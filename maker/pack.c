// pack CACHE_DIR BLOCKS OUT : copies the listed 64 KB blocks of Apple's shared library, unchanged, into one small file.
// BLOCKS (speech-blocks.txt): the first line names the macOS build, then "FILE-ENDING FIRST COUNT" in units of 64 KB ("-" is the main file).
// Ends with 3 when the library belongs to another build of macOS.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define B 65536ull
typedef struct { char tail[16]; uint64_t size; uint32_t first,count; } F; typedef struct { uint64_t off,n,at; } P;
static F f[64]; static P p[20000]; static uint8_t h[1<<20],buf[B]; static char tails[64][40]; // tails[]: the full subcache suffix for opening files (newer caches use long ones like ".03.dyldreadonly"); f[].tail keeps the 16-byte on-disk field
static void die(const char *s){ fprintf(stderr,"%s\n",s); exit(1); }
static const char *arch(const char *d){ char q[2048]; snprintf(q,sizeof q,"%s/dyld_shared_cache_x86_64h",d); FILE *x=fopen(q,"rb"); if(x){ fclose(x); return "x86_64h"; } return "arm64e"; } // Intel or ARM
static const char *A; // the shared library's architecture, chosen from what the folder holds
static FILE *in(const char *d,const char *t){ char q[2048]; snprintf(q,sizeof q,"%s/dyld_shared_cache_%s%s",d,A,t); FILE *x=fopen(q,"rb"); if(!x) die("A part of Apple's library is missing."); return x; }
int main(int c,char **v){
  if(c!=4) die("pack CACHE_DIR BLOCKS OUT"); A=arch(v[1]); FILE *x=in(v[1],""); if(fread(h,1,sizeof h,x)<0x4000) die("Apple's library is too short."); fclose(x);
  FILE *l=fopen(v[2],"r"); char id[64],u[33]; if(!l||fscanf(l,"build %63s",id)!=1) die("The list of blocks is missing."); for(int i=0;i<16;i++) sprintf(u+i*2,"%02x",h[0x58+i]); if(strcmp(id,u)) return 3;
  uint32_t so,sc,np=0; memcpy(&so,h+0x188,4); memcpy(&sc,h+0x18c,4); if(sc>62||so+sc*56ull>sizeof h) die("Apple's library has an unknown form."); int nf=sc+1; for(uint32_t i=0;i<sc;i++){ memcpy(tails[i+1],h+so+i*56+24,32); tails[i+1][32]=0; memcpy(f[i+1].tail,tails[i+1],15); }
  static struct { char t[40]; unsigned long long a,n; } b[20000]; int nb=0; while(nb<20000&&fscanf(l,"%39s %llu %llu",b[nb].t,&b[nb].a,&b[nb].n)==3){ if(!strcmp(b[nb].t,"-")) b[nb].t[0]=0; nb++; }
  int used=0; for(int i=0;i<nf;i++){ x=in(v[1],tails[i]); fseeko(x,0,SEEK_END); f[i].size=ftello(x); fclose(x); f[i].first=np; for(int k=0;k<nb;k++) if(!strcmp(b[k].t,tails[i])){ uint64_t a=b[k].a*B,n=b[k].n*B; if(a>=f[i].size) die("Apple's library is too short."); p[np++]=(P){a,n<f[i].size-a?n:f[i].size-a,0}; used++; } f[i].count=np-f[i].first; } if(used!=nb) die("The list of blocks names an unknown file.");
  uint64_t at=(40+nf*32ull+np*24ull+B-1)/B*B; uint32_t hd[4]={(uint32_t)at,nf,np,0}; for(uint32_t i=0;i<np;i++){ p[i].at=at; at+=(p[i].n+B-1)/B*B; }
  FILE *o=fopen(v[3],"wb"); if(!o) die("Cannot write the new file."); fwrite("TTSPACK1",8,1,o); fwrite(h+0x58,16,1,o); fwrite(hd,16,1,o); fwrite(f,32,nf,o); fwrite(p,24,np,o);
  for(int i=0;i<nf;i++){ x=in(v[1],tails[i]); for(uint32_t k=f[i].first;k<f[i].first+f[i].count;k++){ fseeko(x,p[k].off,SEEK_SET); fseeko(o,p[k].at,SEEK_SET); for(uint64_t n=p[k].n;n;){ size_t z=n<B?n:B; if(fread(buf,1,z,x)!=z) die("Apple's library is too short."); if(z<B) memset(buf+z,0,B-z); if(fwrite(buf,1,B,o)!=B) die("The disk is full."); n-=z; } } fclose(x); }
  if(fclose(o)) die("The disk is full."); return 0; }
