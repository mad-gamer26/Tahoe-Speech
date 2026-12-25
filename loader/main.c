// tahoe: runs unmodified Intel macOS speech engines on other systems.
// The guest is an ordinary Mac program using the VM's own libraries; this file is the CPU and the program start.
#include "loader.h"
#include "kern.h"
#include "native.h"
#include <fcntl.h>
#include <stdarg.h>
#include <time.h>
#ifndef _WIN32
#include <sys/mman.h>
#include <sys/stat.h>
#endif
#include <unicorn/unicorn.h>
#define LOG0(...) do{ if(verbose) fprintf(stderr,__VA_ARGS__); }while(0)
int verbose; static uc_engine *uc; Th *cur; Th ths[MAXTH]; int nths; static bool yield_req; char root[1024],exepath[1100]; int exitcode; bool exiting;
void die(const char *f,...){ va_list v; va_start(v,f); fprintf(stderr,"tahoe: "); vfprintf(stderr,f,v); fputc('\n',stderr); exit(120); }
#ifdef _WIN32
uint64_t now_ns(void){ return native?ncpu_now():w_now(); }
void nap(uint64_t ns){ w_nanosleep(ns); }
#else
uint64_t now_ns(void){ if(native) return ncpu_now(); struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ull+t.tv_nsec; }
void nap(uint64_t ns){ struct timespec t={0,(long)ns}; nanosleep(&t,NULL); }
#endif
#ifdef __aarch64__
static uint64_t *nreg(int r){ NCtx *c=ncpu_ctx(); static const int M[]={UC_X86_REG_RDI,UC_X86_REG_RSI,UC_X86_REG_RDX,UC_X86_REG_RCX,UC_X86_REG_R8,UC_X86_REG_R9,UC_X86_REG_R10,UC_X86_REG_R11,UC_X86_REG_RBX,UC_X86_REG_R12,UC_X86_REG_R13,UC_X86_REG_R14,UC_X86_REG_R15}; static const int K[]={0,1,2,3,4,5,6,7,19,20,21,22,23}; // the first eight carry arguments
  if(r==UC_X86_REG_RIP) return &c->pc; if(r==UC_X86_REG_RSP) return &c->sp; if(r==UC_X86_REG_RBP) return &c->r[29]; if(r==UC_X86_REG_RAX) return &c->r[16]; if(r==UC_X86_REG_EFLAGS) return &c->fl; for(int i=0;i<13;i++) if(M[i]==r) return &c->r[K[i]]; die("register %d",r); }
#else
static uint64_t *nreg(int r){ NCtx *c=ncpu_ctx(); static const int M[]={UC_X86_REG_RAX,UC_X86_REG_RCX,UC_X86_REG_RDX,UC_X86_REG_RBX,UC_X86_REG_RSP,UC_X86_REG_RBP,UC_X86_REG_RSI,UC_X86_REG_RDI,UC_X86_REG_R8,UC_X86_REG_R9,UC_X86_REG_R10,UC_X86_REG_R11,UC_X86_REG_R12,UC_X86_REG_R13,UC_X86_REG_R14,UC_X86_REG_R15};
  if(r==UC_X86_REG_RIP) return &c->rip; if(r==UC_X86_REG_EFLAGS) return &c->fl; for(int i=0;i<16;i++) if(M[i]==r) return &c->r[i]; die("register %d",r); }
#endif
uint64_t rr(int r){ if(native) return *nreg(r); uint64_t v=0; uc_reg_read(uc,r,&v); return v; }
void wr(int r,uint64_t v){ if(native){ *nreg(r)=v; return; } uc_reg_write(uc,r,&v); }
void set_gs(uint64_t v){ if(native) ncpu_gs(v,true); else wr(UC_X86_REG_GS_BASE,v); cur->gs=v; }
void cpu_yield(void){ yield_req=true; if(!native) uc_emu_stop(uc); }
static const char *symof(uint64_t a){ static char b[64]; if(a>=cache_base&&a<cache_end) snprintf(b,sizeof b,"cache %llx",(unsigned long long)(a-cache_slide)); else snprintf(b,sizeof b,"%llx",(unsigned long long)a); return b; }
void dump_guest(void){
  static const int R[]={UC_X86_REG_RAX,UC_X86_REG_RBX,UC_X86_REG_RCX,UC_X86_REG_RDX,UC_X86_REG_RSI,UC_X86_REG_RDI,UC_X86_REG_RBP,UC_X86_REG_RSP,UC_X86_REG_R8,UC_X86_REG_R9,UC_X86_REG_R10,UC_X86_REG_R11,UC_X86_REG_R12,UC_X86_REG_R13,UC_X86_REG_R14,UC_X86_REG_R15,UC_X86_REG_RIP};
  static const char *N[]={"rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp","r8","r9","r10","r11","r12","r13","r14","r15","rip"};
  for(int i=0;i<17;i++) fprintf(stderr,"%s=%llx%c",N[i],(unsigned long long)rr(R[i]),i%6==5?'\n':' ');
#ifdef __aarch64__
  if(arm){ NCtx *c=ncpu_ctx(); fprintf(stderr,"\n"); for(int i=0;i<31;i++) fprintf(stderr,"x%d=%llx%c",i,(unsigned long long)c->r[i],i%6==5?'\n':' '); fprintf(stderr,"sp=%llx pc=%llx lr=%s",(unsigned long long)c->sp,(unsigned long long)c->pc,symof(c->r[30])); }
#endif
  fprintf(stderr,"\nthread %d backtrace:\n  %s\n",cur?cur->tid:-1,symof(rr(UC_X86_REG_RIP)));
  uint64_t f=rr(UC_X86_REG_RBP); for(int i=0;i<40&&f;i++){ uint64_t *p=g2h(f); if(!p||(f&7)) break; if(!p[1]) break; fprintf(stderr,"  %s\n",symof(p[1])); if(p[0]<=f) break; f=p[0]; }
}
static void on_syscall(uc_engine *u,void *x){
#ifdef __aarch64__
  if(arm){ NCtx *r=ncpu_ctx(); Call *c=&cur->call; int nr=(int)r->r[16],k=0; if(!nr){ nr=(int)r->r[0]; k=1; } c->retry=c->woken=c->noret=false; for(int i=0;i<9;i++) c->a[i]=i+k<9?r->r[i+k]:0;
    if((uint32_t)nr==0x80000000u){ c->cls=3; c->nr=r->r[3]==2?3:(int)r->r[3]+100; } else if(nr<0){ c->cls=1; c->nr=-nr; } else { c->cls=2; c->nr=nr; } kcall(cur); return; }
#endif
  uint64_t rax=rr(UC_X86_REG_RAX); uint64_t *sp=g2h(rr(UC_X86_REG_RSP));
  Call *c=&cur->call; c->cls=rax>>24&0xff; c->nr=rax&0xffffff; c->retry=false; c->woken=false; c->noret=false;
  c->a[0]=rr(UC_X86_REG_RDI);c->a[1]=rr(UC_X86_REG_RSI);c->a[2]=rr(UC_X86_REG_RDX);c->a[3]=rr(UC_X86_REG_R10);c->a[4]=rr(UC_X86_REG_R8);c->a[5]=rr(UC_X86_REG_R9);
  for(int i=0;i<6;i++) c->a[6+i]=sp?sp[1+i]:0;
  kcall(cur);
}
void cpu_result(Th *t){ // put a finished call's answer into the registers
  Call *c=&t->call; if(c->noret) { c->noret=false; return; }
#ifdef __aarch64__
  if(arm){ NCtx *r=ncpu_ctx(); r->r[0]=c->ret; if(c->cls==2){ if(c->err){ r->r[0]=c->err; r->fl|=1u<<29; } else { r->r[1]=c->ret2; r->fl&=~(uint64_t)(1u<<29); } } return; }
#endif
  if(c->cls==2){ uint64_t f=rr(UC_X86_REG_EFLAGS); if(c->err){ wr(UC_X86_REG_RAX,c->err); f|=1; } else { wr(UC_X86_REG_RAX,c->ret); wr(UC_X86_REG_RDX,c->ret2); f&=~1ull; } wr(UC_X86_REG_EFLAGS,f); }
  else wr(UC_X86_REG_RAX,c->ret);
}
void cpu_set(Th *t,uint64_t *r){ // r: rip rsp rdi rsi rdx rcx r8 r9 ; only for the thread now loaded
  static const int R[]={UC_X86_REG_RIP,UC_X86_REG_RSP,UC_X86_REG_RDI,UC_X86_REG_RSI,UC_X86_REG_RDX,UC_X86_REG_RCX,UC_X86_REG_R8,UC_X86_REG_R9};
  for(int i=0;i<8;i++) wr(R[i],r[i]); wr(UC_X86_REG_RBP,0); wr(UC_X86_REG_RAX,0);
}
static bool on_unmapped(uc_engine *u,uc_mem_type ty,uint64_t a,int n,int64_t v,void *x){
  fprintf(stderr,"tahoe: bad memory access (%s) at %llx\n",ty==UC_MEM_FETCH_UNMAPPED?"run":ty==UC_MEM_WRITE_UNMAPPED?"write":"read",(unsigned long long)a); return false;
}
static void switch_to(Th *t){
  if(cur==t&&!t->relaunch) return; t->relaunch=false;
  if(native){ NCtx *c=ncpu_ctx(); bool live=cur&&cur->state!=DEAD; if(live) memcpy(cur->ctx,c,sizeof *c); if(cur) ncpu_gs(0,live); memcpy(c,t->ctx,sizeof *c); cur=t; if(!t->started){ t->started=true; cpu_set(t,t->start); } ncpu_gs(t->gs,false); return; }
  if(cur&&cur->state!=DEAD) uc_context_save(uc,cur->ctx);
  if(!t->started){ t->started=true; uc_context_restore(uc,t->ctx); cur=t; cpu_set(t,t->start); wr(UC_X86_REG_GS_BASE,t->gs); }
  else { uc_context_restore(uc,t->ctx); cur=t; }
}
void dump_threads(void){ if(native){ dump_guest(); return; } if(cur&&cur->state!=DEAD) uc_context_save(uc,cur->ctx); for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&!(ths[i].isw&&ths[i].wk==6)){ uc_context_restore(uc,ths[i].ctx); cur=&ths[i]; dump_guest(); } }
extern int thtid; extern uint32_t thport;
Th *thread_new(void){
  int i; for(i=0;i<nths;i++) if(ths[i].state==DEAD) break; if(i==MAXTH) die("too many threads"); if(i==nths) nths++;
  if(native){ Th *t=&ths[i]; NCtx *c=t->ctx; if(!c) posix_memalign((void**)&c,64,sizeof *c); memset(t,0,sizeof *t); t->ctx=c; memcpy(c,ncpu_ctx(),sizeof *c);
#ifndef __aarch64__
    memset(c->xs+512,0,64);
#endif
    t->tid=++thtid; t->port=thport; thport+=0x100; t->state=RUN; return t; }
  Th *t=&ths[i]; uc_context *c=t->ctx; if(!c) uc_context_alloc(uc,&c); 
  memset(t,0,sizeof *t); t->ctx=c; uc_context_save(uc,c); t->tid=++thtid; t->port=thport; thport+=0x100; t->state=RUN; return t;
}
// TAHOE_LOG=1: show what Apple's code writes to the system log
static void on_log(uc_engine *u,uint64_t a,uint32_t n,void *x){ uint64_t f=rr(UC_X86_REG_RCX),b=rr(UC_X86_REG_R8); int len=(int)rr(UC_X86_REG_R9); const char *s=g2h(f); uint8_t *p=g2h(b); fprintf(stderr,"LOG[%d] type %d %s",cur->tid,(int)rr(UC_X86_REG_RDX),s?s:"?"); if(p) for(int i=2;i+2<=len;){ int t=p[i]>>4,z=p[i+1]; uint64_t v=0; memcpy(&v,p+i+2,z<8?z:8); if(t==2){ const char *q=v?g2h(v):NULL; fprintf(stderr," | %s",q?q:"(null)"); } else fprintf(stderr," | %llx",(unsigned long long)v); i+=2+z; } fputc('\n',stderr); }
static void on_log_on(uc_engine *u,uint64_t a,uint32_t n,void *x){ uint64_t sp=rr(UC_X86_REG_RSP); wr(UC_X86_REG_RAX,1); wr(UC_X86_REG_RSP,sp+8); wr(UC_X86_REG_RIP,*(uint64_t*)g2h(sp)); }
// TAHOE_AT=address,...: report calls that reach these addresses, with their arguments and caller
static void on_at(uc_engine *u,uint64_t a,uint32_t n,void *x){ uint64_t *sp=g2h(rr(UC_X86_REG_RSP)); fprintf(stderr,"AT %llx [%d] args %llx %llx %llx from %llx\n",(unsigned long long)a,cur->tid,(unsigned long long)rr(UC_X86_REG_RDI),(unsigned long long)rr(UC_X86_REG_RSI),(unsigned long long)rr(UC_X86_REG_RDX),sp?(unsigned long long)*sp:0); }
static void on_exec(uint64_t a,uint64_t n,bool x){ LOG0("code outside the library area at %llx\n",(unsigned long long)a); uc_err e=uc_mem_protect(uc,a,n,x?7:3); if(e) die("protect: %s",uc_strerror(e)); }
static void cpu_init(void){
  uc_err e=uc_open(UC_ARCH_X86,UC_MODE_64,&uc); if(e) die("cpu: %s",uc_strerror(e));
  uc_ctl_set_cpu_model(uc,UC_CPU_X86_HASWELL);
  uint64_t v=rr(UC_X86_REG_CR4)|0x600; wr(UC_X86_REG_CR4,v);
  extern uint8_t *arena;
  if((e=uc_mem_map_ptr(uc,ARENA_BASE,HEAP_BASE-ARENA_BASE,7,arena))||(e=uc_mem_map_ptr(uc,HEAP_BASE,ARENA_BASE+ARENA_SIZE-HEAP_BASE,3,arena+(HEAP_BASE-ARENA_BASE)))) die("map arena: %s",uc_strerror(e));
  for(int i=0;i<nmaps;i++) if((e=uc_mem_map_ptr(uc,maps[i].a,maps[i].n,maps[i].prot&4?5:3,maps[i].h))) die("map %llx: %s",(unsigned long long)maps[i].a,uc_strerror(e));
  exec_changed=on_exec;
  uc_hook h; uc_hook_add(uc,&h,UC_HOOK_INSN,on_syscall,NULL,1,0,UC_X86_INS_SYSCALL);
  if(getenv("TAHOE_AT")) for(char *s=strdup(getenv("TAHOE_AT")),*q=strtok(s,",");q;q=strtok(NULL,",")) uc_hook_add(uc,&h,UC_HOOK_CODE,on_at,NULL,strtoull(q,0,16),strtoull(q,0,16));
  if(getenv("TAHOE_LOG")){ static const uint64_t A[]={0x7ff802b9f505,0x7ff802ba4c7a,0x7ff802ba3602,0x7ff802ba6fbe}; for(int i=0;i<4;i++) uc_hook_add(uc,&h,UC_HOOK_CODE,on_log,NULL,A[i],A[i]); if(atoi(getenv("TAHOE_LOG"))>1) uc_hook_add(uc,&h,UC_HOOK_CODE,on_log_on,NULL,0x7ff802b9f215,0x7ff802b9f215); }
}
static uint64_t put(uint64_t *sp,const void *d,size_t n){ *sp-=n; memcpy(g2h(*sp),d,n); return *sp; }
static uint64_t load_macho(const char *path,uint64_t want,uint64_t *entry,uint64_t *main_off){ // returns the header's address
  char p[2048]; if(!strncmp(path,"/",1)) snprintf(p,sizeof p,"%s%s",root,path); else snprintf(p,sizeof p,"%s",path);
  int fd=open(p,O_RDONLY); if(fd<0){ fd=open(path,O_RDONLY); if(fd<0) die("cannot open %s",p); }
  struct stat st; fstat(fd,&st); uint8_t *f=mmap(NULL,st.st_size,PROT_READ,MAP_PRIVATE,fd,0); close(fd);
  if(*(uint32_t*)f==0xbebafeca){ uint32_t n=__builtin_bswap32(*(uint32_t*)(f+4)),i; for(i=0;i<n;i++){ uint32_t *a=(uint32_t*)(f+8+i*20); if(__builtin_bswap32(a[0])==(arm?0x100000c:0x1000007)){ f+=__builtin_bswap32(a[2]); break; } } if(i==n) die("%s has no %s code",path,arm?"ARM":"Intel"); }
  if(*(uint32_t*)f!=0xfeedfacf) die("%s is not a Mac program",path);
  uint32_t nc=*(uint32_t*)(f+16); uint8_t *c=f+32; int64_t slide=0; bool first=true; uint64_t hdr=0,xa[8],xn[8]; int nx=0;
  for(uint32_t i=0;i<nc;i++,c+=*(uint32_t*)(c+4)){ uint32_t cmd=*(uint32_t*)c;
    if(cmd==0x19){ uint64_t va=*(uint64_t*)(c+24),vs=*(uint64_t*)(c+32),fo=*(uint64_t*)(c+40),fs=*(uint64_t*)(c+48); int ip=*(int*)(c+60);
      if(!strcmp((char*)c+8,"__PAGEZERO")||!vs) continue;
      if(first){ slide=want-va; hdr=want; first=false; }
      if(!vm_alloc(va+slide,vs,0,ip,33,true)) die("segment does not fit"); memcpy(g2h(va+slide),f+fo,fs); if(native&&(ip&4)){ if(nx==8) die("%s has too many parts",path); xa[nx]=va+slide; xn[nx++]=vs; } }
    if(cmd==5&&entry) *entry=*(uint64_t*)(c+16+(arm?32:16)*8)+slide;
    if(cmd==0x80000028&&main_off) *main_off=*(uint64_t*)(c+8); }
  for(int i=0;i<nx;i++) ncpu_scan(xa[i],xn[i]); // once every part has its place
  return hdr;
}
static int runnable(void){ // next thread that can run, round robin; -1 none
  int s=cur?(int)(cur-ths):0; for(int k=1;k<=nths;k++){ int i=(s+k)%nths; if(ths[i].state==RUN) return i; } return -1; }
static const char *cwdenv; char sites[1300]; // what native.c needs for this build of macOS
int main(int argc,char **argv,char **envp){
#ifdef _WIN32
  w_args(&argc,&argv);
#endif
  const char *r=getenv("TAHOE_ROOT"); if(r) snprintf(root,sizeof root,"%s",r); if(getenv("TAHOE_V")) verbose=atoi(getenv("TAHOE_V"));
  { // with no program named, run the speech program that sits beside the loader
    char *me=NULL; 
#ifdef _WIN32
    { extern const char *w_me(void); me=realpath(w_me(),NULL); }
#elif defined(__APPLE__)
    { extern int _NSGetExecutablePath(char*,uint32_t*); static char b[2048]; uint32_t z=sizeof b; if(!_NSGetExecutablePath(b,&z)) me=realpath(b,NULL); }
#else
    me=realpath("/proc/self/exe",NULL);
#endif
    char dir[1024]="."; if(me){ snprintf(dir,sizeof dir,"%s",me); char *q=strrchr(dir,'/'); if(q) *q=0; } static char prog[1100]; snprintf(prog,sizeof prog,"%s/guest/ttshost",dir);
    if(!r){ static const char *T[]={"original","../original"}; for(int i=0;i<2&&!r;i++){ snprintf(root,sizeof root,"%s/%s",dir[0]=='/'&&dir[1]&&dir[2]==':'?dir+1:dir,T[i]); char t[1100]; snprintf(t,sizeof t,"%s/usr/lib/dyld",root); if(!access(t,R_OK)) r=root; } if(!r) die("cannot find the \"original\" folder; put it beside this program or set TAHOE_ROOT"); }
    { char *q=realpath(root,NULL); if(!q) die("no such folder: %s",root); snprintf(root,sizeof root,"%s",q[0]=='/'&&q[1]&&q[2]==':'?q+1:q); }
    char *q=argc>1?realpath(argv[1],NULL):NULL; struct stat st; if(!q||stat(q,&st)||!S_ISREG(st.st_mode)||!strchr(argv[1],'/')){ char **n=calloc(argc+2,sizeof *n); n[0]=argv[0]; n[1]=prog; for(int i=1;i<argc;i++) n[i+1]=argv[i]; argv=n; argc++; }
    static char cw[1200]; char *w=realpath(".",NULL); snprintf(cw,sizeof cw,"TAHOE_CWD=/host%s",w?w:""); cwdenv=cw; }
  { char *q=realpath(argv[1],NULL); if(!q) die("no such program: %s",argv[1]); snprintf(exepath,sizeof exepath,"/host%s",q); }
  { const char *v=getenv("TAHOE_VOICES"); if(v) snprintf(store,1024,"%s",v); else snprintf(store,1024,"%s/../voices",root); static const char *D[]={"","/home","/home/Library","/home/Library/Caches","/home/tmp"}; for(int i=0;i<5;i++){ char q[1200]; snprintf(q,sizeof q,"%s%s",store,D[i]); mkdir(q,0755); } }
  { extern char guestdir[]; char *q=realpath(argv[1],NULL); snprintf(guestdir,1024,"%s",q); char *z=strrchr(guestdir,'/'); if(z) *z=0; }
  char d[1200]; snprintf(d,sizeof d,"%s/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld",root);
  { char q[1300]; unsigned char u[0x68]; snprintf(q,sizeof q,"%s/speech-library.pack",d); int f=open(q,O_RDONLY); if(f>=0){ if(read(f,u,24)!=24) die("%s is damaged",q); memcpy(u+0x58,u+8,16); }
    else { snprintf(q,sizeof q,"%s/dyld_shared_cache_x86_64h",d); f=open(q,O_RDONLY); char q2[1300]; snprintf(q2,sizeof q2,"%s/speech-library-arm.pack",d); if(f<0||read(f,u,sizeof u)!=sizeof u){ if(access(q2,R_OK)) die("Apple's files are not complete: %s is missing",q); memset(u,0,sizeof u); } } if(f>=0) close(f);
    snprintf(sites,sizeof sites,"%s",argv[1]); char *z=strrchr(sites,'/'); z=z?z+1:sites; z+=sprintf(z,"native."); for(int i=0;i<16;i++) z+=sprintf(z,"%02x",u[0x58+i]); strcpy(z,".sites"); }
  { char q[1300]; snprintf(q,sizeof q,"%s/speech-library-arm.pack",d); bool k=!access(q,R_OK); if(!k){ snprintf(q,sizeof q,"%s/dyld_shared_cache_arm64e",d); k=!access(q,R_OK); } if(!k||!arm_probe()) native=ncpu_probe(sites); }
  mem_init(); cache_open(d);
  kern_init(); if(arm) LOG0("running Apple's ARM code directly on the processor\n"); else if(native){ uint64_t t=now_ns(); ncpu_setup(sites); LOG0("running directly on the processor; preparation %.0f ms\n",(now_ns()-t)/1e6); } else cpu_init();
  { extern bool snap_find(int,char**),snap_load(void); if(snap_find(argc,argv)&&snap_load()) goto run; }
  uint64_t entry=0,mh=load_macho(argv[1],ARENA_BASE,NULL,NULL),dy=load_macho("/usr/lib/dyld",ARENA_BASE+0xf0000000ull,&entry,NULL);
  uint64_t stk=8<<20,sb=vm_alloc(HEAP_BASE,stk,0xfffff,3,30,false),sp=sb+stk-4096,top=sb+stk; Th *t=thread_new(); cur=t; t->started=true;
  char a[10][1200]; int na=0; uint64_t ap[16],av[256],ev[64]; int ne=0;
  snprintf(a[na++],1200,"executable_path=%s",exepath); snprintf(a[na++],1200,"ptr_munge=0x5bd1e995cafe1234"); snprintf(a[na++],1200,"stack_guard=0x00a1b2c3d4e5f607");
  snprintf(a[na++],1200,"malloc_entropy=0x1234567812345678,0x8765432187654321"); snprintf(a[na++],1200,"main_stack=0x%llx,0x%llx,0x%llx,0x%llx",(unsigned long long)top,(unsigned long long)stk,(unsigned long long)top,(unsigned long long)stk);
  snprintf(a[na++],1200,"executable_file=0x1a01000006,0x1234"); snprintf(a[na++],1200,"dyld_file=0x1a01000006,0x1235"); snprintf(a[na++],1200,"executable_cdhash=0123456789abcdef0123456789abcdef01234567"); snprintf(a[na++],1200,"th_port=0x%x",t->port);
  if(arm) snprintf(a[na++],1200,"ptrauth_disabled=1");
  const char *E[]={"HOME=/var/root","CFPREFERENCES_AVOID_DAEMON=1","PATH=/usr/bin","TMPDIR=/tmp/","USER=root","__CF_USER_TEXT_ENCODING=0x0:0:0","LANG=en_US.UTF-8","TAHOE_LOADER=1",cwdenv,NULL};
  for(int i=0;i<na;i++) ap[i]=put(&sp,a[i],strlen(a[i])+1);
  for(ne=0;E[ne];ne++) ev[ne]=put(&sp,E[ne],strlen(E[ne])+1); if(arm){ const char *f="MallocScribble=1"; ev[ne++]=put(&sp,f,strlen(f)+1); } // MacinTalk reads some memory after giving it back: this makes what it finds there the same every time, and its sound the same as on Intel
  for(char **e=envp;*e;e++) if(!strncmp(*e,"GUEST_",6)&&ne<60){ ev[ne++]=put(&sp,*e+6,strlen(*e+6)+1); }
  for(int i=1;i<argc&&i<250;i++) av[i-1]=put(&sp,argv[i],strlen(argv[i])+1);
  sp&=~15ull; int ac=argc-1; int words=1+1+ac+1+ne+1+na+1; if(words&1) sp-=8; uint64_t z=0,n;
  put(&sp,&z,8); put(&sp,ap,na*8); put(&sp,&z,8); put(&sp,ev,ne*8); put(&sp,&z,8); put(&sp,av,ac*8); n=ac; put(&sp,&n,8); put(&sp,&mh,8);
  wr(UC_X86_REG_RSP,sp); wr(UC_X86_REG_RIP,entry); wr(UC_X86_REG_RBP,0); (void)dy;
run: if(native){ void mem_maths(void); mem_maths(); }
  { void mem_watch(void); mem_watch(); }
  while(!exiting){
    int i=runnable();
    if(i<0){ kern_wait(); continue; }
    switch_to(&ths[i]);
    if(cur->pending){ cur->pending=false; cpu_result(cur); }
    kern_poll(); yield_req=false;
    if(native){ do{ ncpu_run(); on_syscall(NULL,NULL); }while(!yield_req&&!exiting); continue; }
    uc_err e=uc_emu_start(uc,rr(UC_X86_REG_RIP),~0ull,0,0);
    if(exiting) break;
    if(e){ fprintf(stderr,"tahoe: stopped: %s\n",uc_strerror(e)); uint8_t *p=g2h(rr(UC_X86_REG_RIP)); if(p){ fprintf(stderr,"code:"); for(int k=0;k<16;k++) fprintf(stderr," %02x",p[k]); fputc('\n',stderr);} dump_guest(); return 121; }
  }
  if(verbose) fprintf(stderr,"tahoe: exit %d\n",exitcode);
  fflush(stdout); _exit(exitcode);
}
