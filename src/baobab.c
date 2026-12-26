/* baobab — compression de RAM en direct, pilotée par un modèle appris en ligne (Linux, root).
 *
 * Le noyau compresse (zram). DAMON observe quelles zones de RAM sont utilisées. Baobab décide QUOI
 * compresser et QUAND : un petit réseau de neurones estime, pour chaque bloc de 128 Kio, la
 * probabilité qu'il resserve dans les HORIZON secondes, et les blocs « gros gain, faible risque »
 * partent dans zram avant que la mémoire ne manque.
 * Aucune donnée ne transite par Baobab : une erreur du modèle coûte du temps, jamais des données. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <lz4.h>

#define PG 4096UL
#define BP 32                       /* pages par bloc */
#define BS (BP*PG)
#define HORIZON 20                  /* s : « va-t-il resservir d'ici là ? » */
#define AGGR 0.2                    /* s : fenêtre d'agrégation DAMON */
#define RUN "/run/baobab"
#define Z "/sys/block/zram0/"
#define KD "/sys/kernel/mm/damon/admin/kdamonds/"
#define CTX KD "0/contexts/0/"

static volatile sig_atomic_t stop_flag;
static void on_sig(int s){(void)s;stop_flag=1;}
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
static void die(const char*f,...){va_list a;va_start(a,f);fputs("baobab: ",stderr);vfprintf(stderr,f,a);fputc('\n',stderr);va_end(a);exit(1);}
static int put(const char*p,const char*f,...){char b[256];va_list a;va_start(a,f);int n=vsnprintf(b,sizeof b,f,a);va_end(a);
  int h=open(p,O_WRONLY);if(h<0)return -1;int r=write(h,b,n)==n?0:-1;int e=errno;close(h);errno=e;return r;}
static int get(const char*p,char*b,int n){int h=open(p,O_RDONLY);if(h<0)return -1;int r=read(h,b,n-1);close(h);if(r<0)return -1;b[r]=0;return r;}
static long long getll(const char*p){char b[64];return get(p,b,sizeof b)<0?-1:atoll(b);}
static long meminfo(const char*k){char b[8192];if(get("/proc/meminfo",b,sizeof b)<0)return 0;char*p=strstr(b,k);return p?atol(p+strlen(k)+1):0;} /* Kio */
/* RAM réellement utilisable (hors pages géantes réservées) */
static long ram_kb(void){return meminfo("MemTotal")-meminfo("HugePages_Total")*meminfo("Hugepagesize");}

/* ------------------------------------------------------------------ zram */
static void setup(const char*algo,double factor){
  char b[256];if(get(Z "disksize",b,sizeof b)<0)die("pas de /dev/zram0 (modprobe zram ?)");
  if(atoll(b))die("zram0 est deja utilise ; je n'y touche pas");
  mkdir(RUN,0755);FILE*f=fopen(RUN "/sysctl","w");if(!f)die("%s: %s",RUN,strerror(errno));
  fprintf(f,"%lld %lld\n",getll("/proc/sys/vm/swappiness"),getll("/proc/sys/vm/page-cluster"));fclose(f);
  if(put(Z "comp_algorithm","%s",algo))die("algorithme %s absent de ce noyau",algo);
  if(put(Z "disksize","%lldK",(long long)(ram_kb()*factor)))die("disksize: %s",strerror(errno));
  if(system("mkswap /dev/zram0 >/dev/null && swapon -p 100 /dev/zram0"))die("swapon a echoue");
  put("/proc/sys/vm/swappiness","180");put("/proc/sys/vm/page-cluster","0"); /* réglages conseillés pour un swap en RAM */
  printf("zram0 actif : %s, %ld Mio de RAM utilisable, %ld Mio de swap compresse\n",algo,ram_kb()/1024,(long)(ram_kb()*factor/1024));}
static void teardown(void){char b[64];int s,p;if(get(RUN "/sysctl",b,sizeof b)<0||sscanf(b,"%d %d",&s,&p)!=2)die("rien a defaire (setup n'a pas ete lance)");
  if(system("swapoff /dev/zram0"))die("swapoff a echoue (pas assez de RAM pour tout decompresser ? fermez des applications)");
  put(Z "reset","1");put("/proc/sys/vm/swappiness","%d",s);put("/proc/sys/vm/page-cluster","%d",p);unlink(RUN "/sysctl");puts("zram0 arrete, reglages restaures");}

/* ------------------------------------------------------------------ DAMON */
typedef struct{uint64_t s,e;float nr,idle;}Reg;
static Reg*reg;static int nreg,creg;
static int cmpreg(const void*a,const void*b){uint64_t x=((Reg*)a)->s,y=((Reg*)b)->s;return x<y?-1:x>y;}
static void damon_start(void){
  char l[256],p[256];if(access(KD "nr_kdamonds",W_OK))die("DAMON absent (CONFIG_DAMON_SYSFS, CONFIG_DAMON_PADDR)");
  if(getll(KD "nr_kdamonds")>0&&get(KD "0/state",l,sizeof l)>0&&!strncmp(l,"on",2))die("DAMON deja utilise par un autre outil");
  put(KD "nr_kdamonds","1");put(KD "0/contexts/nr_contexts","1");if(put(CTX "operations","paddr"))die("DAMON paddr indisponible");
  put(CTX "monitoring_attrs/intervals/sample_us","20000");put(CTX "monitoring_attrs/intervals/aggr_us","%d",(int)(AGGR*1e6));put(CTX "monitoring_attrs/intervals/update_us","2000000");
  put(CTX "monitoring_attrs/nr_regions/max","20000");put(CTX "monitoring_attrs/nr_regions/min","4000");
  put(CTX "targets/nr_targets","1");uint64_t a[64][2];int n=0;FILE*f=fopen("/proc/iomem","r");
  while(f&&fgets(l,sizeof l,f)&&n<64)if(l[0]!=' '&&strstr(l,"System RAM")){unsigned long long x,y;if(sscanf(l,"%llx-%llx",&x,&y)==2&&y>x&&y-x>(16<<20)){a[n][0]=x;a[n++][1]=y+1;}}
  if(f)fclose(f);if(!n)die("/proc/iomem illisible (root requis)");
  put(CTX "targets/0/regions/nr_regions","%d",n);for(int i=0;i<n;i++){snprintf(p,sizeof p,CTX "targets/0/regions/%d/start",i);put(p,"%llu",(unsigned long long)a[i][0]);snprintf(p,sizeof p,CTX "targets/0/regions/%d/end",i);put(p,"%llu",(unsigned long long)a[i][1]);}
  /* on ne demande que le chaud (schéma 0) et le tout juste refroidi (schéma 1) : le reste est froid, inutile de le lire */
  put(CTX "schemes/nr_schemes","2");for(int i=0;i<2;i++){
    #define SCH(f,v) (snprintf(p,sizeof p,CTX "schemes/%d/" f,i),put(p,"%s",v))
    SCH("action","stat");SCH("access_pattern/sz/max","18446744073709551615");SCH("access_pattern/nr_accesses/min",i?"0":"1");SCH("access_pattern/nr_accesses/max",i?"0":"4294967295");SCH("access_pattern/age/max",i?"8":"4294967295");}
  if(put(KD "0/state","on"))die("DAMON ne demarre pas: %s",strerror(errno));}
static void damon_stop(void){put(KD "0/state","off");put(KD "nr_kdamonds","0");}
static int rd_at(int d,const char*f,uint64_t*v){char b[32];int h=openat(d,f,O_RDONLY);if(h<0)return -1;int r=read(h,b,31);close(h);if(r<=0)return -1;b[r]=0;*v=strtoull(b,0,10);return 0;}
static void damon_read(void){
  if(put(KD "0/state","update_schemes_tried_regions"))return;
  nreg=0;for(int i=0;i<2;i++){DIR*D=opendir(i?CTX "schemes/1/tried_regions":CTX "schemes/0/tried_regions");if(!D)continue;struct dirent*e;
    while((e=readdir(D)))if(isdigit(e->d_name[0])){int d=openat(dirfd(D),e->d_name,O_RDONLY|O_DIRECTORY);uint64_t s,t,n,a;if(d<0)continue;
      if(!rd_at(d,"start",&s)&&!rd_at(d,"end",&t)&&!rd_at(d,"nr_accesses",&n)&&!rd_at(d,"age",&a)){if(nreg==creg)reg=realloc(reg,(creg=creg?creg*2:8192)*sizeof*reg);reg[nreg++]=(Reg){s,t,n,n?0:a*AGGR};}
      close(d);}
    closedir(D);}
  qsort(reg,nreg,sizeof*reg,cmpreg);}
static const Reg*damon_find(uint64_t pa){static int c;if(c<nreg&&reg[c].s<=pa&&pa<reg[c].e)return reg+c;
  int l=0,h=nreg-1;while(l<=h){int m=(l+h)/2;if(pa<reg[m].s)h=m-1;else if(pa>=reg[m].e)l=m+1;else{c=m;return reg+m;}}return 0;}

/* ------------------------------------------------------------------ modèle : perceptron 10-16-1, Adam */
#define NF 10
#define NH 16
#define NW (NH*(NF+1)+NH+1)
typedef struct{char magic[8];double t;float w[NW],m[NW],v[NW];}Model;
static Model M;
static float fwd(const float*x,float*h){const float*w=M.w;float o=w[NW-1];for(int j=0;j<NH;j++){const float*r=w+j*(NF+1);float s=r[NF];for(int i=0;i<NF;i++)s+=r[i]*x[i];h[j]=s>0?s:.01f*s;o+=w[NH*(NF+1)+j]*h[j];}return 1/(1+expf(-o));}
static float predict(const float*x){float h[NH];return fwd(x,h);}
static void train(float(*x)[NF],const uint8_t*y,int n){ /* un pas sur un mini-lot */
  float g[NW]={0},h[NH];for(int k=0;k<n;k++){float e=fwd(x[k],h)-y[k];g[NW-1]+=e;for(int j=0;j<NH;j++){float d=e*M.w[NH*(NF+1)+j]*(h[j]>0?1:.01f);g[NH*(NF+1)+j]+=e*h[j];float*r=g+j*(NF+1);for(int i=0;i<NF;i++)r[i]+=d*x[k][i];r[NF]+=d;}}
  M.t++;double c1=1-pow(.9,M.t),c2=1-pow(.999,M.t);for(int i=0;i<NW;i++){float q=g[i]/n;M.m[i]=.9f*M.m[i]+.1f*q;M.v[i]=.999f*M.v[i]+.001f*q*q;M.w[i]-=.003f*(M.m[i]/c1)/(sqrtf(M.v[i]/c2)+1e-8f);}}
static void model_init(const char*f){FILE*h=f?fopen(f,"rb"):0;if(h){int ok=fread(&M,sizeof M,1,h)==1&&!memcmp(M.magic,"BAOBAB1",8);fclose(h);if(ok)return;fprintf(stderr,"baobab: modele %s illisible, je repars de zero\n",f);}
  memset(&M,0,sizeof M);memcpy(M.magic,"BAOBAB1",8);srand(7);for(int i=0;i<NW;i++)M.w[i]=(rand()/(float)RAND_MAX-.5f)*.6f;}
static void model_save(const char*f){char t[512];snprintf(t,sizeof t,"%s.tmp",f);FILE*h=fopen(t,"wb");if(!h)return;int ok=fwrite(&M,sizeof M,1,h)==1;if(fclose(h)==0&&ok)rename(t,f);}

/* ------------------------------------------------------------------ blocs */
typedef struct{uint64_t key;                      /* pid<<40 | adresse/BS ; 0 = libre */
  float hs,hl,idle,gap,ratio,pidle,pact;double born,last,out,pref;uint32_t seen;uint16_t ep,rf;uint8_t pres,swp,hot;}Blk;
static Blk*T;static size_t cap=1<<16,cnt;static uint32_t tick;static double tnow;
static size_t slot(uint64_t k){size_t i=(k*0x9E3779B97F4A7C15ULL)>>20&(cap-1);while(T[i].key&&T[i].key!=k)i=(i+1)&(cap-1);return i;}
static void rehash(size_t nc){Blk*o=T;size_t oc=cap;T=calloc(nc,sizeof*T);if(!T)die("memoire");cap=nc;cnt=0;for(size_t i=0;i<oc;i++)if(o[i].key&&o[i].seen+1>=tick){T[slot(o[i].key)]=o[i];cnt++;}free(o);}
static Blk*blk(uint64_t k){size_t i=slot(k);if(!T[i].key){memset(T+i,0,sizeof*T);T[i].key=k;T[i].born=T[i].last=tnow;T[i].ratio=-1;cnt++;}return T+i;}
static void feats(const Blk*b,float*x){float g=b->gap>0?b->gap:120;
  x[0]=log1pf(b->idle)/4;x[1]=b->hs;x[2]=b->hl;x[3]=log1pf(b->ep)/3;x[4]=log1pf(g)/4;x[5]=fminf(b->idle/g,4)/2;x[6]=log1pf(b->rf)/2;x[7]=log1pf(b->pidle)/4;x[8]=b->pact;x[9]=b->swp>BP/2;}

static int self_pid,min_mb=32;static double t_damon;
static uint64_t pmb[2048];
static void scan_proc(int pid,double dt){
  char p[64],l[512];snprintf(p,sizeof p,"/proc/%d/statm",pid);char b[128];long sz,rss,sh;if(get(p,b,sizeof b)<0||sscanf(b,"%ld %ld %ld",&sz,&rss,&sh)!=3)return;
  /* le swap ne compte pas dans rss : on lit VmSwap si le processus paraît petit */
  if((rss-sh)*4<min_mb*1024L){char s[4096];snprintf(p,sizeof p,"/proc/%d/status",pid);if(get(p,s,sizeof s)<0)return;char*q=strstr(s,"VmSwap:");if(!q||(rss-sh)*4+atol(q+7)<min_mb*1024L)return;}
  snprintf(p,sizeof p,"/proc/%d/maps",pid);FILE*f=fopen(p,"r");if(!f)return;snprintf(p,sizeof p,"/proc/%d/pagemap",pid);int pm=open(p,O_RDONLY);if(pm<0){fclose(f);return;}
  static uint64_t*ks;static size_t cks;size_t nk=0,act=0,pre=0;float pid_idle=1e6;
  while(fgets(l,sizeof l,f)){unsigned long a,e,ino;char pr[8];int o=0;if(sscanf(l,"%lx-%lx %7s %*s %*s %lu %n",&a,&e,pr,&ino,&o)<4)continue;
    if(ino||pr[1]!='w'||pr[3]!='p'||!strncmp(l+o,"[stack",6)||!strncmp(l+o,"[v",2))continue;
    for(unsigned long A=a&~(sizeof pmb/8*PG-1);A<e;A+=sizeof pmb/8*PG){unsigned long lo=A<a?a:A,hi=A+sizeof pmb/8*PG;if(hi>e)hi=e;
      ssize_t r=pread(pm,pmb,(hi-lo)/PG*8,lo/PG*8);if(r<=0)break;size_t n=r/8;
      for(size_t i=0;i<n;){unsigned long va=lo+i*PG,be=(va/BS+1)*BS;size_t m=(be-va)/PG;if(i+m>n)m=n-i;
        int P=0,S=0,H=0;float nr=0,id=0;for(size_t j=i;j<i+m;j++){uint64_t v=pmb[j];if(v>>63){P++;if((j&7)==0){const Reg*g=damon_find((v&((1ULL<<55)-1))*PG);H++;if(g){nr+=g->nr;id+=g->idle;}else id+=1e3;}}else if(v>>62&1)S++;}
        i+=m;if(!P&&!S)continue;
        uint64_t k=(uint64_t)pid<<40|(va/BS&((1ULL<<40)-1));Blk*q=blk(k);int first=q->seen==0;
        if(q->seen==tick){q->pres=fmin(BP,q->pres+P);q->swp=fmin(BP,q->swp+S);continue;}           /* bloc à cheval sur deux zones */
        int ref=!first&&q->swp>=S+2&&P>q->pres;                                                    /* revenu du swap = utilisé */
        float heat=H?nr/H/(float)(AGGR/0.02):0;int hot=ref||(H&&(heat>.04f||id/H<fmin(dt,1.6)*.75f));
        if(H||S||ref){float as=expf(-dt/10),al=expf(-dt/60);q->hs=as*q->hs+(1-as)*hot;q->hl=al*q->hl+(1-al)*hot;
          if(hot){if(!q->hot&&!first){float g=tnow-q->last;q->gap=q->gap>0?.7f*q->gap+.3f*g:g;if(q->ep<65535)q->ep++;}q->last=tnow;}
          q->hot=hot;}
        if(ref&&q->rf<65535)q->rf++;q->idle=tnow-q->last;q->pres=P;q->swp=S;q->seen=tick;
        if(hot)act++;pre++;if(nk==cks)ks=realloc(ks,(cks=cks?cks*2:65536)*8);ks[nk++]=k;}}}
  /* contexte du processus : quand a-t-il vraiment travaillé (≥2 % de ses blocs) pour la dernière fois ? */
  static struct{int pid;double t;float a;}ps[4096];int h=pid&4095;if(ps[h].pid!=pid){ps[h].pid=pid;ps[h].t=tnow;ps[h].a=0;}
  float fr=pre?(float)act/pre:0;if(fr>.02f)ps[h].t=tnow;ps[h].a=.8f*ps[h].a+.2f*fr;pid_idle=tnow-ps[h].t;
  for(size_t i=0;i<nk;i++){Blk*q=T+slot(ks[i]);q->pidle=pid_idle;q->pact=ps[h].a;}
  close(pm);fclose(f);}
static void scan(double dt){tick++;if(cnt*2>cap)rehash(cap*2);else if(tick%32==0)rehash(cap);
  double a=now();damon_read();t_damon=now()-a;DIR*D=opendir("/proc");struct dirent*e;while(D&&(e=readdir(D)))if(isdigit(e->d_name[0])){int p=atoi(e->d_name);if(p>1&&p!=self_pid){if(cnt*2>cap)rehash(cap*2);scan_proc(p,dt);}}if(D)closedir(D);}

/* ------------------------------------------------------------------ apprentissage continu */
typedef struct{uint64_t key;double t;float x[NF],idle;}Snap;
#define SPT 512
#define RB 65536
static Snap*snap;static int sh,st_;                     /* file circulaire d'instantanés à étiqueter */
static float rx[RB][NF];static uint8_t ry[RB];static int rn;
#define EV 20000
static float ep_[EV],ei[EV];static uint8_t ey[EV];static int en;
static float*sk;static int cmpk(const void*a,const void*b){float x=sk[*(int*)a],y=sk[*(int*)b];return x<y?-1:x>y;}
static double auc(float*s){int n=en<EV?en:EV,*ix=malloc(n*sizeof*ix);double r=0,p=0;for(int i=0;i<n;i++)ix[i]=i;sk=s;qsort(ix,n,sizeof*ix,cmpk);
  for(int i=0;i<n;){int j=i;while(j<n&&s[ix[j]]==s[ix[i]])j++;double a=(i+j+1)/2.;for(int k=i;k<j;k++)if(ey[ix[k]]){r+=a;p++;}i=j;}free(ix);return p&&p<n?(r-p*(p+1)/2)/(p*(n-p)):.5;}
static void learn(void){
  static float X[64][NF];uint8_t Y[64];int fresh=0;
  while(st_!=sh&&tnow-snap[st_&(RB-1)].t>=HORIZON){Snap*s=&snap[st_++&(RB-1)];size_t i=slot(s->key);if(!T[i].key||T[i].seen!=tick)continue;
    int y=T[i].last>s->t+.01;int k=en++%EV;ep_[k]=predict(s->x);ei[k]=-s->idle;ey[k]=y;      /* évalué AVANT d'apprendre dessus */
    memcpy(rx[rn%RB],s->x,sizeof s->x);ry[rn++%RB]=y;fresh++;}
  int n=rn<RB?rn:RB;if(fresh&&n>=256)for(int b=0;b<24;b++){for(int k=0;k<64;k++){int j=rand()%n;memcpy(X[k],rx[j],sizeof X[k]);Y[k]=ry[j];}train(X,Y,64);}
  for(int k=0,t=0;k<SPT&&t<SPT*40;t++){Blk*b=T+((size_t)rand()*7919+rand())%cap;if(!b->key||b->seen!=tick)continue;Snap*s=&snap[sh++&(RB-1)];s->key=b->key;s->t=tnow;s->idle=b->idle;feats(b,s->x);k++;}}

/* ------------------------------------------------------------------ décision */
typedef struct{float s;uint64_t key;uint32_t slot;}Cand;
static int cmpc(const void*a,const void*b){float x=((Cand*)a)->s,y=((Cand*)b)->s;return x>y?-1:x<y;}
static int cmpck(const void*a,const void*b){uint64_t x=((Cand*)a)->key,y=((Cand*)b)->key;return x<y?-1:x>y;}
static float measure(uint64_t key){ /* compressibilité : on la MESURE sur 2 pages, inutile de la prédire */
  static char pg[PG],o[LZ4_COMPRESSBOUND(PG)];pid_t pid=key>>40;uint64_t va=(key&((1ULL<<40)-1))*BS;int c=0,n=0;char p[64];uint64_t e[BP];
  snprintf(p,sizeof p,"/proc/%d/pagemap",pid);int f=open(p,O_RDONLY);if(f<0)return 1;int r=pread(f,e,sizeof e,va/PG*8);close(f);
  for(int j=5;j<r/8&&n<2;j+=11)if(e[j]>>63){struct iovec L={pg,PG},R={(void*)(va+j*PG),PG};if(process_vm_readv(pid,&L,1,&R,1,0)!=(ssize_t)PG)continue;int z=LZ4_compress_default(pg,o,PG,sizeof o);c+=z>3264?4096:z;n++;}
  return n?n*4096.f/(c?c:1):2;}
static size_t advise(Cand*c,int n,int adv){ /* regroupe par processus ; renvoie les octets acceptés */
  qsort(c,n,sizeof*c,cmpck);size_t tot=0;for(int i=0;i<n;){pid_t pid=c[i].key>>40;struct iovec v[256];int m=0;
    for(;i<n&&(pid_t)(c[i].key>>40)==pid&&m<256;i++){char*a=(char*)((c[i].key&((1ULL<<40)-1))*BS);if(m&&(char*)v[m-1].iov_base+v[m-1].iov_len==a)v[m-1].iov_len+=BS;else v[m++]=(struct iovec){a,BS};}
    int fd=syscall(SYS_pidfd_open,pid,0);if(fd<0)continue;for(int k=0;k<m;){ssize_t r=syscall(SYS_process_madvise,fd,v+k,m-k,adv,0);if(r<=0){k++;continue;}tot+=r;while(k<m&&r>=(ssize_t)v[k].iov_len)r-=v[k++].iov_len;if(r>0)k++;}
    close(fd);}
  return tot;}
typedef struct{int ai,prefetch;double lo,hi;}Pol;
static double tot_out,tot_pref,t_damon,t_scan,t_learn,t_dec;
static void decide(const Pol*P){
  static Cand*c;static size_t cc;double ram=ram_kb()/1024.,av=meminfo("MemAvailable")/1024.;size_t n=0;static int on;
  /* N'agir que pendant une montée de charge (la demande anonyme croît) : en régime stable, les essais
   * montrent que la LRU du noyau, qui voit chaque page, choisit mieux que nous. */
  static double pd,pt,burst=-1e9;double dem=(meminfo("AnonPages")+meminfo("SwapTotal")-meminfo("SwapFree"))/1024.;
  if(pt&&(dem-pd)/(tnow-pt)>50)burst=tnow;pd=dem;pt=tnow;
  if(tnow-burst>3||av>=P->hi*ram)on=0;else if(av<P->lo*ram)on=1;
  if(cc<cnt+1)c=realloc(c,(cc=cnt*2+1)*sizeof*c);
  if(on){int crit=av<P->lo*ram/2,budget=6000;double need=(P->hi*ram-av)*1048576;if(need>768e6)need=768e6;
    for(size_t i=0;i<cap;i++){Blk*b=T+i;if(!b->key||b->seen!=tick||b->pres<4||b->hot||b->idle<2||tnow-b->pref<HORIZON)continue;float x[NF],s;
      if(P->ai){feats(b,x);float p=predict(x);if(p>.5f&&!crit)continue;s=(1-1/(b->ratio>0?b->ratio:2.5f))/(p+.01f);}else s=b->idle;
      if(b->ratio>0&&b->ratio<1.15f)continue;
      c[n++]=(Cand){s,b->key,i};}
    qsort(c,n,sizeof*c,cmpc);size_t k=0;double got=0;for(size_t i=0;i<n&&got<need;i++){Blk*b=T+c[i].slot;
      if(b->ratio<0&&budget-->0){b->ratio=measure(b->key);if(b->ratio<1.15f)continue;}
      b->out=tnow;got+=b->pres*PG*(1-1/(b->ratio>1?b->ratio:2.5));tot_out+=b->pres*PG;c[k++]=c[i];}
    advise(c,k,MADV_PAGEOUT);}
  else if(P->ai&&P->prefetch&&av>P->hi*ram){size_t k=0; /* mémoire disponible : on ramène d'avance ce qui va resservir */
    for(size_t i=0;i<cap;i++){Blk*b=T+i;if(!b->key||b->seen!=tick||b->swp<4||tnow-b->pref<HORIZON)continue;float x[NF];feats(b,x);float p=predict(x);if(p>.6f)c[n++]=(Cand){p,b->key,i};}
    qsort(c,n,sizeof*c,cmpc);double room=(av-P->lo*ram)*1048576*.5;if(room>128e6)room=128e6;for(;k<n&&room>0;k++){Blk*b=T+c[k].slot;b->pref=tnow;room-=b->swp*PG;tot_pref+=b->swp*PG;}
    advise(c,k,MADV_WILLNEED);}}

static void status(double t0,FILE*log,const Pol*P){
  char m[256];unsigned long long o=0,z=0,u=0;if(get(Z "mm_stat",m,sizeof m)>0)sscanf(m,"%llu %llu %llu",&o,&z,&u);struct rusage r;getrusage(RUSAGE_SELF,&r);
  double cpu=r.ru_utime.tv_sec+r.ru_stime.tv_sec+(r.ru_utime.tv_usec+r.ru_stime.tv_usec)*1e-6;char b[768];
  int n=snprintf(b,sizeof b,"{\"t\":%.1f,\"mode\":\"%s\",\"ram_mb\":%ld,\"dispo_mb\":%ld,\"stocke_mb\":%llu,\"occupe_mb\":%llu,\"gagne_mb\":%lld,\"ratio\":%.2f,\"blocs\":%zu,\"regions\":%d,\"evince_mb\":%.0f,\"precharge_mb\":%.0f,\"auc_ia\":%.3f,\"auc_age\":%.3f,\"exemples\":%d,\"cpu_pct\":%.1f,\"rss_mb\":%ld,\"ms\":[%.0f,%.0f,%.0f,%.0f]}\n",
    tnow-t0,P->ai?"ia":"age",ram_kb()/1024,meminfo("MemAvailable")/1024,o>>20,u>>20,((long long)o-(long long)u)>>20,u?(double)o/u:0,cnt,nreg,tot_out/1048576,tot_pref/1048576,en?auc(ep_):.5,en?auc(ei):.5,en,100*cpu/(tnow-t0+.01),r.ru_maxrss/1024,t_damon*1e3,t_scan*1e3,t_learn*1e3,t_dec*1e3);
  if(log){fwrite(b,1,n,log);fflush(log);}int h=open(RUN "/status.tmp",O_WRONLY|O_CREAT|O_TRUNC,0644);if(h>=0){if(write(h,b,n)==n)rename(RUN "/status.tmp",RUN "/status.json");close(h);}}

static void run(Pol P,const char*mf,const char*lf){
  mkdir(RUN,0755);int lk=open(RUN "/lock",O_CREAT|O_RDWR,0600);if(lk<0||flock(lk,LOCK_EX|LOCK_NB))die("deja en cours d'execution");
  if(getll(Z "disksize")<=0)die("lancez d'abord : baobab setup");
  self_pid=getpid();struct sigaction sa={.sa_handler=on_sig};sigaction(SIGINT,&sa,0);sigaction(SIGTERM,&sa,0);
  T=calloc(cap,sizeof*T);snap=calloc(RB,sizeof*snap);if(!T||!snap)die("memoire");model_init(mf);put("/proc/self/oom_score_adj","-900");
  mlockall(MCL_CURRENT|MCL_FUTURE);damon_start();FILE*log=lf?fopen(lf,"w"):0;double t0=now(),pt=t0,sv=t0;
  while(!stop_flag){usleep(200000);tnow=now();double dt=tnow-pt;int low=meminfo("MemAvailable")<P.lo*ram_kb();if(dt<(low?1:3))continue;pt=tnow;
    double a=now();scan(dt);double b=now();learn();double d=now();decide(&P);t_scan=b-a;t_learn=d-b;t_dec=now()-d;status(t0,log,&P);if(mf&&tnow-sv>30){model_save(mf);sv=tnow;}}
  damon_stop();if(mf)model_save(mf);if(log)fclose(log);unlink(RUN "/status.json");}

int main(int c,char**v){
  const char*cmd=c>1?v[1]:"help",*algo="lz4",*mf=0,*lf=0;double fac=2;Pol P={1,1,.06,.09};
  for(int i=2;i<c;i++){char*a=v[i];
    #define NEXT (i+1<c?v[++i]:(die("%s attend une valeur",a),(char*)0))
    if(!strcmp(a,"--algo"))algo=NEXT;else if(!strcmp(a,"--taille"))fac=atof(NEXT);else if(!strcmp(a,"--modele"))mf=NEXT;else if(!strcmp(a,"--journal"))lf=NEXT;
    else if(!strcmp(a,"--sans-ia"))P.ai=0;else if(!strcmp(a,"--sans-prechargement"))P.prefetch=0;else if(!strcmp(a,"--min-mo"))min_mb=atoi(NEXT);else die("option inconnue %s",a);}
  if(!strcmp(cmd,"status")){char b[1024];if(get(RUN "/status.json",b,sizeof b)<0){puts("baobab n'est pas lance");return 1;}fputs(b,stdout);return 0;}
  if(!strcmp(cmd,"setup")||!strcmp(cmd,"run")||!strcmp(cmd,"stop")){if(geteuid())die("root requis");if(fac<=0||fac>4)die("--taille entre 0 et 4");
    if(*cmd=='r')run(P,mf,lf);else if(cmd[1]=='e')setup(algo,fac);else teardown();return 0;}
  puts("usage: baobab setup [--algo lz4|zstd] [--taille 2]   active zram (taille = multiple de la RAM)\n"
       "       baobab run [--modele f] [--journal f] [--sans-ia] [--sans-prechargement] [--min-mo 32]\n"
       "       baobab status | stop");return strcmp(cmd,"help")!=0;}
