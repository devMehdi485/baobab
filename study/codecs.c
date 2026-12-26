/* Étude hors ligne : que gagne-t-on, page de 4 Kio par page, avec chaque famille de compresseur ?
 * usage: codecs test.bin entrainement.bin [entrainement2.bin...]
 * Le dictionnaire zstd est appris UNIQUEMENT sur les fichiers d'entraînement.
 * "neuronal" : prédicteur de bits par mélange logistique appris en ligne (un neurone alimenté par
 * 6 contextes, comme lpaq/cmix en miniature). La taille rapportée est l'entropie croisée
 * (= taille d'un codeur arithmétique à <0,1 % près). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>
#include <lz4.h>
#include <zstd.h>
#include <zdict.h>
#define P 4096
#define RAW 3264            /* au-delà, zsmalloc stocke la page entière (4096) */
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
static uint8_t*load(const char*f,size_t*n){struct stat s;FILE*h=fopen(f,"rb");if(!h||fstat(fileno(h),&s)){perror(f);exit(1);}
  uint8_t*b=malloc(s.st_size+1);*n=fread(b,1,s.st_size,h)/P;fclose(h);return b;}
static int same(const uint8_t*p){return !memcmp(p,p+8,P-8);}
#define NC 6
#define HB 16
static float st[NC][1<<HB],w[256][NC],lt[NC];
static double neural(const uint8_t*p){ /* bits produits ; état remis à zéro : chaque page doit se décompresser seule */
  memset(st,0,sizeof st);for(int i=0;i<256;i++)for(int j=0;j<NC;j++)w[i][j]=.4f;double bits=0;
  for(int i=0;i<P;i++){uint32_t c1=i?p[i-1]:0,c2=i>1?p[i-2]:0,c3=i>2?p[i-3]:0,c4=i>3?p[i-4]:0,c8=i>7?p[i-8]:0;
    uint32_t h[NC]={0,c1*0x9E3779B1u+1,(c1|c2<<8)*0x85EBCA6Bu+2,(c1|c2<<8|c3<<16)*0xC2B2AE35u+3,(c8|(i&7)<<8)*0x27D4EB2Fu+4,(c4|c8<<8|(i&3)<<16)*0x165667B1u+5};
    int ctx=1;for(int b=7;b>=0;b--){int y=p[i]>>b&1;float d=0;uint32_t k[NC];
      for(int j=0;j<NC;j++){k[j]=((h[j]+ctx)*0x9E3779B1u)>>(32-HB);lt[j]=st[j][k[j]];d+=w[ctx][j]*lt[j];}
      float q=1/(1+expf(-d));q=q<.0005f?.0005f:q>.9995f?.9995f:q;bits-=log2f(y?q:1-q);
      float e=y-q;for(int j=0;j<NC;j++){w[ctx][j]+=.02f*e*lt[j];float s=1/(1+expf(-lt[j]));float v=lt[j]+1.6f*(y-s)+0.f;st[j][k[j]]=v>7?7:v<-7?-7:v;}
      ctx=ctx*2+y;}}
  return bits;}
int main(int c,char**v){size_t n,cap=P*2;uint8_t*T=load(v[1],&n),out[P*2],back[P];
  /* échantillon régulier de 12000 pages max */
  size_t step=n/12000+1,m=0;for(size_t i=0;i<n;i+=step)memmove(T+P*m++,T+P*i,P);n=m;
  size_t nz=0;for(size_t i=0;i<n;i++)nz+=same(T+i*P);
  static uint8_t dict[65536];size_t dn=0;{uint8_t*b=malloc(3000L*P*(c-2)+1);size_t*sz=malloc(3000L*(c-2)*sizeof*sz),k=0;
    for(int f=2;f<c;f++){size_t q;uint8_t*x=load(v[f],&q);for(size_t i=0;i<q&&k<3000u*(f-1);i+=q/3000+1)if(!same(x+i*P)){memcpy(b+k*P,x+i*P,P);sz[k++]=P;}free(x);}
    dn=ZDICT_trainFromBuffer(dict,sizeof dict,b,sz,k);if(ZDICT_isError(dn)){puts(ZDICT_getErrorName(dn));return 1;}free(b);free(sz);}
  ZSTD_CCtx*cc=ZSTD_createCCtx();ZSTD_DCtx*dc=ZSTD_createDCtx();ZSTD_CDict*cd[2]={ZSTD_createCDict(dict,dn,1),ZSTD_createCDict(dict,dn,3)};ZSTD_DDict*dd=ZSTD_createDDict(dict,dn);
  const char*nm[]={"lz4","zstd-1","zstd-3","zstd-1+dico","zstd-3+dico","neuronal"};
  printf("%s : %zu pages, %.1f %% uniformes (exclues)\n%-13s %7s %11s %11s %10s\n",strrchr(v[1],'/')?strrchr(v[1],'/')+1:v[1],n,100.*nz/n,"codec","ratio","comp us/p","decomp us/p","% brutes");
  uint8_t*Z=malloc(n*cap);int*L=malloc(n*sizeof*L);
  for(int k=0;k<6;k++){size_t N=0,big=0;double tot=0,tc=0,td=0;size_t s=k==5?20:1;
    double t=now();for(size_t i=0;i<n;i+=s){uint8_t*p=T+i*P;L[i]=0;if(same(p))continue;
      L[i]=k==0?LZ4_compress_default((char*)p,(char*)Z+i*cap,P,cap):k<3?(int)ZSTD_compressCCtx(cc,Z+i*cap,cap,p,P,k==1?1:3):k<5?(int)ZSTD_compress_usingCDict(cc,Z+i*cap,cap,p,P,cd[k-3]):(int)(neural(p)/8+4);}
    tc=now()-t;t=now();if(k<5)for(size_t i=0;i<n;i+=s)if(L[i]){if(k==0)LZ4_decompress_safe((char*)Z+i*cap,(char*)back,L[i],P);else if(k<3)ZSTD_decompressDCtx(dc,back,P,Z+i*cap,L[i]);else ZSTD_decompress_usingDDict(dc,back,P,Z+i*cap,L[i],dd);
      }
    td=k<5?now()-t:tc;
    for(size_t i=0;i<n;i+=s)if(L[i]){N++;if(k<5&&i%37==0){ /* contrôle d'intégrité */
        if(k==0)LZ4_decompress_safe((char*)Z+i*cap,(char*)back,L[i],P);else if(k<3)ZSTD_decompressDCtx(dc,back,P,Z+i*cap,L[i]);else ZSTD_decompress_usingDDict(dc,back,P,Z+i*cap,L[i],dd);
        if(memcmp(back,T+i*P,P)){puts("CORRUPTION");return 2;}}
      if(L[i]>RAW){big++;tot+=P;}else tot+=L[i];}
    printf("%-13s %7.2f %11.1f %11.1f %10.1f\n",nm[k],N*(double)P/tot,tc/N*1e6,td/N*1e6,100.*big/N);}
  (void)out;}
