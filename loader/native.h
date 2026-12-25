#pragma once
#include "loader.h"
// Runs Apple's Intel code directly on an Intel or AMD processor. See native.c.
typedef struct { uint64_t r[16],rip,fl; uint64_t pad[14]; _Alignas(64) uint8_t xs[1024]; } NCtx; // r is in the processor's own order: ax cx dx bx sp bp si di 8..15
extern bool native; extern uint32_t native_low; // native_low: address of the small area below 2 GB that everything can reach
bool ncpu_touch(uint64_t a); bool ncpu_probe(const char *sites); void ncpu_setup(const char *sites); void ncpu_scan(uint64_t a,uint64_t n); void ncpu_run(void); NCtx *ncpu_ctx(void); void ncpu_gs(uint64_t gs,bool save); uint64_t ncpu_now(void); void ncpu_clock(uint8_t *commpage);
