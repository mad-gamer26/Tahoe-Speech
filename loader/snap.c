// The warm picture: once an engine is loaded and has spoken, everything the guest program holds (changed memory, threads, ports, open files) can be
// written to a file. A loader started from that file goes on from that moment, so speech is ready without loading anything. Direct mode only.
#include "loader.h"
#include "kern.h"
#include "native.h"
#include <fcntl.h>
#ifndef _WIN32
#include <sys/mman.h>
#include <dirent.h>
#include <sys/stat.h>
#endif
bool mem_save(Tape*,int,uint64_t); bool mem_load(Tape*,int,uint8_t*); bool kern_state(Tape*); void ncpu_state(Tape*);
typedef struct { char magic[8]; uint64_t who,tape,size,total,sum; } Head;
static uint64_t who; static char file[1400];
void tp(Tape *t,void *p,uint64_t n){ if(t->out){ if(t->n+n>t->c){ t->c=(t->n+n)*2; t->b=realloc(t->b,t->c); if(!t->b) die("out of memory"); } memcpy(t->b+t->n,p,n); t->n+=n; } else if(t->p+n>t->n){ t->bad=true; memset(p,0,n); } else { memcpy(p,t->b+t->p,n); t->p+=n; } }
static void mix(const void *p,uint64_t n){ const uint8_t *b=p; while(n--) who=(who^*b++)*1099511628211ull; }
static uint64_t sumof(const uint8_t *b,uint64_t n){ uint64_t h=14695981039346656037ull^n,x; for(;n>=8;b+=8,n-=8){ memcpy(&x,b,8); h=(h^x)*1099511628211ull; h^=h>>29; } while(n--) h=(h^*b++)*1099511628211ull; return h; }
static void mixfile(const char *p){ struct stat s={0}; int64_t v[2]={0,0}; if(!stat(p,&s)){ v[0]=s.st_size; v[1]=s.st_mtime; } mix(v,16); }
bool snap_find(int argc,char **argv){ // "serve NAME": NAME is the picture to start from, if there is one. It only fits the very same programs, Apple files and processor features.
  if(!native) return false; who=14695981039346656037ull; mix("6",1); mixfile(argv[1]); char q[1400]; 
#ifdef _WIN32
  { extern const char *w_me(void); char *m=realpath(w_me(),NULL); if(m) mixfile(m); }
#else
  mixfile("/proc/self/exe");
#endif
  { extern char sites[]; mixfile(sites); } mix((void*)(cache_base+0x58),16); mix(&native_low,4); mix(root,strlen(root)); mix(store,strlen(store));
  { int f=open(store,O_RDONLY); DIR *d=f<0?NULL:fdopendir(f); struct dirent *e; uint64_t all=0,keep=who; while(d&&(e=readdir(d))) if(strchr(e->d_name,'.')&&e->d_name[0]!='.'){ char p[1700]; snprintf(p,sizeof p,"%s/%s",store,e->d_name); who=1469598103934665603ull; mix(e->d_name,strlen(e->d_name)); mixfile(p); all+=who; } if(d) closedir(d); who=keep; mix(&all,8); } // downloaded voices and dictionaries: any change makes old pictures useless
#ifdef __x86_64__
  unsigned a,b,c,d,l; for(l=1;l<8;l+=6){ __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(l),"c"(0)); if(l==1) b=0,d=0; mix(&b,4); mix(&c,4); }
#endif
  if(argc<4||strcmp(argv[2],"serve")||strchr(argv[3],'/')||strchr(argv[3],'\\')) return false; snprintf(file,sizeof file,"%s/ready/%s",store,argv[3]); return true; }
bool snap_save(const char *path){
  if(!native||!who) return false; uint64_t t0=now_ns(); char tmp[1500]; snprintf(tmp,sizeof tmp,"%s.part",path); { char d[1500]; snprintf(d,sizeof d,"%s",path); char *z=strrchr(d,'/'); if(z){ *z=0; mkdir(d,0755); } }
  int fd=open(tmp,O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC,0644); if(fd<0) return false; Head h={"TAHOEWRM",who}; static uint8_t z[65536]; bool ok=write(fd,z,65536)==65536;
  ncpu_gs(cur->gs,true); memcpy(cur->ctx,ncpu_ctx(),sizeof(NCtx)); cur->call.ret=1; cur->call.err=0; cur->pending=true;
  Tape t={0}; t.out=true; int me=(int)(cur-ths); tp(&t,&me,4); ncpu_state(&t); ok=ok&&mem_save(&t,fd,65536)&&kern_state(&t); cur->pending=false; cur->call.ret=0;
  h.tape=lseek(fd,0,SEEK_END); h.size=t.n; h.total=h.tape+t.n; h.sum=sumof(t.b,t.n); ok=ok&&write(fd,t.b,t.n)==(int64_t)t.n&&lseek(fd,0,SEEK_SET)==0&&write(fd,&h,sizeof h)==sizeof h; free(t.b); if(close(fd)) ok=false;
  if(!ok||rename(tmp,path)){ unlink(tmp); ok=false; } if(verbose) fprintf(stderr,"picture %s: %s, %llu KB, %.0f ms\n",path,ok?"kept":"not possible",(unsigned long long)h.total>>10,(now_ns()-t0)/1e6); return ok; }
bool snap_load(void){
  int fd=open(file,O_RDONLY|O_CLOEXEC); if(fd<0) return false; Head h; struct stat st; if(read(fd,&h,sizeof h)!=sizeof h||memcmp(h.magic,"TAHOEWRM",8)||h.who!=who||fstat(fd,&st)||(uint64_t)st.st_size!=h.total){ close(fd); if(verbose) fprintf(stderr,"the picture does not fit\n"); return false; }
  uint8_t *v=mmap(NULL,h.total,PROT_READ,MAP_PRIVATE,fd,0); if(v==MAP_FAILED){ close(fd); return false; } if(h.tape>h.total||h.size!=h.total-h.tape||sumof(v+h.tape,h.size)!=h.sum){ close(fd); munmap(v,h.total); unlink(file); if(verbose) fprintf(stderr,"the picture is damaged and was removed\n"); return false; } // a plain start still works
  Tape t={v+h.tape,h.size}; int me; tp(&t,&me,4);
  ncpu_state(&t); bool ok=mem_load(&t,fd,v); close(fd); if(ok) ok=kern_state(&t); // the guest's open files come last: they need their old numbers, so this file must be closed by then
  if(!ok){ unlink(file); fprintf(stderr,"tahoe: %s could not be used and was removed\n",file); exit(119); } // the caller starts again without it
   cur=NULL; if(verbose) fprintf(stderr,"started from the picture\n"); return true; }
