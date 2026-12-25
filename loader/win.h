// Windows stand-ins for the Unix file and memory calls the loader uses (included first, by loader.h)
#pragma once
#define __USE_MINGW_ANSI_STDIO 1
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <time.h>
#undef stat
#undef lseek
#undef ftruncate
#undef fstat
#undef lstat
#undef S_ISLNK
#undef S_ISSOCK
#undef S_ISBLK
struct w_stat { uint32_t st_mode; uint32_t st_nlink; uint64_t st_ino; int64_t st_size,st_blocks; int64_t st_atime_,st_mtime_,st_ctime_; };
#define st_atime st_atime_
#define st_mtime st_mtime_
#define st_ctime st_ctime_
#define S_ISLNK(m) (((m)&0xf000)==0xa000)
#define S_ISSOCK(m) 0
#define S_ISBLK(m) 0
#define O_CLOEXEC 0
#ifndef O_DIRECTORY
#define O_DIRECTORY 0x1000000
#endif
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_PRIVATE 2
#define MAP_FAILED ((void*)-1)
#define POLLIN 1
struct pollfd { int fd; short events,revents; };
struct iovec { void *iov_base; size_t iov_len; };
struct dirent { uint64_t d_ino; int d_type; char d_name[1024]; };
typedef struct WDir { struct dirent *e; int n,i; } DIR;
int w_open(const char*,int,...); int w_close(int); int w_dup(int); int w_dup2(int,int); int w_stat(const char*,struct w_stat*); int w_lstat(const char*,struct w_stat*); int w_fstat(int,struct w_stat*);
int64_t w_read(int,void*,uint64_t); int64_t w_write(int,const void*,uint64_t); int64_t w_pread(int,void*,uint64_t,int64_t); int64_t w_pwrite(int,const void*,uint64_t,int64_t); int64_t w_readv(int,struct iovec*,int); int64_t w_writev(int,struct iovec*,int);
int w_access(const char*,int); int w_readlink(const char*,char*,int); int w_unlink(const char*); int w_rename(const char*,const char*); int w_mkdir(const char*,int); int w_rmdir(const char*);
DIR *w_fdopendir(int); struct dirent *w_readdir(DIR*); int w_closedir(DIR*); char *w_realpath(const char*,char*); int w_poll(struct pollfd*,int,int); void *w_map(int fd,uint64_t n); void *w_mapcode(const char *path,void *at,uint64_t n); char *w_getenv(const char*); void w_args(int*,char***);
int w_nanosleep(uint64_t ns); uint64_t w_now(void); int w_memalign(void**,size_t,size_t);
#define open w_open
#define close w_close
#define dup w_dup
#define dup2 w_dup2
#define stat w_stat
#define lstat w_lstat
#define fstat w_fstat
#define read w_read
#define write w_write
#define pread w_pread
#define pwrite w_pwrite
#define readv w_readv
#define writev w_writev
#define access w_access
#define readlink w_readlink
#define unlink w_unlink
#define rename w_rename
#define mkdir w_mkdir
#define rmdir w_rmdir
#define fdopendir w_fdopendir
#define readdir w_readdir
#define closedir w_closedir
#define telldir(d) ((d)->i)
#define seekdir(d,p) ((d)->i=(int)(p))
#define rewinddir(d) ((d)->i=0)
#define realpath w_realpath
#define poll w_poll
#define getenv w_getenv
#define posix_memalign w_memalign
#define lseek(f,o,w) _lseeki64(f,o,w)
#define ftruncate(f,n) (_chsize_s(f,n)?-1:0)
#define fsync(f) _commit(f)
#define mmap(a,n,p,f,fd,o) w_map(fd,n)
#define munmap(a,n) UnmapViewOfFile(a)
