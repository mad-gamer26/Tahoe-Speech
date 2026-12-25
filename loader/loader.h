#pragma once
#ifdef _WIN32
#include "win.h"
#endif
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
extern uint64_t arena_base;
#define ARENA_BASE arena_base
extern uint64_t arena_size;
#define ARENA_SIZE arena_size // address space, used only as touched: 256 GB; 64 GB on phones, many of which give a program only 512 GB or less, and for ARM code
#define HEAP_BASE  (arena_base+0x100000000ull)
#define LIB_BASE   (arena_base+0x20000000ull)
#define LIB_END    (arena_base+0xe0000000ull)
#define COMMPAGE   0x7fffffe00000ull
extern uint64_t gpm; // size of a page for Apple's code, less 1: 4 KB for Intel code, 16 KB for ARM
#define PG(x) (((x)+gpm)&~gpm)
typedef struct { uint64_t a,n; uint8_t *h; int prot; } Map;
extern Map maps[]; extern int nmaps; extern uint64_t cache_base,cache_end; extern int64_t cache_slide; extern int verbose;
typedef struct { uint8_t *b; uint64_t n,c,p; bool out,bad; } Tape; void tp(Tape*,void*,uint64_t); // the warm picture (snap.c): values go to it or come from it
#define TV(x) tp(t,&(x),sizeof(x))
void die(const char*,...) __attribute__((noreturn,format(printf,1,2)));
void add_map(uint64_t,uint64_t,uint8_t*,int);
void *g2h(uint64_t);
uint64_t vm_alloc(uint64_t hint,uint64_t n,uint64_t mask,int prot,int tag,bool fixed);
uint64_t vm_file(int fd,const char *path,int64_t off,uint64_t n,int64_t size,int prot); void vm_free(uint64_t,uint64_t); void vm_zero(uint64_t,uint64_t); void vm_prot(uint64_t,uint64_t,int); bool vm_region(uint64_t*,uint64_t*,int*,int*);
extern void (*exec_changed)(uint64_t,uint64_t,bool); void mem_init(void); void cache_open(const char*); void dump_guest(void);
