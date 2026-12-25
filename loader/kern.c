// The small part of the macOS kernel that command-line programs use.
#include "kern.h"
#include "native.h"
#include <sys/time.h>
#include <time.h>
#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/mman.h>
#if defined(__aarch64__)&&!defined(__APPLE__)
#include <sys/auxv.h>
#endif
#endif
extern char exepath[]; typedef uint64_t u64; typedef uint32_t u32; typedef uint16_t u16; typedef uint8_t u8;
#define G(T,a) ((T*)g2h(a))
#define LOG(l,...) do{ if(verbose>=(l)) fprintf(stderr,__VA_ARGS__); }while(0)
enum { W_ULOCK=1,W_SEM,W_CV,W_KQ,W_SLEEP,W_PARK,W_MSG,W_MTX,W_JOIN,W_WL };
#define TASKPORT 0x103u
#define HOSTPORT 0x203u
static bool wdirty; static u64 actid=0x1000; static int kqfd=700; int thtid=0x1000; u32 thport=0x1003;
// ---------- waiting
static void block(Th *t,int wk,u64 key,u64 deadline){ t->state=BLOCK; t->wk=wk; t->key=key; t->deadline=deadline; cpu_yield(); }
static void wake(Th *t,int64_t ret,int err){ t->state=RUN; t->pending=true; t->call.ret=ret; t->call.ret2=0; t->call.err=err; }
static int wake_key(int wk,u64 key,int n,int64_t ret){ int c=0; for(int i=0;i<nths&&n>0;i++) if(ths[i].state==BLOCK&&ths[i].wk==wk&&ths[i].key==key){ wake(&ths[i],ret,0); c++; n--; } return c; }
// ---------- ports: semaphores and message queues
typedef struct Msg { struct Msg *next; u32 n; uint8_t d[]; } Msg;
typedef struct { u32 name; int type; int64_t count; Msg *q,**qt; u32 set; u64 ctx;  u64 fire; } Port; enum { P_SEM=1,P_RCV,P_SET,P_OTHER };
static Port ports[8192]; static int nports; static u32 nextport=0x20003;
static Port *pfind(u32 n){ for(int i=0;i<nports;i++) if(ports[i].name==n&&ports[i].type) return &ports[i]; return NULL; }
static Port *pnew(int type){ int i; for(i=0;i<nports;i++) if(!ports[i].type) break; if(i==8192) die("too many ports"); if(i==nports) nports++; ports[i]=(Port){nextport,type}; ports[i].qt=&ports[i].q; nextport+=0x100; return &ports[i]; }
static u32 trsize(u64 opt){ static const u8 T[16]={8,12,20,52,60,68,68,68}; u32 n=T[opt>>24&7]; return n; }
static u32 deliver(Port *s,u64 data,u64 opt){ // takes the first message of a port; returns its size with the trailer
  Msg *m=s->q; memcpy(g2h(data),m->d,m->n); u32 *h=G(u32,data); u32 b=h[0],rd=b>>8&0x1f,ds=b&0x1f,rp=h[3];
  h[0]=(b&0x80000000)|(rp?(rd==21||rd==18?18:17):0)|(ds==21||ds==18?18:17)<<8; h[1]=m->n; h[2]=rp; h[3]=s->name; h[4]=0;
  u32 ts=trsize(opt); u8 *tr=G(u8,data)+m->n; memset(tr,0,ts); *(u32*)(tr+4)=ts; if(ts>=52) *(u32*)(tr+20+20)=4242; if(ts>=52){ *(u32*)(tr+20)=~0u; *(u32*)(tr+20+28)=1; }
  LOG(2,"deliver to %x: bits %x size %x remote %x local %x id %x at %llx\n",s->name,h[0],h[1],h[2],h[3],h[5],(unsigned long long)data);
  u32 r=m->n+ts; s->q=m->next; if(!s->q) s->qt=&s->q; free(m); return r; }
static void transit(u8 *m){ // what the kernel does to rights and attached memory in a complex message
  if(!(*(u32*)m&0x80000000)) return; u32 n=*(u32*)(m+24); u8 *d=m+28; for(u32 i=0;i<n;i++){ int ty=d[11]; if(ty==0){ int x=d[10]; d[10]=x==19||x==20?17:x==21?18:x; d+=12; }
    else { u32 sz=*(u32*)(d+12)*(ty==2?4:1); u64 a=*(u64*)d; if(sz&&a){ u64 b=vm_alloc(0,sz+(a&gpm),0,3,0,false); if(!b) die("no memory for a message"); b+=a&gpm; memcpy(g2h(b),g2h(a),sz); if(d[8]) vm_free(a&~gpm,sz+(a&gpm)); *(u64*)d=b; } d+=16; } } }
static Port *pready(u32 name){ Port *p=pfind(name); if(!p) return NULL; if(p->type==P_SET){ for(int i=0;i<nports;i++) if(ports[i].type==P_RCV&&ports[i].set==name&&ports[i].q) return &ports[i]; return NULL; } return p->q?p:NULL; }
static u64 abstime(u64 ns){ return now_ns()+ns; }
static int64_t sem_wait(Th *t,u32 name,u64 dl){ Port *p=pfind(name); if(!p||p->type!=P_SEM) return 15; if(p->count>0){ p->count--; return 0; } if(dl&&dl<=now_ns()) return 49; block(t,W_SEM,name,dl); return 0; }
static int64_t sem_signal(u32 name,bool all){ Port *p=pfind(name); if(!p||p->type!=P_SEM) return 15; if(all){ wake_key(W_SEM,name,1000,0); return 0; } if(!wake_key(W_SEM,name,1,0)) p->count++; return 0; }
// ---------- files
char store[1024],guestdir[1024]; static char fdpath[1024][512]; static int fdfl[1024]; static struct { DIR *d; } dirs[1024];
static const char *temp(const char *g){ // the rest of the path if it is in one of the Mac's temporary folders
  static const char *T[]={"/tmp","/var/tmp","/var/folders"}; if(!strncmp(g,"/private/",9)) g+=8; for(int i=0;i<3;i++){ size_t n=strlen(T[i]); if(strncmp(g,T[i],n)||(g[n]&&g[n]!='/')) continue; g+=n; if(i==2) for(int k=0;k<3&&*g;k++){ const char *q=strchr(g+1,'/'); g=q?q:g+strlen(g); } return g; } return NULL; }
static const char *real(const char *g,char *b){ const char *t; // guest path -> host path. The guest sees only its own folder, plus /host for the caller's.
  if(!strcmp(g,"/host")) snprintf(b,1500,"/");
  else if(!strncmp(g,"/host/",6)) snprintf(b,1500,"/%s",g+6);
  else if(!strncmp(g,"/host-guest/",12)) snprintf(b,1500,"%s/%s",guestdir,g+12);
  else if(!strncmp(g,"/voices",7)&&(!g[7]||g[7]=='/')) snprintf(b,1500,"%s%s",store,g+7); // downloaded voices
  else if(!strncmp(g,"/var/root/",10)) snprintf(b,1500,"%s/home/%s",store,g+10); // the guest's own settings and caches
  else if(!strcmp(g,"/System/Library/Frameworks/CoreServices.framework/Frameworks/CarbonCore.framework")) snprintf(b,1500,"%s/System/Library",root); // only asked whether it is there (see case 50); an empty folder is easily lost when copying
  else if((t=temp(g))) snprintf(b,1500,"%s/home/tmp%s",store,t); // nothing is written into Apple's folder
  else if(!strcmp(g,"/dev/null")||!strcmp(g,"/dev/urandom")||!strcmp(g,"/dev/random")) snprintf(b,1500,"%s",g);
  else snprintf(b,1500,"%s%s%s",root,g[0]=='/'?"":"/",g);
  return b;
}
static int derr(int e){ // host errno -> macOS errno
#ifndef __APPLE__
  switch(e){ case EAGAIN:return 35; case ENOTSUP:return 45; case ENAMETOOLONG:return 63; case ENOTEMPTY:return 66; case ELOOP:return 62; case ENOSYS:return 78; case ETIMEDOUT:return 60; case EOVERFLOW:return 84; case EDEADLK:return 11; }
#endif
  return e; }
static bool preboot(const char *p){ return p&&!strncmp(p,"/System/Volumes/Preboot",23); } // a second disk, as on a real Mac
static void putstat(u64 g,struct stat *s){ uint8_t *b=g2h(g); memset(b,0,144); *(u32*)b=0x1000004; *(u16*)(b+4)=s->st_mode; *(u16*)(b+6)=s->st_nlink; *(u64*)(b+8)=s->st_ino; *(int*)(b+24)=0;
  for(int i=0;i<4;i++) *(u64*)(b+32+16*i)=(i==0?s->st_atime:s->st_mtime); *(int64_t*)(b+96)=s->st_size; *(int64_t*)(b+104)=s->st_blocks; *(int*)(b+112)=4096; }
#define RET(v) do{ c->ret=(int64_t)(v); c->err=0; return; }while(0)
#define ERR(e) do{ c->err=(e); return; }while(0)
#define HRET(v) do{ int64_t _v=(v); if(_v<0) ERR(derr(errno)); RET(_v); }while(0)
static void sys_open(Call *c,const char *p,int fl,int mode){
  char b[1500]; int h=fl&3; if(fl&0x200)h|=O_CREAT; if(fl&0x400)h|=O_TRUNC; if(fl&0x800)h|=O_EXCL; if(fl&8)h|=O_APPEND; if(fl&0x100000)h|=O_DIRECTORY;
  int fd=open(real(p,b),h|O_CLOEXEC,mode); LOG(1,"open %s = %d%s\n",p,fd,fd<0?" MISSING":""); if(fd<0) ERR(derr(errno));
  if(fd<1024){ snprintf(fdpath[fd],512,"%s",p); fdfl[fd]=h&~(O_CREAT|O_TRUNC|O_EXCL); if(dirs[fd].d) dirs[fd].d=NULL; } RET(fd);
}
static void sys_stat(Call *c,const char *p,u64 out,bool l){ char b[1500]; struct stat s; int r=l?lstat(real(p,b),&s):stat(real(p,b),&s); LOG(1,"stat %s = %d\n",p,r); if(r) ERR(derr(errno)); putstat(out,&s); if(preboot(p)) *G(u32,out)=0x1000006; RET(0); }
static const char *atpath(int dfd,const char *p,char *b){ if(p[0]=='/'||dfd<0||dfd>=1024) return p; snprintf(b,1500,"%s/%s",fdpath[dfd],p); return b; }
static struct Sh { u64 a,n; int fd; int64_t off; } shm[32]; // files mapped for writing by their own mapping: written back when synchronised or unmapped
static void shared_add(u64 a,u64 n,int fd,int64_t off){ for(int i=0;i<32;i++) if(!shm[i].n){ shm[i]=(struct Sh){a,n,dup(fd),off}; return; } die("too many shared files"); }
static void shared_flush(u64 a,u64 n,bool drop){ for(int i=0;i<32;i++){ struct Sh *s=&shm[i]; if(!s->n||s->a>=a+n||s->a+s->n<=a) continue; struct stat st; int64_t z=s->n; if(!fstat(s->fd,&st)&&st.st_size-s->off<z) z=st.st_size-s->off; for(int64_t d=0;d<z;){ ssize_t k=pwrite(s->fd,(uint8_t*)g2h(s->a)+d,z-d>1<<20?1<<20:z-d,s->off+d); if(k<=0) break; d+=k; } if(drop){ close(s->fd); s->n=0; } } }
static int samepath(int from,int to){ if(from>=0&&from<1024&&to>=0&&to<1024&&from!=to){ memcpy(fdpath[to],fdpath[from],512); fdfl[to]=fdfl[from]; } return to; }
static void sys_mmap(Call *c){
  u64 a=c->a[0],n=c->a[1]; int prot=c->a[2],fl=c->a[3],fd=(int)c->a[4]; int64_t off=c->a[5]; if(!n) ERR(22);
  bool fixed=fl&0x10; u64 r;
  if(!fixed&&!(fl&0x1000)&&!(prot&4)&&!((fl&1)&&(prot&2))&&n>=0x40000){ struct stat st; if(!fstat(fd,&st)&&off<st.st_size&&(r=vm_file(fd,fd>=0&&fd<1024?fdpath[fd]:"",off,n,st.st_size,prot)))RET(r); } // big files are read piece by piece, as they are used
  if(fixed){ vm_free(a,n); r=vm_alloc(a,n,0,prot,0,true); } else r=vm_alloc(a,n,0,prot,(fl&0x1000)&&fd>0?fd>>24:0,false);
  if(!r) ERR(12);
  if(!(fl&0x1000)&&(fl&1)&&(prot&2)) shared_add(r,n,fd,off);
  if(!(fl&0x1000)){ uint8_t *h=g2h(r); u64 d=0; while(d<n){ ssize_t k=pread(fd,h+d,n-d,off+d); if(k<=0) break; d+=k; } }
  if(native&&(prot&4)&&!(fl&0x1000)) ncpu_scan(r,n);
  RET(r);
}
static void sys_getdirentries(Call *c){ int fd=c->a[0]; if(fd<0||fd>=1024) ERR(9); uint8_t *o=g2h(c->a[1]); u64 cap=c->a[2],n=0; if(!dirs[fd].d) dirs[fd].d=fdopendir(dup(fd)); if(!dirs[fd].d) ERR(20);
  for(;;){ long pos=telldir(dirs[fd].d); struct dirent *e=readdir(dirs[fd].d); if(!e) break; u32 l=strlen(e->d_name),rl=(21+l+1+7)&~7; if(n+rl>cap){ seekdir(dirs[fd].d,pos); break; }
    memset(o+n,0,rl); *(u64*)(o+n)=e->d_ino; *(u64*)(o+n+8)=pos; *(u16*)(o+n+16)=rl; *(u16*)(o+n+18)=l; o[n+20]=e->d_type; memcpy(o+n+21,e->d_name,l); n+=rl; }
  if(c->a[3]) *G(u64,c->a[3])=0; if(!n){ rewinddir(dirs[fd].d); static bool ended[1024]; (void)ended; } RET(n); }
#include "attr.h"
// ---------- sysctl
static int sysctl_put(Call *c,u64 oldp,u64 oldl,const void *v,size_t n){ if(oldl){ u64 *l=G(u64,oldl); if(oldp){ if(*l<n) { *l=n; return 12; } memcpy(g2h(oldp),v,n); } *l=n; } return 0; }
static int sysctl_name(Call *c,const char *n,u64 op,u64 ol){
  if(arm){ static const struct { const char *n; int sz; u64 v; } A[]={{"hw.pagesize",8,16384},{"hw.pagesize32",4,16384},{"hw.cachelinesize",8,128},{"hw.cputype",4,0x100000c},{"hw.cpusubtype",4,2},{"hw.cpufamily",4,0x1b588bb3},{"hw.optional.arm64",4,1},{"hw.optional.neon",4,1},{"hw.optional.AdvSIMD",4,1},{"hw.optional.armv8_1_atomics",4,1},{"hw.optional.arm.FEAT_LSE",4,1},{"hw.optional.x86_64",4,0},{"hw.optional.sse4_2",4,0},{"hw.optional.supplementalsse3",4,0},{"hw.optional.arm.caps",8,0}};
    for(unsigned i=0;i<sizeof A/sizeof*A;i++) if(!strcmp(n,A[i].n)){ u64 *l=ol?G(u64,ol):NULL; int sz=A[i].sz; if(op&&l&&*l==8) sz=8; if(op&&l&&*l==4) sz=4; return sysctl_put(c,op,ol,&A[i].v,sz); }
    if(!strcmp(n,"hw.tbfrequency")){ u32 a,b; arm_timebase(&a,&b); u64 v=1000000000ull*b/a; return sysctl_put(c,op,ol,&v,8); }
    static const char *B[][2]={{"kern.version","Darwin Kernel Version 25.6.0: root:xnu/RELEASE_ARM64_T8103"},{"kern.osversion","25G450"},{"kern.osproductversion","26.7.5"},{"kern.osproductversioncompat","26.7.5"},{"hw.model","MacBookAir10,1"},{"hw.machine","arm64"},{"hw.target","J313AP"},{"hw.product","MacBookAir10,1"},{"machdep.cpu.brand_string","Apple M1"}}; for(unsigned i=0;i<sizeof B/sizeof*B;i++) if(!strcmp(n,B[i][0])) return sysctl_put(c,op,ol,B[i][1],strlen(B[i][1])+1); }
  static const struct { const char *n; int sz; u64 v; } T[]={ {"hw.ncpu",4,4},{"hw.activecpu",4,4},{"hw.logicalcpu",4,4},{"hw.logicalcpu_max",4,4},{"hw.physicalcpu",4,4},{"hw.physicalcpu_max",4,4},{"hw.memsize",8,8ull<<30},{"hw.pagesize",8,4096},{"hw.pagesize32",4,4096},{"hw.cachelinesize",8,64},{"hw.l1dcachesize",8,32768},{"hw.l1icachesize",8,32768},{"hw.l2cachesize",8,262144},{"hw.l3cachesize",8,8388608},{"hw.cputype",4,7},{"hw.cpusubtype",4,8},{"hw.cpu64bit_capable",4,1},{"hw.packages",4,1},{"hw.cpufamily",4,0x37fc219f},{"hw.nperflevels",4,1},{"hw.tbfrequency",8,1000000000},{"hw.optional.x86_64",4,1},{"hw.optional.sse4_2",4,1},{"hw.optional.supplementalsse3",4,1},{"hw.optional.floatingpoint",4,1},{"hw.optional.avx1_0",4,0},{"hw.optional.avx2_0",4,0},{"hw.optional.fma",4,0},{"hw.optional.f16c",4,0},{"hw.optional.avx512f",4,0},{"kern.osreleasedate",4,0},{"kern.maxfilesperproc",4,10240},{"kern.argmax",4,1048576},{"kern.secure_kernel",4,1},{"kern.hv_vmm_present",4,1},{"kern.osvariant_status",8,0x70010000f388828aull},{"kern.ngroups",4,16},{"kern.wq_max_threads",4,64},{"machdep.cpu.vendor_dummy",4,0},{"vm.shared_region_pivot",8,0},{"kern.maxproc",4,2000},{"sysctl.proc_translated",4,0},{"machdep.cpu.core_count",4,4},{"machdep.cpu.thread_count",4,4},{"kern.apfsprebootuuid_dummy",4,0},{"vm.malloc_ranges",8,0},{"security.mac.lockdown_mode_state",4,0},{"hw.physmem",4,0x7fffffff},{"hw.perflevel0.physicalcpu",4,4},{"hw.perflevel0.logicalcpu",4,4},{"hw.perflevel0.l2cachesize",4,262144},{"hw.perflevel0.cpusperl2",4,1},{"kern.willshutdown",4,0},{"kern.safeboot",4,0} };
  for(unsigned i=0;i<sizeof T/sizeof*T;i++) if(!strcmp(n,T[i].n)){ LOG(2,"sysctl %s\n",n); u64 *l=ol?G(u64,ol):NULL; int sz=T[i].sz; if(op&&l&&*l==8) sz=8; if(op&&l&&*l==4) sz=4; return sysctl_put(c,op,ol,&T[i].v,sz); }
  static const struct { const char *n,*v; } S[]={{"kern.osversion","25G342"},{"kern.osproductversion","26.7.3"},{"kern.osproductversioncompat","26.7.3"},{"kern.osrelease","25.6.0"},{"kern.ostype","Darwin"},{"kern.version","Darwin Kernel Version 25.6.0: root:xnu/RELEASE_X86_64"},{"kern.hostname","tahoe"},{"hw.model","iMac20,1"},{"hw.machine","x86_64"},{"hw.target","Mac-CFF7D910A743CAAF"},{"hw.product","iMac20,1"},{"machdep.cpu.vendor","GenuineIntel"},{"machdep.cpu.brand_string","Intel(R) Core(TM) i5"},{"kern.bootargs",""},{"kern.uuid","00000000-0000-0000-0000-000000000001"},{"kern.bootsessionuuid","00000000-0000-0000-0000-000000000002"},{"kern.osreleasetype","User"}};
  for(unsigned i=0;i<sizeof S/sizeof*S;i++) if(!strcmp(n,S[i].n)){ LOG(2,"sysctl %s\n",n); return sysctl_put(c,op,ol,S[i].v,strlen(S[i].v)+1); }
  if(!strcmp(n,"kern.boottime")){ u64 v[2]={1766500000,0}; return sysctl_put(c,op,ol,v,16); }
  LOG(1,"sysctl %s UNKNOWN\n",n); return 2; }
static char mibname[256][64]; static int nmib;
static int sysctl_mib(Call *c,int *m,int n,u64 op,u64 ol){
  if(n==2&&m[0]==0&&m[1]==3){ char k[64]={0}; u64 l=c->a[5]; memcpy(k,g2h(c->a[4]),l<63?l:63); int i; for(i=0;i<nmib;i++) if(!strcmp(mibname[i],k)) break; if(i==nmib){ if(nmib==256) return 12; strcpy(mibname[nmib++],k); } int v[2]={9999,i}; LOG(2,"sysctl id for %s\n",k); return sysctl_put(c,op,ol,v,8); }
  if(n==2&&m[0]==9999&&m[1]<nmib) return sysctl_name(c,mibname[m[1]],op,ol);
 const char *s=NULL; if(n==2&&m[0]==1){ static const struct{int i;const char*s;}K[]={{1,"kern.ostype"},{2,"kern.osrelease"},{4,"kern.version"},{8,"kern.argmax"},{10,"kern.hostname"},{65,"kern.osversion"},{59,"kern.secure_kernel"},{21,"kern.boottime"},{38,"kern.bootargs"},{0,0}}; for(int i=0;K[i].s;i++) if(K[i].i==m[1]) s=K[i].s; }
  if(n==2&&m[0]==6){ static const struct{int i;const char*s;}K[]={{1,"hw.machine"},{2,"hw.model"},{3,"hw.ncpu"},{5,"hw.physmem"},{7,"hw.pagesize32"},{24,"hw.memsize"},{25,"hw.activecpu"},{16,"hw.cachelinesize"},{0,0}}; for(int i=0;K[i].s;i++) if(K[i].i==m[1]) s=K[i].s; }
  if(s) return sysctl_name(c,s,op,ol); LOG(1,"sysctl mib %d.%d.%d UNKNOWN\n",m[0],n>1?m[1]:-1,n>2?m[2]:-1); return 2; }
// ---------- kqueues, the thread pool and workloops
typedef struct { u64 ident; int16_t filter; u16 flags; int32_t qos; u64 udata; u32 fflags,xflags; int64_t data; u64 ext[4]; } Kev;
typedef struct Kn { struct Kn *next; Kev k; bool active; u64 fire,interval; int64_t count; bool enabled; } Kn;
typedef struct Kq { struct Kq *next; int fd; u64 id; int kind; Kn *l; Th *servicer; bool bound; } Kq; enum { KQ_FD,KQ_WQ,KQ_WL };
static Kq *kqs; static Kq *kq_get(int kind,u64 id,bool mk){ for(Kq *q=kqs;q;q=q->next) if(q->kind==kind&&q->id==id) return q; if(!mk) return NULL; Kq *q=calloc(1,sizeof*q); q->kind=kind;q->id=id;q->next=kqs;kqs=q;return q; }
static u64 tsd_start,wq_start; static int pthsize,tsdoff; static int wq_requests[32]; static int nreq; static u64 dispq_off;
#define EV_ADD 1
#define EV_DELETE 2
#define EV_ENABLE 4
#define EV_DISABLE 8
#define EV_ONESHOT 0x10
#define EV_CLEAR 0x20
#define EV_RECEIPT 0x40
#define EV_DISPATCH 0x80
#define EV_ERROR 0x4000
#define FT_MACHPORT (-8)
#define FT_TIMER (-7)
#define FT_USER (-10)
#define FT_READ (-1)
#define FT_WORKLOOP (-17)
static void timer_set(Kn *n){ u32 f=n->k.fflags; u64 v=n->k.data<0?0:n->k.data; u64 mul=(f&1)?1000000000ull:(f&2)?1000:(f&4)?1:(f&0x100)?1:1000000; v*=mul;
  if(f&8){ if(f&0x100) n->fire=arm_ns(v); else { struct timespec t; clock_gettime(CLOCK_REALTIME,&t); int64_t d=(int64_t)v-(t.tv_sec*1000000000ll+t.tv_nsec); n->fire=now_ns()+(d>0?d:0); } n->interval=0; } else { if(f&0x100) v=arm_ns(v); n->fire=now_ns()+v; n->interval=(n->k.flags&EV_ONESHOT)?0:v; } if(!n->fire) n->fire=1; n->active=false; n->count=0; }
static bool port_ready(u32 name){ Port *p=pfind(name); if(!p) return false; if(p->type==P_SET){ for(int i=0;i<nports;i++) if(ports[i].type==P_RCV&&ports[i].set==name&&ports[i].q) return true; return false; } return p->q!=NULL; }
static bool kn_ready(Kn *n){ if(!n->enabled) return false; if(n->k.filter==FT_TIMER){ if(n->fire&&now_ns()>=n->fire){ n->count++; if(n->interval){ while(n->fire+n->interval<=now_ns()){ n->fire+=n->interval; n->count++; } n->fire+=n->interval; } else n->fire=0; n->active=true; } } if(n->k.filter==FT_MACHPORT) return port_ready(n->k.ident); return n->active; }
static int kq_change(Kq *q,Kev *k,Th *t){ // returns an error number
  LOG(2,"  kev kq%d/%llx id %llx filt %d flags %x ff %x data %llx qos %x ext %llx %llx %llx\n",q->kind,(unsigned long long)q->id,(unsigned long long)k->ident,k->filter,k->flags,k->fflags,(unsigned long long)k->data,k->qos,(unsigned long long)k->ext[0],(unsigned long long)k->ext[1],(unsigned long long)k->ext[2]);
  Kn **pp=&q->l,*n; for(;(n=*pp);pp=&n->next) if(n->k.ident==k->ident&&n->k.filter==k->filter&&(k->filter!=FT_WORKLOOP||n->k.udata==k->udata||!(k->fflags&4))) break;
  if(k->filter==FT_WORKLOOP){
    if(k->ext[2]&&k->ext[1]){ // compare the lane's state word before acting (EV_EXTIDX_WL_ADDR/MASK/VALUE)
      u64 *ad=G(u64,k->ext[1]); u64 mask=k->ext[2],val=k->ext[3]; if(ad&&((*ad^val)&mask)){ k->ext[3]=*ad; if(!(k->fflags&0x40000000)) return (k->fflags&0x100)?0:70; } } }
  if(k->flags&EV_DELETE){ if(!n) return k->filter==FT_WORKLOOP&&(k->flags&EV_ADD)?0:2; if(k->filter==FT_WORKLOOP&&q->servicer==t) q->servicer=t; *pp=n->next; free(n); return 0; }
  if(!n){ if(!(k->flags&EV_ADD)) return 2; n=calloc(1,sizeof*n); n->next=q->l; q->l=n; n->k=*k; n->enabled=!(k->flags&EV_DISABLE); if(k->filter==FT_TIMER) timer_set(n); if(k->filter==FT_WORKLOOP&&(k->fflags&1)) n->active=true; }
  else { u32 ff=k->fflags; if(k->filter==FT_USER){ if(ff&0x01000000) n->active=true; n->k.udata=k->udata?k->udata:n->k.udata; }
    else { if(k->flags&EV_ADD||k->filter==FT_TIMER||k->filter==FT_WORKLOOP){ u64 u=n->k.udata; n->k=*k; if(!k->udata) n->k.udata=u; if(k->filter==FT_TIMER&&(k->flags&EV_ADD)) timer_set(n); if(k->filter==FT_WORKLOOP) n->active=ff&1; } }
    if(k->flags&EV_ENABLE) n->enabled=true; if(k->flags&EV_DISABLE) n->enabled=false; }
  if(k->filter==FT_USER&&(k->fflags&0x01000000)) n->active=true;
  wdirty=true; return 0; }
// a thread that waits for a queue owned by another (SYNC_WAIT, 4) sleeps until the owner hands it over (SYNC_WAKE, 8)
static struct { u64 wl,ident; } early[64]; static int nearly;
static int wl_sync(Kq *q,Kev *k,Th *t,bool *wait){
  if(k->fflags&8){ for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_WL&&ths[i].key==k->ident&&ths[i].key2==q->id){ wake(&ths[i],0,0); wdirty=true; return 0; }
    int i; for(i=0;i<nearly;i++) if(early[i].wl==q->id&&early[i].ident==k->ident) break; if(k->flags&EV_DELETE){ if(i<nearly) early[i]=early[--nearly]; return 0; }
    if(i==nearly&&nearly<64){ early[i].wl=q->id; early[i].ident=k->ident; nearly++; } return 0; }
  if(k->flags&EV_DELETE) return 0;
  if(k->ext[2]&&k->ext[1]){ u64 *ad=G(u64,k->ext[1]); if(ad&&((*ad^k->ext[3])&k->ext[2])){ k->ext[3]=*ad; return (k->fflags&0x100)?0:70; } }
  for(int i=0;i<nearly;i++) if(early[i].wl==q->id&&early[i].ident==k->ident){ early[i]=early[--nearly]; return 0; }
  t->key2=q->id; *wait=true; t->key=k->ident; return 0; }
static int kq_collect(Kq *q,Kev *o,int max,u64 buf,u64 *avail){ int c=0; Kn **pp=&q->l; while(*pp&&c<max){ Kn *n=*pp; if(!kn_ready(n)){ pp=&n->next; continue; } Kev e=n->k; e.flags&=~(EV_ADD|EV_ENABLE|EV_DISABLE|EV_RECEIPT|0x200); if(n->k.filter==FT_TIMER) e.data=n->count,n->count=0; if(n->k.filter==FT_MACHPORT){ Port *p=pready(n->k.ident); e.data=p->name; if(n->k.fflags&2){ u64 z=(p->q->n+trsize(n->k.fflags)+15)&~15ull; e.fflags=0; e.ext[0]=e.ext[1]=0;
        if(buf&&avail&&*avail>=z&&c<8){ *avail-=z; e.ext[0]=buf+*avail; e.ext[1]=deliver(p,e.ext[0],n->k.fflags); } else { e.fflags=0x10004004; e.ext[1]=p->q->n; } } } o[c++]=e;
    if(n->k.flags&EV_ONESHOT){ *pp=n->next; free(n); continue; } if(n->k.flags&EV_DISPATCH) n->enabled=false; if(n->k.filter!=FT_MACHPORT&&(n->k.filter!=FT_WORKLOOP)) if(n->k.flags&(EV_CLEAR|EV_DISPATCH)||n->k.filter==FT_TIMER) n->active=false; if(n->k.filter==FT_WORKLOOP) n->active=false; pp=&n->next; } return c; }
static bool kq_ready(Kq *q){ for(Kn *n=q->l;n;n=n->next) if(kn_ready(n)) return true; return false; }
static u64 qos_flags(int qos){ return qos>0?(1ull<<(qos-1))<<8:0; }
#define WQ_STACK (512<<10)
static Th *wq_thread(void){ // make or reuse a pool thread, parked
  for(int i=0;i<nths;i++) if(ths[i].isw&&ths[i].state==BLOCK&&ths[i].wk==W_PARK) return &ths[i];
  int n=0; for(int i=0;i<nths;i++) if(ths[i].isw&&ths[i].state!=DEAD) n++; if(n>=64) return NULL;
  Th *t=thread_new(); t->isw=true; u64 gp=gpm+1,sz=gp+WQ_STACK+PG(pthsize); u64 a=vm_alloc(0,sz,gpm,3,30,false); if(!a) die("no room for a thread"); t->wstack=a; t->self=a+gp+WQ_STACK; t->state=BLOCK; t->wk=W_PARK; t->deadline=0; return t; }
static void wq_launch(Th *t,u64 qos,bool over,Kev *ev,int nev,u64 id,bool wl){
  bool fresh=!t->started; u64 sp=t->self&~63ull,kl=0,flags=qos|0x4000|0x00200000|(over?0x00010000:0); // priority is a service class, thread base already set
  if(ev){ sp-=sizeof(Kev)*16; memcpy(g2h(sp),ev,sizeof(Kev)*nev); kl=sp; sp-=8; *G(u64,sp)=id; flags|=0x00080000; if(wl) flags|=0x00400000; }
  sp=(sp-16384)&~63ull; // the kernel leaves room for returned event data
  if(!fresh) flags|=0x00020000;
  t->gs=t->self+tsdoff; u64 r[8]={wq_start,sp,t->self,t->port,t->wstack+gpm+1,kl,flags,(u64)nev};
  memcpy(t->start,r,sizeof r); t->started=false; t->state=RUN; t->pending=false; LOG(2,"wq thread %d flags %llx nev %d\n",t->tid,(unsigned long long)flags,nev); }
static void mk_timers(u64 now){ for(int i=0;i<nports;i++){ Port *p=&ports[i]; if(p->type!=P_RCV||!p->fire||now<p->fire) continue; p->fire=0; if(p->q) continue; // the timer's message
    Msg *m=calloc(1,sizeof*m+48); m->n=48; u32 *h=(u32*)m->d; h[0]=0x1300; h[1]=48; h[3]=p->name; *p->qt=m; p->qt=&m->next; } }
void kern_poll(void){ // hand ready events and queued work to pool threads
  static u64 last; u64 now=now_ns();
  if(!wdirty&&now-last<200000) return; last=now; wdirty=false; mk_timers(now);
  for(int i=0;i<nths;i++){ Th *t=&ths[i]; if(t->state!=BLOCK) continue; if(t->wk==W_KQ){ Kq *q=t->kq; if(kq_ready(q)){ t->state=RUN; t->pending=true; t->call.retry=true; t->call.err=0; kcall(t); } }
    else if(t->wk==W_MSG&&port_ready(t->key)){ t->state=RUN; t->pending=true; t->call.retry=true; kcall(t); }
    if(t->state==BLOCK&&t->deadline&&now>=t->deadline){ switch(t->wk){ case W_ULOCK: wake(t,0,60); if(t->call.a[0]&0x1000000){ t->call.err=0; t->call.ret=-60; } break; case W_SEM: wake(t,49,t->call.cls==2?60:0); break; case W_CV: wake(t,0,60|0x100); t->call.err=60; break; case W_KQ: wake(t,0,0); break; case W_MSG: wake(t,0x10004003,0); break; default: wake(t,0,t->wk==W_SLEEP&&t->call.nr==334&&t->call.cls==2?60:0); } } }
  for(Kq *q=kqs;q;q=q->next){ if(q->kind==KQ_FD||q->servicer) continue; if(!kq_ready(q)) continue; Th *t=wq_thread(); if(!t) return; Kev ev[16]; int qos=0; for(Kn *n=q->l;n;n=n->next) if(n->active||n->k.filter==FT_MACHPORT){ int z=n->k.qos; for(int b=13;b>=8;b--) if(z>>b&1){ if(b-7>qos) qos=b-7; break; } } u64 top=(t->self&~63ull)-sizeof(Kev)*16-8,lo=(top-16384)&~63ull,av=16384-128; int c=kq_collect(q,ev,16,lo,&av); if(!c) continue; q->servicer=t; t->kq=q; if(!qos) qos=4; t->wqos=qos; wq_launch(t,qos,false,ev,c,q->id,q->kind==KQ_WL); }
  for(int o=1;o>=0;o--) for(int b=6;b>=1;b--) while(wq_requests[b+8*o]>0){ Th *t=wq_thread(); if(!t) return; int busy=0; for(int i=0;i<nths;i++) if(ths[i].isw&&ths[i].state==RUN) busy++; if(busy>=4&&!o) return; wq_requests[b+8*o]--; t->kq=NULL; t->wqos=b; wq_launch(t,b,o,NULL,0,0,false); }
}
void kern_wait(void){ // nothing can run: sleep until the next deadline
  u64 now=now_ns(),dl=~0ull; wdirty=true; bool any=false;
  for(int i=0;i<nths;i++) if(ths[i].state==BLOCK){ if(!(ths[i].isw&&ths[i].wk==W_PARK)) any=true; if(ths[i].deadline&&ths[i].deadline<dl) dl=ths[i].deadline; }
  for(int i=0;i<nports;i++) if(ports[i].type==P_RCV&&ports[i].fire&&ports[i].fire<dl) dl=ports[i].fire;
  for(Kq *q=kqs;q;q=q->next) for(Kn *n=q->l;n;n=n->next) if(n->k.filter==FT_TIMER&&n->enabled&&n->fire&&n->fire<dl) dl=n->fire;
  for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_KQ){ for(Kn *n=((Kq*)ths[i].kq)->l;n;n=n->next) if(n->k.filter==FT_READ){ struct pollfd p={(int)n->k.ident,POLLIN}; if(poll(&p,1,0)>0) n->active=true; if(dl>now+2000000) dl=now+2000000; } }
  if(dl==~0ull){ kern_poll(); for(int i=0;i<nths;i++) if(ths[i].state==RUN) return; fprintf(stderr,"tahoe: every thread is waiting and nothing can wake them\n"); for(int i=0;i<nths;i++) if(ths[i].state==BLOCK) fprintf(stderr,"  thread %d wait %d key %llx call %d/%d\n",ths[i].tid,ths[i].wk,(unsigned long long)ths[i].key,ths[i].call.cls,ths[i].call.nr); extern void dump_threads(void); dump_threads(); exit(122); }
  if(dl>now){ u64 d=dl-now; if(d>50000000) d=50000000; nap(d); }
  (void)any; kern_poll();
}
static void sys_kevent(Th *t,Call *c,Kq *q,u64 cl,int nc,u64 el,int ne,int esz,u64 flags,bool immediate,u64 dl){ // esz 72 qos, 48 kevent64, 32 kevent
  int no=0; uint8_t *o=el?g2h(el):NULL; if(q->kind!=KQ_FD&&0) return;
  #define OUT(e) do{ uint8_t *p=o+no++*esz; if(esz==72) memcpy(p,&(e),72); else { *(u64*)p=(e).ident; *(int16_t*)(p+8)=(e).filter; *(u16*)(p+10)=(e).flags; *(u32*)(p+12)=(e).fflags; *(int64_t*)(p+16)=(e).data; *(u64*)(p+24)=(e).udata; if(esz==48){ *(u64*)(p+32)=(e).ext[0]; *(u64*)(p+40)=(e).ext[1]; } } }while(0)
  bool wait=false; if(!c->retry) for(int i=0;i<nc;i++){ Kev k={0}; uint8_t *p=G(uint8_t,cl)+i*esz; if(esz==72) memcpy(&k,p,72); else { k.ident=*(u64*)p; k.filter=*(int16_t*)(p+8); k.flags=*(u16*)(p+10); k.fflags=*(u32*)(p+12); k.data=*(int64_t*)(p+16); k.udata=*(u64*)(p+24); if(esz==48){ k.ext[0]=*(u64*)(p+32); k.ext[1]=*(u64*)(p+40);} }
    int e=k.filter==FT_WORKLOOP&&(k.fflags&12)?wl_sync(q,&k,t,&wait):kq_change(q,&k,t); if((e||(k.flags&EV_RECEIPT))&&no<ne){ k.flags|=EV_ERROR; k.data=e; OUT(k); } else if(e&&!ne) ERR(e); }
  if(wait&&!no){ block(t,W_WL,t->key,0); return; }
  if(no||(flags&2)||ne==0) RET(no); // KEVENT_FLAG_ERROR_EVENTS: only errors
  Kev ev[16]; bool dq=c->cls==2&&(c->nr==374||c->nr==375); u64 *av=dq&&c->a[5]&&c->a[6]?G(u64,c->a[6]):NULL; int n=kq_collect(q,ev,ne<16?ne:16,dq?c->a[5]:0,av); for(int i=0;i<n;i++) OUT(ev[i]); if(n||immediate||(flags&1)||q->kind!=KQ_FD) RET(n);
  t->kq=q; block(t,W_KQ,0,dl); }
static void wq_park(Th *t){ t->call.noret=true; if(t->kq){ Kq *q=t->kq; if(q->servicer==t) q->servicer=NULL; t->kq=NULL; } wdirty=true; block(t,W_PARK,0,0); }
static void sys_workq(Th *t,Call *c){ int op=c->a[0]; u64 it=c->a[1]; int n=(int)c->a[2],pr=(int)c->a[3];
  switch(op){
    case 0x400: dispq_off=0; RET(0);
    case 0x20: { int b=0; for(int i=13;i>=8;i--) if(pr>>i&1){ b=i-7; break; } if(!b) b=4; if(b>6) b=6; wq_requests[b+((u32)pr>>31)*8]+=n; wdirty=true; RET(0); }
    case 4: wq_park(t); return;
    case 0x40: case 0x100: { Kq *q=t->kq; if(it&&n>0){ q=q?q:kq_get(KQ_WQ,0,true); Kev *k=G(Kev,it); int no=0; for(int i=0;i<n;i++){ Kev e=k[i]; bool w=false; int r=e.filter==FT_WORKLOOP&&(e.fflags&12)?wl_sync(q,&e,t,&w):kq_change(q,&e,t); if(r){ e.flags|=EV_ERROR; e.data=r; k[no++]=e; } } if(no){ Kev ev[16]; if(no>16) no=16; memcpy(ev,k,no*sizeof(Kev)); c->noret=true; int nr=c->nr; wq_launch(t,t->wqos?t->wqos:4,false,ev,no,q->id,q->kind==KQ_WL); t->relaunch=true; cpu_yield(); return; } } // changes that failed go back to the thread, which starts over with them
      // more events for the same queue: deliver without parking
      wq_park(t); return; }
    case 0x200: RET(0); case 0x80: RET(0); case 0x10: RET(0); }
  LOG(1,"workq op %x\n",op); RET(0); }
// ---------- mach messages to the kernel's own ports
typedef struct { u32 bits,size,remote,local,voucher; int id; } Hdr;
static u32 bootport; u32 mig_reply(Th *t,Hdr *h,uint8_t *o); 
static u32 simple(uint8_t *o,int kr){ *(u32*)(o+32)=kr; return 36; }
u32 mig_reply(Th *t,Hdr *h,uint8_t *o){ // fills a reply after its header; returns its size
  uint8_t *b=(uint8_t*)h; memset(o,0,64); o[24]=0; o[25]=0; o[26]=0; o[27]=0; o[28]=1; // NDR
  LOG(2,"mig id %d port %x\n",h->id,h->remote);
  switch(h->id){
    case 200: { u32 f=*(u32*)(b+32); LOG(2," host_info %u\n",f); u32 cnt=0,*d=(u32*)(o+40); if(f==1){ cnt=12; memset(d,0,48); d[0]=4;d[1]=4;d[2]=0x7fffffff;d[3]=arm?0x100000c:7;d[4]=arm?2:8;d[5]=0;d[6]=4;d[7]=4;d[8]=4;d[9]=4; *(u64*)&d[10]=8ull<<30; } else if(f==5){ cnt=8; memset(d,0,32); d[0]=0; } *(u32*)(o+36)=cnt; *(u32*)(o+32)=cnt?0:4; return cnt?40+cnt*4:36; }
    case 202: *(u32*)(o+36)=gpm+1; simple(o,0); return 40; // page size
    case 206: case 412: case 3409: case 3418: case 3616+20000: { u32 name=0; if(h->id==3418) { Port *p=pnew(P_SEM); p->count=*(int*)(b+36); name=p->name; } else if(h->id==3409){ int w=*(int*)(b+32); name=w==4?bootport:w==1?TASKPORT:0; LOG(2," special port %d\n",w); } else name=pnew(P_OTHER)->name; h->bits=0; *(u32*)(o+24)=1; *(u32*)(o+28)=name; *(u32*)(o+32)=0; *(u32*)(o+36)=17u<<16; return 40|0x80000000; }
    case 3405: { u32 f=*(u32*)(b+32),want=*(u32*)(b+36),*d=(u32*)(o+40),cnt=0; LOG(2," task_info %u count %u\n",f,want); memset(d,0,400);
      if(f==17){ cnt=5; } else if(f==20||f==18){ cnt=12; *(u64*)&d[1]=100<<20; *(u64*)&d[3]=50<<20; } else if(f==22){ cnt=want>87?87:want; *(u64*)&d[0]=1ull<<32; d[2]=100; d[3]=4096; } else if(f==15){ cnt=8; d[0]=~0u; d[5]=4242; d[7]=1; } else if(f==13){ cnt=2; } else if(f==1){ cnt=want>8?8:want; } else if(f==5){ cnt=want>10?10:want; }
      *(u32*)(o+36)=cnt; *(u32*)(o+32)=cnt?0:4; return cnt?40+cnt*4:36; }
    case 3419: return simple(o,0);
    case 3404: { *(u32*)(o+24)=1; *(u64*)(o+28)=0; *(u32*)(o+36)=0; *(u32*)(o+40)=17u<<16|2u<<24; *(u32*)(o+44)=0; *(u32*)(o+48)=0; return 52|0x80000000; }
    case 3612: { u32 f=*(u32*)(b+32),*d=(u32*)(o+40),cnt=0; memset(d,0,200); if(f==4){ cnt=6; *(u64*)d=t->tid; *(u64*)(d+2)=t->gs; } else if(f==3) cnt=10; else if(f==5) cnt=28; *(u32*)(o+36)=cnt; *(u32*)(o+32)=cnt?0:4; return cnt?40+cnt*4:36; }
    case 3408: case 3410: case 3617: case 3618: case 3635: case 3403+100000: return simple(o,0);
    case 4800: case 3801: { u64 a=*(u64*)(b+32),n=*(u64*)(b+40); u32 fl=*(u32*)(b+48); if(!(fl&1)){ if(fl&0x4000) vm_free(a,n); a=vm_alloc(a&~gpm,n,0,3,fl>>24,true); } else a=vm_alloc(0,n,0,3,fl>>24,false); simple(o,a?0:3); *(u64*)(o+36)=a; return 44; }
    case 3228: { Port *p=pfind(*(u32*)(b+32)); simple(o,p?0:15); *(u64*)(o+36)=p?p->ctx:0; return 44; }
    case 4801: vm_free(*(u64*)(b+32),*(u64*)(b+40)); return simple(o,0);
    case 4802: vm_prot(*(u64*)(b+32),*(u64*)(b+40),*(int*)(b+52)); return simple(o,0);
    case 4803: case 4809: case 4810: return simple(o,0);
    case 4811: { // mach_vm_map with an object port descriptor
      u64 a=*(u64*)(b+48),n=*(u64*)(b+56),mask=*(u64*)(b+64); u32 fl=*(u32*)(b+72); u32 obj=*(u32*)(b+28); LOG(2," vm_map obj %x size %llx mask %llx flags %x\n",obj,(unsigned long long)n,(unsigned long long)mask,fl); if(!(fl&1)){ if(fl&0x4000) vm_free(a,n); a=vm_alloc(a,n,0,3,fl>>24,true);} else a=vm_alloc(0,n,mask,3,fl>>24,false); simple(o,a?0:3); *(u64*)(o+36)=a; return 44; }
    case 4813: { // mach_vm_remap: copy the pages
      u32 task=*(u32*)(b+28); (void)task; u64 ta=*(u64*)(b+48),n=*(u64*)(b+56),mask=*(u64*)(b+64); u32 fl=*(u32*)(b+72); u64 sa=*(u64*)(b+76); LOG(2," remap %llx+%llx from %llx fl %x\n",(unsigned long long)ta,(unsigned long long)n,(unsigned long long)sa,fl); if(!(fl&1)){ if(fl&0x4000) vm_free(ta,n); ta=vm_alloc(ta,n,0,3,0,true);} else ta=vm_alloc(0,n,mask,3,0,false); if(ta) { memcpy(g2h(ta),g2h(sa),n); int pr=0,tg; u64 ra=sa,rn; if(arm&&vm_region(&ra,&rn,&pr,&tg)&&ra<=sa&&(pr&4)) arm_code(ta,n); } simple(o,ta?0:3); *(u64*)(o+36)=ta; *(u32*)(o+44)=5; *(u32*)(o+48)=5; return 52; }
    case 4815: { u64 a=*(u64*)(b+32); u64 n; int pr,tag; if(!vm_region(&a,&n,&pr,&tag)) return simple(o,1); simple(o,0); *(u64*)(o+36)=a; *(u64*)(o+44)=n; *(u32*)(o+52)=0; *(u32*)(o+56)=19; u32 *d=(u32*)(o+60); memset(d,0,76); d[0]=pr; d[1]=7; d[6]=tag; return 60+76; }
    case 4816: { u64 a=*(u64*)(b+32); u64 n; int pr,tag; if(!vm_region(&a,&n,&pr,&tag)) return simple(o,1); *(u32*)(o+24)=1; *(u32*)(o+28)=0; *(u32*)(o+32)=0; *(u32*)(o+36)=17u<<16; o[44]=1; *(u64*)(o+48)=a; *(u64*)(o+56)=n; *(u32*)(o+64)=9; u32 *d=(u32*)(o+68); memset(d,0,36); d[0]=pr; d[1]=7; return 104|0x80000000; }
  }
  LOG(1,"mig id %d port %x UNKNOWN\n",h->id,h->remote); return simple(o,-303);
}
static void port_close(u32 name){ Port *p=pfind(name); if(!p) return; if(p->type==P_RCV) while(p->q){ Msg *m=p->q; p->q=m->next; free(m); } p->type=0; p->fire=0; for(int i=0;i<nths;i++) if(ths[i].rport==name) ths[i].rport=0; // anyone still waiting for a message is told that the port is gone
  for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_MSG&&ths[i].key==name){ wake(&ths[i],0x10004009,0); wdirty=true; } }
static int64_t msg_recv(Th *t,Call *c,u64 data,u64 opt,u32 rcv,u32 rsize,u64 dl){
  Port *p=pfind(rcv); if(!p) return 0x10004002; Port *s=pready(rcv);
  if(!s){ if((opt&0x100)&&dl<=now_ns()) return 0x10004003; block(t,W_MSG,rcv,(opt&0x100)?dl:0); return 0; }
  if(s->q->n+trsize(opt)>rsize){ G(u32,data)[1]=s->q->n; return 0x10004004; } deliver(s,data,opt); return 0; }
static int64_t do_msg(Th *t,Call *c,u64 data,u64 rdata,u64 opt,Hdr *hs,u32 ssize,u32 rcv,u32 rsize,u64 timeout){
  u64 dl=c->retry?t->deadline:(opt&0x100)?now_ns()+timeout*1000000ull:0;
  if((opt&1)&&!c->retry){ u32 rp=hs->remote; Port *p=pfind(rp);
    LOG(3,"send opt %llx to %x bits %x local %x id %x size %x rcv %x\n",(unsigned long long)opt,rp,hs->bits,hs->local,hs->id,ssize,rcv);
    if(p&&p->type==P_RCV){ Msg *m=malloc(sizeof*m+ssize); m->next=NULL; m->n=ssize; memcpy(m->d,G(uint8_t,data),ssize); memcpy(m->d,hs,24); ((Hdr*)m->d)->size=ssize; transit(m->d); *p->qt=m; p->qt=&m->next; wdirty=true; LOG(2,"msg to own port %x id %d\n",rp,hs->id); }
    else if(rp==0||(p&&p->type==P_OTHER)){ LOG(1,"message id %d to %s port %x refused\n",hs->id,rp?"stub":"null",rp); return 0x10000003; }
    else { static uint8_t rb[4096]; Hdr h=*hs; uint8_t req[2048]={0}; memcpy(req,g2h(data),ssize<2048?ssize:2048); memcpy(req,hs,24); u32 sz=mig_reply(t,(Hdr*)req,rb); bool cx=sz&0x80000000; sz&=0x7fffffff; if(!(opt&2)) return 0; if(sz>rsize) return 0x10004004;
      Hdr r={0x1200|(cx?0x80000000:0),sz,0,h.local,0,h.id+100}; memcpy(rb,&r,24); memcpy(g2h(rdata),rb,sz); uint8_t *tr=G(uint8_t,rdata)+sz; if(sz+8<=rsize){ *(u32*)tr=0; *(u32*)(tr+4)=8; } return 0; } }
  if(opt&2) return msg_recv(t,c,rdata,opt,rcv,rsize,dl); return 0; }
static void mach_trap(Th *t,Call *c){ u64 *a=c->a; int64_t r=0; if(c->nr!=47&&c->nr!=10&&c->nr!=12) LOG(3,"[%d] trap %d(%llx,%llx,%llx,%llx,%llx)\n",t->tid,c->nr,(unsigned long long)a[0],(unsigned long long)a[1],(unsigned long long)a[2],(unsigned long long)a[3],(unsigned long long)a[4]);
  switch(c->nr){
    case 3: case 4: r=arm_ticks(); break; // ARM only: the time
    case 10: { u64 *p=G(u64,a[1]); u64 v; LOG(3,"vm_allocate %llx flags %llx\n",(unsigned long long)a[2],(unsigned long long)a[3]); if(a[3]&1) v=vm_alloc(0,a[2],0,3,a[3]>>24&0xff,false); else { if(a[3]&0x4000) vm_free(*p,a[2]); v=vm_alloc(*p,a[2],0,3,a[3]>>24&0xff,true); } if(v) *p=v; r=v?0:3; break; }
    case 12: vm_free(a[1],a[2]); break;
    case 14: vm_prot(a[1],a[2],a[4]); break;
    case 15: { u64 *p=G(u64,a[1]); u64 v; int fl=a[4]; if(fl&1) v=vm_alloc(0,a[2],a[3],a[5],fl>>24&0xff,false); else { if(fl&0x4000) vm_free(*p,a[2]); v=vm_alloc(*p,a[2],0,a[5],fl>>24&0xff,true); } LOG(2,"vm_map size %llx mask %llx fl %x = %llx\n",(unsigned long long)a[2],(unsigned long long)a[3],fl,(unsigned long long)v); if(v) *p=v; r=v?0:3; break; }
    case 11: r=0; break;
    case 16: { Port *p=pnew(a[1]==3?P_SET:P_RCV); *G(u32,a[2])=p->name; break; }
    case 18: { Port *p=pfind(a[1]); if(p&&p->type!=P_RCV) {} break; } case 19: if(a[2]==1&&(int)a[3]<0) port_close(a[1]); break; case 17: port_close(a[1]); break;
    case 20: case 22: { Port *p=pfind(a[1]); if(p) p->set=a[2]; break; } case 21: break; case 23: { Port *p=pfind(a[1]); if(p) p->set=0; break; }
    case 24: { Port *p=pnew(P_RCV); p->ctx=a[2]; *G(u32,a[3])=p->name; break; } case 25: port_close(a[1]); break;
    case 26: r=pnew(P_RCV)->name; break; case 27: r=t->port; break; case 28: r=TASKPORT; break; case 29: r=HOSTPORT; break;
    case 40: *G(u32,a[1])=17; r=15; break; case 70: *G(u32,a[3])=pnew(P_OTHER)->name; break; case 77: break;
    case 33: r=sem_signal(a[0],false); break; case 34: r=sem_signal(a[0],true); break; case 35: r=sem_signal(a[0],false); break;
    case 36: r=sem_wait(t,a[0],0); break; case 37: sem_signal(a[1],false); r=sem_wait(t,a[0],0); break;
    case 38: r=sem_wait(t,a[0],now_ns()+a[1]*1000000000ull+a[2]); break; case 39: sem_signal(a[1],false); r=sem_wait(t,a[0],now_ns()+a[2]*1000000000ull+a[3]); break;
    case 41: { Port *p=pfind(a[1]); if(p) p->ctx=a[2]; else r=15; break; } case 42: { Port *p=pfind(a[1]); if(p) p->ctx=0; else r=15; break; } // guarding a port also sets its context
    case 43: { *G(u64,a[2])=actid; actid+=a[1]; break; } // activity numbers for the system log
    case 31: { Hdr h=*G(Hdr,a[0]); r=do_msg(t,c,a[0],a[0],a[1],&h,a[2],a[4],a[3],a[5]); break; }
    case 47: { Hdr h={(u32)a[2],(u32)(a[2]>>32),(u32)a[3],(u32)(a[3]>>32),(u32)a[4],(int)(a[4]>>32)}; u32 ss=(u32)(a[2]>>32),rs=(u32)a[6]; u64 sd=a[0],rd=a[0];
      if(a[1]>>32&1){ u64 *v=G(u64,a[0]); sd=v[0]; rd=v[1]?v[1]:v[0]; ss=(u32)v[2]; rs=(u32)(v[2]>>32); if((a[1]&2)&&(u32)(a[6])>1&&(u32)(v[5]>>32)>=8){ u64 x=v[4]?v[4]:v[3]; if(x) *G(u64,x)=0; } } // pieces: the message, then optional extra data (none here)
      r=do_msg(t,c,sd,rd,a[1],&h,ss,(u32)(a[5]>>32),rs,a[7]); break; }
    case 50: if(!t->rport) t->rport=pnew(P_RCV)->name; r=t->rport; break; case 51: break;
    case 59: case 60: case 61: if(c->nr==61||c->nr==59||c->nr==60){ if(!c->retry&&nths>1){ u64 ms=c->nr==61?a[2]:0; u64 o=a[1]; block(t,W_SLEEP,0,now_ns()+((c->nr==61&&(o==2||o==1))?ms*1000000ull:1)); wdirty=true; } } break;
    case 89: arm_timebase(G(u32,a[0]),G(u32,a[0])+1); break;
    case 90: { u64 d=arm_ns(a[0]); if(d>now_ns()) block(t,W_SLEEP,0,d); break; }
    case 91: r=pnew(P_RCV)->name; break; // timers that send a message when due
    case 92: port_close(a[0]); break;
    case 93: case 95: { Port *p=pfind(a[0]); u64 w=arm_ns(c->nr==93?a[1]:a[2]); if(!p) r=15; else p->fire=w?w:1; wdirty=true; break; }
    case 94: { Port *p=pfind(a[0]); if(!p) r=15; else { if(a[1]) *G(u64,a[1])=arm_tk(p->fire); p->fire=0; } break; }
    default: LOG(1,"mach trap %d UNKNOWN\n",c->nr); r=4; }
  LOG(4,"   = %llx\n",(long long)r); c->ret=r; }
// ---------- pthread kernel support
#define PTHRW_INC 0x100
static void unix_call(Th *t,Call *c);
void kcall(Th *t){ Call *c=&t->call; c->err=0; c->ret=0; c->ret2=0; bool retry=c->retry;
  { static int bt=-1; if(bt<0) bt=getenv("TAHOE_BT")?atoi(getenv("TAHOE_BT")):0; if(bt&&bt==c->cls*1000+c->nr) dump_guest(); }
  if(c->cls==1) mach_trap(t,c); else if(c->cls==2){ LOG(3,"[%d] sys %d(%llx,%llx,%llx,%llx)\n",t->tid,c->nr,(unsigned long long)c->a[0],(unsigned long long)c->a[1],(unsigned long long)c->a[2],(unsigned long long)c->a[3]); unix_call(t,c); if(c->err&&verbose>=3) fprintf(stderr,"   err %d\n",c->err); }
  else if(c->cls==3){ if(c->nr==3) set_gs(c->a[0]); else LOG(1,"machdep %d\n",c->nr); c->ret=c->nr==3?0xf:0; }
  else { LOG(1,"call class %d nr %d\n",c->cls,c->nr); }
  if(retry) return; if(t->state==RUN) cpu_result(t); if(wdirty&&nths>1) cpu_yield(); }
static void unix_call(Th *t,Call *c){ u64 *a=c->a; char pb[1500],qb[1500]; struct stat st;
  switch(c->nr){
    case 1: shared_flush(0,~0ull>>1,true); exitcode=a[0]; exiting=true; cpu_yield(); RET(0);
    case 3: case 396: if(a[0]==0&&nths>1){ int n=0; for(int i=0;i<nths;i++) if(ths[i].state==RUN) n++; if(n>1){ struct pollfd p={0,POLLIN}; if(poll(&p,1,0)==0){ struct timespec z={0,200000}; (void)z; } } } HRET(read(a[0],g2h(a[1]),a[2]));
    case 4: case 397: HRET(write(a[0],g2h(a[1]),a[2]));
    case 5: case 398: sys_open(c,G(char,a[0]),a[1],a[2]); return;
    case 1000: { extern long host_fetch(const char*,const char*,const char*,const char*,int64_t); char x[3][1500]; const char *p[3]; for(int i=0;i<3;i++){ p[i]=a[1+i]?real(G(char,a[1+i]),x[i]):NULL; if(p[i]&&p[i][0]=='/'&&p[i][1]&&p[i][2]==':') p[i]++; } RET(host_fetch(G(char,a[0]),p[0],p[1],p[2],a[4])); } // the loader's own: fetch a web file
    case 1001: { extern bool snap_save(const char*); char x[1500]; RET(snap_save(real(G(char,a[0]),x))?0:-1); } // the loader's own: keep a picture of this moment; a loader started from it returns 1 here
    case 475: HRET(mkdir(real(atpath((int)a[0],G(char,a[1]),qb),pb),a[2])); case 465: { char q2[1500],p2[1500]; HRET(rename(real(atpath((int)a[0],G(char,a[1]),qb),pb),real(atpath((int)a[2],G(char,a[3]),q2),p2))); }
    case 216: sys_open(c,G(char,a[0]),a[1],a[4]); return; // the same as open, with a data protection class
    case 463: case 464: sys_open(c,atpath((int)a[0],G(char,a[1]),qb),a[2],a[3]); return;
    case 6: case 399: if(a[0]<1024){ if(dirs[a[0]].d){ closedir(dirs[a[0]].d); dirs[a[0]].d=NULL; } fdpath[a[0]][0]=0; for(Kq**q=&kqs;*q;q=&(*q)->next) if((*q)->kind==KQ_FD&&(*q)->id==a[0]){ *q=(*q)->next; break; } } if(a[0]<3) RET(0); HRET(close(a[0]));
    case 20: RET(4242); case 24: case 25: case 43: case 47: RET(0); case 39: RET(1);
    case 33: { int r=access(real(G(char,a[0]),pb),a[1]); LOG(1,"access %s = %d\n",G(char,a[0]),r); HRET(r); } case 466: { int r=access(real(atpath((int)a[0],G(char,a[1]),qb),pb),a[2]); HRET(r); }
    case 48: case 46: case 329: case 330: case 53: if((c->nr==48||c->nr==329)&&a[2]) *G(u32,a[2])=0; RET(0);
    case 37: case 328: LOG(1,"guest raised signal %d\n",(int)a[1]); if(a[1]){ dump_guest(); exitcode=128+a[1]; exiting=true; cpu_yield(); } RET(0);
    case 41: HRET(samepath(a[0],dup(a[0]))); case 90: HRET(samepath(a[0],dup2(a[0],a[1])));
    case 54: ERR(25);
    case 58: { char l[1024]; ssize_t n=readlink(real(G(char,a[0]),pb),l,sizeof l); if(n<0) ERR(derr(errno)); if((u64)n>a[2]) n=a[2]; memcpy(g2h(a[1]),l,n); RET(n); }
    case 36: shared_flush(0,~0ull>>1,false); RET(0); // sync: files written through memory otherwise reach the disk when they are closed
    case 65: shared_flush(a[0],a[1],false); RET(0); case 73: shared_flush(a[0],a[1],true); vm_free(a[0],a[1]); RET(0); case 74: vm_prot(a[0],a[1],a[2]); RET(0); case 75: if(arm&&(a[2]==11||a[2]==6)&&g2h(a[0])) vm_zero(a[0],PG(a[1])); RET(0); /* "clear these pages"; the other kinds are only advice */ case 78: { u64 n=PG(a[1])/(gpm+1); memset(g2h(a[2]),1,n); RET(0); } case 203: case 204: RET(0);
    case 92: case 406: switch(a[1]){ case 1: case 2: RET(a[1]==1); case 3: RET(0); case 50: { char *o=G(char,a[2]); const char *f=a[0]<1024?fdpath[a[0]]:"",*k="/CoreServices.framework/Frameworks/",*q=strstr(f,k); /* a link on the Mac; without the true path Apple's audio code takes us for an ancient app */ if(q) snprintf(o,1024,"%.*s/CoreServices.framework/Versions/A/Frameworks/%s",(int)(q-f),f,q+strlen(k)); else snprintf(o,1024,"%s",f); RET(0); } case 48: case 44: case 45: case 73: case 59: case 61: case 62: case 103: RET(0); case 97: *G(u64,a[2])=1ull<<40; RET(0); /* the signature covers everything up to here */ case 67: case 0: HRET(samepath(a[0],dup(a[0]))); default: LOG(2,"fcntl %d\n",(int)a[1]); RET(0); }
    case 116: { struct timeval tv; gettimeofday(&tv,NULL); if(a[0]){ G(u64,a[0])[0]=tv.tv_sec; G(u32,a[0])[2]=tv.tv_usec; } if(a[2]) *G(u64,a[2])=arm_tk(now_ns()); RET(0); }
    case 117: { memset(g2h(a[1]),0,144); G(u64,a[1])[0]=now_ns()/1000000000; RET(0); }
    case 120: case 411: { struct iovec v[64]; u64 *g=G(u64,a[1]); int n=a[2]>64?64:a[2]; for(int i=0;i<n;i++) v[i]=(struct iovec){g2h(g[i*2]),g[i*2+1]}; HRET(readv(a[0],v,n)); }
    case 121: case 412: { struct iovec v[64]; u64 *g=G(u64,a[1]); int n=a[2]>64?64:a[2]; for(int i=0;i<n;i++) v[i]=(struct iovec){g2h(g[i*2]),g[i*2+1]}; HRET(writev(a[0],v,n)); }
    case 10: case 472: HRET(unlink(real(G(char,a[c->nr==472]),pb))); case 128: HRET(rename(real(G(char,a[0]),pb),real(G(char,a[1]),qb))); case 136: HRET(mkdir(real(G(char,a[0]),pb),a[1])); case 137: HRET(rmdir(real(G(char,a[0]),pb)));
    case 153: case 414: HRET(pread(a[0],g2h(a[1]),a[2],a[3])); case 154: case 415: HRET(pwrite(a[0],g2h(a[1]),a[2],a[3]));
    case 169: case 170: { u32 op=a[1]; LOG(2,"csops %u\n",op); if(op==0){ *G(u32,a[2])=0x22000201; RET(0); } if(op==16){ *G(u32,a[2])=0; RET(0);} ERR(22); }
    case 180: RET(0); // trace
    case 194: { u64 *l=G(u64,a[1]); l[0]=(a[0]&7)==3?8<<20:10240; l[1]=l[0]; RET(0); } case 195: RET(0);
    case 197: sys_mmap(c); return; case 199: HRET(lseek(a[0],a[1],a[2])); case 201: HRET(ftruncate(a[0],a[1]));
    case 202: { int e=sysctl_mib(c,G(int,a[0]),a[1],a[2],a[3]); if(e) ERR(e); RET(0); } case 274: { char n[256]={0}; memcpy(n,g2h(a[0]),a[1]<255?a[1]:255); int e=sysctl_name(c,n,a[2],a[3]); if(e) ERR(e); RET(0); }
    case 220: case 476: { const char *p=G(char,a[c->nr==476]); int k=c->nr==476; char b[1500],g[1500]; if(p[0]!='/'&&k&&(int)a[0]>=0&&a[0]<1024) snprintf(g,sizeof g,"%s/%s",fdpath[a[0]],p); else snprintf(g,sizeof g,"%s",p); struct stat s; u64 op=k?a[5]:a[4]; if((op&1)?lstat(real(g,b),&s):stat(real(g,b),&s)) ERR(derr(errno)); sys_getattrlist(c,g,&s,a[1+k],a[2+k],a[3+k],op); return; }
    case 228: { struct stat s; if(fstat(a[0],&s)) ERR(derr(errno)); sys_getattrlist(c,a[0]<1024&&fdpath[a[0]][0]?fdpath[a[0]]:"/",&s,a[1],a[2],a[3],a[4]); return; }
    case 461: sys_bulk(c); return;
    case 234: case 235: case 236: case 237: case 238: case 240: case 241: ERR(93);
    case 266: ERR(2); case 294: if(a[0]!=~0ull&&g2h(a[0])) *G(u64,a[0])=cache_base; RET(0);
    case 327: RET(0); case 305+100000: RET(0);
    case 336: { LOG(2,"proc_info call %d flavor %d\n",(int)a[0],(int)a[2]); if(a[0]==2&&a[2]==11){ snprintf(G(char,a[4]),a[5],"%s",exepath); RET(0); } if(a[0]==2&&a[2]==17){ memset(g2h(a[4]),0,a[5]); RET(a[5]); } if(a[0]==2&&(a[2]==13||a[2]==3)){ memset(g2h(a[4]),0,a[5]); RET(a[5]); } if(a[0]==5||a[0]==9||a[0]==8) RET(0); if(a[0]==15) RET(0); ERR(22); }
    case 338: sys_stat(c,G(char,a[0]),a[1],false); return; case 340: sys_stat(c,G(char,a[0]),a[1],true); return; case 470: sys_stat(c,atpath((int)a[0],G(char,a[1]),qb),a[2],a[3]&0x20); return;
    case 339: if(fstat(a[0],&st)) ERR(derr(errno)); putstat(a[1],&st); RET(0);
    case 344: sys_getdirentries(c); return;
    case 191: case 192: switch((int)a[1]){ case 1: RET(32767); case 4: RET(255); case 5: RET(1024); case 6: RET(512); case 7: RET(1); case 8: RET(1); case 11: RET(0); case 12: RET(1); case 18: RET(64); case 27: RET(1048576); default: ERR(22); }
    case 345: case 346: { if(c->nr==345){ char b[1500]; if(stat(real(G(char,a[0]),b),&st)) ERR(derr(errno)); } bool pb=preboot(c->nr==345?G(char,a[0]):a[0]<1024?fdpath[a[0]]:NULL); uint8_t *o=g2h(a[1]); memset(o,0,2168); *(u32*)o=4096; *(int*)(o+4)=1048576; for(int i=0;i<5;i++) ((u64*)(o+8))[i]=100000000; *(u32*)(o+48)=pb?0x1000006:0x1000004; *(u32*)(o+60)=0x1a; *(u32*)(o+64)=0x1000|0x4000; strcpy((char*)o+72,"apfs"); strcpy((char*)o+88,pb?"/System/Volumes/Preboot":"/"); strcpy((char*)o+88+1024,pb?"/dev/disk1s2":"/dev/disk1s1"); RET(0); }
    case 357: case 358: ERR(22);
    case 360: { // bsdthread_create(func,arg,stack,pthread,flags)
      Th *n=thread_new(); n->self=a[3]; n->gs=a[3]+tsdoff; *G(u32,n->gs+24)=n->port; u64 r[8]={tsd_start,a[2]&~15ull,a[3],n->port,a[0],a[1],a[2],a[4]|0x10000000}; memcpy(n->start,r,sizeof r); n->start[0]=tsd_start; LOG(2,"thread %d created\n",n->tid); wdirty=true; RET(a[3]); }
    case 361: { if(a[0]&&a[1]) vm_free(a[0],a[1]); if((u32)a[3]){ if((a[3]>>32)==0&&pfind(a[3])) sem_signal(a[3],false); else if(a[3]>0x100000){ *G(u32,a[3])=0; wake_key(W_ULOCK,a[3],100,0);} } t->state=DEAD; c->noret=true; cpu_yield(); return; }
    case 366: { tsd_start=a[0]; wq_start=a[1]; pthsize=(int)a[2]; uint8_t *d=a[3]?g2h(a[3]):NULL; u64 dl=a[4]; if(d&&dl>=16){ if(dl>=32) tsdoff=*(u32*)(d+24); if(dl>=24) *(u64*)(d+16)=0x8ff; LOG(2,"register pthsize %x tsd %x datalen %lld\n",pthsize,tsdoff,(long long)dl); } RET(0x40000000|0x1|0x2|0x4|0x8|0x10|0x40|0x80); }
    case 367: RET(0); case 368: sys_workq(t,c); return; case 372: RET(t->tid);
    case 362: { int k=++kqfd; Kq *q=kq_get(KQ_FD,k,true); q->fd=k; RET(k); }
    case 363: case 369: { Kq *q=kq_get(KQ_FD,a[0],false); if(!q) ERR(9); u64 to=c->nr==363?a[5]:a[6]; bool im=false; u64 dl=0; if(c->nr==369&&(a[5]&1)) im=true; if(to){ u64 *ts=G(u64,to); u64 d=ts[0]*1000000000ull+ts[1]; if(!d) im=true; else dl=now_ns()+d; } sys_kevent(t,c,q,a[1],a[2],a[3],a[4],c->nr==363?32:48,c->nr==369?a[5]&3:0,im,dl); return; }
    case 374: { u64 f=a[7]; LOG(2,"kevent_qos fd %d nch %d nev %d flags %llx\n",(int)a[0],(int)a[2],(int)a[4],(unsigned long long)f); Kq *q=(f&0x20)?kq_get(KQ_WQ,0,true):kq_get(KQ_FD,a[0],false); if(!q) ERR(9); sys_kevent(t,c,q,a[1],a[2],a[3],a[4],72,f&3,f&1,0); return; }
    case 375: { u64 f=a[7]; LOG(2,"kevent_id %llx nch %d nev %d flags %llx\n",(unsigned long long)a[0],(int)a[2],(int)a[4],(unsigned long long)f); Kq *q=kq_get(KQ_WL,a[0],true); sys_kevent(t,c,q,a[1],a[2],a[3],a[4],72,f&3,f&1,0);
      return; }
    case 381: LOG(2,"mac_syscall %s %d\n",G(char,a[0]),(int)a[1]); if(!strcmp(G(char,a[0]),"AMFI")&&a[1]==0x5a){ u64 *p=G(u64,a[2]); if(p&&p[1]) *G(u64,p[1])=0x7f; RET(0);} ERR(78);
    case 483: case 484: { if(c->nr==483) RET(0); RET(0); }
    case 427: { u64 o=a[3]; const char *p=o==0x1234?exepath:o==0x1235?"/usr/lib/dyld":o==0x1236?"/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_x86_64h":NULL; if(arm&&p&&o==0x1236) p="/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e"; LOG(2,"fsgetpath %llx\n",(unsigned long long)o); if(!p) ERR(2); snprintf(G(char,a[0]),a[1],"%s",p); RET(strlen(p)+1); }
    case 500: { int fd=open("/dev/urandom",O_RDONLY); read(fd,g2h(a[0]),a[1]); close(fd); RET(0); }
    case 515: case 544: { u32 op=a[0]; u64 ad=a[1],val=a[2]; u32 k=op&0xff; bool w64=k==5||k==6; u64 cv=w64?*G(u64,ad):*G(u32,ad); if(!w64) val=(u32)val; if(cv!=val) RET(0); u64 to=c->nr==544?a[3]:(u64)(u32)a[3]*1000; block(t,W_ULOCK,ad,to?now_ns()+to:0); return; }
    case 516: { u32 op=a[0]; int n=wake_key(W_ULOCK,a[1],op&0x100?1000:1,0); if(n) wdirty=true; else if(op&0x1000000) RET(-2); else ERR(2); RET(0); }
    case 301: { // psynch_mutexwait: hand over directly
      block(t,W_MTX,a[0],0); return; }
    case 302: { u32 ug=a[2]; (void)ug; int n=0; for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_MTX&&ths[i].key==a[0]){ u32 l=*G(u32,a[0]); wake(&ths[i],(l&~0xffu)|0x3|0x0,0); n=1; break; } wdirty|=n; RET(0); }
    case 303: case 304: { int max=c->nr==303?1000:1,n=0; for(int i=0;i<nths&&n<max;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_CV&&ths[i].key==a[0]){ wake(&ths[i],0x20,0); n++; } wdirty|=n>0; LOG(2,"cv signal %llx woke %d\n",(unsigned long long)a[0],n); if(!n){ // remember it for a waiter that is on its way
        Port *p=NULL; for(int i=0;i<nports;i++) if(ports[i].type==P_OTHER+1&&ports[i].ctx==a[0]) p=&ports[i]; if(!p){ p=pnew(P_OTHER+1); p->ctx=a[0]; } p->count=c->nr==303?1:p->count+1; RET(0); } RET(n*PTHRW_INC); }
    case 305: { u64 m=a[3]; if(m){ for(int i=0;i<nths;i++) if(ths[i].state==BLOCK&&ths[i].wk==W_MTX&&ths[i].key==m){ u32 l=*G(u32,m); wake(&ths[i],(l&~0xffu)|3,0); wdirty=true; break; } }
      for(int i=0;i<nports;i++) if(ports[i].type==P_OTHER+1&&ports[i].ctx==a[0]&&ports[i].count>0){ ports[i].count--; RET(0x20); }
      u64 d=a[6]*1000000000ull+(u32)a[7]; block(t,W_CV,a[0],d?now_ns()+d:0); return; }
    case 268: ERR(78); case 269: case 270: case 271: case 272: case 273: ERR(9); // named semaphores are unused; on unnamed ones a real Mac answers the same
    case 312: RET(0); case 306: case 307: case 308: case 309: case 310: LOG(1,"rwlock call %d\n",c->nr); RET(0);
    case 334: case 423: { if(a[0]&&(u32)a[0]){ } u64 d=0; bool to=a[2]; if(to){ d=a[4]*1000000000ull+(u32)a[5]; } if(a[1]) sem_signal(a[1],false); if(!(u32)a[0]){ block(t,W_SLEEP,0,now_ns()+(d?d:1)); return; } int64_t r=sem_wait(t,a[0],to?(a[3]?now_ns()+d:d):0); if(t->state==BLOCK) return; if(r==49) ERR(60); if(r) ERR(22); RET(0); }
    case 331: case 332: case 333: RET(0);
    case 520: case 521: LOG(1,"terminate_with_payload reason %d %s\n",(int)a[1],a[4]?G(char,a[4]):""); dump_guest(); exitcode=134; exiting=true; cpu_yield(); RET(0);
    case 530: RET(0); case 478: RET(0); case 515+100000: RET(0);
    case 539: RET(0); case 536: ERR(22); case 441: case 442: case 443: case 444: ERR(9); case 480: case 481: case 482: ERR(1);
    case 243: case 244: ERR(78); case 407: ERR(78); case 97: case 98: ERR(1); case 55: ERR(1); case 34: RET(0); case 15: case 16: case 123: case 124: case 138: case 139: RET(0); case 60: RET(022);
    ERR(78); case 230: { struct pollfd *p=G(struct pollfd,a[0]); HRET(poll(p,a[1],a[2])); } case 95: case 187: HRET(fsync(a[0]));
    case 490: case 491: case 501: case 522: case 523: case 527: case 531: RET(0); case 519: ERR(45); case 460: ERR(45);
  }
  LOG(1,"syscall %d UNKNOWN (%llx %llx %llx)\n",c->nr,(unsigned long long)a[0],(unsigned long long)a[1],(unsigned long long)a[2]); ERR(78); }

static void arm_page(void){ // the area every Mac program can read facts about the computer from. A Mac has one already.
#if defined(__aarch64__)&&!defined(__APPLE__)
  uint8_t *b=mmap((void*)0xFFFFF0000ull,0x10000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0),*q=b+0x4000,*p=b+0xC000; if((u64)b!=0xFFFFF0000ull) die("cannot place the system area");
  unsigned long hw=getauxval(AT_HWCAP); u64 cap=0x02047fc8ull|(hw>>3&1&hw>>4&hw>>6?1ull<<24:0)|(hw>>7&1?1ull<<26:0); // only what every such processor has: atomics, encryption and checksums if present
  strcpy((char*)p,"commpage 64-bit"); *(u64*)(p+0x10)=cap; *(u32*)(p+0x20)=(u32)cap; *(u16*)(p+0x1e)=3; q[0x24]=q[0x25]=q[0x37]=p[0x24]=p[0x25]=p[0x37]=14; *(u16*)(p+0x26)=128; p[0x2f]=1; p[0x34]=p[0x35]=p[0x36]=4; *(u64*)(p+0x38)=8ull<<30; p[0x90]=1; *(u32*)(p+0x80)=0x1b588bb3; mprotect(b,0x10000,PROT_READ);
#endif
}
void kern_init(void){ if(arm){ arm_page(); return; } uint8_t *cp=NULL; if(native) cp=(uint8_t*)COMMPAGE; else { posix_memalign((void**)&cp,16384,32768); memset(cp,0,32768); } add_map(COMMPAGE-0x4000*0,0x4000,cp,1);
  static const uint8_t real[0x50]={99,111,109,109,112,97,103,101,32,54,52,45,98,105,116,0,175,31,4,255,12,0,0,0,0,0,0,0,0,0,14,0,175,31,4,255,0,0,64,0,0,0,0,0,26,10,0,0,0,0,0,0,4,4,4,1,0,0,0,0,2,0,0,0,159,33,252,55,0,0,0,0,1,0,0,0,1,12,12,0}; // copied from the VM (AVX2 and FMA present)
  memcpy(cp,real,sizeof real);
  *(u64*)(cp+0x50)=0; *(u32*)(cp+0x58)=0xffffffff; *(u32*)(cp+0x5c)=0; *(u64*)(cp+0x60)=0; *(u32*)(cp+0x68)=1; *(u32*)(cp+0x6c)=0; if(native) ncpu_clock(cp); }

// ---------- the warm picture (snap.c)
int snap_open(const char *g){ char b[1500]; return open(real(g,b),O_RDONLY|O_CLOEXEC); }
static void th_ref(Tape *t,Th **p){ int i=t->out&&*p?(int)(*p-ths):-1; TV(i); if(!t->out) *p=i<0?NULL:&ths[i]; }
static void kq_ref(Tape *t,void **p){ int i=-1,n=0; if(t->out&&*p) for(Kq *q=kqs;q;q=q->next,n++) if(q==*p) i=n; TV(i); if(!t->out){ Kq *q=i<0?NULL:kqs; while(i-->0&&q) q=q->next; *p=q; } }
bool kern_state(Tape *t){
  TV(wdirty); TV(actid); TV(kqfd); TV(thtid); TV(thport); TV(nextport); TV(tsd_start); TV(wq_start); TV(pthsize); TV(tsdoff); TV(wq_requests); TV(nreq); TV(dispq_off); TV(early); TV(nearly); TV(nmib); tp(t,mibname,sizeof mibname); TV(bootport);
  if(t->out) for(int i=0;i<32;i++) if(shm[i].n) return false; // a file open for shared writing cannot be picked up again
  TV(nports); for(int i=0;i<nports&&!t->bad;i++){ Port *p=&ports[i]; Msg *m=p->q; TV(*p); if(!t->out){ p->q=NULL; p->qt=&p->q; } for(;;){ u32 n=t->out&&m?m->n:~0u; TV(n); if(n==~0u||t->bad) break; if(t->out){ tp(t,m->d,n); m=m->next; } else { Msg *x=calloc(1,sizeof *x+n); x->n=n; tp(t,x->d,n); *p->qt=x; p->qt=&x->next; } } }
  int k=0; for(Kq *q=kqs;q;q=q->next) k++; TV(k); Kq *q=kqs,**qt=&kqs; for(int i=0;i<k&&!t->bad;i++){ if(!t->out){ q=calloc(1,sizeof *q); *qt=q; qt=&q->next; } TV(q->fd); TV(q->id); TV(q->kind); TV(q->bound); th_ref(t,&q->servicer); int n=0; for(Kn *x=q->l;x&&t->out;x=x->next) n++; TV(n); Kn *x=q->l,**xt=&q->l; for(int j=0;j<n;j++){ if(!t->out){ x=calloc(1,sizeof *x); *xt=x; xt=&x->next; Kn y; TV(y); y.next=NULL; *x=y; } else { TV(*x); x=x->next; } } if(t->out) q=q->next; }
  TV(nths); for(int i=0;i<nths&&!t->bad;i++){ Th *h=&ths[i]; void *ctx=h->ctx,*kq=h->kq; if(!t->out&&!ctx) posix_memalign(&ctx,64,sizeof(NCtx)); TV(*h); h->ctx=ctx; h->kq=kq; kq_ref(t,&h->kq); tp(t,ctx,sizeof(NCtx)); }
  for(int fd=t->out?3:0;;fd++){ int64_t at=0; struct stat st; if(t->out){ while(fd<1024&&(!fdpath[fd][0]||fstat(fd,&st))) fd++; if(fd<1024) at=lseek(fd,0,SEEK_CUR); } TV(fd); if(fd>=1024||t->bad) break; char p[512]; int fl; if(t->out){ memcpy(p,fdpath[fd],512); fl=fdfl[fd]; } TV(p); TV(fl); TV(at);
    if(!t->out){ char b[1500]; int f=open(real(p,b),fl|O_CLOEXEC); if(f<0) return false; if(f!=fd){ if(dup2(f,fd)<0) return false; close(f); } if(at>0) lseek(fd,at,SEEK_SET); memcpy(fdpath[fd],p,512); fdfl[fd]=fl; } }
  return !t->bad; }
