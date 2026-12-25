#pragma once
#include "loader.h"
#define MAXTH 256
enum { RUN, BLOCK, DEAD };
typedef struct { int cls,nr; uint64_t a[12]; int64_t ret; uint64_t ret2; int err; bool retry,woken,noret; } Call;
typedef struct Th { void *ctx; int tid; uint32_t port; int state; bool started,pending,relaunch; uint64_t start[8],gs; Call call;
  int wk; uint64_t key,key2; uint64_t deadline; int64_t wval; uint64_t self; bool isw; uint64_t wstack; int wqos; void *kq; uint32_t wkev; uint32_t rport; } Th;
extern Th ths[]; extern int nths; extern Th *cur; extern char root[]; extern char store[]; extern int exitcode; extern bool exiting;
void kcall(Th*); void kern_init(void); void kern_wait(void); void kern_poll(void); void cpu_yield(void); void cpu_result(Th*); void set_gs(uint64_t); Th *thread_new(void); uint64_t now_ns(void); void nap(uint64_t ns);
