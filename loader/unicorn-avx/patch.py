import sys,os,shutil
# adds AVX to a clean Unicorn 2.1.4 source tree: patch.py UNICORN_DIR
u=sys.argv[1]; here=os.path.dirname(os.path.abspath(__file__))
shutil.copy(here+'/vex_helper.c',u+'/qemu/target/i386/vex_helper.c')
def sub(f,a,b,n=1):
    s=open(u+'/'+f).read()
    if b in s: return
    assert s.count(a)>=1,(f,a); open(u+'/'+f,'w').write(s.replace(a,b,n))
sub('CMakeLists.txt','    qemu/target/i386/fpu_helper.c\n','    qemu/target/i386/fpu_helper.c\n    qemu/target/i386/vex_helper.c\n')
sub('qemu/target/i386/helper.h','DEF_HELPER_2(ldmxcsr, void, env, i32)\n','DEF_HELPER_2(ldmxcsr, void, env, i32)\nDEF_HELPER_3(vex, void, env, i64, tl)\n')
T='qemu/target/i386/translate.c'
sub(T,'''            prefixes |= pp_prefix[vex3 & 3] | PREFIX_VEX;
        }''','''            prefixes |= pp_prefix[vex3 & 3] | PREFIX_VEX;
            if (CODE64(s) && gen_vex(env, s, b, vex3 & 3, rex_w == 1, rex_r, prefixes)) {
                return s->pc;
            }
        }''')
sub(T,'#include "tcg/tcg-op.h"\n','#include "tcg/tcg-op.h"\n#include "tcg/tcg-op-gvec.h"\n')
sub(T,'''/* convert one instruction. s->base.is_jmp is set if the translation must''',r'''/* AVX: everything except the BMI instructions, which the code below handles. */
static bool gen_vex(CPUX86State *env, DisasContext *s, int b, int pp, int w, int rex_r, int prefixes)
{
    TCGContext *tcg_ctx = s->uc->tcg_ctx;
    int map = 1, op = b & 0xff, modrm, mod, reg, rm = 0, imm = 0, idx = 0, sc = 0;
    bool mem = false, hasimm, l = s->vex_l, bmi = false;
    uint64_t k;
    if (b == 0x138 || b == 0x13a) {
        map = b == 0x138 ? 2 : 3;
        op = x86_ldub_code(env, s);
        if (map == 2 && l == 0 && ((op == 0xf5 && pp != 1) || (op == 0xf7 && pp == 0) || (op == 0xf3 && pp == 0))) {
            bmi = true;
        } else if ((map == 2 && op >= 0xf0) || (map == 3 && op == 0xf0)) {
            s->pc--;                /* BMI */
            return false;
        }
    }
    s->prefix = prefixes;
    s->aflag = (prefixes & PREFIX_ADR) ? MO_32 : MO_64;
    s->dflag = MO_32;
    if (map == 1 && op == 0x77) {
        modrm = 0xc0;
    } else {
        modrm = x86_ldub_code(env, s);
    }
    mod = modrm >> 6;
    reg = ((modrm >> 3) & 7) | rex_r;
    hasimm = map == 3 || (map == 1 && ((op >= 0x70 && op <= 0x73) || op == 0xc2 || (op >= 0xc4 && op <= 0xc6)));
    if (mod == 3) {
        rm = (modrm & 7) | REX_B(s);
    } else {
        AddressParts a;
        TCGv ea;
        mem = true;
        s->rip_offset = hasimm;
        a = gen_lea_modrm_0(env, s, modrm);
        if (map == 2 && op >= 0x90 && op <= 0x93) {
            idx = a.index < 0 ? 4 : a.index;
            sc = a.scale;
            a.index = -1;
        }
        ea = gen_lea_modrm_1(s, a);
        gen_lea_v_seg(s, s->aflag, ea, a.def_seg, s->override);
    }
    if (hasimm) {
        imm = x86_ldub_code(env, s);
    }
#define VOFS(n) offsetof(CPUX86State, xmm_regs[n])
#define T0OFS offsetof(CPUX86State, xmm_t0)
    {
        int n = l ? 32 : 16, i;
        int bofs = mem ? T0OFS : VOFS(rm), dofs = VOFS(reg), aofs = VOFS(s->vex_v);
        bool ld = false, st = false;
        int g = -1, vece = 0;
        if (map == 1) {
            if (pp < 2 && (op == 0x10 || op == 0x28)) ld = true;
            if (pp < 2 && (op == 0x11 || op == 0x29)) st = true;
            if ((pp == 1 || pp == 2) && op == 0x6f) ld = true;
            if ((pp == 1 || pp == 2) && op == 0x7f) st = true;
            if (pp < 2) switch (op) { case 0x54: g = 0; break; case 0x55: g = 3; break; case 0x56: g = 1; break; case 0x57: g = 2; break; }
            if (pp == 1) switch (op) {
            case 0xdb: g = 0; break; case 0xeb: g = 1; break; case 0xef: g = 2; break; case 0xdf: g = 3; break;
            case 0xfc: case 0xfd: case 0xfe: g = 4; vece = op - 0xfc; break; case 0xd4: g = 4; vece = 3; break;
            case 0xf8: case 0xf9: case 0xfa: case 0xfb: g = 5; vece = op - 0xf8; break;
            case 0x74: case 0x75: case 0x76: g = 6; vece = op - 0x74; break;
            case 0x64: case 0x65: case 0x66: g = 7; vece = op - 0x64; break;
            }
        }
        if (st && mem) {
            for (i = 0; i < n; i += 16) {
                tcg_gen_ld_i64(tcg_ctx, s->tmp1_i64, tcg_ctx->cpu_env, dofs + i);
                tcg_gen_qemu_st_i64(tcg_ctx, s->tmp1_i64, s->A0, s->mem_index, MO_LEQ);
                tcg_gen_addi_tl(tcg_ctx, s->A0, s->A0, 8);
                tcg_gen_ld_i64(tcg_ctx, s->tmp1_i64, tcg_ctx->cpu_env, dofs + i + 8);
                tcg_gen_qemu_st_i64(tcg_ctx, s->tmp1_i64, s->A0, s->mem_index, MO_LEQ);
                if (i + 16 < n) tcg_gen_addi_tl(tcg_ctx, s->A0, s->A0, 8);
            }
            return true;
        }
        if (st) { tcg_gen_gvec_mov(tcg_ctx, 3, VOFS(rm), dofs, n, 32); return true; }
        if ((ld || g >= 0) && mem) {
            for (i = 0; i < n; i += 8) {
                tcg_gen_qemu_ld_i64(tcg_ctx, s->tmp1_i64, s->A0, s->mem_index, MO_LEQ);
                tcg_gen_st_i64(tcg_ctx, s->tmp1_i64, tcg_ctx->cpu_env, T0OFS + i);
                if (i + 8 < n) tcg_gen_addi_tl(tcg_ctx, s->A0, s->A0, 8);
            }
        }
        if (ld) { tcg_gen_gvec_mov(tcg_ctx, 3, dofs, bofs, n, 32); return true; }
        switch (g) {
        case 0: tcg_gen_gvec_and(tcg_ctx, 3, dofs, aofs, bofs, n, 32); return true;
        case 1: tcg_gen_gvec_or(tcg_ctx, 3, dofs, aofs, bofs, n, 32); return true;
        case 2: tcg_gen_gvec_xor(tcg_ctx, 3, dofs, aofs, bofs, n, 32); return true;
        case 3: tcg_gen_gvec_andc(tcg_ctx, 3, dofs, bofs, aofs, n, 32); return true;
        case 4: tcg_gen_gvec_add(tcg_ctx, vece, dofs, aofs, bofs, n, 32); return true;
        case 5: tcg_gen_gvec_sub(tcg_ctx, vece, dofs, aofs, bofs, n, 32); return true;
        case 6: tcg_gen_gvec_cmp(tcg_ctx, TCG_COND_EQ, vece, dofs, aofs, bofs, n, 32); return true;
        case 7: tcg_gen_gvec_cmp(tcg_ctx, TCG_COND_GT, vece, dofs, aofs, bofs, n, 32); return true;
        }
    }
    k = op | map << 8 | pp << 10 | (int)l << 12 | w << 13 | (int)mem << 14 | s->vex_v << 16 | reg << 20 | rm << 24;
    k |= (uint64_t)(imm | idx << 8 | sc << 12) << 32;
    if (bmi) k |= 1ull << 63;
    {
        TCGv_i64 kk = tcg_const_i64(tcg_ctx, k);
        if (!mem) tcg_gen_movi_tl(tcg_ctx, s->A0, 0);
        gen_helper_vex(tcg_ctx, tcg_ctx->cpu_env, kk, s->A0);
        tcg_temp_free_i64(tcg_ctx, kk);
    }
    if ((map == 1 && (op == 0x2e || op == 0x2f)) || (map == 2 && (op == 0x0e || op == 0x0f || op == 0x17)) || (map == 3 && op >= 0x60 && op <= 0x63) || (bmi && pp == 0)) {
        set_cc_op(s, CC_OP_EFLAGS);
    }
    return true;
}

/* convert one instruction. s->base.is_jmp is set if the translation must''')
sub('qemu/target/i386/cpu.h','    ZMMReg xmm_regs[CPU_NB_REGS == 8 ? 8 : 32];','    ZMMReg xmm_regs[CPU_NB_REGS == 8 ? 8 : 32] __attribute__((aligned(16)));')

# the approximate reciprocals exactly as Intel processors give them, and DPPS's real order of additions
for f in ('approx.h','rcp_tab.h'): shutil.copy(here+'/'+f,u+'/qemu/target/i386/'+f)
O='qemu/target/i386/ops_sse.h'
s=open(u+'/'+O).read()
if 'intel_rcp' not in s:
    import re
    s=s.replace('void helper_rsqrtps(','#include "approx.h"\n#define AP(n,f) d->ZMM_S(n) = make_float32(f(float32_val(s->ZMM_S(n))))\nvoid helper_rsqrtps(',1)
    for n,f in (('rsqrt','intel_rsqrt'),('rcp','intel_rcp')):
        for k,c in (('ps',4),('ss',1)):
            a=s.index('void helper_%s%s('%(n,k)); b=s.index('{',a); e=s.index('\n}\n',a)
            s=s[:b]+'{\n    '+' '.join('AP(%d, %s);'%(i,f) for i in range(c))+s[e:]
    a=s.index('void glue(helper_dpps, SUFFIX)'); b=s.index('{',a); e=s.index('    d->ZMM_S(0) = (mask & (1 << 0))',a)
    s=s[:b]+"""{
    float_status *st = &env->sse_status;
    float32 p[4], iresult;
    int i;
    for (i = 0; i < 4; i++) {
        p[i] = (mask & (16 << i)) ? float32_mul(d->ZMM_S(i), s->ZMM_S(i), st) : float32_zero;
    }
    iresult = float32_add(float32_add(p[0], p[1], st), float32_add(p[2], p[3], st), st);
"""+s[e:]
    open(u+'/'+O,'w').write(s)
# string compare: extreme lengths, and matches that run off the end of the register
sub(O,'''    int val;

    /* Presence of REX.W is indicated by a bit higher than 7 set */
    if (ctrl >> 8) {
        val = abs1((int64_t)env->regs[reg]);
    } else {
        val = abs1((int32_t)env->regs[reg]);
    }
''','''    int64_t x = (ctrl >> 8) ? (int64_t)env->regs[reg] : (int32_t)env->regs[reg];
    int val = (x > 16 || x < -16) ? 17 : x < 0 ? (int)-x : (int)x;
''')
sub(O,'''        for (j = valids - validd; j >= 0; j--) {
            res <<= 1;
            v = 1;
            for (i = validd; i >= 0; i--) {''','''        for (j = valids == upper ? valids : valids - validd; j >= 0; j--) {
            res <<= 1;
            v = 1;
            for (i = MIN(valids - j, validd); i >= 0; i--) {''')
# results must not spill into the upper half of a register, and PHADD/PHSUB must work with one register used twice
s=open(u+'/'+O).read()
if 'SSE_SET' not in s:
    import re
    s=s.replace('*d = r;','SSE_SET(d, r);')
    s=re.sub(r'(void glue\(helper_ph(?:add|sub)(?:w|d|sw), SUFFIX\)\(CPUX86State \*env, Reg \*d, Reg \*s\)\n\{\n)',r'\1    Reg same = *s;\n    s = &same;\n\n',s)
    s=s.replace('#if SHIFT == 0\n','#undef SSE_SET\n#define SSE_SET(d, r) memcpy((d), &(r), 8 << SHIFT)\n#if SHIFT == 0\n',1)
    open(u+'/'+O,'w').write(s)

# a processor clock that counts nanoseconds on every host
sub('qemu/target/i386/misc_helper.c','    val = cpu_get_tsc(env) + env->tsc_offset;','''    { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); val = ts.tv_sec * 1000000000ull + ts.tv_nsec; }''',2)

# Apple Silicon / ARM64 code generator: shifting or rotating by zero made an invalid instruction
A='qemu/tcg/aarch64/tcg-target.inc.c'
sub(A,'tcg_out_ubfm(s, ext, rd, rn, bits - (m & max), max - (m & max));','tcg_out_ubfm(s, ext, rd, rn, (bits - (m & max)) & max, max - (m & max));')
sub(A,'tcg_out_extr(s, ext, rd, rn, rn, bits - (m & max));','tcg_out_extr(s, ext, rd, rn, rn, (bits - (m & max)) & max);')

# speed: the stop request is already checked between blocks, so do not call a function after every memory access as well
sub('qemu/tcg/tcg-op.c','''    if (tcg_ctx->uc->no_exit_request) {
        return;
    }
''','''    if (!tcg_ctx->uc->hooks_count[UC_HOOK_CODE_IDX]) {
        return;
    }
''')
# speed: only pages mapped as code need the slow, checked write path
sub('qemu/accel/tcg/cputlb.c','            !(tlbe->addr_code != -1) &&','            !(mr && (mr->perms & UC_PROT_EXEC)) &&')
# the Windows C library rounds fmaf twice; use the exact software version there
sub('qemu/fpu/softfloat.c','static bool force_soft_fma;','''#ifdef _WIN32
static bool force_soft_fma = true;
#else
static bool force_soft_fma;
#endif''')
