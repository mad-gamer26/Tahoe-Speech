#define _GNU_SOURCE
#ifdef __APPLE__
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#endif
// Guest memory: one big arena for the program, heap and stacks, plus the shared library cache mapped from its own files.
#include "loader.h"
#include "native.h"
uint64_t arena_base=0x100000000ull,gpm=4095;
#ifdef __ANDROID__
uint64_t arena_size=0x1000000000ull;
#else
uint64_t arena_size=0x4000000000ull;
#endif
#ifdef __APPLE__
#include <unistd.h>
#define getpagesize() ((int)sysconf(_SC_PAGESIZE)) // newer SDKs hide getpagesize here
#endif
#ifdef __APPLE__
#define ARM_AT 0x10000000000ull // (Macs keep the range from 64 to 448 GB to themselves)
#else
#define ARM_AT 0x2000000000ull  // phones often have only 512 GB in all
#endif
#define CACHE_AT (arm?ARM_AT+0x2000000000ull:0x300000000000ull)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <sys/mman.h>
#include <sys/stat.h>
#endif
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
uint8_t *arena; uint64_t cache_base, cache_end; int64_t cache_slide; static int rec_data=-1;
Map maps[64]; int nmaps; static long hostpg;

void add_map(uint64_t a, uint64_t n, uint8_t *h, int prot){
  if(nmaps==64) die("too many maps");
  maps[nmaps++]=(Map){a,n,h,prot};
}
void *g2h(uint64_t a){
  if(a>=ARENA_BASE&&a<ARENA_BASE+ARENA_SIZE) return arena+(a-ARENA_BASE);
  for(int i=0;i<nmaps;i++) if(a-maps[i].a<maps[i].n) return maps[i].h+(a-maps[i].a);
  return NULL;
}
void (*exec_changed)(uint64_t a,uint64_t n,bool x); // tells the CPU which pages hold code; other pages can then be written quickly
#define EX(a,n,x) do{ if(exec_changed&&(a)>=HEAP_BASE) exec_changed(a,n,x); }while(0) // everything below the heap may always hold code
// ---- pages in use. Kept as sorted, merged ranges.
typedef struct { uint64_t a,e; int prot,tag; } R;
static R *rs; static int nr,cr;
static int find(uint64_t a){ int l=0,h=nr; while(l<h){int m=(l+h)/2; if(rs[m].e<=a) l=m+1; else h=m;} return l; }
static void ins(int i,R r){ if(nr==cr){cr=cr?cr*2:256; rs=realloc(rs,cr*sizeof(R));} memmove(rs+i+1,rs+i,(nr-i)*sizeof(R)); rs[i]=r; nr++; }
static void del(int i){ memmove(rs+i,rs+i+1,(nr-i-1)*sizeof(R)); nr--; }
static void carve(uint64_t a,uint64_t e){ // forget [a,e)
  int i=find(a);
  while(i<nr&&rs[i].a<e){
    R r=rs[i];
    if(r.a<a&&r.e>e){ rs[i].e=a; r.a=e; ins(i+1,r); return; }
    if(r.a<a){ rs[i].e=a; i++; }
    else if(r.e>e){ rs[i].a=e; return; }
    else del(i);
  }
}
static bool isfree(uint64_t a,uint64_t e){ int i=find(a); return i>=nr||rs[i].a>=e; }
#ifdef _WIN32
static void zero(uint64_t a,uint64_t n){ if(!VirtualFree(g2h(a),n,MEM_DECOMMIT)) die("decommit: %lu",GetLastError()); } // pages come back clean on next use
#else
static void zero(uint64_t a,uint64_t n){ // give back clean pages
  uint64_t hp=getpagesize(),h=(uint64_t)g2h(a),s=(h+hp-1)&~(hp-1),e=(h+n)&~(hp-1);
  if(s>=e){ memset((void*)h,0,n); return; }
  memset((void*)h,0,s-h); memset((void*)e,0,h+n-e);
  if(mmap((void*)s,e-s,PROT_READ|PROT_WRITE|(native&&!arm&&s<HEAP_BASE?PROT_EXEC:0),MAP_PRIVATE|MAP_ANON|MAP_FIXED|MAP_NORESERVE,-1,0)==MAP_FAILED) die("remap: %s",strerror(errno));
}
#endif
static uint64_t vm_alloc1(uint64_t hint,uint64_t n,uint64_t mask,int prot,int tag,bool fixed);
#ifdef _WIN32
// Memory is made ready when it is asked for, so that touching it needs no help from this program. That matters: while the wide halves of the AVX registers
// are in use, Windows writes its report of a fault right below the stack pointer, where Mac code may keep values (the 128 byte "red zone").
static void commit(uint64_t a,uint64_t n){ uint64_t s=a&~65535ull,e=(a+n+65535)&~65535ull; if(!VirtualAlloc((void*)s,e-s,MEM_COMMIT,s<HEAP_BASE?PAGE_EXECUTE_READWRITE:PAGE_READWRITE)) die("out of memory: %lu",GetLastError()); }
#endif
uint64_t vm_alloc(uint64_t hint,uint64_t n,uint64_t mask,int prot,int tag,bool fixed){
  uint64_t a=vm_alloc1(hint,n,mask,prot,tag,fixed);
#ifdef _WIN32
  if(native&&a&&(tag==30||n<=256u<<20)) commit(a,PG(n));
#endif
  return a; }
static uint64_t vm_alloc1(uint64_t hint,uint64_t n,uint64_t mask,int prot,int tag,bool fixed){
  n=PG(n); if(!n) return 0;
  if(fixed){
    if(hint<ARENA_BASE||hint+n>ARENA_BASE+ARENA_SIZE) return 0;
    if(!isfree(hint,hint+n)) return 0;
    ins(find(hint),(R){hint,hint+n,prot,tag}); if(prot&4) EX(hint,n,true); return hint;
  }
  if(tag==33||tag==0||(prot&4)) for(uint64_t a=LIB_BASE;;){ // libraries get their own area
    a=PG((a+mask)&~mask); if(a+n>LIB_END) break; int i=find(a); if(i>=nr||rs[i].a>=a+n){ ins(i,(R){a,a+n,prot,tag}); return a; } a=rs[i].e; }
  uint64_t a=hint>=HEAP_BASE&&hint<ARENA_BASE+ARENA_SIZE?hint:HEAP_BASE;
  for(int pass=0;pass<2;pass++){
    a=(a+mask)&~mask; a=PG(a);
    for(;;){
      if(a+n>ARENA_BASE+ARENA_SIZE) break;
      int i=find(a);
      if(i>=nr||rs[i].a>=a+n){ ins(i,(R){a,a+n,prot,tag}); if(prot&4) EX(a,n,true); return a; }
      a=PG((rs[i].e+mask)&~mask);
    }
    a=HEAP_BASE;
  }
  return 0;
}
// Files that are read as they are used. Mac and Linux map them straight into guest memory; Windows copies each 64 KB when first touched.
#ifdef _WIN32
static uint8_t *sview; // a warm picture
#define FILES 0x2f0000000000ull // file views lie here, outside the arena
typedef struct { uint64_t a,n,left; int64_t off; char path[512]; } View; static View *lz; static int nlz,clz;
static bool viewat(int fd,int64_t off,uint64_t n,int64_t size,uint64_t at){ HANDLE m=CreateFileMappingW((HANDLE)_get_osfhandle(fd),NULL,PAGE_WRITECOPY,0,0,NULL); if(!m) return false; uint64_t k=size-off<(int64_t)n?size-off:n; void *v=MapViewOfFileEx(m,FILE_MAP_COPY,(DWORD)(off>>32),(DWORD)off,k,(void*)at); CloseHandle(m); return v!=NULL; }
static void viewadd(uint64_t a,uint64_t n,uint64_t left,int64_t off,const char *path){ if(nlz==clz) lz=realloc(lz,(clz=clz*2+16)*sizeof *lz); lz[nlz]=(View){a,n,left,off}; snprintf(lz[nlz++].path,512,"%s",path); }
static bool viewdrop(uint64_t a,uint64_t e){ if(a<FILES) return false; carve(a,e); for(int i=0;i<nlz;i++){ View *l=&lz[i]; uint64_t s=a>l->a?a:l->a,f=e<l->a+l->n?e:l->a+l->n; if(s>=f) continue; if(l->left>f-s){ l->left-=f-s; continue; } UnmapViewOfFile((void*)l->a); *l=lz[--nlz]; i--; } return true; } // a view goes when the last of it is given back
uint64_t vm_file(int fd,const char *path,int64_t off,uint64_t n,int64_t size,int prot){ if(!native||off&65535) return 0; uint64_t a=FILES; n=PG(n); if(PG((uint64_t)(size-off))<n) return 0; for(int i=0;i<nlz;i++) if(lz[i].a+lz[i].n>a) a=lz[i].a+lz[i].n; a=(a+65535)&~65535ull; if(!viewat(fd,off,n,size,a)) return 0; ins(find(a),(R){a,a+n,prot,99}); viewadd(a,n,n,off,path); return a; }
#else
typedef struct { uint64_t a,n; int64_t off; char path[512]; } Fmap; static Fmap *fm; static int nfm; // files mapped into guest memory
static void fmadd(uint64_t a,uint64_t n,int64_t off,const char *p){ fm=realloc(fm,(nfm+1)*sizeof *fm); fm[nfm]=(Fmap){a,n,off}; snprintf(fm[nfm++].path,512,"%s",p); }
static bool viewdrop(uint64_t a,uint64_t e){ return false; }
static void lazydrop(uint64_t a,uint64_t e){ for(int i=0;i<nfm;i++){ Fmap f=fm[i]; if(f.a>=e||f.a+f.n<=a) continue; fm[i--]=fm[--nfm]; if(f.a<a) fmadd(f.a,a-f.a,f.off,f.path); if(f.a+f.n>e) fmadd(e,f.a+f.n-e,f.off+(e-f.a),f.path); } }
uint64_t vm_file(int fd,const char *path,int64_t off,uint64_t n,int64_t size,int prot){ uint64_t hp=hostpg; if(off&(hp-1)) return 0; uint64_t len=size-off; if(len>PG(n)) len=PG(n); len=(len+hp-1)&~(hp-1); uint64_t a=vm_alloc(0,(PG(n)+hp-1)&~(hp-1),hp-1,prot,99,false); if(!a) return 0;
  if(mmap(g2h(a),len,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_FIXED,fd,off)==MAP_FAILED){ vm_free(a,(PG(n)+hp-1)&~(hp-1)); return 0; } fmadd(a,len,off,path); return a; }
#endif
void vm_free(uint64_t a,uint64_t n){
  n=PG(n); if(viewdrop(a,a+n)) return; if(a<ARENA_BASE||a+n>ARENA_BASE+ARENA_SIZE) return;
  for(int i=find(a);i<nr&&rs[i].a<a+n;i++) if(rs[i].prot&4){ EX(a,n,false); break; }
#ifndef _WIN32
  lazydrop(a,a+n);
#endif
  carve(a,a+n); zero(a,n);
}
void vm_zero(uint64_t a,uint64_t n){ if(a>=ARENA_BASE&&a+n<=ARENA_BASE+ARENA_SIZE) memset(g2h(a),0,n); }
void vm_prot(uint64_t a,uint64_t n,int prot){
  uint64_t e=PG(a+n); int i=find(a);
  while(i<nr&&rs[i].a<e){
    R r=rs[i]; uint64_t s=r.a>a?r.a:a,f=r.e<e?r.e:e; if(r.prot==prot){i++;continue;} if((r.prot^prot)&4) EX(s,f-s,prot&4);
    carve(s,f); r.a=s;r.e=f;r.prot=prot; ins(find(s),r); i=find(f);
  }
}
bool vm_region(uint64_t *a,uint64_t *n,int *prot,int *tag){ // first range at or after *a
  int i=find(*a);
  if(i<nr){ *a=rs[i].a; *n=rs[i].e-rs[i].a; *prot=rs[i].prot; *tag=rs[i].tag; return true; }
  for(i=0;i<nmaps;i++) if(maps[i].a+maps[i].n>*a){ *a=maps[i].a;*n=maps[i].n;*prot=maps[i].prot;*tag=0; return true; }
  return false;
}
// ---- the shared cache
typedef struct { uint8_t *h; uint64_t g,n; const uint8_t *si; uint32_t psz; uint8_t *done; const uint8_t *src; bool ro; uint32_t *from; bool code; bool raw; uint64_t srcn; } Slid;
static Slid sl[512]; static int nsl; static void sladd(Slid x){ if(nsl>=512) die("too many cache segments"); sl[nsl++]=x; }
static void fixpage5(Slid *s,uint64_t pi){ // the same for a 16 KB page of the ARM library (version 5). Signed pointers are written unsigned; see arm.c
  const uint32_t *w=(const uint32_t*)s->si; if(pi>=w[2]) return; uint64_t va=*(uint64_t*)(s->si+16)+cache_slide; uint16_t v=((const uint16_t*)(s->si+24))[pi]; if(v==0xffff) return;
  uint64_t *p=(uint64_t*)(s->h+pi*s->psz+v); for(;;){ uint64_t r=*p,t=(r&0x3ffffffffull)+va; if(!(r>>63)) t|=(r>>34&255)<<56; *p=t; r=r>>52&2047; if(!r) break; p+=r; } }
static void fixpage(Slid *s,uint64_t pi){ // adjust the pointers in one 4 KB page (slide info version 2)
  const uint32_t *w=(const uint32_t*)s->si; uint32_t so=w[2],sc=w[3],eo=w[4]; if(pi>=sc) return;
  uint64_t dm=*(uint64_t*)(s->si+24),va=*(uint64_t*)(s->si+32); int sh=__builtin_ctzll(dm)-2;
  const uint16_t *st=(const uint16_t*)(s->si+so),*ex=(const uint16_t*)(s->si+eo); uint16_t v=st[pi]; if(v==0x4000) return;
  uint8_t *pg=s->h+pi*s->psz;
  for(int k=0;;k++){
    uint32_t off; bool last=true;
    if(v&0x8000){ uint16_t x=ex[(v&0x3fff)+k]; off=(x&0x3fff)*4; last=x&0x8000; } else off=v*4;
    for(uint32_t d=1;d;){ uint64_t *p=(uint64_t*)(pg+off),r=*p; d=(uint32_t)((r&dm)>>sh); r&=~dm; if(r) r+=va+cache_slide; *p=r; off+=d; }
    if(last) break;
  }
}
// ---- the packed library: only the 64 KB blocks speech uses, unchanged, in one file. Anything else is closed, and using it ends the program with a clear message.
typedef struct { uint64_t off,n,at; } Part; typedef struct { int fd; const char *path; uint64_t size; int n; const Part *p; } Lib;
static uint8_t *have[64]; static bool small; // for each part of the library, one byte for each 64 KB block counted from its start: is it there
bool cache_has(uint64_t a){ if(small) for(int i=0;i<nmaps;i++) if(have[i]&&a-maps[i].a<maps[i].n) return have[i][(a-maps[i].a)>>16]; return true; }
#if defined(__linux__)&&defined(__x86_64__)
static void regs_from(void *c){ if(native&&c){ static const int M[]={REG_RAX,REG_RCX,REG_RDX,REG_RBX,REG_RSP,REG_RBP,REG_RSI,REG_RDI,REG_R8,REG_R9,REG_R10,REG_R11,REG_R12,REG_R13,REG_R14,REG_R15}; long long *g=((ucontext_t*)c)->uc_mcontext.gregs; for(int i=0;i<16;i++) ncpu_ctx()->r[i]=g[M[i]]; ncpu_ctx()->rip=g[REG_RIP]; } }
#elif defined(__aarch64__)
static void regs_from(void *c){ if(!arm||!c) return; NCtx *x=ncpu_ctx(); ucontext_t *u=c;
#ifdef __APPLE__
  memcpy(x->r,u->uc_mcontext->__ss.__x,29*8); x->r[29]=u->uc_mcontext->__ss.__fp; x->r[30]=u->uc_mcontext->__ss.__lr; x->sp=u->uc_mcontext->__ss.__sp; x->pc=u->uc_mcontext->__ss.__pc;
#else
  memcpy(x->r,u->uc_mcontext.regs,31*8); x->sp=u->uc_mcontext.sp; x->pc=u->uc_mcontext.pc;
#endif
}
#else
static void regs_from(void *c){ (void)c; }
#endif
static void *faultctx;
static void absent(uint8_t *f){ if(!small) return; for(int i=0;i<nmaps;i++) if(have[i]&&f>=maps[i].h&&f<maps[i].h+maps[i].n){ uint64_t a=maps[i].a+(f-maps[i].h); if(cache_has(a)) return; fprintf(stderr,"tahoe: speech needed a part of Apple's library that was left out of this small folder (%llx). The complete folder has it.\n",(unsigned long long)(a-cache_slide)); if(verbose){ regs_from(faultctx); dump_guest(); } fflush(stderr); _exit(118); } }
static bool onfault(uint8_t *f){
  absent(f); for(int i=0;i<nsl;i++){ Slid *s=&sl[i]; if(f<s->h||f>=s->h+s->n) continue;
    if(arm){ // 16 KB at a time, whatever the size of the system's own pages; code 64 KB at a time
      uint64_t g=s->code?0x10000:0x4000,k=(f-s->h)/g,z=s->n-k*g; uint8_t *b=s->h+k*g; if(z>g) z=g; if(s->done[k]) return false; if(mprotect(b,z,PROT_READ|PROT_WRITE)) return false;
      if(s->code){ if(!cache_has(s->g+k*g)) return false; memcpy(b,s->src+k*g,z); arm_cached(s->g+k*g,z); } else if(s->raw){ if(!cache_has(s->g+k*g)) return false; uint64_t av=k*16384<s->srcn?s->srcn-k*16384:0; memcpy(b,s->src+k*16384,z<av?z:av); } else if(s->si) fixpage5(s,k); s->done[k]=1;
      { static int rc=-1; if(rc<0) rc=getenv("TAHOE_REC")?open(getenv("TAHOE_REC"),O_WRONLY|O_CREAT|O_APPEND,0644):-2; if(rc>=0){ uint64_t va=(s->g+k*g-cache_slide)&~0xffffull; char o[20]; int l=snprintf(o,20,"%llx\n",(unsigned long long)va); (void)!write(rc,o,l); } }
      return true; }
    uint64_t hp=(f-s->h)/hostpg; uint8_t *b=s->h+hp*hostpg; uint64_t n=s->n-hp*hostpg; if(n>(uint64_t)hostpg) n=hostpg;
    if(s->done[hp]) return false;
#ifdef _WIN32
    if(!VirtualAlloc(b,n,MEM_COMMIT,PAGE_READWRITE)) die("out of memory"); if(s->from&&s->from[hp]){ memcpy(b,sview+(uint64_t)(s->from[hp]-1)*65536,n); s->done[hp]=1; return true; } memcpy(b,s->src+hp*hostpg,n);
#else
    if(mprotect(b,n,PROT_READ|PROT_WRITE)) return false;
#endif
    if(s->si) for(uint64_t q=0;q<n;q+=s->psz) fixpage(s,(hp*hostpg+q)/s->psz);
    s->done[hp]=1; return true; }
  return false;
}
#ifdef _WIN32
static LONG CALLBACK veh(EXCEPTION_POINTERS *x){ // memory is supplied when first touched
  DWORD xc=x->ExceptionRecord->ExceptionCode; if(xc!=EXCEPTION_ACCESS_VIOLATION&&!(native&&(xc==EXCEPTION_ILLEGAL_INSTRUCTION||xc==EXCEPTION_BREAKPOINT||xc==EXCEPTION_DATATYPE_MISALIGNMENT))) return EXCEPTION_CONTINUE_SEARCH;
  uint8_t *f=xc==EXCEPTION_ACCESS_VIOLATION?(uint8_t*)x->ExceptionRecord->ExceptionInformation[1]:NULL;
  if(f>=arena&&f<arena+ARENA_SIZE){ uint8_t *b=arena+((f-arena)&~65535ull); if(VirtualAlloc(b,65536,MEM_COMMIT,native&&(uint64_t)b<HEAP_BASE?PAGE_EXECUTE_READWRITE:PAGE_READWRITE)){ return EXCEPTION_CONTINUE_EXECUTION; } die("out of memory"); }
  if(f) absent(f); if(native&&f&&ncpu_touch((uint64_t)f)) return EXCEPTION_CONTINUE_EXECUTION; if(onfault(f)) return EXCEPTION_CONTINUE_EXECUTION; if(native&&verbose){ fprintf(stderr,"fault at %llx touching %p\n",(unsigned long long)x->ContextRecord->Rip,f); memcpy(ncpu_ctx()->r,&x->ContextRecord->Rax,128); ncpu_ctx()->rip=x->ContextRecord->Rip; dump_guest(); fflush(stderr); } return EXCEPTION_CONTINUE_SEARCH; }
void mem_init(void){ hostpg=65536; if(native){ arena_base=0x200000000000ull; for(uint64_t a=CACHE_AT;a<CACHE_AT+0x700000000ull;a+=1ull<<32) for(int i=0;i<3;i++) if(!VirtualAlloc((void*)(a+i*0x40000000ull),0x20000000,MEM_RESERVE,PAGE_READWRITE)) die("cannot reserve room for the libraries: %lu",GetLastError()); } arena=VirtualAlloc(native?(void*)ARENA_BASE:NULL,ARENA_SIZE,MEM_RESERVE,PAGE_READWRITE); if(!arena) die("cannot reserve guest memory: %lu",GetLastError()); AddVectoredExceptionHandler(1,veh); }
#else
static struct sigaction oldsegv,oldbus;
// TAHOE_TOUCH=FILE: closes the whole library and notes each 4 KB page (its address as Apple numbered it) the first time anything uses it. For finding out what speech needs.
static int touchfd=-1; static uint8_t *shut[64];
static bool touched(uint8_t *f){ if(touchfd<0) return false; for(int i=0;i<nmaps;i++) if(shut[i]&&f>=maps[i].h&&f<maps[i].h+maps[i].n){ uint64_t p=(uint64_t)(f-maps[i].h)>>12,a=maps[i].a+(p<<12)-cache_slide; if(shut[i][p]!=1) return false; if(write(touchfd,&a,8)!=8) return false; shut[i][p]=2; for(int k=0;k<nsl;k++) if(sl[k].h==maps[i].h) return onfault(f); return !mprotect(maps[i].h+(p<<12),4096,maps[i].prot&2?PROT_READ|PROT_WRITE:PROT_READ|(native&&maps[i].prot&4?PROT_EXEC:0)); } return false; }
void mem_watch(void){ const char *f=getenv("TAHOE_TOUCH"); if(!f||hostpg!=4096||arm) return; touchfd=open(f,O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC,0644); if(touchfd<0) die("cannot write %s",f);
  for(int i=0;i<nmaps;i++) if(maps[i].a>=cache_base&&!(maps[i].n&4095)&&maps[i].n>=1u<<20&&!((uint64_t)maps[i].h&4095)){ uint64_t n=(maps[i].n+4095)>>12; shut[i]=malloc(n); memset(shut[i],1,n); for(int k=0;k<nsl;k++) if(sl[k].h==maps[i].h) for(uint64_t p=0;p<n;p++) if(sl[k].done[p]){ uint64_t a=maps[i].a+(p<<12)-cache_slide; shut[i][p]=2; (void)!write(touchfd,&a,8); } bool s=false; for(int k=0;k<nsl;k++) s|=sl[k].h==maps[i].h; if(!s) mprotect(maps[i].h,n<<12,PROT_NONE); } }
static void sig1(int n,siginfo_t *si,void *c);
#ifdef __aarch64__
static void sig(int n,siginfo_t *si,void *c){ // first give this program its own thread register back
  register uint64_t in __asm__("x20")=arm_host[2];
#ifdef __APPLE__
#define TSD(v) do{ register uint64_t x0 __asm__("x0")=(v),x3 __asm__("x3")=2,x16 __asm__("x16")=0x80000000; __asm__ volatile("svc #0x80":"+r"(x0),"+r"(x3),"+r"(x16)::"x1","x2","x17","memory","cc"); }while(0)
  extern int arm_sme,sm_leave(int,void*,void*); extern void sm_back(int,void*,void*); static uint8_t zs[32*256] __attribute__((aligned(256))),ps[16*32]; int sm=in?sm_leave(arm_sme,zs,ps):0;
  if(in) TSD(arm_host[1]); arm_host[2]=0; sig1(n,si,c); arm_host[2]=in; if(in) TSD(ncpu_ctx()->tsd); if(sm) sm_back(0,zs,ps);
#else
  if(in) __asm__ volatile("mov x18,%0"::"r"(arm_host[1]):"x18"); arm_host[2]=0; sig1(n,si,c); arm_host[2]=in; // (the system puts x18 back)
#endif
}
#else
#define sig1 sig
#endif
static void sig1(int n,siginfo_t *si,void *c){ faultctx=c;
  if(touchfd>=0) absent(si->si_addr); if(touchfd>=0?touched(si->si_addr):onfault(si->si_addr)) return;
  fprintf(stderr,"loader: host fault at %p\n",si->si_addr);
#ifdef __APPLE__
  { extern int backtrace(void**,int); extern void backtrace_symbols_fd(void*const*,int,int); void *b[24]; if(verbose) backtrace_symbols_fd(b,backtrace(b,24),2); }
#endif
  regs_from(c); dump_guest(); signal(n,SIG_DFL); raise(n);
}
void mem_init(void){
  hostpg=getpagesize(); if(arm){ arena_base=ARM_AT; arena_size=0x1000000000ull; gpm=16383; }
  else if(native) arena_base=0x200000000000ull; arena=mmap(native?(void*)ARENA_BASE:NULL,ARENA_SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,-1,0);
  if(arena==MAP_FAILED) die("cannot reserve guest memory: %s",strerror(errno)); if(native&&((uint64_t)arena!=ARENA_BASE||(!arm&&mprotect(arena,HEAP_BASE-ARENA_BASE,PROT_READ|PROT_WRITE|PROT_EXEC)))) die("cannot place guest memory");
  if(arm){ uint8_t *r=mmap((void*)(CACHE_AT-0x100000),0x200000000ull,PROT_NONE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,-1,0); if((uint64_t)r!=CACHE_AT-0x100000) die("cannot reserve room for the libraries"); arm_isle(CACHE_AT-0x100000); static uint8_t as[65536]; stack_t k={0}; k.ss_sp=as; k.ss_size=sizeof as; sigaltstack(&k,NULL); }
  struct sigaction s={0}; s.sa_sigaction=sig; s.sa_flags=SA_SIGINFO|(arm?SA_ONSTACK:0)|(getenv("TAHOE_TOUCH")?SA_NODEFER:0); sigaction(SIGSEGV,&s,&oldsegv); sigaction(SIGBUS,&s,&oldbus); if(native){ sigaction(SIGILL,&s,NULL); sigaction(SIGTRAP,&s,NULL); sigaction(SIGFPE,&s,NULL); }
}
#endif
#ifdef _WIN32
static bool native_extra(uint64_t a,uint64_t n){ return VirtualAlloc((void*)a,n,MEM_COMMIT,PAGE_READWRITE)||VirtualAlloc((void*)a,n,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE); }
#else
static bool native_extra(uint64_t a,uint64_t n){ return mmap((void*)a,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON|MAP_FIXED,-1,0)!=MAP_FAILED; }
#endif
#ifdef _WIN32
extern void *w_view(const char*,void*,uint64_t,uint64_t,bool);
static uint8_t *lay(const Lib *l,uint64_t n,uint8_t *at,bool code){ // the first n bytes of a library file; blocks that were left out stay closed
  for(int go=0;go<20;go++){ uint8_t *b=at; if(!b){ b=VirtualAlloc(NULL,n,MEM_RESERVE,PAGE_NOACCESS); if(!b) return NULL; VirtualFree(b,0,MEM_RELEASE); } bool ok=true; uint64_t z=0; int k=0;
    for(;k<l->n&&ok;k++){ Part p=l->p[k]; if(p.off>=n) break; if(p.n>n-p.off) p.n=n-p.off; if(p.off>z&&!VirtualAlloc(b+z,p.off-z,MEM_RESERVE,PAGE_NOACCESS)) ok=false; else if(!w_view(l->path,b+p.off,p.at,p.n,code)) ok=false; z=(p.off+p.n+65535)&~65535ull; }
    if(ok&&(z>=n||VirtualAlloc(b+z,n-z,MEM_RESERVE,PAGE_NOACCESS))) return b; if(at) return NULL; } // (what a lost race leaves behind is only address space)
  return NULL; }
#else
static uint8_t *lay(const Lib *l,uint64_t fo,uint64_t n,uint8_t *at,int prot){ // n bytes of a library file from fo on; blocks that were left out stay closed
  uint8_t *b=mmap(at,n,PROT_NONE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE|(at?MAP_FIXED:0),-1,0); if(b==MAP_FAILED) return NULL;
  for(int k=0;k<l->n;k++){ Part p=l->p[k]; uint64_t s=p.off>fo?p.off:fo,e=p.off+p.n<fo+n?p.off+p.n:fo+n; if(s<e&&mmap(b+(s-fo),e-s,prot,MAP_PRIVATE|MAP_FIXED,l->fd,p.at+(s-p.off))==MAP_FAILED) return NULL; }
  return b; }
#endif
static void cachefile(const Lib *l){
  const char *path=l->path;
#ifdef _WIN32
  uint8_t *ro=lay(l,l->size,NULL,false);
#else
  uint8_t *ro=lay(l,0,l->size,NULL,PROT_READ);
#endif
  if(!ro) die("cannot map %s: %s",path,strerror(errno));
  if(memcmp(ro,arm?"dyld_v1  arm64e":"dyld_v1 x86_64",14)) die("%s is not the right kind of library",path);
  uint32_t mo=*(uint32_t*)(ro+0x138),mc=*(uint32_t*)(ro+0x13c);
  for(uint32_t i=0;i<mc;i++){
    uint64_t *m=(uint64_t*)(ro+mo+i*56); uint64_t a=m[0]+cache_slide,n=m[1],fo=m[2],so=m[3],ss=m[4]; int prot=*(uint32_t*)&m[6];
    uint8_t *h=ro+fo;
    if(rec_data<0) rec_data=(arm&&getenv("TAHOE_REC"))?1:0;
    if(arm&&!ss&&(prot&4)){ h=(uint8_t*)a; sladd((Slid){h,a,n,NULL,16384,calloc((n>>16)+2,1),ro+fo,true,NULL,true,false}); } // copied as it is used; see arm.c
    else if(arm&&rec_data&&!ss&&!(prot&2)){ h=(uint8_t*)a; sladd((Slid){h,a,n,NULL,16384,calloc((n>>14)+2,1),ro+fo,true,NULL,false,true,l->size>fo?l->size-fo:0}); } // recording only: fault RO data so every needed block is logged
    else if(native&&!ss&&!(prot&2)){
#ifdef _WIN32
      if(prot&4){ VirtualFree((void*)a,0,MEM_RELEASE); h=fo?NULL:lay(l,n,(void*)a,true); if(!h) die("cannot place the code of %s: %lu",path,GetLastError()); }
      else { h=(uint8_t*)a; sl[nsl++]=(Slid){h,a,n,NULL,4096,calloc(n/hostpg+2,1),ro+fo,true}; }
#else
      h=lay(l,fo,n,(void*)a,PROT_READ|(prot&4?PROT_EXEC:0)); if(!h) die("map %s: %s",path,strerror(errno));
#endif
    }
    if(prot&2||ss){ // data: private copy-on-write view, pointers fixed page by page on first use
#ifdef _WIN32
      h=native?(uint8_t*)a:VirtualAlloc(NULL,n,MEM_RESERVE,PAGE_READWRITE); if(!h) die("cannot reserve memory for %s",path);
      if(!ss) sl[nsl++]=(Slid){h,a,n,NULL,4096,calloc(n/hostpg+2,1),ro+fo};
#else
      h=lay(l,fo,n,native?(void*)a:NULL,ss||native?PROT_NONE:PROT_READ|PROT_WRITE); if(!h) die("map data %s: %s",path,strerror(errno));
      if(!ss&&native) sl[nsl++]=(Slid){h,a,n,NULL,4096,calloc(n/hostpg+2,1),ro+fo};
#endif
      if(ss){ if(*(uint32_t*)(ro+so)!=(arm?5:2)) die("slide info version %u",*(uint32_t*)(ro+so)); sl[nsl++]=(Slid){h,a,n,ro+so,*(uint32_t*)(ro+so+4),calloc(n/hostpg+2,1),ro+fo}; }
    }
    add_map(a,n,h,prot); if(a+n>cache_end) cache_end=a+n;
    if(small){ uint8_t *v=have[nmaps-1]=calloc((n>>16)+1,1); int k=0; for(uint64_t b=0;b<n;b+=65536){ uint64_t q=fo+b,e=fo+(b+65536<n?b+65536:n); while(k<l->n&&l->p[k].off+l->p[k].n<=q) k++; // a block of memory can lie in two neighbouring pieces of the file; it counts only when it is all there
      int i=k; while(i<l->n&&l->p[i].off<=q&&q<e){ q=l->p[i].off+l->p[i].n; i++; } v[b>>16]=q>=e; } }
  }
}
typedef struct { char magic[8]; uint8_t uuid[16]; uint32_t head,files,parts,zero; } PackHead; typedef struct { char tail[16]; uint64_t size; uint32_t first,count; } PackFile;
const uint8_t *cache_src(uint64_t a,uint64_t *n){ if(!cache_has(a)) return NULL; for(int i=0;i<nsl;i++) if(sl[i].code&&a-sl[i].g<sl[i].n){ uint64_t o=a-sl[i].g; *n=sl[i].n-o; if(small&&!cache_has(a+0x10000)&&*n>0x10000-(o&65535)) *n=0x10000-(o&65535); return sl[i].src+o; } return NULL; }
void cache_open(const char *dir){
  char p[1200]; snprintf(p,sizeof p,"%s/speech-library%s.pack",dir,arm?"-arm":""); int fd=open(p,O_RDONLY); static uint8_t h[0x4000]; PackHead ph={0}; PackFile *pf=NULL; Part *pp=NULL;
  if(fd>=0){ struct stat st; if(fstat(fd,&st)||read(fd,&ph,sizeof ph)!=sizeof ph||memcmp(ph.magic,"TTSPACK1",8)||ph.files>64||ph.parts>1000000) die("%s is damaged",p); pf=malloc(ph.files*sizeof *pf); pp=malloc(ph.parts*sizeof *pp);
    if(read(fd,pf,ph.files*sizeof *pf)!=(int64_t)(ph.files*sizeof *pf)||read(fd,pp,ph.parts*sizeof *pp)!=(int64_t)(ph.parts*sizeof *pp)) die("%s is damaged",p);
    for(uint32_t i=0;i<ph.parts;i++) if(pp[i].at+pp[i].n>(uint64_t)st.st_size||pp[i].at&65535||pp[i].off&65535) die("%s is not complete",p); if(!ph.files||pf[0].first||!ph.parts||pp[0].off||pread(fd,h,sizeof h,pp[0].at)!=sizeof h) die("%s is damaged",p); }
  else { snprintf(p,sizeof p,"%s/dyld_shared_cache_%s",dir,arm?"arm64e":"x86_64h"); fd=open(p,O_RDONLY); if(fd<0) die("cannot open %s",p); if(read(fd,h,sizeof h)!=sizeof h) die("short cache file"); }
  if(native) cache_slide=(int64_t)(CACHE_AT-*(uint64_t*)(h+0xe0));
  cache_base=*(uint64_t*)(h+0xe0)+cache_slide; small=pf!=NULL;
  uint32_t eo=*(uint32_t*)(h+0x188),sc=*(uint32_t*)(h+0x18c); if(pf&&ph.files!=sc+1) die("%s is damaged",p);
  for(uint32_t i=0;i<=sc;i++){ char q[1300]; if(pf){ Lib l={fd,p,pf[i].size,pf[i].count,pp+pf[i].first}; cachefile(&l); continue; }
    char e[57]={0}; if(i&&pread(fd,e,56,eo+(i-1)*56)!=56) die("short cache file"); snprintf(q,sizeof q,"%s%s",p,e+24); int f=open(q,O_RDONLY); struct stat st; if(f<0||fstat(f,&st)) die("cannot open %s: %s",q,strerror(errno)); Part one={0,st.st_size,0}; Lib l={f,q,st.st_size,1,&one}; cachefile(&l); close(f); }
  close(fd); if(arm){ uint64_t m; const uint8_t *t=cache_src(cache_base+*(uint32_t*)(h+0x1c0),&m); if(!t||*(uint32_t*)(h+0x1c4)*32ull>m) die("the library has no list of its parts"); arm_libs(t,*(uint32_t*)(h+0x1c4),cache_slide); }
  uint64_t dd=*(uint64_t*)(h+0x1f0),dn=*(uint64_t*)(h+0x1f8); // the kernel adds this small area after mapping the cache
  if(dd){ uint8_t *x; if(native){ x=(uint8_t*)(cache_base+dd); if(!native_extra((uint64_t)x,dn)) die("memory"); } else if(posix_memalign((void**)&x,16384,dn)) die("memory"); memset(x,0,dn); memcpy(x,"dyld_data    v3",16); *(uint32_t*)(x+0x24)=0x50; sprintf((char*)x+0x50,"/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_%s",arm?"arm64e":"x86_64h"); *(uint64_t*)(x+16)=0x1a01000006; *(uint64_t*)(x+24)=0x1236; add_map(cache_base+dd,dn,x,1); }
}

// ---- the warm picture: every page the guest has changed. Blocks are 64 KB on Windows and one page elsewhere.
extern int snap_open(const char *guest); // kern.c
typedef struct { uint64_t a,n,off; int sl; } Run;
static bool blank(const uint8_t *p,uint64_t n){ const uint64_t *q=(const uint64_t*)p; for(uint64_t i=0;i<n/8;i++) if(q[i]) return false; return true; }
bool mem_save(Tape *t,int fd,uint64_t pos){
  Run *r=NULL; int n=0,c=0; uint64_t bs=hostpg; bool ok=true;
#define ADD(A,S) do{ uint64_t _a=(A); int _s=(S); if(ok&&write(fd,(void*)_a,bs)!=(int64_t)bs) ok=false; if(n&&r[n-1].sl==_s&&r[n-1].a+r[n-1].n==_a) r[n-1].n+=bs; else { if(n==c) r=realloc(r,(c=c?c*2:1024)*sizeof *r); r[n++]=(Run){_a,bs,pos,_s}; } pos+=bs; }while(0)
#ifndef _WIN32
  int pm=open("/proc/self/pagemap",O_RDONLY|O_CLOEXEC); if(pm<0) return false; static uint64_t e[4096];
#endif
  uint64_t next=0; for(int i=0;i<nr&&ok;i++) for(uint64_t a=rs[i].a&~(bs-1)<next?next:rs[i].a&~(bs-1);a<rs[i].e&&ok;){
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION q; if(!VirtualQuery((void*)a,&q,sizeof q)) return false; uint64_t qe=(uint64_t)q.BaseAddress+q.RegionSize; bool file=a>=FILES;
    if(q.State!=MEM_COMMIT||(file&&q.Protect!=PAGE_READWRITE)){ uint64_t to=qe<a+bs?a:qe&~(bs-1); if(to>a){ a=next=to; continue; } if(file) goto keep; } // in a file view only what was changed is writable
    if(file||!blank((uint8_t*)a,bs)){ keep: if(file&&a+bs>((rs[i].e+4095)&~4095ull)){ static uint8_t last[65536]; memset(last,0,65536); memcpy(last,(void*)a,rs[i].e-a); if(write(fd,last,bs)!=(int64_t)bs) ok=false; if(n==c) r=realloc(r,(c=c?c*2:1024)*sizeof *r); r[n++]=(Run){a,rs[i].e-a,pos,-1}; pos+=bs; } else ADD(a,-1); } a+=bs; next=a;
#else
    uint64_t k=(rs[i].e-a+bs-1)/bs; if(k>4096) k=4096; if(pread(pm,e,k*8,a/bs*8)!=(int64_t)k*8){ ok=false; break; }
    for(uint64_t j=0;j<k&&ok;j++,a+=bs) if((e[j]>>62)&&!(e[j]>>61&1)&&!blank((uint8_t*)a,bs)) ADD(a,-1); next=a;
#endif
  }
#ifndef _WIN32
  close(pm);
#endif
  for(int i=0;i<nsl&&ok;i++) if(!sl[i].ro) for(uint64_t p=0;p*bs<sl[i].n&&ok;p++){ if(!sl[i].done[p]&&!(sl[i].from&&sl[i].from[p])) continue; if(p*bs+bs>sl[i].n&&hostpg>4096){ uint64_t v=sl[i].n-p*bs; static uint8_t pad[65536]; memcpy(pad,sl[i].h+p*bs,v); memset(pad+v,0,65536-v); if(write(fd,pad,bs)!=(int64_t)bs) ok=false; if(n==c) r=realloc(r,(c=c?c*2:1024)*sizeof *r); r[n++]=(Run){(uint64_t)sl[i].h+p*bs,bs,pos,i}; pos+=bs; continue; } ADD((uint64_t)sl[i].h+p*bs,i); }
  TV(nr); for(int i=0;i<nr;i++) TV(rs[i]); TV(n); tp(t,r,n*sizeof *r); free(r);
#ifdef _WIN32
  TV(nlz); for(int i=0;i<nlz;i++) TV(lz[i]);
#else
  TV(nfm); for(int i=0;i<nfm;i++) TV(fm[i]);
#endif
  return ok; }
#ifdef _WIN32
static Run *fillr; static int filln; static volatile LONG filli;
static DWORD WINAPI fill(void *x){ for(;;){ LONG k=InterlockedIncrement(&filli)-1; uint64_t p=(uint64_t)k<<20; int i=0; for(;i<filln;i++){ if(fillr[i].sl>=0) continue; uint64_t z=(fillr[i].n+0xfffff)&~0xfffffull; if(p<z) break; p-=z; } if(i==filln) return 0; uint64_t n=fillr[i].n-p; memcpy((void*)(fillr[i].a+p),sview+fillr[i].off+p,n>1<<20?1<<20:n); } } // everything is put back before the guest goes on
#endif
bool mem_load(Tape *t,int fd,uint8_t *view){ // nothing has run yet; a failure here is final
  int n; TV(nr); cr=nr+64; rs=malloc(cr*sizeof(R)); for(int i=0;i<nr;i++) TV(rs[i]); TV(n); Run *r=malloc((n+1)*sizeof *r); tp(t,r,n*sizeof *r); if(t->bad) return false; int nf; TV(nf);
#ifdef _WIN32
  sview=view; for(int i=0;i<nf;i++){ View l; TV(l); int f=snap_open(l.path); struct stat st; if(f<0||fstat(f,&st)||st.st_size<=l.off||PG((uint64_t)(st.st_size-l.off))<l.n) return false; bool k=viewat(f,l.off,l.n,st.st_size,l.a); close(f); if(!k) return false; viewadd(l.a,l.n,l.left,l.off,l.path); }
  for(int i=0;i<nr;i++) if(rs[i].a<FILES&&(rs[i].tag==30||rs[i].e-rs[i].a<=256u<<20)) commit(rs[i].a,rs[i].e-rs[i].a);
  for(int i=0;i<n;i++) if(r[i].sl<0){ if(r[i].a<FILES) commit(r[i].a,r[i].n); } else for(uint64_t p=0;p<r[i].n;p+=65536){ Slid *s=&sl[r[i].sl]; if(!s->from) s->from=calloc(s->n/hostpg+2,4); s->from[(r[i].a+p-(uint64_t)s->h)>>16]=(uint32_t)((r[i].off+p)>>16)+1; }
  { fillr=r; filln=n; HANDLE h[3]; int k=0; for(;k<3;k++) if(!(h[k]=CreateThread(NULL,0,fill,NULL,0,NULL))) break; fill(NULL); if(k) WaitForMultipleObjects(k,h,TRUE,INFINITE); while(k) CloseHandle(h[--k]); }
#else
  for(int i=0;i<nf;i++){ Fmap f; TV(f); int q=snap_open(f.path); if(q<0) return false; void *m=mmap((void*)f.a,f.n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_FIXED,q,f.off); close(q); if(m==MAP_FAILED) return false; fmadd(f.a,f.n,f.off,f.path); }
  for(int i=0;i<n;i++){ if(mmap((void*)r[i].a,r[i].n,PROT_READ|PROT_WRITE|(r[i].sl<0&&r[i].a<HEAP_BASE?PROT_EXEC:0),MAP_PRIVATE|MAP_FIXED,fd,r[i].off)==MAP_FAILED) return false; if(r[i].sl>=0){ Slid *s=&sl[r[i].sl]; memset(s->done+(r[i].a-(uint64_t)s->h)/hostpg,1,r[i].n/hostpg); } }
#endif
  free(r); return !t->bad; }

#ifdef _WIN32
void mem_watch(void){}
void mem_maths(void){ // the data of Apple's maths libraries (Accelerate, Siri's), ready from the start for the reason given at commit()
  extern const uint64_t *mathspages; extern int nmaths; for(int i=0;i<nmaths;i++) for(uint32_t k=0;k<mathspages[i]>>56;k++){ uint8_t *p=(uint8_t*)(mathspages[i]&0xffffffffffffull)+cache_slide+((uint64_t)k<<16); for(int j=0;j<nsl;j++) if(p+65535>=sl[j].h&&p<sl[j].h+sl[j].n) for(int q=0;q<2;q++){ uint8_t *f=p+q*65535; if(f>=sl[j].h&&f<sl[j].h+sl[j].n&&cache_has((uint64_t)f)) onfault(f); } } }
#else
void mem_maths(void){}
#endif
