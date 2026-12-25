// Fetches one web file with the system's curl, printing "progress BYTES TOTAL" lines. A partly finished file is carried on.
// With TAHOE_WATCH=1, closing standard input (or sending any line) cancels. Returns 0, curl's own error number, -1 (no curl) or -2 (cancelled).
#include "loader.h"
#include <fcntl.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
extern char **environ;
#endif
static int64_t fsize(const char *p){ struct stat s; return stat(p,&s)?0:s.st_size; }
void nap(uint64_t ns);
long host_fetch(const char *url,const char *out,const char *body,const char *ca,int64_t size){
  if(strncmp(url,"https://",8)) return 3; if(size&&fsize(out)==size) return 0; if(size&&fsize(out)>size) unlink(out);
  const char *a[32]; int n=0; a[n++]="curl"; a[n++]="-fsSL"; a[n++]="--proto"; a[n++]="=https"; a[n++]="--retry"; a[n++]="5"; a[n++]="--connect-timeout"; a[n++]="20"; a[n++]="--speed-limit"; a[n++]="1000"; a[n++]="--speed-time"; a[n++]="60"; if(size){ a[n++]="-C"; a[n++]="-"; }
  char b[1600]; if(body){ a[n++]="-H"; a[n++]="Content-Type: application/json"; a[n++]="--data-binary"; snprintf(b,sizeof b,"@%s",body); a[n++]=b; } if(ca){ a[n++]="--cacert"; a[n++]=ca; } a[n++]="-o"; a[n++]=out; a[n++]=url; a[n]=NULL;
  bool watch=getenv("TAHOE_WATCH")!=NULL,cancel=false; int64_t last=-1; long rc=-1; fflush(stdout);
#ifdef _WIN32
  char cl[8192]; int k=0; for(int i=0;i<n;i++) k+=snprintf(cl+k,sizeof cl-k,"%s\"%s\"",i?" ":"",a[i]); wchar_t w[8192],sys[600]; MultiByteToWideChar(CP_UTF8,0,cl,-1,w,8192); GetSystemDirectoryW(sys,500); wcscat(sys,L"\\curl.exe");
  STARTUPINFOW si={sizeof si}; PROCESS_INFORMATION pi; HANDLE job=CreateJobObjectW(NULL,NULL); JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl={0}; jl.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(job,JobObjectExtendedLimitInformation,&jl,sizeof jl); // curl ends if this program does
  if(!CreateProcessW(GetFileAttributesW(sys)==INVALID_FILE_ATTRIBUTES?NULL:sys,w,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi)){ CloseHandle(job); return -1; } AssignProcessToJobObject(job,pi.hProcess);
  for(;;){ DWORD r=WaitForSingleObject(pi.hProcess,250); if(size){ int64_t s=fsize(out); if(s!=last){ last=s; printf("progress %lld %lld\n",(long long)s,(long long)size); fflush(stdout); } } if(r==WAIT_OBJECT_0) break; if(watch){ struct pollfd p={0,POLLIN}; if(poll(&p,1,0)!=0){ cancel=true; TerminateProcess(pi.hProcess,1); WaitForSingleObject(pi.hProcess,3000); break; } } }
  DWORD x=1; GetExitCodeProcess(pi.hProcess,&x); rc=x; CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(job);
#else
#ifdef __ANDROID__
  if(getenv("TAHOE_FETCH")){ // inside an app there is no curl: the app fetches the file and answers with a number, or with "stop" when the person cancelled
    printf("fetch %s\t%s\t%s\t%s\t%lld\n",url,out,body?body:"",ca?ca:"",(long long)size); fflush(stdout); char l[64]; int k=0; while(k<63&&read(0,l+k,1)==1&&l[k]!='\n') k++; l[k]=0; if(!strcmp(l,"stop")) return -2; rc=k?atoi(l):1; if(!rc&&size&&fsize(out)!=size) return 18; return rc; }
  pid_t pid=fork(); if(pid<0) return -1; if(!pid){ execvp("curl",(char**)a); _exit(127); } int st=0;
#else
  pid_t pid; if(posix_spawnp(&pid,"curl",NULL,NULL,(char**)a,environ)) return -1; int st=0;
#endif
  for(;;){ int r=0; for(int i=0;i<25&&!(r=waitpid(pid,&st,WNOHANG));i++) nap(10000000); if(size){ int64_t s=fsize(out); if(s!=last){ last=s; printf("progress %lld %lld\n",(long long)s,(long long)size); fflush(stdout); } } if(r) break; if(watch){ struct pollfd p={0,POLLIN}; if(poll(&p,1,0)>0){ cancel=true; kill(pid,SIGTERM); waitpid(pid,&st,0); break; } } }
  rc=WIFEXITED(st)?WEXITSTATUS(st):1; if(rc==127) rc=-1;
#endif
  if(cancel) return -2; if(!rc&&size&&fsize(out)!=size) return 18; return rc; }
