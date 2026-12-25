// Windows versions of the Unix calls listed in win.h. Paths are UTF-8 with forward slashes.
// Links: Windows cannot store the Mac folder's links without special rights, so they are listed in guest/links.txt beside the program (path<TAB>target).
#ifdef _WIN32
#include "win.h"
#undef open
#undef close
#undef dup
#undef dup2
#undef read
#undef write
#undef rename
#undef unlink
#undef mkdir
#undef rmdir
#undef access
#undef getenv
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <malloc.h>
#include <share.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
extern char root[];
extern unsigned char __stdcall SystemFunction036(void*,unsigned long);
static struct { char *p; bool dir,rnd; } F[2048]; // what each open file is
static char **ln,**lt; static int nl=-1; // the link list
static void wide(const char *s,wchar_t *w,int n){ if(!MultiByteToWideChar(CP_UTF8,0,s,-1,w,n)) w[0]=0; for(;*w;w++) if(*w=='/') *w='\\'; }
const char *w_me(void){ static char b[4096]; if(!b[0]){ wchar_t w[2048]; DWORD n=GetModuleFileNameW(NULL,w,2048); if(n&&n<2048) WideCharToMultiByte(CP_UTF8,0,w,-1,b,sizeof b,NULL,NULL); } return b; } // this program's own path, whatever letters are in it
static void links(void){ static char was[1024]; if(nl>=0&&!strcmp(was,root)) return; nl=0; snprintf(was,sizeof was,"%s",root); char p[4200]; { snprintf(p,sizeof p,"%s",w_me()); char *z=strrchr(p,'\\'),*y=strrchr(p,'/'); if(y>z) z=y; strcpy(z?z+1:p,"guest/links.txt"); } wchar_t w[1200]; wide(p,w,1200); FILE *f=_wfopen(w,L"rb"); if(!f) return; char b[3000]; static int c;
  while(fgets(b,sizeof b,f)){ b[strcspn(b,"\r\n")]=0; char *t=strchr(b,'\t'); if(!t) continue; *t++=0; if(nl==c){ c=c?c*2:64; ln=realloc(ln,c*sizeof *ln); lt=realloc(lt,c*sizeof *lt); } ln[nl]=strdup(b); lt[nl++]=strdup(t); } fclose(f); }
static int link_at(const char *p){ size_t r=strlen(root); if(_strnicmp(p,root,r)) return -1; for(int i=0;i<nl;i++) if(!_stricmp(p+r,ln[i])) return i; return -1; }
static bool resolve(const char *in,char *o,bool last){ // clean up a path and follow links; o has 2048 bytes
  links(); char s[4096]; if(in[0]=='/'&&in[1]&&in[2]==':') in++; snprintf(s,sizeof s,"%s",in); for(char *q=s;*q;q++) if(*q=='\\') *q='/';
  for(int hop=0;hop<20;hop++){ size_t n=0; char *q=s; o[0]=0; bool again=false; if(*q=='/'&&!strncmp(q,"//",2)){ o[0]='/'; o[1]=0; n=1; }
    while(*q){ bool abs=*q=='/'; while(*q=='/') q++; size_t l=strcspn(q,"/"); if(!l) break; char *rest=q+l;
      if(l==1&&*q=='.'){ q=rest; continue; } if(l==2&&q[0]=='.'&&q[1]=='.'){ char *z=strrchr(o,'/'); if(z){ *z=0; n=z-o; } q=rest; continue; }
      if(n+l+2>2040) return false; if(n||abs) o[n++]='/'; memcpy(o+n,q,l); n+=l; o[n]=0;
      int k=(last||rest[strspn(rest,"/")])?link_at(o):-1;
      if(k>=0){ char t[4096]; if(lt[k][0]=='/') snprintf(t,sizeof t,"%s%s%s",root,lt[k],rest); else { *strrchr(o,'/')=0; snprintf(t,sizeof t,"%s/%s%s",o,lt[k],rest); } strcpy(s,t); again=true; break; }
      q=rest; }
    if(!again) return true; }
  return false; }
static bool wpath(const char *p,wchar_t *w,char *o,bool last){ if(!resolve(p,o,last)){ errno=ENOENT; return false; } wide(o,w,2100); return true; }
static int fail(void){ DWORD e=GetLastError(); errno=e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND||e==ERROR_INVALID_NAME||e==ERROR_BAD_NETPATH||e==ERROR_BAD_PATHNAME?ENOENT:e==ERROR_ACCESS_DENIED||e==ERROR_SHARING_VIOLATION?EACCES:e==ERROR_ALREADY_EXISTS||e==ERROR_FILE_EXISTS?EEXIST:e==ERROR_DIR_NOT_EMPTY?ENOTEMPTY:e==ERROR_NOT_ENOUGH_MEMORY?ENOMEM:e==ERROR_DISK_FULL?ENOSPC:EIO; return -1; }
static void touch(const void *p,uint64_t n){ // make lazily supplied memory real before Windows itself uses it
  if(!n) return; const volatile uint8_t *q=p; for(uint64_t i=0;i<n;i+=4096) (void)q[i]; (void)q[n-1]; }
static uint64_t ino(const char *o){ uint64_t h=0xcbf29ce484222325ull; for(;*o;o++){ unsigned char c=*o; if(c>='A'&&c<='Z') c+=32; h=(h^c)*0x100000001b3ull; } h&=0xffffffff; return h<16?h+16:h; }
static int64_t ut(FILETIME f){ return (int64_t)(((uint64_t)f.dwHighDateTime<<32|f.dwLowDateTime)/10000000)-11644473600ll; }
static int info(const char *p,struct w_stat *s,bool last){ char o[2100]; wchar_t w[2100]; if(!wpath(p,w,o,last)) return -1; memset(s,0,sizeof *s); s->st_nlink=1; s->st_ino=ino(o);
  int k=last?-1:link_at(o); if(k>=0){ s->st_mode=0xa000|0755; s->st_size=strlen(lt[k]); return 0; }
  WIN32_FILE_ATTRIBUTE_DATA a; if(!GetFileAttributesExW(w,GetFileExInfoStandard,&a)) return fail();
  bool d=a.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY; s->st_mode=(d?0x4000:0x8000)|0755; if(d) s->st_nlink=3; s->st_size=d?96:(int64_t)((uint64_t)a.nFileSizeHigh<<32|a.nFileSizeLow); s->st_blocks=(s->st_size+511)/512; s->st_atime=ut(a.ftLastAccessTime); s->st_mtime=ut(a.ftLastWriteTime); s->st_ctime=ut(a.ftCreationTime); return 0; }
int w_stat(const char *p,struct w_stat *s){ return info(p,s,true); }
int w_lstat(const char *p,struct w_stat *s){ return info(p,s,false); }
static void note(int fd,const char *p,bool d,bool r){ if(fd<0||fd>=2048) return; free(F[fd].p); F[fd].p=p?strdup(p):NULL; F[fd].dir=d; F[fd].rnd=r; }
int w_fstat(int fd,struct w_stat *s){ if(fd<0||fd>=2048){ errno=EBADF; return -1; } if(F[fd].p){ if(info(F[fd].p,s,true)) return -1; if(!F[fd].dir) { int64_t z=_filelengthi64(fd); if(z>=0){ s->st_size=z; s->st_blocks=(z+511)/512; } } return 0; }
  memset(s,0,sizeof *s); HANDLE h=(HANDLE)_get_osfhandle(fd); if(h==INVALID_HANDLE_VALUE){ errno=EBADF; return -1; } s->st_nlink=1; s->st_ino=16+fd; s->st_mode=(GetFileType(h)==FILE_TYPE_PIPE?0x1000:0x2000)|0666; return 0; }
int w_open(const char *p,int fl,...){ bool rnd=!strcmp(p,"/dev/urandom")||!strcmp(p,"/dev/random"); if(rnd||!strcmp(p,"/dev/null")){ int fd=_wopen(L"NUL",_O_RDWR|_O_BINARY); note(fd,NULL,false,rnd); return fd; }
  char o[2100]; wchar_t w[2100]; if(!wpath(p,w,o,true)) return -1; DWORD a=GetFileAttributesW(w);
  if(a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY)){ if(fl&3){ errno=EISDIR; return -1; } int fd=_wopen(L"NUL",_O_RDONLY|_O_BINARY); note(fd,o,true,false); return fd; }
  if((fl&O_DIRECTORY)&&a!=INVALID_FILE_ATTRIBUTES){ errno=ENOTDIR; return -1; }
  // opened so that it can still be renamed or deleted, as on a Mac
  DWORD how=fl&_O_CREAT?(fl&_O_EXCL?CREATE_NEW:fl&_O_TRUNC?CREATE_ALWAYS:OPEN_ALWAYS):fl&_O_TRUNC?TRUNCATE_EXISTING:OPEN_EXISTING;
  HANDLE h=CreateFileW(w,(fl&3)==_O_RDONLY?GENERIC_READ:(fl&3)==_O_WRONLY?GENERIC_WRITE:GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,how,FILE_ATTRIBUTE_NORMAL,NULL); if(h==INVALID_HANDLE_VALUE) return fail();
  int fd=_open_osfhandle((intptr_t)h,(fl&(3|_O_APPEND))|_O_BINARY|_O_NOINHERIT); if(fd<0){ CloseHandle(h); return -1; } note(fd,o,false,false); return fd; }
int w_close(int fd){ note(fd,NULL,false,false); return _close(fd); }
int w_dup(int fd){ int n=_dup(fd); if(n>=0&&n<2048&&fd<2048) note(n,F[fd].p,F[fd].dir,F[fd].rnd); return n; }
int w_dup2(int a,int b){ int r=_dup2(a,b); if(r) return -1; if(a!=b&&a<2048) note(b,F[a].p,F[a].dir,F[a].rnd); return b; }
int64_t w_read(int fd,void *b,uint64_t n){ if(fd<0||fd>=2048){ errno=EBADF; return -1; } if(F[fd].dir){ errno=EISDIR; return -1; } touch(b,n); if(F[fd].rnd){ SystemFunction036(b,(unsigned long)n); return n; } return _read(fd,b,n>0x40000000?0x40000000:(unsigned)n); }
int64_t w_write(int fd,const void *b,uint64_t n){ touch(b,n); return _write(fd,b,n>0x40000000?0x40000000:(unsigned)n); }
static int64_t at(int fd,void *b,uint64_t n,int64_t off,bool wr){ if(fd<0||fd>=2048||F[fd].dir){ errno=EBADF; return -1; } touch(b,n); if(F[fd].rnd) return w_read(fd,b,n);
  HANDLE h=(HANDLE)_get_osfhandle(fd); int64_t was=_telli64(fd); OVERLAPPED o={0}; o.Offset=(DWORD)off; o.OffsetHigh=(DWORD)(off>>32); DWORD k=0; if(n>0x40000000) n=0x40000000;
  BOOL r=wr?WriteFile(h,b,(DWORD)n,&k,&o):ReadFile(h,b,(DWORD)n,&k,&o); DWORD e=GetLastError(); _lseeki64(fd,was,SEEK_SET); if(!r&&e!=ERROR_HANDLE_EOF){ SetLastError(e); return fail(); } return k; }
int64_t w_pread(int fd,void *b,uint64_t n,int64_t off){ return at(fd,b,n,off,false); }
int64_t w_pwrite(int fd,const void *b,uint64_t n,int64_t off){ return at(fd,(void*)b,n,off,true); }
int64_t w_readv(int fd,struct iovec *v,int n){ int64_t t=0; for(int i=0;i<n;i++){ int64_t k=w_read(fd,v[i].iov_base,v[i].iov_len); if(k<0) return t?t:-1; t+=k; if((uint64_t)k<v[i].iov_len) break; } return t; }
int64_t w_writev(int fd,struct iovec *v,int n){ int64_t t=0; for(int i=0;i<n;i++){ int64_t k=w_write(fd,v[i].iov_base,v[i].iov_len); if(k<0) return t?t:-1; t+=k; } return t; }
int w_access(const char *p,int m){ struct w_stat s; (void)m; return info(p,&s,true); }
int w_readlink(const char *p,char *b,int n){ char o[2100]; if(!resolve(p,o,false)){ errno=ENOENT; return -1; } int k=link_at(o); if(k<0){ struct w_stat s; if(!info(p,&s,false)) errno=EINVAL; return -1; } int l=strlen(lt[k]); if(l>n) l=n; memcpy(b,lt[k],l); return l; }
int w_unlink(const char *p){ char o[2100]; wchar_t w[2100]; if(!wpath(p,w,o,false)) return -1; return DeleteFileW(w)?0:fail(); }
int w_rename(const char *a,const char *b){ char o[2100]; wchar_t w[2100],x[2100]; if(!wpath(a,w,o,false)||!wpath(b,x,o,false)) return -1; if(!MoveFileExW(w,x,MOVEFILE_REPLACE_EXISTING)) return fail(); char f[2100],n[2100]; if(resolve(a,f,false)&&resolve(b,n,false)) for(int i=0;i<2048;i++) if(F[i].p&&!strcmp(F[i].p,f)){ free(F[i].p); F[i].p=strdup(n); } return 0; }
int w_mkdir(const char *p,int m){ char o[2100]; wchar_t w[2100]; (void)m; if(!wpath(p,w,o,true)) return -1; return CreateDirectoryW(w,NULL)?0:fail(); }
int w_rmdir(const char *p){ char o[2100]; wchar_t w[2100]; if(!wpath(p,w,o,false)) return -1; return RemoveDirectoryW(w)?0:fail(); }
DIR *w_fdopendir(int fd){ // reads the whole folder at once
  if(fd<0||fd>=2048||!F[fd].dir){ errno=ENOTDIR; return NULL; } DIR *d=calloc(1,sizeof *d); int cap=0; char base[2100],q[4200]; snprintf(base,sizeof base,"%s",F[fd].p); snprintf(q,sizeof q,"%s/*",base); wchar_t w[2200]; wide(q,w,2200);
  #define ADD(nm,ty) do{ if(d->n==cap){ cap=cap?cap*2:64; d->e=realloc(d->e,cap*sizeof *d->e); } struct dirent *e=&d->e[d->n++]; snprintf(e->d_name,sizeof e->d_name,"%s",nm); e->d_type=ty; snprintf(q,sizeof q,"%s/%s",base,e->d_name); e->d_ino=ino(q); }while(0)
  WIN32_FIND_DATAW f; HANDLE h=FindFirstFileW(w,&f); if(h!=INVALID_HANDLE_VALUE){ do{ char n8[1024]; WideCharToMultiByte(CP_UTF8,0,f.cFileName,-1,n8,sizeof n8,NULL,NULL); snprintf(q,sizeof q,"%s/%s",base,n8); if(link_at(q)<0) ADD(n8,f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY?4:8); }while(FindNextFileW(h,&f)); FindClose(h); }
  size_t r=strlen(root),bl=strlen(base); if(!_strnicmp(base,root,r)) for(int i=0;i<nl;i++){ const char *z=strrchr(ln[i],'/'); if(z&&(size_t)(z-ln[i])==bl-r&&!_strnicmp(ln[i],base+r,bl-r)) ADD(z+1,10); }
  _close(fd); note(fd,NULL,false,false); return d; }
struct dirent *w_readdir(DIR *d){ return d->i<d->n?&d->e[d->i++]:NULL; }
int w_closedir(DIR *d){ free(d->e); free(d); return 0; }
char *w_realpath(const char *p,char *x){ (void)x; char o[2100]; wchar_t w[2100],f[2100]; if(p[0]=='/'&&p[1]&&p[2]==':') p++; wide(p,w,2100); if(!GetFullPathNameW(w,2100,f,NULL)||GetFileAttributesW(f)==INVALID_FILE_ATTRIBUTES) return NULL; WideCharToMultiByte(CP_UTF8,0,f,-1,o+1,2099,NULL,NULL); o[0]='/'; for(char *q=o;*q;q++) if(*q=='\\') *q='/'; return strdup(o); }
int w_poll(struct pollfd *p,int n,int ms){ (void)ms; int c=0; for(int i=0;i<n;i++){ HANDLE h=(HANDLE)_get_osfhandle(p[i].fd); DWORD k=1; if(h!=INVALID_HANDLE_VALUE&&GetFileType(h)==FILE_TYPE_PIPE&&(p[i].events&POLLIN)&&PeekNamedPipe(h,NULL,0,NULL,&k,NULL)==0) k=1; p[i].revents=k?p[i].events:0; c+=k!=0; } return c; }
void *w_view(const char *p,void *at,uint64_t off,uint64_t n,bool code){ // part of a file at a fixed place
  static char was[1300]; static HANDLE map[2]; if(strcmp(was,p)){ snprintf(was,sizeof was,"%s",p); map[0]=map[1]=NULL; } HANDLE *m=&map[code]; // (the old ones stay open; there are only a few)
  if(!*m){ char o[2100]; wchar_t w[2100]; if(!wpath(p,w,o,true)) return NULL; HANDLE f=CreateFileW(w,GENERIC_READ|(code?GENERIC_EXECUTE:0),FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL); if(f==INVALID_HANDLE_VALUE) return NULL; *m=CreateFileMappingW(f,NULL,code?PAGE_EXECUTE_WRITECOPY:PAGE_READONLY,0,0,NULL); CloseHandle(f); if(!*m) return NULL; }
  return MapViewOfFileEx(*m,FILE_MAP_READ|(code?FILE_MAP_EXECUTE:0),(DWORD)(off>>32),(DWORD)off,n,at); }
void *w_map(int fd,uint64_t n){ HANDLE m=CreateFileMappingW((HANDLE)_get_osfhandle(fd),NULL,PAGE_READONLY,0,0,NULL); if(!m){ fail(); return MAP_FAILED; } void *v=MapViewOfFile(m,FILE_MAP_READ,0,0,n); if(!v) fail(); CloseHandle(m); return v?v:MAP_FAILED; }
char *w_getenv(const char *k){ wchar_t n[128],v[4096]; wide(k,n,128); DWORD r=GetEnvironmentVariableW(n,v,4096); if(!r||r>=4096) return NULL; char b[8192]; WideCharToMultiByte(CP_UTF8,0,v,-1,b,sizeof b,NULL,NULL); return strdup(b); }
void w_args(int *c,char ***v){ int n; wchar_t **w=CommandLineToArgvW(GetCommandLineW(),&n); if(!w) return; char **a=calloc(n+1,sizeof *a); for(int i=0;i<n;i++){ int l=WideCharToMultiByte(CP_UTF8,0,w[i],-1,NULL,0,NULL,NULL); a[i]=malloc(l); WideCharToMultiByte(CP_UTF8,0,w[i],-1,a[i],l,NULL,NULL); } *c=n; *v=a; _setmode(0,_O_BINARY); _setmode(1,_O_BINARY); _setmode(2,_O_BINARY); }
uint64_t w_now(void){ static LARGE_INTEGER f; LARGE_INTEGER t; if(!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (uint64_t)(t.QuadPart/f.QuadPart)*1000000000ull+(uint64_t)(t.QuadPart%f.QuadPart)*1000000000ull/f.QuadPart; }
int w_nanosleep(uint64_t ns){ static HANDLE h; if(!h){ h=CreateWaitableTimerExW(NULL,NULL,2,TIMER_ALL_ACCESS); if(!h) h=CreateWaitableTimerW(NULL,FALSE,NULL); } LARGE_INTEGER d; d.QuadPart=-(int64_t)(ns/100+1); if(h&&SetWaitableTimer(h,&d,0,NULL,NULL,FALSE)) WaitForSingleObject(h,INFINITE); else Sleep((DWORD)(ns/1000000)+1); return 0; }
int w_memalign(void **p,size_t a,size_t n){ *p=_aligned_malloc(n,a); return *p?0:ENOMEM; }
#endif
