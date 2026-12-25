#pragma once
#include "loader.h"
// Runs Apple's Intel code directly on an Intel or AMD processor. See native.c.
#ifndef __aarch64__
typedef struct { uint64_t r[16],rip,fl; uint64_t pad[14]; _Alignas(64) uint8_t xs[1024]; } NCtx; // r is in the processor's own order: ax cx dx bx sp bp si di 8..15
#endif
#if defined(__aarch64__)
typedef struct { uint64_t r[31],sp,pc,fl,fpcr,fpsr,tsd,pad; _Alignas(16) uint8_t v[512]; } NCtx; // see arm.c
extern bool arm; extern uint64_t arm_host[]; bool arm_probe(void); void arm_isle(uint64_t a); const uint8_t *cache_src(uint64_t a,uint64_t *n); void arm_libs(const uint8_t *table,int n,int64_t slide); void arm_cached(uint64_t a,uint64_t n); void arm_code(uint64_t a,uint64_t n); uint64_t arm_ticks(void); uint64_t arm_ns(uint64_t ticks); uint64_t arm_tk(uint64_t ns); void arm_timebase(uint32_t *n,uint32_t *d);
#else
#define arm false
static inline bool arm_probe(void){ return false; } static inline void arm_isle(uint64_t a){} static inline void arm_libs(const uint8_t *t,int n,int64_t s){} static inline void arm_cached(uint64_t a,uint64_t n){} static inline void arm_code(uint64_t a,uint64_t n){} static inline uint64_t arm_ticks(void){ return 0; } static inline uint64_t arm_ns(uint64_t t){ return t; } static inline uint64_t arm_tk(uint64_t t){ return t; } static inline void arm_timebase(uint32_t *n,uint32_t *d){ *n=*d=1; }
#endif
extern bool native; extern uint32_t native_low; // native_low: address of the small area below 2 GB that everything can reach
bool ncpu_touch(uint64_t a); bool ncpu_probe(const char *sites); void ncpu_setup(const char *sites); void ncpu_scan(uint64_t a,uint64_t n); void ncpu_run(void); NCtx *ncpu_ctx(void); void ncpu_gs(uint64_t gs,bool save); uint64_t ncpu_now(void); void ncpu_clock(uint8_t *commpage);
