/* « Bureau » synthétique : des applications (processus distincts) remplies de VRAIES pages mémoire capturées,
 * un utilisateur qui passe de l'une à l'autre, des tâches de fond périodiques. Mesure les latences et
 * vérifie l'intégrité des données. Même graine => même scénario.
 * usage: bureau corpus.bin total_mo duree_s graine [verif_pct] */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define PG 4096
#define CH 256                       /* pages par morceau (1 Mio) */
#define APP 512                      /* Mio par application */
#define MAXA 64
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
static uint64_t mix(uint64_t x){x+=0x9E3779B97F4A7C15ULL;x=(x^x>>30)*0xBF58476D1CE4E5B9ULL;x=(x^x>>27)*0x94D049BB133111EBULL;return x^x>>31;}
static uint64_t rs;static uint64_t rnd(void){return mix(rs++);}
static const uint8_t*C;static size_t cn;static uint8_t*A;static uint16_t*ver;static int id;static volatile int quit;
static uint8_t kind[APP];            /* 0 froid, 1 chaud (à chaque usage), 2 périodique */
static double period;
static void page(uint8_t*o,int ch,int p){uint64_t s=mix(id*1000003ULL+ch);
  if(s%100<15){uint64_t*q=(uint64_t*)o;for(int i=0;i<PG/8;i++)q[i]=mix(s+p*512ULL+i);}       /* 15 % de médias déjà compressés */
  else memcpy(o,C+(mix(s)%(cn/CH)*CH+p)*PG,PG);
  ((uint32_t*)o)[0]=id<<20|ch<<8|p;((uint32_t*)o)[1]=ver[ch*CH+p];}
static void touch(int ch,int p,int wr){volatile uint8_t*q=A+((size_t)ch*CH+p)*PG;if(wr)((volatile uint32_t*)q)[1]=__atomic_add_fetch(&ver[ch*CH+p],1,__ATOMIC_RELAXED);else(void)q[128];}
static void*bg(void*_){double t=now()+period*(mix(id)%100)/100.;while(!quit){double w=t-now();if(w>0){usleep(fmin(w,.2)*1e6);continue;}for(int c=0;c<APP;c++)if(kind[c]==2)for(int p=0;p<CH;p++)touch(c,p,0);t+=period;}return _;}
typedef struct{int op;double arg;}Cmd;typedef struct{int n;double sw;float l[400];}Rep;
static void child(int in,int out){
  int f=open("/proc/self/oom_score_adj",O_WRONLY);if(f>=0){if(write(f,"1000",4)<0){}close(f);}
  A=mmap(0,(size_t)APP<<20,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);ver=calloc(APP*CH,2);
  for(int c=0;c<APP;c++){unsigned r=mix(id*77ULL+c)%100;kind[c]=r<10?1:r<14&&id%2?2:0;}period=8+mix(id*31)%14;
  pthread_t th;Cmd m;static Rep R;rs=id*1e6;int started=0;
  while(read(in,&m,sizeof m)==sizeof m){memset(&R,0,sizeof R);
    if(m.op==0){for(int c=0;c<APP;c++)for(int p=0;p<CH;p++)page(A+((size_t)c*CH+p)*PG,c,p);}
    if(m.op==1){if(!started++)pthread_create(&th,0,bg,0);}
    if(m.op==2){double t=now(),e;for(int c=0;c<APP;c++)if(kind[c]==1)for(int p=0;p<CH;p++)touch(c,p,!(p&3));R.sw=now()-t;e=now()+m.arg;
      int hot[APP],nh=0;for(int c=0;c<APP;c++)if(kind[c]==1)hot[nh++]=c;
      while(now()<e&&R.n<400){t=now();for(int i=0;i<200;i++){uint64_t r=rnd();touch(hot[r%nh],r>>20&(CH-1),!(r>>40&7));}
        if(rnd()%20==0){int c=rnd()%APP;for(int p=0;p<64;p++)touch(c,p,0);}                    /* parfois : un contenu ancien */
        R.l[R.n++]=now()-t;usleep(8000);}}
    if(m.op==3){quit=1;if(started)pthread_join(th,0);uint8_t b[PG];for(int c=0;c<APP;c++)if(mix(c*13+id)%100<m.arg)for(int p=0;p<CH;p++){page(b,c,p);R.n++;if(memcmp(b,A+((size_t)c*CH+p)*PG,PG))R.sw++;}}
    if(write(out,&R,sizeof R)!=sizeof R)break;}
  _exit(0);}
static int to[MAXA],fr[MAXA];static pid_t pid[MAXA];
static int rdall(int f,void*b,size_t n){size_t g=0;while(g<n){ssize_t r=read(f,(char*)b+g,n-g);if(r<=0)return -1;g+=r;}return 0;}
static int cmpf(const void*a,const void*b){float x=*(float*)a,y=*(float*)b;return x<y?-1:x>y;}
static float q(float*v,int n,double p){return n?v[(int)fmin(n-1,p*n)]:0;}
static double vm(const char*k){char l[128],n[64];double v;FILE*f=fopen("/proc/vmstat","r");while(f&&fgets(l,128,f))if(sscanf(l,"%63s %lf",n,&v)==2&&!strcmp(n,k)){fclose(f);return v;}if(f)fclose(f);return 0;}
static double cpu(void){double a[8];FILE*f=fopen("/proc/stat","r");int n=fscanf(f,"cpu %lf %lf %lf %lf %lf %lf %lf",a,a+1,a+2,a+3,a+4,a+5,a+6);fclose(f);return n==7?(a[0]+a[1]+a[2]+a[5]+a[6])/sysconf(_SC_CLK_TCK):0;}
static void die_all(int na){for(int i=0;i<na;i++)kill(pid[i],SIGKILL);}
int main(int c,char**v){if(c<5)return 1;signal(SIGPIPE,SIG_IGN);int na=atoi(v[2])/APP;double D=atof(v[3]);uint64_t seed=atoi(v[4]);double vp=c>5?atof(v[5]):5;if(na>MAXA)na=MAXA;
  int f=open(v[1],O_RDONLY);struct stat s;if(f<0||fstat(f,&s)){perror(v[1]);return 1;}cn=s.st_size/PG;C=mmap(0,s.st_size,PROT_READ,MAP_SHARED,f,0);
  for(int i=0;i<na;i++){int a[2],b[2];if(pipe(a)||pipe(b))return 1;id=i;if(!(pid[i]=fork())){close(a[1]);close(b[0]);for(int j=0;j<i;j++){close(to[j]);close(fr[j]);}child(a[0],b[1]);}close(a[0]);close(b[1]);to[i]=a[1];fr[i]=b[0];}
  static Rep R;Cmd m={0,0};double t=now();
  for(int i=0;i<na;i+=3){for(int j=i;j<i+3&&j<na;j++)if(write(to[j],&m,sizeof m)<0){}
    for(int j=i;j<i+3&&j<na;j++)if(rdall(fr[j],&R,sizeof R)){printf("{\"ok\":0,\"mort_a_mo\":%d}\n",i*APP);die_all(na);return 3;}}
  double tf=now()-t;m.op=1;for(int i=0;i<na;i++){if(write(to[i],&m,sizeof m)<0||rdall(fr[i],&R,sizeof R)){printf("{\"ok\":0,\"mort_a_mo\":%d}\n",na*APP);die_all(na);return 3;}}
  sleep(3);
  double si=vm("pswpin"),so=vm("pswpout"),al=vm("allocstall_normal")+vm("allocstall_movable")+vm("allocstall_dma32"),c0=cpu();t=now();
  static float L[200000],W[1000];int nl=0,nw=0;rs=seed*7777777;double zs=0;for(int i=1;i<=na;i++)zs+=1./i;m.op=2;
  while(now()-t<D){double u=(rnd()%1000000)/1e6*zs;int a=0;while(a<na-1&&(u-=1./(a+1))>0)a++;a=(a*7+3)%na;m.arg=.8+(rnd()%100)/100.;
    if(write(to[a],&m,sizeof m)<0||rdall(fr[a],&R,sizeof R)){printf("{\"ok\":0,\"mort_a_mo\":%d,\"phase\":\"session\"}\n",na*APP);die_all(na);return 3;}
    W[nw++]=R.sw*1e3;for(int i=0;i<R.n&&nl<200000;i++)L[nl++]=R.l[i]*1e3;}
  double dt=now()-t;si=vm("pswpin")-si;so=vm("pswpout")-so;al=vm("allocstall_normal")+vm("allocstall_movable")+vm("allocstall_dma32")-al;double c1=cpu()-c0;
  double av=0;{char l[128];FILE*h=fopen("/proc/meminfo","r");while(fgets(l,128,h))if(sscanf(l,"MemAvailable: %lf",&av)==1)break;fclose(h);}
  double sum=0;for(int i=0;i<nw;i++)sum+=W[i];qsort(L,nl,4,cmpf);qsort(W,nw,4,cmpf);long nv=0,bad=0;m.op=3;m.arg=vp;
  for(int i=0;i<na;i++){if(write(to[i],&m,sizeof m)<0||rdall(fr[i],&R,sizeof R)){bad=-1;break;}nv+=R.n;bad+=R.sw;}
  die_all(na);while(wait(0)>0);
  printf("{\"ok\":1,\"total_mo\":%d,\"remplissage_s\":%.1f,\"bascules\":%d,\"bascule_moy_ms\":%.1f,\"bascule_p50_ms\":%.1f,\"bascule_p95_ms\":%.1f,\"action_p50_ms\":%.3f,\"action_p99_ms\":%.3f,\"action_max_ms\":%.1f,\"swapin_mo_s\":%.1f,\"swapout_mo_s\":%.1f,\"allocstall\":%.0f,\"cpu_coeurs\":%.2f,\"dispo_mo\":%.0f,\"pages_verifiees\":%ld,\"pages_corrompues\":%ld}\n",
    na*APP,tf,nw,sum/nw,q(W,nw,.5),q(W,nw,.95),q(L,nl,.5),q(L,nl,.99),L[nl-1],si/256/dt,so/256/dt,al,c1/dt,av/1024,nv,bad);return 0;}
