// Runs Apple's ARM code directly on an ARM processor (Apple silicon Macs, ARM Linux, Android phones), inside an ordinary program.
// Apple lets ordinary ("arm64") programs use its "arm64e" libraries with pointer signing switched off, so that is how they are used here: no pointer is ever signed.
// Each page of code is copied when it is first used, and a few instructions in the copy are changed (the files stay as they are):
//  * "svc #0x80", a call to the macOS kernel: replaced by a jump to a small piece of code that comes back to this program.
//  * reading the thread register: on Linux and Android register 18 holds its value instead, which Apple's code never uses. A Mac can set the real one.
//  * signing and checking pointers: does nothing, as older processors lack it and Linux switches it on for every program.
#include "native.h"
#if defined(__aarch64__)
#include <signal.h>
#include <stddef.h>
#include <sys/mman.h>

#ifdef __APPLE__
#include <mach/mach_time.h>
#include <libkern/OSCacheControl.h>
#else
#include <sys/auxv.h>
#include <time.h>
#endif
bool arm; NCtx arm_c; uint64_t arm_host[4]; // the host's stack pointer, thread register, "Apple's code is running", room
#ifdef __APPLE__
#define N(x) "_" #x
#define ADR(r,s) "adrp " r ",_" #s "@PAGE\n add " r "," r ",_" #s "@PAGEOFF\n"
#else
#define N(x) #x
#define ADR(r,s) "adrp " r "," #s "\n add " r "," r ",:lo12:" #s "\n"
#endif
_Static_assert(offsetof(NCtx,sp)==248&&offsetof(NCtx,pc)==256&&offsetof(NCtx,fl)==264&&offsetof(NCtx,fpcr)==272&&offsetof(NCtx,tsd)==288&&offsetof(NCtx,v)==304,"layout");
__asm__(".text\n .p2align 4\n .globl " N(arm_enter) "\n" N(arm_enter) ":\n"
" sub sp,sp,#192\n stp x19,x20,[sp]\n stp x21,x22,[sp,#16]\n stp x23,x24,[sp,#32]\n stp x25,x26,[sp,#48]\n stp x27,x28,[sp,#64]\n stp x29,x30,[sp,#80]\n stp d8,d9,[sp,#96]\n stp d10,d11,[sp,#112]\n stp d12,d13,[sp,#128]\n stp d14,d15,[sp,#144]\n mrs x9,fpcr\n str x9,[sp,#160]\n"
ADR("x10",arm_host) " mov x9,sp\n str x9,[x10]\n mov x9,#1\n str x9,[x10,#16]\n" ADR("x9",arm_c)
#ifdef __APPLE__
" mrs x11,tpidrro_el0\n str x11,[x10,#8]\n mov x19,x9\n ldr x0,[x9,#288]\n mov x3,#2\n mov x16,#0x80000000\n svc #0x80\n mov x9,x19\n"
#else
" str x18,[x10,#8]\n ldr x18,[x9,#288]\n"
#endif
" ldr x10,[x9,#264]\n msr nzcv,x10\n ldr x10,[x9,#272]\n msr fpcr,x10\n ldr x10,[x9,#280]\n msr fpsr,x10\n add x10,x9,#304\n"
" ldp q0,q1,[x10],#32\n ldp q2,q3,[x10],#32\n ldp q4,q5,[x10],#32\n ldp q6,q7,[x10],#32\n ldp q8,q9,[x10],#32\n ldp q10,q11,[x10],#32\n ldp q12,q13,[x10],#32\n ldp q14,q15,[x10],#32\n ldp q16,q17,[x10],#32\n ldp q18,q19,[x10],#32\n ldp q20,q21,[x10],#32\n ldp q22,q23,[x10],#32\n ldp q24,q25,[x10],#32\n ldp q26,q27,[x10],#32\n ldp q28,q29,[x10],#32\n ldp q30,q31,[x10]\n"
" ldr x10,[x9,#248]\n mov sp,x10\n ldp x0,x1,[x9]\n ldp x2,x3,[x9,#16]\n ldp x4,x5,[x9,#32]\n ldp x6,x7,[x9,#48]\n ldr x8,[x9,#64]\n ldp x11,x12,[x9,#88]\n ldp x13,x14,[x9,#104]\n ldr x15,[x9,#120]\n ldr x16,[x9,#128]\n ldp x19,x20,[x9,#152]\n ldp x21,x22,[x9,#168]\n ldp x23,x24,[x9,#184]\n ldp x25,x26,[x9,#200]\n ldp x27,x28,[x9,#216]\n ldp x29,x30,[x9,#232]\n ldr x17,[x9,#256]\n ldr x10,[x9,#80]\n ldr x9,[x9,#72]\n br x17\n"
// comes here from Apple's code: x17 is the place to go on from, x0 and x1 are kept below the stack
" .p2align 4\n .globl " N(arm_exit) "\n" N(arm_exit) ":\n" ADR("x0",arm_c)
" stp x2,x3,[x0,#16]\n stp x4,x5,[x0,#32]\n stp x6,x7,[x0,#48]\n stp x8,x9,[x0,#64]\n stp x10,x11,[x0,#80]\n stp x12,x13,[x0,#96]\n stp x14,x15,[x0,#112]\n str x16,[x0,#128]\n stp x19,x20,[x0,#152]\n stp x21,x22,[x0,#168]\n stp x23,x24,[x0,#184]\n stp x25,x26,[x0,#200]\n stp x27,x28,[x0,#216]\n stp x29,x30,[x0,#232]\n str x17,[x0,#256]\n mov x1,sp\n str x1,[x0,#248]\n ldp x2,x3,[sp,#-160]\n stp x2,x3,[x0]\n"
" mrs x1,nzcv\n str x1,[x0,#264]\n mrs x1,fpcr\n str x1,[x0,#272]\n mrs x1,fpsr\n str x1,[x0,#280]\n add x1,x0,#304\n"
" stp q0,q1,[x1],#32\n stp q2,q3,[x1],#32\n stp q4,q5,[x1],#32\n stp q6,q7,[x1],#32\n stp q8,q9,[x1],#32\n stp q10,q11,[x1],#32\n stp q12,q13,[x1],#32\n stp q14,q15,[x1],#32\n stp q16,q17,[x1],#32\n stp q18,q19,[x1],#32\n stp q20,q21,[x1],#32\n stp q22,q23,[x1],#32\n stp q24,q25,[x1],#32\n stp q26,q27,[x1],#32\n stp q28,q29,[x1],#32\n stp q30,q31,[x1]\n"
ADR("x9",arm_host) " ldr x10,[x9]\n mov sp,x10\n"
#ifdef __APPLE__
" mov x19,x9\n ldr x0,[x9,#8]\n mov x3,#2\n mov x16,#0x80000000\n svc #0x80\n mov x9,x19\n"
#else
" ldr x18,[x9,#8]\n"
#endif
" str xzr,[x9,#16]\n ldr x9,[sp,#160]\n msr fpcr,x9\n ldp x19,x20,[sp]\n ldp x21,x22,[sp,#16]\n ldp x23,x24,[sp,#32]\n ldp x25,x26,[sp,#48]\n ldp x27,x28,[sp,#64]\n ldp x29,x30,[sp,#80]\n ldp d8,d9,[sp,#96]\n ldp d10,d11,[sp,#112]\n ldp d12,d13,[sp,#128]\n ldp d14,d15,[sp,#144]\n add sp,sp,#192\n ret\n");
extern void arm_enter(void),arm_exit(void);
#ifdef __APPLE__
#include <sys/sysctl.h>
// The M4 and later have a mode for matrix maths, in which ordinary vector instructions are not allowed. Apple's maths library can be in it when a page has to be brought in, and a Mac does not leave it for a signal handler.
__asm__(".text\n .arch_extension sme\n .p2align 2\n .globl _sm_leave\n_sm_leave:\n mov w9,w0\n cbz w9,1f\n mrs x9,svcr\n and x9,x9,#1\n cbz x9,1f\n"
" str z0,[x1]\n str z1,[x1,#1,mul vl]\n str z2,[x1,#2,mul vl]\n str z3,[x1,#3,mul vl]\n str z4,[x1,#4,mul vl]\n str z5,[x1,#5,mul vl]\n str z6,[x1,#6,mul vl]\n str z7,[x1,#7,mul vl]\n str z8,[x1,#8,mul vl]\n str z9,[x1,#9,mul vl]\n str z10,[x1,#10,mul vl]\n str z11,[x1,#11,mul vl]\n str z12,[x1,#12,mul vl]\n str z13,[x1,#13,mul vl]\n str z14,[x1,#14,mul vl]\n str z15,[x1,#15,mul vl]\n"
" str z16,[x1,#16,mul vl]\n str z17,[x1,#17,mul vl]\n str z18,[x1,#18,mul vl]\n str z19,[x1,#19,mul vl]\n str z20,[x1,#20,mul vl]\n str z21,[x1,#21,mul vl]\n str z22,[x1,#22,mul vl]\n str z23,[x1,#23,mul vl]\n str z24,[x1,#24,mul vl]\n str z25,[x1,#25,mul vl]\n str z26,[x1,#26,mul vl]\n str z27,[x1,#27,mul vl]\n str z28,[x1,#28,mul vl]\n str z29,[x1,#29,mul vl]\n str z30,[x1,#30,mul vl]\n str z31,[x1,#31,mul vl]\n"
" str p0,[x2]\n str p1,[x2,#1,mul vl]\n str p2,[x2,#2,mul vl]\n str p3,[x2,#3,mul vl]\n str p4,[x2,#4,mul vl]\n str p5,[x2,#5,mul vl]\n str p6,[x2,#6,mul vl]\n str p7,[x2,#7,mul vl]\n str p8,[x2,#8,mul vl]\n str p9,[x2,#9,mul vl]\n str p10,[x2,#10,mul vl]\n str p11,[x2,#11,mul vl]\n str p12,[x2,#12,mul vl]\n str p13,[x2,#13,mul vl]\n str p14,[x2,#14,mul vl]\n str p15,[x2,#15,mul vl]\n smstop sm\n mov w0,#1\n ret\n1: mov w0,#0\n ret\n"
" .globl _sm_back\n_sm_back:\n smstart sm\n"
" ldr z0,[x1]\n ldr z1,[x1,#1,mul vl]\n ldr z2,[x1,#2,mul vl]\n ldr z3,[x1,#3,mul vl]\n ldr z4,[x1,#4,mul vl]\n ldr z5,[x1,#5,mul vl]\n ldr z6,[x1,#6,mul vl]\n ldr z7,[x1,#7,mul vl]\n ldr z8,[x1,#8,mul vl]\n ldr z9,[x1,#9,mul vl]\n ldr z10,[x1,#10,mul vl]\n ldr z11,[x1,#11,mul vl]\n ldr z12,[x1,#12,mul vl]\n ldr z13,[x1,#13,mul vl]\n ldr z14,[x1,#14,mul vl]\n ldr z15,[x1,#15,mul vl]\n"
" ldr z16,[x1,#16,mul vl]\n ldr z17,[x1,#17,mul vl]\n ldr z18,[x1,#18,mul vl]\n ldr z19,[x1,#19,mul vl]\n ldr z20,[x1,#20,mul vl]\n ldr z21,[x1,#21,mul vl]\n ldr z22,[x1,#22,mul vl]\n ldr z23,[x1,#23,mul vl]\n ldr z24,[x1,#24,mul vl]\n ldr z25,[x1,#25,mul vl]\n ldr z26,[x1,#26,mul vl]\n ldr z27,[x1,#27,mul vl]\n ldr z28,[x1,#28,mul vl]\n ldr z29,[x1,#29,mul vl]\n ldr z30,[x1,#30,mul vl]\n ldr z31,[x1,#31,mul vl]\n"
" ldr p0,[x2]\n ldr p1,[x2,#1,mul vl]\n ldr p2,[x2,#2,mul vl]\n ldr p3,[x2,#3,mul vl]\n ldr p4,[x2,#4,mul vl]\n ldr p5,[x2,#5,mul vl]\n ldr p6,[x2,#6,mul vl]\n ldr p7,[x2,#7,mul vl]\n ldr p8,[x2,#8,mul vl]\n ldr p9,[x2,#9,mul vl]\n ldr p10,[x2,#10,mul vl]\n ldr p11,[x2,#11,mul vl]\n ldr p12,[x2,#12,mul vl]\n ldr p13,[x2,#13,mul vl]\n ldr p14,[x2,#14,mul vl]\n ldr p15,[x2,#15,mul vl]\n ret\n");
int arm_sme; // this processor has that mode
static void smode(void){ size_t n=4; if(sysctlbyname("hw.optional.arm.FEAT_SME",&arm_sme,&n,NULL,0)) arm_sme=0; }
#else
static void smode(void){}
#endif
NCtx *ncpu_ctx(void){ return &arm_c; } void ncpu_run(void){ arm_enter(); }
bool arm_probe(void){ const char *w=getenv("TAHOE_CPU"); if(w&&!strcmp(w,"emulate")) return false;
#ifndef __APPLE__
  if(!(getauxval(AT_HWCAP)&(1<<8))) return false; // the atomic instructions of ARMv8.1, which Apple's code uses everywhere
#endif
  memset(&arm_c,0,sizeof arm_c); smode(); ncpu_now(); return arm=native=true; }
// ---- time: Apple's code counts in ticks of the processor's clock; this program in nanoseconds
static uint32_t num,den;
#ifdef __APPLE__
uint64_t arm_ticks(void){ return mach_absolute_time(); } static void tbase(void){ mach_timebase_info_data_t t; mach_timebase_info(&t); num=t.numer; den=t.denom; }
#else
uint64_t arm_ticks(void){ uint64_t v; __asm__ volatile("isb\n mrs %0,cntvct_el0":"=r"(v)); return v; } static void tbase(void){ uint64_t f; __asm__("mrs %0,cntfrq_el0":"=r"(f)); uint64_t a=1000000000,b=f; while(b){ uint64_t t=a%b; a=b; b=t; } num=1000000000/a; den=f/a; }
#endif
void arm_timebase(uint32_t *n,uint32_t *d){ *n=num; *d=den; }
uint64_t arm_ns(uint64_t t){ return (uint64_t)((unsigned __int128)t*num/den); } uint64_t arm_tk(uint64_t ns){ return (uint64_t)((unsigned __int128)ns*den/num); }
uint64_t ncpu_now(void){ if(!num) tbase(); return arm_ns(arm_ticks()); }
void ncpu_clock(uint8_t *p){} void ncpu_gs(uint64_t g,bool save){ arm_c.tsd=g; }
// ---- changing code
typedef struct { uint64_t a,at,end; } Isle; static Isle isle[64]; static int nisle; // small pieces of code within reach of what jumps to them
static void rx(uint64_t a,uint64_t n){ if(mprotect((void*)a,n,PROT_READ|PROT_EXEC)) die("this system does not allow Apple's code to run: %s",strerror(errno)); __builtin___clear_cache((char*)a,(char*)a+n); }
#define ISLE 0x10000ull
static void isle_new(uint64_t a){ if(nisle==64) die("too many pieces of code"); if(mprotect((void*)a,ISLE,PROT_READ|PROT_WRITE)) die("no memory for code"); uint32_t *p=(uint32_t*)a;
  p[0]=0xa93607e0; /* stp x0,x1,[sp,#-160] */ p[1]=0x58000040; /* ldr x0,+8 */ p[2]=0xd61f0000; /* br x0 */ uint64_t e=(uint64_t)arm_exit; memcpy(p+3,&e,8); rx(a,ISLE); isle[nisle++]=(Isle){a,a+32,a+ISLE}; }
void arm_isle(uint64_t a){ isle_new(a); }
static uint32_t stub(uint64_t from){ // the jump that takes the place of the kernel call at "from"
  int i; for(i=0;i<nisle;i++){ int64_t d=(int64_t)(isle[i].at-from); if(d<0x7f00000&&d>-0x7f00000&&isle[i].at+16<=isle[i].end) break; }
  if(i==nisle){ if(from<ARENA_BASE||from>=ARENA_BASE+ARENA_SIZE) return 0; uint64_t q=0; for(uint64_t k=16;k<0x700&&!q;k++) for(int up=1;up>=0&&!q;up--) q=vm_alloc((from&~(ISLE-1))+(up?k*ISLE:-k*ISLE),ISLE,0,5,33,true); if(!q) die("no room for redirected code"); isle_new(q); }
  Isle *s=&isle[i]; uint64_t at=s->at,to=from+4; s->at+=16; uint64_t pg=at&~0x3fffull; if(mprotect((void*)pg,0x4000,PROT_READ|PROT_WRITE)) die("cannot change code"); uint32_t *p=(uint32_t*)at;
  p[0]=0xd2800011|(uint32_t)(to&0xffff)<<5; p[1]=0xf2a00011|(uint32_t)(to>>16&0xffff)<<5; p[2]=0xf2c00011|(uint32_t)(to>>32&0xffff)<<5; p[3]=0x14000000|((uint32_t)((int64_t)(s->a-(at+12))>>2)&0x3ffffff); rx(pg,0x4000);
  return 0x14000000|((uint32_t)((int64_t)(at-from)>>2)&0x3ffffff); }
static void words(uint8_t *code,uint64_t a,uint64_t n){ // code: n bytes that will run at address a
  uint32_t *w=(uint32_t*)code; for(uint64_t i=0;i<n/4;i++){ uint32_t o=w[i],hi=o>>24;
    if(hi==0xd4){ if(o==0xd4001001){ uint32_t j=stub(a+i*4); if(j) w[i]=j; } continue; }
#ifndef __APPLE__
    if(hi==0xd5){ if((o&~31u)==0xd53bd060) w[i]=0xaa1203e0|(o&31); /* thread register -> x18 */ else if((o&~31u)==0xd53bd040) w[i]=0xd2800000|(o&31); /* processor number: 0 */
      else if((o&0xffffff1f)==0xd503211f||(o&0xffffff1f)==0xd503231f||o==0xd50320ff) w[i]=0xd503201f; /* signing and checking of the return address */ continue; }
    if(hi==0xda){ if((o&0xffff0000)==0xdac10000&&(o>>10&63)<=17) w[i]=0xd503201f; continue; }
    if(hi==0x9a){ if((o&0xffe0fc00)==0x9ac03000) w[i]=0xd2800000|(o&31); continue; }
    if(hi==0xd6||hi==0xd7){ if((o&0xfe9ff800)==0xd61f0800){ if((o&0x600000)==0x400000) w[i]=0xd65f03c0; else w[i]=0xd61f0000|(o&0x200000)|(o&0x3e0); } continue; }
    if(hi==0xf8&&(o&0x200400)==0x200400){ // load through a signed pointer
      int32_t f=(int32_t)((o>>12&511)|(o>>13&512)); if(f&512) f-=1024; f*=8; uint32_t rn=o>>5&31,rt=o&31; if(!(o&0x800)&&f>=0) w[i]=0xf9400000|(uint32_t)(f/8)<<10|rn<<5|rt; else if(f>=-256&&f<=255) w[i]=0xf8400000|((uint32_t)f&511)<<12|(o&0x800?0xc00:0)|rn<<5|rt; else w[i]=0xd4200000|0x7a01<<5; continue; }
#endif
  } }
// Tables of numbers sit beside the code, and some of the numbers look like instructions: only what a library's own header calls code may be changed.
// f: the header, m: how much of it can be read, h: its address in use. Changes the code among the n bytes at a; returns where the library's first segment ends, or 0 if this is no header.
static uint64_t lib(const uint8_t *f,uint64_t m,uint64_t h,uint64_t a,uint64_t n){ if(m<32||*(uint32_t*)f!=0xfeedfacf) return 0; uint32_t nc=*(uint32_t*)(f+16),sz=*(uint32_t*)(f+20); if(sz+32>m) return 0; const uint8_t *c=f+32,*e=c+sz; uint64_t end=0;
  for(;nc--&&c+8<=e;c+=*(uint32_t*)(c+4)){ if(*(uint32_t*)(c+4)<8) break; if(*(uint32_t*)c!=0x19||strcmp((char*)c+8,"__TEXT")) continue; uint64_t va=*(uint64_t*)(c+24); end=h+*(uint64_t*)(c+32); uint32_t k=*(uint32_t*)(c+64);
    for(const uint8_t *s=c+72;k--&&s+80<=e;s+=80) if(*(uint32_t*)(s+64)&0x80000400){ uint64_t x=(*(uint64_t*)(s+32)-va+h)&~3ull,y=*(uint64_t*)(s+32)-va+h+*(uint64_t*)(s+40); if(x<a) x=a; if(y>a+n) y=a+n; if(x<y) words((uint8_t*)x,x,y-x); } }
  return end; }
static uint64_t *lb; static int nlb; static int ucmp(const void *x,const void *y){ uint64_t a=*(uint64_t*)x,b=*(uint64_t*)y; return a<b?-1:a>b; }
void arm_libs(const uint8_t *t,int n,int64_t slide){ lb=malloc((n+1)*8); for(int i=0;i<n;i++) lb[i]=*(uint64_t*)(t+i*32)+slide; qsort(lb,n,8,ucmp); nlb=n; }
void arm_cached(uint64_t a,uint64_t n){ // a page of the shared library, which holds thousands of libraries
  uint64_t at=a; int lo=0,hi=nlb; while(lo<hi){ int m=(lo+hi)/2; if(lb[m]<=a) lo=m+1; else hi=m; } int i=lo?lo-1:0;
  for(;i<nlb&&lb[i]<a+n;i++){ uint64_t m; const uint8_t *f=cache_src(lb[i],&m); uint64_t end=f?lib(f,m,lb[i],a,n):0; if(!end) end=i+1<nlb?lb[i+1]:a+n; // a header that was left out: nothing of this library is used
    if(lb[i]>at) words((uint8_t*)at,at,lb[i]-at); if(end>at) at=end; }
  if(at<a+n) words((uint8_t*)at,at,a+n-at); rx(a,PG(n)); }
void arm_code(uint64_t a,uint64_t n){ static struct { uint64_t a,n; } in[64]; static int k; // code that was loaded from a file of its own and is in place already
  uint64_t h=0; if(n>=32&&*(uint32_t*)a==0xfeedfacf){ h=a; in[k++&63].a=a; in[(k-1)&63].n=n; } else for(int i=0;i<64;i++) if(in[i].a&&a>in[i].a&&a<in[i].a+in[i].n) h=in[i].a;
  if(!h||!lib((uint8_t*)h,h==a?n:in[0].n?0x10000:0,h,a,n)) words((uint8_t*)a,a,n); rx(a,PG(n)); }
void ncpu_scan(uint64_t a,uint64_t n){ arm_code(a,n); }
bool ncpu_touch(uint64_t a){ return false; } void ncpu_state(Tape *t){} bool ncpu_probe(const char *s){ return false; } const uint64_t *mathspages; int nmaths; void ncpu_setup(const char *f){}
#endif
