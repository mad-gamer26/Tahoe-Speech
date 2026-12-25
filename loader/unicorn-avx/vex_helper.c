/* AVX, AVX2, FMA and F16C for Unicorn 2.1.4's x86 emulator, which has none and
 * silently runs 128-bit forms as two-operand SSE. Little-endian hosts only. */
#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/exec-all.h"
#include "exec/helper-proto.h"
#include "exec/cpu_ldst.h"
#include "fpu/softfloat.h"

typedef union { ZMMReg z[1]; uint64_t q[8]; uint32_t d[16]; uint16_t w[32]; uint8_t b[64]; int64_t sq[8]; int32_t sd[16]; int16_t sw[32]; int8_t sb[64]; } V;
typedef void (*F3)(CPUX86State *, ZMMReg *, ZMMReg *);
#define X(n) helper_##n##_xmm
/* plain "dst = src1 OP src2" on each 128-bit half, by prefix (none, 66, F3, F2) */
static const F3 M1[4][256] = {
  { [0x58]=helper_addps,[0x59]=helper_mulps,[0x5c]=helper_subps,[0x5d]=helper_minps,[0x5e]=helper_divps,[0x5f]=helper_maxps },
  { [0x58]=helper_addpd,[0x59]=helper_mulpd,[0x5c]=helper_subpd,[0x5d]=helper_minpd,[0x5e]=helper_divpd,[0x5f]=helper_maxpd,
    [0x60]=X(punpcklbw),[0x61]=X(punpcklwd),[0x62]=X(punpckldq),[0x63]=X(packsswb),[0x64]=X(pcmpgtb),[0x65]=X(pcmpgtw),[0x66]=X(pcmpgtl),[0x67]=X(packuswb),
    [0x68]=X(punpckhbw),[0x69]=X(punpckhwd),[0x6a]=X(punpckhdq),[0x6b]=X(packssdw),[0x6c]=X(punpcklqdq),[0x6d]=X(punpckhqdq),
    [0x74]=X(pcmpeqb),[0x75]=X(pcmpeqw),[0x76]=X(pcmpeql),[0x7c]=helper_haddpd,[0x7d]=helper_hsubpd,[0xd0]=helper_addsubpd,
    [0xd4]=X(paddq),[0xd5]=X(pmullw),[0xd8]=X(psubusb),[0xd9]=X(psubusw),[0xda]=X(pminub),[0xdb]=X(pand),[0xdc]=X(paddusb),[0xdd]=X(paddusw),[0xde]=X(pmaxub),[0xdf]=X(pandn),
    [0xe0]=X(pavgb),[0xe3]=X(pavgw),[0xe4]=X(pmulhuw),[0xe5]=X(pmulhw),[0xe8]=X(psubsb),[0xe9]=X(psubsw),[0xea]=X(pminsw),[0xeb]=X(por),[0xec]=X(paddsb),[0xed]=X(paddsw),[0xee]=X(pmaxsw),[0xef]=X(pxor),
    [0xf4]=X(pmuludq),[0xf5]=X(pmaddwd),[0xf6]=X(psadbw),[0xf8]=X(psubb),[0xf9]=X(psubw),[0xfa]=X(psubl),[0xfb]=X(psubq),[0xfc]=X(paddb),[0xfd]=X(paddw),[0xfe]=X(paddl) },
  { [0x51]=helper_sqrtss,[0x52]=helper_rsqrtss,[0x53]=helper_rcpss,[0x58]=helper_addss,[0x59]=helper_mulss,[0x5a]=helper_cvtss2sd,[0x5c]=helper_subss,[0x5d]=helper_minss,[0x5e]=helper_divss,[0x5f]=helper_maxss },
  { [0x51]=helper_sqrtsd,[0x58]=helper_addsd,[0x59]=helper_mulsd,[0x5a]=helper_cvtsd2ss,[0x5c]=helper_subsd,[0x5d]=helper_minsd,[0x5e]=helper_divsd,[0x5f]=helper_maxsd,
    [0x7c]=helper_haddps,[0x7d]=helper_hsubps,[0xd0]=helper_addsubps },
};
static const F3 M2[256] = { [0x00]=X(pshufb),[0x01]=X(phaddw),[0x02]=X(phaddd),[0x03]=X(phaddsw),[0x04]=X(pmaddubsw),[0x05]=X(phsubw),[0x06]=X(phsubd),[0x07]=X(phsubsw),
  [0x08]=X(psignb),[0x09]=X(psignw),[0x0a]=X(psignd),[0x0b]=X(pmulhrsw),[0x28]=X(pmuldq),[0x29]=X(pcmpeqq),[0x2b]=X(packusdw),[0x37]=X(pcmpgtq),
  [0x38]=X(pminsb),[0x39]=X(pminsd),[0x3a]=X(pminuw),[0x3b]=X(pminud),[0x3c]=X(pmaxsb),[0x3d]=X(pmaxsd),[0x3e]=X(pmaxuw),[0x3f]=X(pmaxud),[0x40]=X(pmulld),
  [0xdc]=X(aesenc),[0xdd]=X(aesenclast),[0xde]=X(aesdec),[0xdf]=X(aesdeclast) };
/* one-operand forms on each half */
static const F3 U1[4][256] = { { [0x51]=helper_sqrtps,[0x52]=helper_rsqrtps,[0x53]=helper_rcpps,[0x5b]=helper_cvtdq2ps }, { [0x51]=helper_sqrtpd,[0x5b]=helper_cvtps2dq }, { [0x5b]=helper_cvttps2dq }, { 0 } };
static const F3 U2[256] = { [0x1c]=X(pabsb),[0x1d]=X(pabsw),[0x1e]=X(pabsd),[0x41]=X(phminposuw),[0xdb]=X(aesimc) };

static void rd(CPUX86State *env, target_ulong a, int n, V *v, uintptr_t ra)
{
    int i;
    for (i = 0; i + 8 <= n; i += 8) v->q[i / 8] = cpu_ldq_data_ra(env, a + i, ra);
    if (n & 4) v->d[i / 4] = cpu_ldl_data_ra(env, a + i, ra);
    else if (n & 2) v->w[i / 2] = cpu_lduw_data_ra(env, a + i, ra);
    else if (n & 1) v->b[i] = cpu_ldub_data_ra(env, a + i, ra);
}
static void wrm(CPUX86State *env, target_ulong a, int n, V *v, uintptr_t ra)
{
    int i;
    for (i = 0; i + 8 <= n; i += 8) cpu_stq_data_ra(env, a + i, v->q[i / 8], ra);
    if (n & 4) cpu_stl_data_ra(env, a + i, v->d[i / 4], ra);
    else if (n & 2) cpu_stw_data_ra(env, a + i, v->w[i / 2], ra);
    else if (n & 1) cpu_stb_data_ra(env, a + i, v->b[i], ra);
}
static bool pred(int rel, int p)
{
    static const uint8_t T[16] = { 2,1,3,8,13,14,12,7,10,9,11,0,5,6,4,15 };
    return (T[p & 15] >> rel) & 1;
}
static int rel32(float32 a, float32 b, float_status *s) { return float32_compare_quiet(a, b, s) + 1; }
static int rel64(float64 a, float64 b, float_status *s) { return float64_compare_quiet(a, b, s) + 1; }

void helper_vex(CPUX86State *env, uint64_t k, target_ulong ea)
{
    uintptr_t ra = GETPC();
    int op = k & 255, map = (k >> 8) & 3, pp = (k >> 10) & 3, L = (k >> 12) & 1, W = (k >> 13) & 1, mem = (k >> 14) & 1;
    int vn = (k >> 16) & 15, rg = (k >> 20) & 15, rm = (k >> 24) & 15, imm = (k >> 32) & 255, i, j, n = L ? 32 : 16, nl = L + 1;
    float_status *st = &env->sse_status;
    V *D = (V *)&env->xmm_regs[rg], *A = (V *)&env->xmm_regs[vn], *B = (V *)&env->xmm_regs[rm], m, r;
    F3 f; int sz = n;
    memset(&r, 0, sizeof r);
#define SRC(bytes) do { if (mem) { memset(&m, 0, 32); rd(env, ea, (bytes), &m, ra); B = &m; } } while (0)
#define LANE(v, l) ((ZMMReg *)&(v).q[(l) * 2])
#define DONE do { memcpy(D, &r, 32); return; } while (0)
#define GPR(x, val) env->regs[x] = (val)

    if (k >> 63) { /* BMI1/BMI2 forms that the original translation gets wrong for some counts */
        uint64_t a = mem ? (W ? cpu_ldq_data_ra(env, ea, ra) : cpu_ldl_data_ra(env, ea, ra)) : env->regs[rm], c = env->regs[vn], v = 0; int bits = W ? 64 : 32;
        if (!W) { a = (uint32_t)a; }
        if (op == 0xf7) { int sh = c & 255, len = (c >> 8) & 255; v = sh >= bits ? 0 : a >> sh; if (len < bits) v &= (1ull << len) - 1; env->cc_src = v ? 0 : CC_Z; }
        else if (op == 0xf3) { int g = rg & 7; v = g == 1 ? a & (a - 1) : g == 2 ? a ^ (a - 1) : a & -a; if (!W) v = (uint32_t)v; env->cc_src = (v ? 0 : CC_Z) | ((v >> (bits - 1)) & 1 ? CC_S : 0) | ((g == 3) == (a != 0) ? CC_C : 0); GPR(vn, v); return; }
        else if (pp == 0) { int x = c & 255; v = x >= bits ? a : a & ((1ull << x) - 1); env->cc_src = (v ? 0 : CC_Z) | ((v >> (bits - 1)) & 1 ? CC_S : 0) | (x >= bits ? CC_C : 0); }
        else { if (!W) c = (uint32_t)c; int q = 0; for (i = 0; i < bits; i++) if ((a >> i) & 1) { if (pp == 3) v |= ((c >> q) & 1) << i; else v |= ((c >> i) & 1) << q; q++; } }
        GPR(rg, v); return;
    }
    if (map == 1 && (f = M1[pp][op])) {
        if (pp >= 2 && op < 0x60) { SRC(pp == 2 ? 4 : 8); nl = 1; } else SRC(sz);
        V s; memset(&s, 0, sizeof s); memcpy(&r, A, 16 * nl); memcpy(&s, B, 16 * nl);
        for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&a, LANE(r, i), 16); memcpy(&b, LANE(s, i), 16); f(env, &a, &b); memcpy(LANE(r, i), &a, 16); }
        DONE;
    }
    if (map == 2 && pp == 1 && (f = M2[op])) {
        SRC(sz); V s; memcpy(&r, A, 16 * nl); memcpy(&s, B, 16 * nl);
        for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&a, LANE(r, i), 16); memcpy(&b, LANE(s, i), 16); f(env, &a, &b); memcpy(LANE(r, i), &a, 16); }
        DONE;
    }
    if ((map == 1 && (f = U1[pp][op])) || (map == 2 && pp == 1 && (f = U2[op]))) {
        SRC(sz); V s; memcpy(&s, B, 16 * nl);
        for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&b, LANE(s, i), 16); memset(&a, 0, 16); f(env, &a, &b); memcpy(LANE(r, i), &a, 16); }
        DONE;
    }
    if (map == 1) switch (op) {
    case 0x10: if (pp < 2) { SRC(n); memcpy(&r, B, n); DONE; }
        if (mem) { SRC(pp == 2 ? 4 : 8); memcpy(&r, B, 16); DONE; }
        memcpy(&r, A, 16); if (pp == 2) r.d[0] = B->d[0]; else r.q[0] = B->q[0]; DONE;
    case 0x11: if (pp < 2) { if (mem) wrm(env, ea, n, D, ra); else { memcpy(&r, D, n); memcpy(B, &r, 32); } return; }
        if (mem) { wrm(env, ea, pp == 2 ? 4 : 8, D, ra); return; }
        memcpy(&r, A, 16); if (pp == 2) r.d[0] = D->d[0]; else r.q[0] = D->q[0]; memcpy(B, &r, 32); return;
    case 0x28: case 0x6f: SRC(n); memcpy(&r, B, n); DONE;
    case 0x29: case 0x7f: case 0x2b: case 0xe7: if (mem) wrm(env, ea, n, D, ra); else { memcpy(&r, D, n); memcpy(B, &r, 32); } return;
    case 0x7e: if (pp == 2) { SRC(8); r.q[0] = B->q[0]; DONE; }
        if (mem) wrm(env, ea, W ? 8 : 4, D, ra); else GPR(rm, W ? D->q[0] : D->d[0]); return;
    case 0x6e: if (mem) { rd(env, ea, W ? 8 : 4, &r, ra); } else if (W) r.q[0] = env->regs[rm]; else r.d[0] = env->regs[rm]; DONE;
    case 0xd6: if (mem) wrm(env, ea, 8, D, ra); else { r.q[0] = D->q[0]; memcpy(B, &r, 32); } return;
    case 0x12: if (pp == 2) { SRC(n); for (i = 0; i < n / 4; i++) r.d[i] = B->d[i & ~1]; DONE; }
        if (pp == 3) { SRC(L ? 32 : 8); for (i = 0; i < n / 8; i++) r.q[i] = B->q[i & ~1]; DONE; }
        r.q[1] = A->q[1]; if (mem) { rd(env, ea, 8, &m, ra); r.q[0] = m.q[0]; } else r.q[0] = B->q[1]; DONE;
    case 0x16: if (pp == 2) { SRC(n); for (i = 0; i < n / 4; i++) r.d[i] = B->d[i | 1]; DONE; }
        r.q[0] = A->q[0]; SRC(8); r.q[1] = B->q[0]; DONE;
    case 0x13: wrm(env, ea, 8, D, ra); return;
    case 0x17: r.q[0] = D->q[1]; wrm(env, ea, 8, &r, ra); return;
    case 0x14: case 0x15: SRC(n); j = op & 1;
        for (i = 0; i < nl; i++) { if (pp == 1) { r.q[i * 2] = A->q[i * 2 + j]; r.q[i * 2 + 1] = B->q[i * 2 + j]; }
            else { r.d[i * 4] = A->d[i * 4 + 2 * j]; r.d[i * 4 + 1] = B->d[i * 4 + 2 * j]; r.d[i * 4 + 2] = A->d[i * 4 + 2 * j + 1]; r.d[i * 4 + 3] = B->d[i * 4 + 2 * j + 1]; } } DONE;
    case 0x54: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = A->q[i] & B->q[i]; DONE;
    case 0x55: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = ~A->q[i] & B->q[i]; DONE;
    case 0x56: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = A->q[i] | B->q[i]; DONE;
    case 0x57: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = A->q[i] ^ B->q[i]; DONE;
    case 0x2a: { int64_t s; if (mem) { rd(env, ea, W ? 8 : 4, &m, ra); s = W ? m.sq[0] : m.sd[0]; } else s = W ? (int64_t)env->regs[rm] : (int32_t)env->regs[rm];
        memcpy(&r, A, 16); if (pp == 2) r.d[0] = float32_val(int64_to_float32(s, st)); else r.q[0] = float64_val(int64_to_float64(s, st)); DONE; }
    case 0x2c: case 0x2d: { SRC(pp == 2 ? 4 : 8); ZMMReg *z = (ZMMReg *)B; uint64_t v;
        if (op == 0x2c) v = pp == 2 ? (W ? (uint64_t)helper_cvttss2sq(env, z) : (uint32_t)helper_cvttss2si(env, z)) : (W ? (uint64_t)helper_cvttsd2sq(env, z) : (uint32_t)helper_cvttsd2si(env, z));
        else v = pp == 2 ? (W ? (uint64_t)helper_cvtss2sq(env, z) : (uint32_t)helper_cvtss2si(env, z)) : (W ? (uint64_t)helper_cvtsd2sq(env, z) : (uint32_t)helper_cvtsd2si(env, z));
        GPR(rg, v); return; }
    case 0x2e: SRC(pp ? 8 : 4); if (pp) helper_ucomisd(env, (ZMMReg *)D, (ZMMReg *)B); else helper_ucomiss(env, (ZMMReg *)D, (ZMMReg *)B); return;
    case 0x2f: SRC(pp ? 8 : 4); if (pp) helper_comisd(env, (ZMMReg *)D, (ZMMReg *)B); else helper_comiss(env, (ZMMReg *)D, (ZMMReg *)B); return;
    case 0x50: { uint32_t v = 0; if (pp) for (i = 0; i < n / 8; i++) v |= (uint32_t)(B->q[i] >> 63) << i; else for (i = 0; i < n / 4; i++) v |= (B->d[i] >> 31) << i; GPR(rg, v); return; }
    case 0xd7: { uint32_t v = 0; for (i = 0; i < n; i++) v |= (uint32_t)(B->b[i] >> 7) << i; GPR(rg, v); return; }
    case 0x5a: if (pp == 0) { SRC(n / 2); for (i = 0; i < n / 8; i++) r.q[i] = float64_val(float32_to_float64(make_float32(B->d[i]), st)); }
        else { SRC(n); for (i = 0; i < n / 8; i++) r.d[i] = float32_val(float64_to_float32(make_float64(B->q[i]), st)); } DONE;
    case 0xe6: if (pp == 2) { SRC(n / 2); for (i = 0; i < n / 8; i++) r.q[i] = float64_val(int32_to_float64(B->sd[i], st)); DONE; }
        SRC(n); { V s; memcpy(&s, B, 32); for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&b, LANE(s, i), 16); if (pp == 1) helper_cvttpd2dq(env, &a, &b); else helper_cvtpd2dq(env, &a, &b); r.q[i] = a.ZMM_Q(0); } } DONE;
    case 0x70: SRC(n); for (i = 0; i < nl; i++) { V *s = B; int o = i * 4;
            if (pp == 1) for (j = 0; j < 4; j++) r.d[o + j] = s->d[o + ((imm >> (2 * j)) & 3)];
            else { r.q[i * 2 + (pp == 3)] = s->q[i * 2 + (pp == 3)]; int h = i * 8 + (pp == 2 ? 4 : 0); for (j = 0; j < 4; j++) r.w[h + j] = s->w[h + ((imm >> (2 * j)) & 3)]; } } DONE;
    case 0x71: case 0x72: case 0x73: { int g = rg & 7; memcpy(&r, B, n); /* the result goes to vvvv */
        for (i = 0; i < n; ) {
            if (op == 0x71) { j = i / 2; r.w[j] = g == 4 ? (uint16_t)(r.sw[j] >> (imm > 15 ? 15 : imm)) : imm > 15 ? 0 : g == 2 ? r.w[j] >> imm : (uint16_t)(r.w[j] << imm); i += 2; }
            else if (op == 0x72) { j = i / 4; r.d[j] = g == 4 ? (uint32_t)(r.sd[j] >> (imm > 31 ? 31 : imm)) : imm > 31 ? 0 : g == 2 ? r.d[j] >> imm : r.d[j] << imm; i += 4; }
            else if (g == 2 || g == 6) { j = i / 8; r.q[j] = imm > 63 ? 0 : g == 2 ? r.q[j] >> imm : r.q[j] << imm; i += 8; }
            else { uint8_t t[16]; int c = imm > 15 ? 16 : imm; memcpy(t, &r.b[i], 16); for (j = 0; j < 16; j++) r.b[i + j] = g == 3 ? (j + c < 16 ? t[j + c] : 0) : (j >= c ? t[j - c] : 0); i += 16; }
        }
        memcpy(A, &r, 32); return; }
    case 0xd1: case 0xd2: case 0xd3: case 0xe1: case 0xe2: case 0xf1: case 0xf2: case 0xf3: { SRC(16); uint64_t c = B->q[0]; memcpy(&r, A, n);
        for (i = 0; i < n / 2 && (op & 15) == 1; i++) r.w[i] = op == 0xe1 ? (uint16_t)(r.sw[i] >> (c > 15 ? 15 : c)) : c > 15 ? 0 : op == 0xd1 ? r.w[i] >> c : (uint16_t)(r.w[i] << c);
        for (i = 0; i < n / 4 && (op & 15) == 2; i++) r.d[i] = op == 0xe2 ? (uint32_t)(r.sd[i] >> (c > 31 ? 31 : c)) : c > 31 ? 0 : op == 0xd2 ? r.d[i] >> c : r.d[i] << c;
        for (i = 0; i < n / 8 && (op & 15) == 3; i++) r.q[i] = c > 63 ? 0 : op == 0xd3 ? r.q[i] >> c : r.q[i] << c; DONE; }
    case 0x77: for (i = 0; i < 16; i++) memset((uint8_t *)&env->xmm_regs[i] + (L ? 0 : 16), 0, L ? 32 : 16); return;
    case 0xae: if ((rg & 7) == 2) { rd(env, ea, 4, &m, ra); helper_ldmxcsr(env, m.d[0]); } else { m.d[0] = env->mxcsr; wrm(env, ea, 4, &m, ra); } return;
    case 0xc2: SRC(pp == 2 ? 4 : pp == 3 ? 8 : n); if (pp >= 2) memcpy(&r, A, 16);
        if (pp == 0 || pp == 2) for (i = 0; i < (pp ? 1 : n / 4); i++) r.d[i] = pred(rel32(make_float32(A->d[i]), make_float32(B->d[i]), st), imm) ? ~0u : 0;
        else for (i = 0; i < (pp == 3 ? 1 : n / 8); i++) r.q[i] = pred(rel64(make_float64(A->q[i]), make_float64(B->q[i]), st), imm) ? ~0ull : 0; DONE;
    case 0xc4: memcpy(&r, A, 16); if (mem) { rd(env, ea, 2, &m, ra); r.w[imm & 7] = m.w[0]; } else r.w[imm & 7] = env->regs[rm]; DONE;
    case 0xc5: GPR(rg, B->w[imm & 7]); return;
    case 0xc6: SRC(n); for (i = 0; i < nl; i++) if (pp) { r.q[i * 2] = A->q[i * 2 + ((imm >> (i * 2)) & 1)]; r.q[i * 2 + 1] = B->q[i * 2 + ((imm >> (i * 2 + 1)) & 1)]; }
            else for (j = 0; j < 4; j++) r.d[i * 4 + j] = (j < 2 ? A : B)->d[i * 4 + ((imm >> (2 * j)) & 3)]; DONE;
    case 0xf0: rd(env, ea, n, &r, ra); DONE;
    case 0xf7: for (i = 0; i < 16; i++) if (B->b[i] & 0x80) cpu_stb_data_ra(env, env->regs[R_EDI] + i, D->b[i], ra); return;
    }
    if (map == 2 && op >= 0x96 && op <= 0xbf && (op & 15) >= 6) { /* fused multiply-add */
        int lo = op & 15, sc = lo >= 8 && (lo & 1), cnt = sc ? 1 : n / (W ? 8 : 4), o = op >> 4; SRC(sc ? (W ? 8 : 4) : n);
        if (sc) memcpy(&r, D, 16);
        for (i = 0; i < cnt; i++) { int fl = 0; if (lo == 6) fl = (i & 1) ? 0 : float_muladd_negate_c; else if (lo == 7) fl = (i & 1) ? float_muladd_negate_c : 0;
            else { if (lo == 10 || lo == 11 || lo >= 14) fl |= float_muladd_negate_c; if (lo >= 12) fl |= float_muladd_negate_product; }
            if (W) { uint64_t a = D->q[i], v = A->q[i], b = B->q[i], x = o == 9 ? a : v, y = o == 10 ? a : b, z = o == 9 ? v : o == 10 ? b : a; r.q[i] = float64_val(float64_muladd(make_float64(x), make_float64(y), make_float64(z), fl, st)); }
            else { uint32_t a = D->d[i], v = A->d[i], b = B->d[i], x = o == 9 ? a : v, y = o == 10 ? a : b, z = o == 9 ? v : o == 10 ? b : a; r.d[i] = float32_val(float32_muladd(make_float32(x), make_float32(y), make_float32(z), fl, st)); } }
        DONE;
    }
    if (map == 2) switch (op) {
    case 0x0c: SRC(n); for (i = 0; i < n / 4; i++) r.d[i] = A->d[(i & ~3) + (B->d[i] & 3)]; DONE;
    case 0x0d: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = A->q[(i & ~1) + ((B->q[i] >> 1) & 1)]; DONE;
    case 0x0e: case 0x0f: case 0x17: { uint64_t z = 0, c = 0, M = op == 0x0e ? 0x8000000080000000ull : op == 0x0f ? 0x8000000000000000ull : ~0ull; SRC(n);
        for (i = 0; i < n / 8; i++) { z |= D->q[i] & B->q[i] & M; c |= ~D->q[i] & B->q[i] & M; } env->cc_src = (z ? 0 : CC_Z) | (c ? 0 : CC_C); return; }
    case 0x13: SRC(n / 2); for (i = 0; i < n / 4; i++) r.d[i] = float32_val(float16_to_float32(make_float16(B->w[i]), true, st)); DONE;
    case 0x16: case 0x36: SRC(32); for (i = 0; i < 8; i++) r.d[i] = B->d[A->d[i] & 7]; DONE;
    case 0x18: case 0x58: SRC(4); for (i = 0; i < n / 4; i++) r.d[i] = B->d[0]; DONE;
    case 0x19: case 0x59: SRC(8); for (i = 0; i < n / 8; i++) r.q[i] = B->q[0]; DONE;
    case 0x1a: case 0x5a: SRC(16); for (i = 0; i < 4; i++) r.q[i] = B->q[i & 1]; DONE;
    case 0x78: SRC(1); memset(&r, B->b[0], n); DONE;
    case 0x79: SRC(2); for (i = 0; i < n / 2; i++) r.w[i] = B->w[0]; DONE;
    case 0x2a: rd(env, ea, n, &r, ra); DONE;
#define EXT(cnt, dst, src, bytes) SRC(bytes); for (i = 0; i < (cnt); i++) r.dst[i] = B->src[i]; DONE
    case 0x20: EXT(n / 2, sw, sb, n / 2); case 0x21: EXT(n / 4, sd, sb, n / 4); case 0x22: EXT(n / 8, sq, sb, n / 8); case 0x23: EXT(n / 4, sd, sw, n / 2); case 0x24: EXT(n / 8, sq, sw, n / 4); case 0x25: EXT(n / 8, sq, sd, n / 2);
    case 0x30: EXT(n / 2, w, b, n / 2); case 0x31: EXT(n / 4, d, b, n / 4); case 0x32: EXT(n / 8, q, b, n / 8); case 0x33: EXT(n / 4, d, w, n / 2); case 0x34: EXT(n / 8, q, w, n / 4); case 0x35: EXT(n / 8, q, d, n / 2);
    case 0x2c: case 0x8c: case 0x2d: if (op == 0x2d || (op == 0x8c && W)) { for (i = 0; i < n / 8; i++) if (A->q[i] >> 63) r.q[i] = cpu_ldq_data_ra(env, ea + i * 8, ra); }
        else for (i = 0; i < n / 4; i++) if (A->d[i] >> 31) r.d[i] = cpu_ldl_data_ra(env, ea + i * 4, ra); DONE;
    case 0x2e: case 0x8e: case 0x2f: if (op == 0x2f || (op == 0x8e && W)) { for (i = 0; i < n / 8; i++) if (A->q[i] >> 63) cpu_stq_data_ra(env, ea + i * 8, D->q[i], ra); }
        else for (i = 0; i < n / 4; i++) if (A->d[i] >> 31) cpu_stl_data_ra(env, ea + i * 4, D->d[i], ra); return;
    case 0x45: SRC(n); if (W) for (i = 0; i < n / 8; i++) r.q[i] = B->q[i] > 63 ? 0 : A->q[i] >> B->q[i]; else for (i = 0; i < n / 4; i++) r.d[i] = B->d[i] > 31 ? 0 : A->d[i] >> B->d[i]; DONE;
    case 0x46: SRC(n); for (i = 0; i < n / 4; i++) r.sd[i] = A->sd[i] >> (B->d[i] > 31 ? 31 : B->d[i]); DONE;
    case 0x47: SRC(n); if (W) for (i = 0; i < n / 8; i++) r.q[i] = B->q[i] > 63 ? 0 : A->q[i] << B->q[i]; else for (i = 0; i < n / 4; i++) r.d[i] = B->d[i] > 31 ? 0 : A->d[i] << B->d[i]; DONE;
    case 0x90: case 0x91: case 0x92: case 0x93: { V *I = (V *)&env->xmm_regs[(k >> 40) & 15]; int sc = (k >> 44) & 3, qi = op & 1, cnt = (W || qi) ? n / 8 : n / 4;
        memcpy(&r, D, (W || !qi) ? n : n / 2); if (!W && qi) memset(&r.d[cnt], 0, 32 - cnt * 4);
        for (i = 0; i < cnt; i++) { target_ulong a = ea + ((target_ulong)(qi ? I->sq[i] : (int64_t)I->sd[i]) << sc); if (W) { if (A->q[i] >> 63) r.q[i] = cpu_ldq_data_ra(env, a, ra); } else if (A->d[i] >> 31) r.d[i] = cpu_ldl_data_ra(env, a, ra); }
        memset(A, 0, 32); DONE; }
    }
    if (map == 3) { F3 dummy = 0; (void)dummy; switch (op) {
    case 0x00: case 0x01: SRC(32); for (i = 0; i < 4; i++) r.q[i] = B->q[(imm >> (2 * i)) & 3]; DONE;
    case 0x02: case 0x0c: SRC(n); for (i = 0; i < n / 4; i++) r.d[i] = ((imm >> i) & 1 ? B : A)->d[i]; DONE;
    case 0x0d: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = ((imm >> i) & 1 ? B : A)->q[i]; DONE;
    case 0x0e: SRC(n); for (i = 0; i < n / 2; i++) r.w[i] = ((imm >> (i & 7)) & 1 ? B : A)->w[i]; DONE;
    case 0x04: SRC(n); for (i = 0; i < n / 4; i++) r.d[i] = B->d[(i & ~3) + ((imm >> (2 * (i & 3))) & 3)]; DONE;
    case 0x05: SRC(n); for (i = 0; i < n / 8; i++) r.q[i] = B->q[(i & ~1) + ((imm >> i) & 1)]; DONE;
    case 0x06: case 0x46: SRC(32); for (i = 0; i < 2; i++) { int c = imm >> (4 * i); if (!(c & 8)) memcpy(&r.q[i * 2], &(c & 2 ? B : A)->q[(c & 1) * 2], 16); } DONE;
    case 0x08: case 0x09: SRC(n); { V s; memcpy(&s, B, 32); for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&b, LANE(s, i), 16); if (op == 8) helper_roundps_xmm(env, &a, &b, imm); else helper_roundpd_xmm(env, &a, &b, imm); memcpy(LANE(r, i), &a, 16); } } DONE;
    case 0x0a: case 0x0b: SRC(op == 0x0a ? 4 : 8); { ZMMReg a, b; memcpy(&a, A, 16); memcpy(&b, B, 16); if (op == 0x0a) helper_roundss_xmm(env, &a, &b, imm); else helper_roundsd_xmm(env, &a, &b, imm); memcpy(&r, &a, 16); } DONE;
    case 0x0f: SRC(n); for (i = 0; i < nl; i++) { uint8_t t[48]; memset(t, 0, 48); memcpy(t, &B->q[i * 2], 16); memcpy(t + 16, &A->q[i * 2], 16); if (imm < 32) memcpy(&r.q[i * 2], t + imm, 16); } DONE;
    case 0x14: if (mem) { m.b[0] = D->b[imm & 15]; wrm(env, ea, 1, &m, ra); } else GPR(rm, D->b[imm & 15]); return;
    case 0x15: if (mem) { m.w[0] = D->w[imm & 7]; wrm(env, ea, 2, &m, ra); } else GPR(rm, D->w[imm & 7]); return;
    case 0x16: if (W) { m.q[0] = D->q[imm & 1]; if (mem) wrm(env, ea, 8, &m, ra); else GPR(rm, m.q[0]); } else { m.d[0] = D->d[imm & 3]; if (mem) wrm(env, ea, 4, &m, ra); else GPR(rm, m.d[0]); } return;
    case 0x17: m.d[0] = D->d[imm & 3]; if (mem) wrm(env, ea, 4, &m, ra); else GPR(rm, m.d[0]); return;
    case 0x18: case 0x38: SRC(16); { V s; memcpy(&s, B, 16); memcpy(&r, A, 32); memcpy(&r.q[(imm & 1) * 2], &s, 16); } DONE;
    case 0x19: case 0x39: memcpy(&r, &D->q[(imm & 1) * 2], 16); if (mem) wrm(env, ea, 16, &r, ra); else memcpy(B, &r, 32); return;
    case 0x1d: { float_status t = *st; if (!(imm & 4)) set_float_rounding_mode(imm & 3, &t); t.flush_to_zero = 0; for (i = 0; i < n / 4; i++) r.w[i] = float16_val(float32_to_float16(make_float32(D->d[i]), true, &t)); if (mem) wrm(env, ea, n / 2, &r, ra); else memcpy(B, &r, 32); return; }
    case 0x20: memcpy(&r, A, 16); if (mem) { rd(env, ea, 1, &m, ra); r.b[imm & 15] = m.b[0]; } else r.b[imm & 15] = env->regs[rm]; DONE;
    case 0x21: { uint32_t s; if (mem) { rd(env, ea, 4, &m, ra); s = m.d[0]; } else s = B->d[(imm >> 6) & 3]; memcpy(&r, A, 16); r.d[(imm >> 4) & 3] = s; for (i = 0; i < 4; i++) if ((imm >> i) & 1) r.d[i] = 0; DONE; }
    case 0x22: memcpy(&r, A, 16); if (W) { if (mem) { rd(env, ea, 8, &m, ra); r.q[imm & 1] = m.q[0]; } else r.q[imm & 1] = env->regs[rm]; } else { if (mem) { rd(env, ea, 4, &m, ra); r.d[imm & 3] = m.d[0]; } else r.d[imm & 3] = env->regs[rm]; } DONE;
    case 0x40: case 0x41: case 0x42: case 0x44: SRC(n); { V s; memcpy(&r, A, n); memcpy(&s, B, n); for (i = 0; i < nl; i++) { ZMMReg a, b; memcpy(&a, LANE(r, i), 16); memcpy(&b, LANE(s, i), 16); int c = op == 0x42 && i ? imm >> 3 : imm;
            if (op == 0x40) helper_dpps_xmm(env, &a, &b, c); else if (op == 0x41) helper_dppd_xmm(env, &a, &b, c); else if (op == 0x42) helper_mpsadbw_xmm(env, &a, &b, c & 7); else helper_pclmulqdq_xmm(env, &a, &b, c); memcpy(LANE(r, i), &a, 16); } } DONE;
    case 0x4a: case 0x4b: case 0x4c: { V *Q = (V *)&env->xmm_regs[imm >> 4]; SRC(n); if (op == 0x4a) for (i = 0; i < n / 4; i++) r.d[i] = (Q->d[i] >> 31 ? B : A)->d[i]; else if (op == 0x4b) for (i = 0; i < n / 8; i++) r.q[i] = (Q->q[i] >> 63 ? B : A)->q[i]; else for (i = 0; i < n; i++) r.b[i] = (Q->b[i] >> 7 ? B : A)->b[i]; DONE; }
    case 0x60: case 0x61: case 0x62: case 0x63: SRC(16); { ZMMReg a, b; memcpy(&a, D, 16); memcpy(&b, B, 16);
        if (op == 0x60) helper_pcmpestrm_xmm(env, &a, &b, imm | W << 8); else if (op == 0x61) helper_pcmpestri_xmm(env, &a, &b, imm | W << 8); else if (op == 0x62) helper_pcmpistrm_xmm(env, &a, &b, imm); else helper_pcmpistri_xmm(env, &a, &b, imm); if (!(op & 1)) memset((uint8_t *)&env->xmm_regs[0] + 16, 0, 16); } return;
    case 0xdf: SRC(16); { ZMMReg a, b; memcpy(&b, B, 16); helper_aeskeygenassist_xmm(env, &a, &b, imm); memcpy(&r, &a, 16); } DONE;
    } }
    raise_exception_ra(env, EXCP06_ILLOP, ra);
}
