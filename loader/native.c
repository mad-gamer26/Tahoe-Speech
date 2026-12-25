// Runs Apple's Intel code directly on an Intel or AMD processor, inside an ordinary program.
// Two things in that code expect the macOS kernel, and both are redirected in memory (the files stay as they are):
//  * "syscall": replaced by a jump to a small piece of code that comes back to this program.
//  * the thread register (gs): Windows uses it for itself, so those instructions are pointed at a fixed area, the window.
//    It holds the running thread's data and is swapped when the thread changes.
#include "native.h"
bool native; uint32_t native_low;
#if defined(__x86_64__)
#include <cpuid.h>
#include <fcntl.h>
#include <stddef.h>
#include <time.h>
#include <x86intrin.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static void *grab(uint64_t a,uint64_t n,bool x){ return VirtualAlloc((void*)a,n,MEM_RESERVE|MEM_COMMIT,x?PAGE_EXECUTE_READWRITE:PAGE_READWRITE); }
static bool room(uint64_t a,uint64_t n){ void *p=VirtualAlloc((void*)a,n,MEM_RESERVE,PAGE_NOACCESS); if(!p) return false; VirtualFree(p,0,MEM_RELEASE); return (uint64_t)p==a; }
static void drop(uint64_t a,uint64_t n){ VirtualFree((void*)a,0,MEM_RELEASE); }
static void writable(uint64_t a,uint64_t n){ DWORD o; if(!VirtualProtect((void*)a,n,PAGE_EXECUTE_WRITECOPY,&o)&&!VirtualProtect((void*)a,n,PAGE_EXECUTE_READWRITE,&o)) die("cannot prepare code at %llx: %lu",(unsigned long long)a,GetLastError()); }
#else
#include <sys/mman.h>
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0
#endif
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
static void *grab(uint64_t a,uint64_t n,bool x){ void *p=mmap((void*)a,n,PROT_READ|PROT_WRITE|(x?PROT_EXEC:0),MAP_PRIVATE|MAP_ANON|MAP_FIXED_NOREPLACE,-1,0); if(p==MAP_FAILED) return NULL; if((uint64_t)p!=a){ munmap(p,n); return NULL; } return p; }
static bool room(uint64_t a,uint64_t n){ void *p=mmap((void*)a,n,PROT_NONE,MAP_PRIVATE|MAP_ANON|MAP_FIXED_NOREPLACE|MAP_NORESERVE,-1,0); if(p==MAP_FAILED) return false; munmap(p,n); return (uint64_t)p==a; }
static void drop(uint64_t a,uint64_t n){ munmap((void*)a,n); }
static void writable(uint64_t a,uint64_t n){ if(mprotect((void*)a,n,PROT_READ|PROT_WRITE|PROT_EXEC)) die("cannot prepare code at %llx: %s",(unsigned long long)a,strerror(errno)); }
#endif
// ---- the low area:  0 the window's copy   0x4000 registers   0x5000 switching code
#define WIN  (native_low+0x40u)      // address that stands for gs:0
#define WLO  0x30                    // bytes before it that belong to the thread
#define WHI  0x1800
#define CTX  (native_low+0x4000u)
#define SCR  (native_low+0x4e00u)    // scratch words
#define CODE (native_low+0x5000u)
#define L(T,a) ((T*)(uintptr_t)(a))
static uint64_t snap[(WLO+WHI)/8]; static uint8_t *e; static uint32_t c_exit,c_enter; static uint64_t gsnow;
static void B(int n,...){ __builtin_va_list v; __builtin_va_start(v,n); while(n--) *e++=(uint8_t)__builtin_va_arg(v,int); __builtin_va_end(v); }
static void D(uint32_t x){ memcpy(e,&x,4); e+=4; }
static void Q(uint64_t x){ memcpy(e,&x,8); e+=8; }
static void st(int r,uint32_t a){ B(4,r>7?0x4c:0x48,0x89,4|(r&7)<<3,0x25); D(a); }
static void ld(int r,uint32_t a){ B(4,r>7?0x4c:0x48,0x8b,4|(r&7)<<3,0x25); D(a); }
static void build(void){
  e=L(uint8_t,CODE); c_exit=CODE; // rcx holds the address to go on from
  for(int i=0;i<16;i++) if(i!=1) st(i,CTX+i*8); st(1,CTX+offsetof(NCtx,rip)); st(1,CTX+8);
  ld(4,SCR); B(2,0x9c,0x58); st(0,CTX+offsetof(NCtx,fl)); st(0,CTX+11*8); // host stack; pushf, pop rax
  B(1,0xb8); D(7); B(2,0x31,0xd2); B(5,0x48,0x0f,0xae,0x24,0x25); D(CTX+offsetof(NCtx,xs)); // xsave64
  B(4,0x0f,0xae,0x14,0x25); D(SCR+8); B(2,0xdb,0xe3); B(3,0xd9,0x2c,0x25); D(SCR+16); B(3,0xc5,0xf8,0x77); B(1,0xfc); // ldmxcsr, fninit, fldcw, vzeroupper, cld
  for(int i=0;i<10;i++){ int x=6+i; if(x>7) B(1,0x44); B(3,0x0f,0x28,0x84|(x&7)<<3); B(1,0x24); D(i*16); }
  B(3,0x48,0x81,0xc4); D(0xa8); B(8,0x41,0x5f,0x41,0x5e,0x41,0x5d,0x41,0x5c); B(5,0x5f,0x5e,0x5d,0x5b,0xc3);
  while((uintptr_t)e&15) B(1,0xcc); c_enter=(uint32_t)(uintptr_t)e;
  B(4,0x53,0x55,0x56,0x57); B(8,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57); B(3,0x48,0x81,0xec); D(0xa8);
  for(int i=0;i<10;i++){ int x=6+i; if(x>7) B(1,0x44); B(3,0x0f,0x29,0x84|(x&7)<<3); B(1,0x24); D(i*16); }
  B(4,0x0f,0xae,0x1c,0x25); D(SCR+8); B(4,0x9b,0xd9,0x3c,0x25); D(SCR+16); st(4,SCR); // stmxcsr, fstcw
  B(1,0xb8); D(7); B(2,0x31,0xd2); B(5,0x48,0x0f,0xae,0x2c,0x25); D(CTX+offsetof(NCtx,xs)); // xrstor64
  B(3,0xff,0x34,0x25); D(CTX+offsetof(NCtx,fl)); B(1,0x9d); for(int i=0;i<16;i++) if(i!=4) ld(i,CTX+i*8); ld(4,CTX+32); B(3,0xff,0x24,0x25); D(CTX+offsetof(NCtx,rip));
  *L(uint64_t,SCR+24)=c_exit;
}
bool ncpu_probe(const char *sites){ // sites: the data for this build of macOS; other builds are translated
  const char *w=getenv("TAHOE_CPU"); if((w&&!strcmp(w,"emulate"))||access(sites,R_OK)) return false;
#ifdef __APPLE__
  return false;   // the Mac's own system area sits where the engines expect theirs; not done yet
#endif
  unsigned a,b,c,d; if(!__get_cpuid(1,&a,&b,&c,&d)||(c&(1u<<12|1u<<20|1u<<22|1u<<23|1u<<27|1u<<28|1u<<29))!=(1u<<12|1u<<20|1u<<22|1u<<23|1u<<27|1u<<28|1u<<29)) return false; // FMA SSE4.2 MOVBE POPCNT OSXSAVE AVX F16C
  uint32_t lo,hi; __asm__ volatile("xgetbv":"=a"(lo),"=d"(hi):"c"(0)); if((lo&7)!=7) return false;
  if(!__get_cpuid_count(7,0,&a,&b,&c,&d)||(b&(1u<<3|1u<<5|1u<<8))!=(1u<<3|1u<<5|1u<<8)) return false; // BMI1 AVX2 BMI2
  if(!room(0x200000000000ull,ARENA_SIZE)||!room(0x300000000000ull,0x700000000ull)) return false;
  static const uint32_t T[]={0x10000000,0x20000000,0x30000000,0x50000000,0x60000000}; for(unsigned i=0;i<sizeof T/4&&!native_low;i++) if(grab(T[i],65536,true)) native_low=T[i]; if(!native_low) return false;
  if(!grab(COMMPAGE,65536,false)){ drop(native_low,65536); return false; }
  build(); NCtx *x=ncpu_ctx(); memset(x,0,sizeof *x); x->fl=0x202; *(uint32_t*)(x->xs+24)=0x1f80; *(uint16_t*)x->xs=0x37f; ncpu_now(); return native=true;
}
NCtx *ncpu_ctx(void){ return L(NCtx,CTX); }
void ncpu_run(void){ ((void(*)(void))(uintptr_t)c_enter)(); }
void ncpu_gs(uint64_t gs,bool save){ // the window now belongs to the thread whose data is at gs
  uint64_t *w=L(uint64_t,WIN-WLO); int n=(WLO+WHI)/8;
  if(save&&gsnow){ uint64_t *o=(uint64_t*)(gsnow-WLO); for(int i=0;i<n;i++) if(w[i]!=snap[i]) o[i]=w[i]; }
  gsnow=gs; *L(uint64_t,SCR+48)=gs-0xe0; if(gs){ memcpy(w,(void*)(gs-WLO),n*8); memcpy(snap,w,n*8); }
}
// ---- time: the processor's clock turned into nanoseconds, the same way for Apple's code and for this program
static uint64_t t0,n0; static uint32_t scale; static int shift;
#ifdef _WIN32
static uint64_t host_ns(void){ return w_now(); }
#else
static uint64_t host_ns(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ull+t.tv_nsec; }
#endif
uint64_t ncpu_now(void){
  if(!scale){ n0=host_ns(); t0=__rdtsc(); uint64_t n; while((n=host_ns())-n0<3000000); double f=(double)(__rdtsc()-t0)/(n-n0); while(f<=1.0){ f*=2; shift++; } scale=(uint32_t)(4294967296.0/f); }
  return (uint64_t)(((unsigned __int128)((__rdtsc()-t0)<<shift)*scale)>>32)+n0; }
void ncpu_clock(uint8_t *p){ *(uint64_t*)(p+0x50)=t0; *(uint32_t*)(p+0x58)=scale; *(uint32_t*)(p+0x5c)=shift; *(uint64_t*)(p+0x60)=n0; }
// ---- redirecting
static uint8_t *isle; static uint64_t isle_end,wpage; // where the pieces for nearby code go; the page last made writable
static void island(uint64_t a){ if(!grab(a,1<<20,true)) die("no room for the code at %llx",(unsigned long long)a); isle=(uint8_t*)a; isle_end=a+(1<<20); }
static void open_page(uint64_t a,int n){ if(a>=ARENA_BASE&&a<HEAP_BASE) return; for(uint64_t p=a&~4095ull;p<a+n;p+=4096) if(p!=wpage){ writable(p,4096); wpage=p; } }
static void jump(uint64_t from,int len,const uint8_t *to){ uint8_t *p=(uint8_t*)from; int32_t d=(int32_t)((uint64_t)to-(from+5)); if((int64_t)((uint64_t)to-(from+5))!=d) die("code too far away"); p[0]=0xe9; memcpy(p+1,&d,4); memset(p+5,0xcc,len-5); }
static void back(uint64_t to){ B(1,0xe9); D((uint32_t)(to-((uint64_t)e+4))); }
static void restore(void){ ld(0,SCR+40); B(3,0x04,0x7f,0x9e); ld(0,SCR+32); }
static void patch(uint64_t a,int kind,int off,int len){
  uint8_t *p=(uint8_t*)a,o[16]; open_page(a,len>7?len:7); memcpy(o,p,16>len?len:16); e=isle; if((uint64_t)e+160>isle_end) die("too many redirections");
  if(kind==0){ int32_t d; memcpy(&d,p+off,4); d+=WIN; memcpy(p+off,&d,4); p[0]=0x3e; return; }
  if(kind==5){ // Apple's memory and task code asks for the processor's number with the sidt instruction. Outside a Mac that gives nonsense (and memory outside anything
    // the guest asked for would be used), or is not allowed at all. Make it do nothing, and the number 0.
    int k; for(k=4;k<16;k++) if((p[k]==0xff&&p[k+1]==0x0f&&!p[k+2]&&!p[k+3])||(p[k]==0x83&&p[k+1]==0xe2&&p[k+2]==0x3f)) break; if(p[0]!=0x0f||p[1]!=1||k==16) die("unexpected code at %llx",(unsigned long long)a);
    p[1]=0x1f; if(p[k]==0xff) p[k]=p[k+1]=0; else p[k+2]=0; return; }
  if(kind==1||kind==2){ B(0); memcpy(e,o,kind==1?3:5); e+=kind==1?3:5; B(2,0x48,0xb9); Q(a+len); B(3,0xff,0x24,0x25); D(SCR+24); }
  else if(kind==3){ B(3,o[1],0x8b,0x80|o[3]); D(WIN); B(3,o[4],o[5],o[6]); back(a+len); } // mov r,[r+window]; test r,r
  else if(kind==4){ // thread data reached through a pointer: use the window when it is the running thread's own
    int i=0; bool lock=false; while(o[i]==0x66||o[i]==0xf0||o[i]==0xf2||o[i]==0xf3) i++; int rx=(o[i]&0xf0)==0x40?i:-1,mr,sib=-1; if(o[off-1]>>6==2&&(o[off-1]&7)!=4) mr=off-1; else { mr=off-2; sib=off-1; }
    int base=((sib>=0?o[sib]:o[mr])&7)|(rx>=0&&(o[rx]&1)?8:0); int32_t d; memcpy(&d,o+off,4); (void)lock;
    st(0,SCR+32); B(4,0x9f,0x0f,0x90,0xc0); st(0,SCR+40); ld(0,SCR+32); B(4,base>7?0x4c:0x48,0x3b,4|(base&7)<<3,0x25); D(SCR+48); B(2,0x75,0); uint8_t *j=e;
    restore(); for(int k=0;k<mr;k++) B(1,k==rx?o[k]&~1:o[k]); B(2,(o[mr]&0x38)|4,sib>=0?(o[sib]&~7)|5:0x25); D(WIN+d-0xe0); for(int k=off+4;k<len;k++) B(1,o[k]); back(a+len);
    j[-1]=(uint8_t)(e-j); restore(); memcpy(e,o,len); e+=len; back(a+len); }
  jump(a,len,isle); isle=(uint8_t*)(((uint64_t)e+15)&~15ull);
}
// The places to redirect, in address order. On Linux all are done at the start. Windows needs far longer for each page, so there the pages are closed to use
// and each is done when first touched (ncpu_touch, from the memory fault handler).
static uint64_t site[65536]; static int nsite; static struct { uint8_t *next; uint64_t end; } isles[16];
static void site_do(int i){ uint64_t a=(site[i]&0xffffffffffffull)+cache_slide,s=a&~0xffffffffull; int k=s-0x300000000000ull>>32; if(!isles[k].next){ island(s+0x60000000); isles[k].end=isle_end; } else { isle=isles[k].next; isle_end=isles[k].end; } patch(a,site[i]>>48&15,site[i]>>52&15,site[i]>>56); isles[k].next=isle; }
#define SA(i) ((site[i]&0xffffffffffffull)+cache_slide)
#ifdef _WIN32
static uint8_t *closed; static uint64_t clo,cn; // one byte for each page of the cache: 1 = not done yet
static bool isclosed(uint64_t p){ uint64_t k=(p-clo)>>12; return closed&&p>=clo&&k<cn&&closed[k]; }
bool ncpu_touch(uint64_t a){ uint64_t lo=a&~4095ull,hi=lo+4096; if(!isclosed(lo)) return false; int l=0,h=nsite; while(l<h){ int m=(l+h)/2; if(SA(m)<lo) l=m+1; else h=m; }
  while(l>0&&SA(l-1)+(site[l-1]>>56<7?7:site[l-1]>>56)>lo){ l--; if(SA(l)<lo) lo=SA(l)&~4095ull; } h=l; while(h<nsite&&SA(h)<hi){ uint64_t e=SA(h)+(site[h]>>56<7?7:site[h]>>56); if(e>hi) hi+=4096; h++; } // an instruction can lie across two pages: then both are done together
  while(l>0&&SA(l-1)>=lo) l--; while(l>0&&SA(l-1)+(site[l-1]>>56<7?7:site[l-1]>>56)>lo){ l--; lo=SA(l)&~4095ull; while(l>0&&SA(l-1)>=lo) l--; }
  DWORD o; if(!VirtualProtect((void*)lo,hi-lo,PAGE_EXECUTE_WRITECOPY,&o)&&!VirtualProtect((void*)lo,hi-lo,PAGE_EXECUTE_READWRITE,&o)) die("cannot prepare code at %llx: %lu",(unsigned long long)lo,GetLastError());
  for(uint64_t p=lo;p<hi;p+=4096) if(p>=clo&&(p-clo)>>12<cn) closed[(p-clo)>>12]=0; uint8_t *keep=e; for(;l<h;l++) site_do(l); e=keep; return true; }
static void close_pages(void){ clo=cache_base&~4095ull; cn=(cache_end-clo)>>12; closed=VirtualAlloc(NULL,cn,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE); if(!closed) die("out of memory"); uint64_t s=0,z=0; for(int i=0;i<=nsite;i++){ uint64_t p=i<nsite?SA(i)&~4095ull:0,q=i<nsite?((SA(i)+(site[i]>>56<7?7:site[i]>>56)-1)&~4095ull)+4096:0; if(i==nsite||p>z){ DWORD o; if(z>s&&!VirtualProtect((void*)s,z-s,PAGE_NOACCESS,&o)) die("cannot prepare code at %llx: %lu",(unsigned long long)s,GetLastError()); s=p; z=q; } else if(q>z) z=q; if(i<nsite) for(uint64_t t=p;t<q;t+=4096) closed[(t-clo)>>12]=1; } }
#else
bool ncpu_touch(uint64_t a){ return false; }
#endif
static int bysite(const void *a,const void *b){ uint64_t x=*(uint64_t*)a&0xffffffffffffull,y=*(uint64_t*)b&0xffffffffffffull; return x<y?-1:x>y; }
const uint64_t *mathspages; int nmaths;
void ncpu_setup(const char *file){ // everything listed for the shared cache
  int f=open(file,O_RDONLY); if(f<0) die("cannot open %s",file); uint8_t h[24]; if(read(f,h,24)!=24||memcmp(h,"TTSN0002",8)||memcmp(h+8,(void*)(cache_base+0x58),16)) die("%s does not belong to these Apple files",file);
  int64_t n=0,k; while((k=read(f,(char*)site+n,sizeof site-n))>0) n+=k; close(f); nsite=n/8; while(nsite&&(site[nsite-1]>>48&15)==6) nsite--; mathspages=site+nsite; nmaths=n/8-nsite; // the last ones are pages of data, for mem_maths
  { extern bool cache_has(uint64_t); int k=0; for(int i=0;i<nsite;i++) if(cache_has(SA(i))&&cache_has(SA(i)+(site[i]>>56)-1)) site[k++]=site[i]; nsite=k; } // a small library lacks some
  for(int i=1;i<nsite;i++) if(bysite(&site[i-1],&site[i])>0){ qsort(site,nsite,8,bysite); break; }
#ifdef _WIN32
  close_pages();
#else
  for(int i=0;i<nsite;i++) site_do(i);
#endif
}
static uint8_t *lib; static uint64_t libe;
void ncpu_state(Tape *t){ TV(lib); TV(libe); uint64_t now=ncpu_now(); TV(now); if(!t->out){ n0+=now-ncpu_now(); ncpu_clock((uint8_t*)COMMPAGE); gsnow=0; } } // the guest's clock goes on from where it was
void ncpu_scan(uint64_t a,uint64_t n){ // code that was loaded from a file of its own
  if(!lib){ uint64_t q=vm_alloc(ARENA_BASE+0x80000000ull-(1<<20),1<<20,0,7,33,true); if(!q) die("no room for redirected code"); lib=(uint8_t*)q; libe=q+(1<<20); } isle=lib; isle_end=libe; uint8_t *p=(uint8_t*)a; int c=0; wpage=0;
  for(uint64_t i=0;i+16<n;i++){
    if(p[i]==0x65){ int q=(p[i+1]&0xf0)==0x40?2:1,op=p[i+q]; if(op==0x0f) q++; q++; int32_t d; memcpy(&d,p+i+q+2,4); // [prefix] operation modrm sib displacement
      if((p[i+q]&0xc7)==4&&d>=-WLO&&d<WHI&&strchr("\x8b\x89\x3b\x39\x33\x83\x81\xc7\xc6\x80\x0f\x23\x21\x03\xff",op)&&op&&(p[i+q+1]==0x25||((p[i+q+1]&0xc7)==0xc5&&!d&&(op==0x8b||op==0x89)))){ patch(a+i,0,q+2,q+6); c++; i+=q+5; } }
    else if(p[i]==0x0f&&p[i+1]==5&&i>=5){ if(p[i-3]==0x49&&p[i-2]==0x89&&p[i-1]==0xca){ patch(a+i-3,1,0,5); c++; } else if((p[i-5]==0xb8||p[i-5]==0x0d)&&p[i-1]<4&&p[i-1]){ patch(a+i-5,2,0,7); c++; } } }
  lib=isle; if(verbose) fprintf(stderr,"redirected %d places in code at %llx\n",c,(unsigned long long)a);
}
#elif !defined(__aarch64__)
bool ncpu_touch(uint64_t a){ return false; } void ncpu_state(Tape *t){} bool ncpu_probe(const char *s){ return false; } const uint64_t *mathspages; int nmaths; void ncpu_setup(const char *f){} void ncpu_scan(uint64_t a,uint64_t n){} void ncpu_run(void){} NCtx *ncpu_ctx(void){ return NULL; } void ncpu_gs(uint64_t g,bool s){} uint64_t ncpu_now(void){ return 0; } void ncpu_clock(uint8_t *p){}
#endif
