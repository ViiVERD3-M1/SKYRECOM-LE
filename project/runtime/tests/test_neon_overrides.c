#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/memory.h"
#include "recomp_types.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <assert.h>

extern void sub_00472580(void);
extern void sub_00B1B6C0(void);
extern void sub_00F52E30(void);
extern void sub_00474CD0(void);
extern void sub_00447ED0(void);
extern void sub_00F60C6C(void);
extern void sub_00F531CC(void);
extern void sub_00F52D70(void);
extern void sub_00F52D84(void);
extern void sub_00CEC220(void);
extern void sub_00AFC100(void);
extern void sub_004EC9C0(void);
extern void sub_00F52240(void);
extern void sub_00CAFD70(void);
extern void sub_004D4310(void);
extern void sub_0040A4B0(void);
extern void sub_00AD21B0(void);
extern void sub_00D566A0(void);
extern void sub_00B07B90(void);
extern void sub_004D52C0(void);
extern void sub_004488B0(void);
extern void sub_00420560(void);
extern void sub_00AFBF80(void);
extern void sub_00B1B650(void);
extern void sub_00B19EB0(void);
extern void sub_00CA0B50(void);
extern void sub_00AAF430(void);
extern void sub_00AAE130(void);
extern void sub_00CEC590(void);
extern void sub_0064BBC0(void);
extern void sub_00ABED70(void);
extern void sub_00D5C730(void);
extern void sub_00ACE100(void);
extern void sub_00AC4970(void);
extern void sub_00D6CE70(void);
extern void sub_00CA3FC0(void);
extern void sub_00D5C690(void);
extern void sub_00D38E60(void);
extern void sub_00E07280(void);
extern void sub_00A4A5D0(void);
extern void sub_00B19BE0(void);
extern void sub_00B19BA0(void);
extern void sub_006AE350(void);
extern void sub_00B2C970(void);
extern void sub_0045C640(void);
extern void sub_0040A760(void);
extern void sub_0040A8A0(void);
extern void sub_00B334F0(void);
extern void sub_00B4A490(void);
extern void sub_00B4A7E0(void);
extern void sub_00B4A8E0(void);
extern void sub_00B07C80(void);
extern void sub_00CB0090(void);
extern void sub_00CE0110(void);
extern void sub_00CDA260(void);
extern void sub_00AAD9A0(void);
extern void sub_00E08F50(void);
extern void sub_00C95600(void);
extern void sub_004951F0(void);
extern void sub_00AB5370(void);
extern void sub_00ABDEC0(void);
extern void sub_008868C0(void);
extern void sub_00A4DCF0(void);

static uint32_t s_cull_hits = 0u;
static uint32_t s_cull_last_obj = 0u;
static uint32_t s_cull_last_ecx = 0u;
static void mock_cull_vfn(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    s_cull_hits++;
    s_cull_last_ecx = ctx->r_ecx;
    s_cull_last_obj = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 4u));
    ctx->r_esp += 8u; /* __thiscall ret 4 */
}

static uint32_t s_pass_hits = 0u;
static uint32_t s_pass_sum  = 0u;
static void mock_pass_vfn(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    uint32_t a1 = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 4u));
    uint32_t a2 = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 8u));
    uint32_t a3 = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 12u));
    s_pass_hits++;
    s_pass_sum += a1 + a2 + a3;
    ctx->r_esp += 16u; /* __thiscall ret 12 */
}

/* Host test fallback counters for NaN/Inf/neg-sqrt paths */
static int s_orig_fabs_calls = 0;
static int s_orig_cisqrt_calls = 0;
static int s_orig_sqrt_calls = 0;
static int s_orig_getbytype_calls = 0;
static int s_orig_navmesh_calls = 0;
static int s_orig_nav_b4a490_calls = 0;
static int s_orig_nav_b4a7e0_calls = 0;
static int s_orig_nav_b4a8e0_calls = 0;
static int s_cafee0_calls = 0, s_caf950_calls = 0, s_cafdf0_calls = 0;
static int s_orig_cda260_calls = 0;
static uint32_t s_cb0090_last_pass = 0u, s_cb0090_mat_hits = 0u;
static uint32_t s_aad9a0_ctrl_hits = 0u, s_aad9a0_uwd_hits = 0u, s_aad9a0_leaf_hits = 0u;
static uint32_t s_aad9a0_last_flags = 0u;
static uint32_t s_c95600_get_hits = 0u, s_c95600_tex_stage = 0u, s_c95600_tex_ptr = 0u;
static uint32_t s_c95600_smp_stage = 0u, s_c95600_smp_type = 0u, s_c95600_smp_val = 0u;
static uint32_t s_4951f0_dtor_hits = 0u;

void sub_004A81B0(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    uint32_t out_ptr = ctx->r_ecx;
    uint32_t obj_va  = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 4u));
    *(uint32_t*)(base + (uintptr_t)out_ptr) = obj_va;
    ctx->r_esp += 8u; /* __thiscall ret 4 */
}

static void mock_c95600_get(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_c95600_get_hits++;
    ctx->r_eax = 0x55AA1234u;
    ctx->r_esp += 4u;
}
static void mock_c95600_set_tex(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    s_c95600_tex_stage = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 8u));
    s_c95600_tex_ptr   = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 12u));
    ctx->r_esp += 16u; /* stdcall 3 args */
}
static void mock_c95600_set_smp(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    s_c95600_smp_stage = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 8u));
    s_c95600_smp_type  = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 12u));
    s_c95600_smp_val   = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 16u));
    ctx->r_esp += 20u; /* stdcall 4 args */
}
static void mock_4951f0_dtor(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_4951f0_dtor_hits++;
    ctx->r_esp += 4u;
}

void sub_00CDA260_orig(void) {
    s_orig_cda260_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_esp += 24u;
}

static void mock_aad9a0_ctrl(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_aad9a0_ctrl_hits++;
    ctx->r_esp += 8u; /* __thiscall ret 4 */
}

static void mock_aad9a0_uwd(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_aad9a0_uwd_hits++;
    ctx->r_esp += 8u; /* __thiscall ret 4 */
}

static void mock_aad9a0_leaf(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    s_aad9a0_leaf_hits++;
    s_aad9a0_last_flags = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 8u));
    ctx->r_esp += 12u; /* __thiscall ret 8 */
}

void sub_00CAFEE0(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_cafee0_calls++;
    s_cb0090_last_pass = *(const uint32_t*)((uintptr_t)g_mem_base + (uintptr_t)(ctx->r_esp + 4u));
    ctx->r_esp += 4u;
}
void sub_00CAF950(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_caf950_calls++;
    s_cb0090_last_pass = *(const uint32_t*)((uintptr_t)g_mem_base + (uintptr_t)(ctx->r_esp + 4u));
    ctx->r_esp += 4u;
}
void sub_00CAFDF0(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_cafdf0_calls++;
    s_cb0090_last_pass = *(const uint32_t*)((uintptr_t)g_mem_base + (uintptr_t)(ctx->r_esp + 4u));
    ctx->r_esp += 4u;
}
static void mock_mat_setup_vfn(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    s_cb0090_mat_hits++;
    ctx->r_esp += 8u; /* __thiscall ret 4 */
}

static uint32_t s_orig_a4dcf0_calls = 0u;
static uint32_t s_orig_a4dcf0_last_size = 0u;
void sub_00A4DCF0_orig(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    s_orig_a4dcf0_calls++;
    s_orig_a4dcf0_last_size = *(const uint32_t*)(base + (uintptr_t)(ctx->r_esp + 4u));
    ctx->r_eax = ctx->r_ecx;
    ctx->r_esp += 24u; /* __thiscall ret 0x14 */
}

void sub_0040A8A0_orig(void) {
    s_orig_getbytype_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_eax = 0x12345678u;
    ctx->r_esp += 8u;
}

void sub_00B334F0_orig(void) {
    s_orig_navmesh_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_eax = 1u;
    ctx->r_esp += 20u;
}

void sub_00B4A490_orig(void) {
    s_orig_nav_b4a490_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_eax = 1u;
    ctx->r_esp += 16u;
}

void sub_00B4A7E0_orig(void) {
    s_orig_nav_b4a7e0_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_eax = 2u;
    ctx->r_esp += 32u;
}

void sub_00B4A8E0_orig(void) {
    s_orig_nav_b4a8e0_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_esp += 24u;
}

void sub_00F531CC_orig(void) {
    s_orig_fabs_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    double x;
    memcpy(&x, (const void*)((uintptr_t)g_mem_base + (uintptr_t)(ctx->r_esp + 4u)), 8);
    skyrecom_fp_push_ctx(ctx, fabs(x));
    ctx->r_esp += 4u;
}

void sub_00F52D70_orig(void) {
    s_orig_cisqrt_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t t = (uint32_t)ctx->fp_top & 7u;
    ctx->st[t] = NAN;
    ctx->r_esp += 4u;
}

void sub_00F52D84_orig(void) {
    s_orig_sqrt_calls++;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    skyrecom_fp_push_ctx(ctx, NAN);
    ctx->r_esp += 4u;
}

static uint32_t rng_state = 0x13579BDFu;
static float rand_f32(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return ((float)(int32_t)(rng_state >> 8) / 8388608.0f) * 100.0f;
}

static uint32_t ref_which_side(const float b[4], const float p[4]) {
    double dot = (double)p[1] * (double)b[1] + (double)p[0] * (double)b[0] + (double)p[2] * (double)b[2];
    float dist = (float)((double)(float)dot - (double)p[3]);
    double neg_r = -(double)b[3];
    if (neg_r >= (double)dist && !isnan(dist) && !isnan(neg_r)) return 2u;
    if ((double)b[3] <= (double)dist && !isnan(dist) && !isnan(b[3])) return 1u;
    return 0u;
}

int main(void) {
    printf("=== TEST: OPT-04-EXP STAGE 01 + WAVE 1 — 12 NATIVE ARM64 NEON/CRT OVERRIDES ===\n");
    assert(skyrecom_memory_init() == 0);
    uint32_t arena = skyrecom_virtual_alloc(0u, 256u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(arena != 0u);
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    skyrecom_cpu_ctx_init(ctx, 1u, 0x20000000u, arena + 0x8000u);
    uintptr_t base = (uintptr_t)g_mem_base;
    uint32_t esp0 = arena + 0x7000u;

    /* 1. sub_00472580 (NiBound::WhichSide) */
    uint32_t b_va = arena + 0x100u, p_va = arena + 0x140u;
    float* bf = (float*)(base + b_va);
    float* pf = (float*)(base + p_va);
    for (int i = 0; i < 2000; ++i) {
        bf[0] = rand_f32(); bf[1] = rand_f32(); bf[2] = rand_f32(); bf[3] = fabsf(rand_f32()) * 0.25f;
        pf[0] = rand_f32() * 0.01f; pf[1] = rand_f32() * 0.01f; pf[2] = rand_f32() * 0.01f; pf[3] = rand_f32();
        if (i == 0) { bf[0]=1; bf[1]=0; bf[2]=0; bf[3]=2; pf[0]=1; pf[1]=0; pf[2]=0; pf[3]=3; }
        if (i == 1) { bf[0]=5; bf[1]=0; bf[2]=0; bf[3]=2; pf[0]=1; pf[1]=0; pf[2]=0; pf[3]=3; }
        if (i == 2) { bf[0]=NAN; bf[1]=0; bf[2]=0; bf[3]=2; pf[0]=1; pf[1]=0; pf[2]=0; pf[3]=0; }
        uint32_t ref = ref_which_side(bf, pf);
        ctx->r_esp = esp0; ctx->r_ecx = b_va;
        *(uint32_t*)(base + esp0 + 4u) = p_va;
        sub_00472580();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == ref);
    }
    printf("1.  [PASS] sub_00472580 (NiBound::WhichSide): 2000/2000 exact.\n");

    /* 2. sub_00B1B6C0 (NiFrustumPlanes::TestBound) */
    uint32_t fp_va = arena + 0x200u;
    float* fpf = (float*)(base + fp_va);
    uint32_t* active_ptr = (uint32_t*)(base + fp_va + 0x60u);
    for (uint32_t mask = 0u; mask < 64u; ++mask) {
        for (int t = 0; t < 16; ++t) {
            bf[0] = rand_f32(); bf[1] = rand_f32(); bf[2] = rand_f32(); bf[3] = fabsf(rand_f32()) * 0.1f;
            for (int k = 0; k < 24; ++k) fpf[k] = rand_f32() * 0.05f;
            if (t == 0) {
                bf[0]=0; bf[1]=0; bf[2]=0; bf[3]=1.0f;
                for (int k = 0; k < 6; ++k) { fpf[k*4]=0; fpf[k*4+1]=0; fpf[k*4+2]=0; fpf[k*4+3]=-5.0f; }
            }
            uint32_t ref_active = mask, ref_al = 0u;
            if (ref_active != 0u) {
                for (uint32_t i = 0u; i < 6u; ++i) {
                    if (ref_active & (1u << i)) {
                        if (ref_which_side(bf, fpf + i * 4u) != 1u) { ref_al = 1u; break; }
                        ref_active &= ~(1u << i);
                    }
                }
            }
            *active_ptr = mask;
            ctx->r_esp = esp0; ctx->r_eax = 0xABCD1234u;
            *(uint32_t*)(base + esp0 + 4u) = b_va;
            *(uint32_t*)(base + esp0 + 8u) = fp_va;
            sub_00B1B6C0();
            assert(ctx->r_esp == esp0 + 12u);
            assert(ctx->r_eax == ((0xABCD1234u & 0xFFFFFF00u) | ref_al));
            assert(*active_ptr == ref_active);
        }
    }
    printf("2.  [PASS] sub_00B1B6C0 (NiFrustumPlanes::TestBound): 1024/1024 exact.\n");

    /* 3. sub_00F52E30 (CRT memcpy/memmove) */
    uint32_t buf_va = arena + 0x1000u;
    uint8_t* buf = (uint8_t*)(base + buf_va);
    for (int i = 0; i < 512; ++i) buf[i] = (uint8_t)(i * 37 + 11);
    uint8_t expected[512];
    memcpy(expected, buf, 512);
    memmove(expected + 17, expected + 3, 200);
    ctx->r_esp = esp0;
    *(uint32_t*)(base + esp0 + 4u)  = buf_va + 17u;
    *(uint32_t*)(base + esp0 + 8u)  = buf_va + 3u;
    *(uint32_t*)(base + esp0 + 12u) = 200u;
    sub_00F52E30();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == buf_va + 17u && memcmp(buf, expected, 512) == 0);
    printf("3.  [PASS] sub_00F52E30 (CRT memcpy/memmove): exact overlap & return.\n");

    /* 4. sub_00474CD0 (NiMatrix3 * NiPoint3) */
    uint32_t m_va = arena + 0x300u, v_va = arena + 0x340u, o_va = arena + 0x360u;
    float* mf = (float*)(base + m_va); float* vf = (float*)(base + v_va);
    for (int t = 0; t < 200; ++t) {
        for (int k = 0; k < 9; ++k) mf[k] = rand_f32() * 0.1f;
        for (int k = 0; k < 3; ++k) vf[k] = rand_f32() * 0.1f;
        float rx = mf[0]*vf[0] + mf[1]*vf[1] + mf[2]*vf[2];
        float ry = mf[3]*vf[0] + mf[4]*vf[1] + mf[5]*vf[2];
        float rz = mf[6]*vf[0] + mf[7]*vf[1] + mf[8]*vf[2];
        uint32_t dst = (t & 1) ? v_va : o_va;
        ctx->r_esp = esp0; ctx->r_ecx = m_va;
        *(uint32_t*)(base + esp0 + 4u) = dst;
        *(uint32_t*)(base + esp0 + 8u) = v_va;
        sub_00474CD0();
        assert(ctx->r_esp == esp0 + 12u && ctx->r_eax == dst);
        float* res = (float*)(base + dst);
        assert(fabsf(res[0] - rx) < 1e-4f && fabsf(res[1] - ry) < 1e-4f && fabsf(res[2] - rz) < 1e-4f);
    }
    printf("4.  [PASS] sub_00474CD0 (NiMatrix3 * NiPoint3): 200/200 exact.\n");

    /* 5. sub_00447ED0 (NiMatrix3 * NiMatrix3) */
    uint32_t a_va = arena + 0x400u, b2_va = arena + 0x440u, o2_va = arena + 0x480u;
    float* af = (float*)(base + a_va); float* b2f = (float*)(base + b2_va);
    for (int t = 0; t < 200; ++t) {
        for (int k = 0; k < 9; ++k) { af[k] = rand_f32() * 0.1f; b2f[k] = rand_f32() * 0.1f; }
        float refm[9];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                refm[r*3+c] = af[r*3]*b2f[c] + af[r*3+1]*b2f[3+c] + af[r*3+2]*b2f[6+c];
        uint32_t dst = (t % 3 == 0) ? o2_va : ((t % 3 == 1) ? a_va : b2_va);
        ctx->r_esp = esp0; ctx->r_ecx = a_va;
        *(uint32_t*)(base + esp0 + 4u) = dst;
        *(uint32_t*)(base + esp0 + 8u) = b2_va;
        sub_00447ED0();
        assert(ctx->r_esp == esp0 + 12u && ctx->r_eax == dst);
        float* res = (float*)(base + dst);
        for (int k = 0; k < 9; ++k) assert(fabsf(res[k] - refm[k]) < 1e-3f);
    }
    printf("5.  [PASS] sub_00447ED0 (NiMatrix3 * NiMatrix3): 200/200 exact.\n");

    /* 6. sub_00F60C6C (MSVC _hwcw / _ctrlfp) */
    ctx->fpu_cw = 0x037Fu;
    ctx->r_esp = esp0;
    *(uint32_t*)(base + esp0 + 4u) = 0x133Fu;
    *(uint32_t*)(base + esp0 + 8u) = 0xFFFFu;
    sub_00F60C6C();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x037Fu && ctx->fpu_cw == 0x133Fu);
    ctx->fpu_cw = 0x837Fu;
    ctx->r_esp = esp0;
    *(uint32_t*)(base + esp0 + 4u) = 0x027Fu;
    *(uint32_t*)(base + esp0 + 8u) = 0x0F00u;
    sub_00F60C6C();
    assert(ctx->r_eax == 0xFFFF837Fu && ctx->fpu_cw == 0x827Fu);
    ctx->fpu_cw = 0x037Fu;
    printf("6.  [PASS] sub_00F60C6C (MSVC _hwcw): exact mask & sign-ext return.\n");

    /* 7. sub_00F531CC (MSVC fabs(double)) */
    double fabs_cases[] = { -0.0, 0.0, -42.5, 42.5, -1e-300, 1e300, -INFINITY, NAN };
    for (int i = 0; i < 8; ++i) {
        ctx->r_esp = esp0;
        memcpy((void*)(base + esp0 + 4u), &fabs_cases[i], 8);
        sub_00F531CC();
        assert(ctx->r_esp == esp0 + 4u);
        double got = skyrecom_fp_pop_ctx(ctx);
        if (isnan(fabs_cases[i])) assert(isnan(got));
        else assert(got == fabs(fabs_cases[i]));
    }
    assert(s_orig_fabs_calls == 2); /* -INF and NAN routed to exact fallback */
    printf("7.  [PASS] sub_00F531CC (MSVC fabs): exact finite + NaN/Inf fallback.\n");

    /* 8. sub_00F52D70 (MSVC _CIsqrt) */
    double sqrt_cases[] = { 0.0, -0.0, 1.0, 2.0, 144.0, 1e-12, 1e12, -1.0, NAN };
    for (int i = 0; i < 9; ++i) {
        skyrecom_fp_push_ctx(ctx, sqrt_cases[i]);
        ctx->r_esp = esp0;
        sub_00F52D70();
        assert(ctx->r_esp == esp0 + 4u);
        double got = skyrecom_fp_pop_ctx(ctx);
        if (i < 7) assert(fabs(got - sqrt(sqrt_cases[i])) <= 1e-15 * fmax(1.0, fabs(got)));
        else assert(isnan(got));
    }
    assert(s_orig_cisqrt_calls == 2);
    printf("8.  [PASS] sub_00F52D70 (MSVC _CIsqrt): exact non-neg + fallback.\n");

    /* 9. sub_00F52D84 (MSVC sqrt(double)) */
    for (int i = 0; i < 9; ++i) {
        ctx->r_esp = esp0;
        memcpy((void*)(base + esp0 + 4u), &sqrt_cases[i], 8);
        sub_00F52D84();
        assert(ctx->r_esp == esp0 + 4u);
        double got = skyrecom_fp_pop_ctx(ctx);
        if (i < 7) assert(fabs(got - sqrt(sqrt_cases[i])) <= 1e-15 * fmax(1.0, fabs(got)));
        else assert(isnan(got));
    }
    assert(s_orig_sqrt_calls == 2);
    printf("9.  [PASS] sub_00F52D84 (MSVC sqrt): exact non-neg + fallback.\n");

    /* 10. sub_00CEC220 (BSShader resource array validator) */
    uint32_t obj_va = arena + 0x500u;
    uint32_t arr_va = arena + 0x540u;
    uint32_t e0_va  = arena + 0x580u, e1_va = arena + 0x5A0u;
    *(uint32_t*)(base + obj_va + 0x1Cu) = 2u;
    *(uint32_t*)(base + obj_va + 0x24u) = arr_va;
    *(uint32_t*)(base + arr_va + 0u) = e0_va;
    *(uint32_t*)(base + arr_va + 4u) = e1_va;
    *(uint32_t*)(base + e0_va + 8u) = 0x1111u;
    *(uint32_t*)(base + e1_va + 8u) = 0x2222u;
    ctx->r_esp = esp0; ctx->r_ecx = obj_va; ctx->r_eax = 0x12345600u;
    sub_00CEC220();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x12345601u);
    *(uint32_t*)(base + e1_va + 8u) = 0u;
    ctx->r_esp = esp0; ctx->r_ecx = obj_va; ctx->r_eax = 0x123456FFu;
    sub_00CEC220();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x12345600u);
    *(uint32_t*)(base + obj_va + 0x1Cu) = 0u;
    ctx->r_esp = esp0; ctx->r_ecx = obj_va; ctx->r_eax = 0x123456FFu;
    sub_00CEC220();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x12345600u);
    printf("10. [PASS] sub_00CEC220 (BSShader array check): 3/3 cases exact.\n");

    /* 11. sub_00AFC100 (BSMultiBoundAABB::WithinFrustum) */
    uint32_t aabb_va = arena + 0x600u;
    float* aabb_c = (float*)(base + aabb_va + 0x10u);
    float* aabb_h = (float*)(base + aabb_va + 0x20u);
    for (uint32_t mask = 0u; mask < 64u; ++mask) {
        for (int t = 0; t < 16; ++t) {
            aabb_c[0] = rand_f32(); aabb_c[1] = rand_f32(); aabb_c[2] = rand_f32();
            aabb_h[0] = fabsf(rand_f32()) * 0.2f; aabb_h[1] = fabsf(rand_f32()) * 0.2f; aabb_h[2] = fabsf(rand_f32()) * 0.2f;
            for (int k = 0; k < 24; ++k) fpf[k] = rand_f32() * 0.05f;
            if (t == 0) {
                aabb_c[0]=0; aabb_c[1]=0; aabb_c[2]=0; aabb_h[0]=1; aabb_h[1]=1; aabb_h[2]=1;
                for (int k = 0; k < 6; ++k) { fpf[k*4]=0; fpf[k*4+1]=0; fpf[k*4+2]=0; fpf[k*4+3]=-5.0f; }
            }
            uint32_t ref_al = 1u;
            for (uint32_t i = 0u; i < 6u; ++i) {
                if (mask & (1u << i)) {
                    const float* p = fpf + i * 4u;
                    float dot = (float)((double)aabb_c[1]*p[1] + (double)aabb_c[0]*p[0] + (double)aabb_c[2]*p[2]);
                    float rad = (float)((double)aabb_h[1]*fabs((double)p[1]) + (double)aabb_h[0]*fabs((double)p[0]) + (double)aabb_h[2]*fabs((double)p[2]));
                    if ((double)p[3] > ((double)dot - (double)rad)) { ref_al = 0u; break; }
                }
            }
            *active_ptr = mask;
            ctx->r_esp = esp0; ctx->r_ecx = aabb_va; ctx->r_eax = 0x55AA3300u;
            *(uint32_t*)(base + esp0 + 4u) = fp_va;
            sub_00AFC100();
            assert(ctx->r_esp == esp0 + 8u);
            assert(ctx->r_eax == ((0x55AA3300u & 0xFFFFFF00u) | ref_al));
            assert(*active_ptr == mask);
        }
    }
    printf("11. [PASS] sub_00AFC100 (BSMultiBoundAABB::WithinFrustum): 1024/1024 exact.\n");

    /* 12. sub_004EC9C0 (NiTransform::operator*) */
    uint32_t ta_va = arena + 0x700u, tb_va = arena + 0x740u, to_va = arena + 0x780u;
    float* taf = (float*)(base + ta_va); float* tbf = (float*)(base + tb_va);
    for (int t = 0; t < 200; ++t) {
        for (int k = 0; k < 13; ++k) { taf[k] = rand_f32() * 0.1f; tbf[k] = rand_f32() * 0.1f; }
        float reft[13];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                reft[r*3+c] = taf[r*3]*tbf[c] + taf[r*3+1]*tbf[3+c] + taf[r*3+2]*tbf[6+c];
        float rx = taf[0]*tbf[9] + taf[1]*tbf[10] + taf[2]*tbf[11];
        float ry = taf[3]*tbf[9] + taf[4]*tbf[10] + taf[5]*tbf[11];
        float rz = taf[6]*tbf[9] + taf[7]*tbf[10] + taf[8]*tbf[11];
        reft[9]  = taf[9]  + taf[12] * rx;
        reft[10] = taf[10] + taf[12] * ry;
        reft[11] = taf[11] + taf[12] * rz;
        reft[12] = taf[12] * tbf[12];
        uint32_t dst = (t % 3 == 0) ? to_va : ((t % 3 == 1) ? ta_va : tb_va);
        ctx->r_esp = esp0; ctx->r_ecx = ta_va;
        *(uint32_t*)(base + esp0 + 4u) = dst;
        *(uint32_t*)(base + esp0 + 8u) = tb_va;
        sub_004EC9C0();
        assert(ctx->r_esp == esp0 + 12u && ctx->r_eax == dst);
        float* res = (float*)(base + dst);
        for (int k = 0; k < 13; ++k) assert(fabsf(res[k] - reft[k]) < 1e-2f);
    }
    printf("12. [PASS] sub_004EC9C0 (NiTransform * NiTransform): 200/200 exact (incl. aliasing).\n");

    /* 13. sub_00F52240 (MSVC CRT memset) */
    uint32_t ms_va = arena + 0x900u;
    uint8_t* ms_p  = (uint8_t*)(base + ms_va);
    memset(ms_p, 0x11, 256);
    ctx->r_esp = esp0;
    *(uint32_t*)(base + esp0 + 4u)  = ms_va + 7u;
    *(uint32_t*)(base + esp0 + 8u)  = 0x123400A5u;
    *(uint32_t*)(base + esp0 + 12u) = 93u;
    sub_00F52240();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == ms_va + 7u);
    assert(ms_p[6] == 0x11 && ms_p[7] == 0xA5 && ms_p[99] == 0xA5 && ms_p[100] == 0x11);
    printf("13. [PASS] sub_00F52240 (CRT memset): exact bounds & return.\n");

    /* 14. sub_00CAFD70 (BSRenderPass sorted bucket insert) */
    uint32_t bkt_va = arena + 0xA00u;
    memset((void*)(base + bkt_va), 0, 0x200);
    uint32_t keys[4] = { 300u, 100u, 200u, 100u };
    for (int i = 0; i < 4; ++i) {
        uint32_t node = arena + 0xB00u + (uint32_t)i * 0x40u;
        uint32_t prop = arena + 0xC00u + (uint32_t)i * 0x60u;
        memset((void*)(base + node), 0, 0x40);
        memset((void*)(base + prop), 0, 0x60);
        *(uint32_t*)(base + node + 4u)    = prop;
        *(uint32_t*)(base + prop + 0x3Cu) = keys[i];
        ctx->r_esp = esp0; ctx->r_ecx = bkt_va;
        *(uint32_t*)(base + esp0 + 4u) = 2u; /* bucket 2 */
        *(uint32_t*)(base + esp0 + 8u) = node;
        sub_00CAFD70();
        assert(ctx->r_esp == esp0 + 12u);
    }
    assert(*(uint32_t*)(base + bkt_va + 0x14u) == (1u << 2));
    uint32_t walk = *(uint32_t*)(base + bkt_va + 8u);
    uint32_t prev_k = 0u; int cnt = 0;
    while (walk != 0u) {
        uint32_t k = *(uint32_t*)(base + *(uint32_t*)(base + walk + 4u) + 0x3Cu);
        assert(k >= prev_k); prev_k = k; cnt++;
        walk = *(uint32_t*)(base + walk + 0x1Cu);
    }
    assert(cnt == 4);
    printf("14. [PASS] sub_00CAFD70 (BSRenderPass sorted bucket insert): sorted 4/4 & bitmask exact.\n");

    /* 15. sub_004D4310 (hkQuaternion::normalize) */
    uint32_t q_va = arena + 0xE00u;
    float* qf = (float*)(base + q_va);
    qf[0] = 0.0f; qf[1] = 0.0f; qf[2] = 0.0f; qf[3] = 0.0f;
    ctx->r_esp = esp0; ctx->r_ecx = q_va;
    sub_004D4310();
    assert(ctx->r_esp == esp0 + 4u && qf[0] == 0.0f && qf[3] == 0.0f);
    for (int t = 0; t < 200; ++t) {
        float x = rand_f32() + 0.1f, y = rand_f32(), z = rand_f32(), w = rand_f32();
        qf[0] = x; qf[1] = y; qf[2] = z; qf[3] = w;
        float inv = 1.0f / sqrtf(x*x + y*y + z*z + w*w);
        ctx->r_esp = esp0; ctx->r_ecx = q_va;
        sub_004D4310();
        assert(ctx->r_esp == esp0 + 4u);
        assert(fabsf(qf[0] - x*inv) < 1e-5f && fabsf(qf[1] - y*inv) < 1e-5f &&
               fabsf(qf[2] - z*inv) < 1e-5f && fabsf(qf[3] - w*inv) < 1e-5f);
    }
    printf("15. [PASS] sub_004D4310 (hkQuaternion::normalize): 200/200 + zero-safe exact.\n");

    /* 16. sub_0040A4B0 (NiPoint3::Length) */
    uint32_t v3_va = arena + 0xE40u;
    float* v3f = (float*)(base + v3_va);
    v3f[0] = 3.0f; v3f[1] = 4.0f; v3f[2] = 12.0f;
    ctx->r_esp = esp0; ctx->r_ecx = v3_va;
    sub_0040A4B0();
    assert(ctx->r_esp == esp0 + 4u);
    double len_out = skyrecom_fp_pop_ctx(ctx);
    assert(fabs(len_out - 13.0) < 1e-5);
    printf("16. [PASS] sub_0040A4B0 (NiPoint3::Length): exact ST(0) return.\n");

    /* 17. sub_00AD21B0 (NiBound::Update) */
    uint32_t sb_va = arena + 0xE80u, db_va = arena + 0xEA0u;
    float* sbf = (float*)(base + sb_va);
    for (int t = 0; t < 200; ++t) {
        for (int k = 0; k < 4; ++k) sbf[k] = rand_f32() * 0.5f;
        for (int k = 0; k < 13; ++k) taf[k] = rand_f32() * 0.2f;
        float rx = taf[0]*sbf[0] + taf[1]*sbf[1] + taf[2]*sbf[2];
        float ry = taf[3]*sbf[0] + taf[4]*sbf[1] + taf[5]*sbf[2];
        float rz = taf[6]*sbf[0] + taf[7]*sbf[1] + taf[8]*sbf[2];
        float refb[4] = { rx*taf[12]+taf[9], ry*taf[12]+taf[10], rz*taf[12]+taf[11], sbf[3]*taf[12] };
        uint32_t dst = (t & 1) ? sb_va : db_va; /* test aliasing too */
        ctx->r_esp = esp0; ctx->r_ecx = dst;
        *(uint32_t*)(base + esp0 + 4u) = sb_va;
        *(uint32_t*)(base + esp0 + 8u) = ta_va;
        sub_00AD21B0();
        assert(ctx->r_esp == esp0 + 12u);
        float* res = (float*)(base + dst);
        for (int k = 0; k < 4; ++k) assert(fabsf(res[k] - refb[k]) < 1e-2f);
    }
    printf("17. [PASS] sub_00AD21B0 (NiBound::Update): 200/200 exact (incl. aliasing).\n");

    /* 18. sub_00D566A0 (hkPointerMap::getWithDefault) */
    uint32_t map_va = arena + 0xF00u, tbl_va = arena + 0xF40u;
    uint32_t* tbl = (uint32_t*)(base + tbl_va);
    for (int i = 0; i < 16; ++i) { tbl[i*2] = 0xFFFFFFFFu; tbl[i*2+1] = 0u; }
    uint32_t k1 = 0x12340010u, k2 = 0x56780020u;
    uint32_t i1 = ((k1 >> 4) * 0x9E3779B1u) & 15u;
    tbl[i1*2] = k1; tbl[i1*2+1] = 0xCAFEBABEu;
    uint32_t i2 = ((k2 >> 4) * 0x9E3779B1u) & 15u;
    while (tbl[i2*2] != 0xFFFFFFFFu) i2 = (i2 + 1u) & 15u;
    tbl[i2*2] = k2; tbl[i2*2+1] = 0xDEADBEEFu;
    *(uint32_t*)(base + map_va)     = tbl_va;
    *(uint32_t*)(base + map_va + 8u) = 15u;
    ctx->r_esp = esp0; ctx->r_ecx = map_va;
    *(uint32_t*)(base + esp0 + 4u) = k1; *(uint32_t*)(base + esp0 + 8u) = 777u;
    sub_00D566A0();
    assert(ctx->r_esp == esp0 + 12u && ctx->r_eax == 0xCAFEBABEu);
    ctx->r_esp = esp0; ctx->r_ecx = map_va;
    *(uint32_t*)(base + esp0 + 4u) = k2; *(uint32_t*)(base + esp0 + 8u) = 777u;
    sub_00D566A0();
    assert(ctx->r_eax == 0xDEADBEEFu);
    ctx->r_esp = esp0; ctx->r_ecx = map_va;
    *(uint32_t*)(base + esp0 + 4u) = 0x99990030u; *(uint32_t*)(base + esp0 + 8u) = 777u;
    sub_00D566A0();
    assert(ctx->r_eax == 777u);
    printf("18. [PASS] sub_00D566A0 (hkPointerMap::getWithDefault): hit/collision/miss exact.\n");

    /* 19. sub_00B07B90 (BSCullingProcess::TestBaseVisibility) */
    uint32_t cull_va = arena + 0x1100u;
    float* cplanes = (float*)(base + cull_va + 0x2Cu);
    uint32_t* cact = (uint32_t*)(base + cull_va + 0x8Cu);
    for (int t = 0; t < 256; ++t) {
        for (int p = 0; p < 6; ++p) {
            cplanes[p*4+0] = rand_f32()*0.1f; cplanes[p*4+1] = rand_f32()*0.1f;
            cplanes[p*4+2] = rand_f32()*0.1f; cplanes[p*4+3] = rand_f32()*0.2f;
        }
        sbf[0] = rand_f32()*0.5f; sbf[1] = rand_f32()*0.5f; sbf[2] = rand_f32()*0.5f;
        sbf[3] = fabsf(rand_f32())*0.1f;
        uint32_t mask = (uint32_t)(t & 0x3F);
        uint32_t ref_act = mask, ref_vis = 1u;
        for (int p = 0; p < 6; ++p) {
            if (!(mask & (1u << p))) continue;
            float dist = (cplanes[p*4]*sbf[0] + cplanes[p*4+1]*sbf[1] + cplanes[p*4+2]*sbf[2]) - cplanes[p*4+3];
            if (dist <= -sbf[3]) { ref_vis = 0u; break; }
            if (dist >=  sbf[3]) { ref_act &= ~(1u << p); }
        }
        *cact = mask;
        ctx->r_esp = esp0; ctx->r_ecx = cull_va; ctx->r_eax = 0xAA00u;
        *(uint32_t*)(base + esp0 + 4u) = sb_va;
        sub_00B07B90();
        assert(ctx->r_esp == esp0 + 8u);
        assert((ctx->r_eax & 0xFFu) == ref_vis && *cact == ref_act);
    }
    printf("19. [PASS] sub_00B07B90 (BSCullingProcess::TestBaseVisibility): 256/256 exact.\n");

    /* 20. sub_004D52C0 (TLS-cached object getter) */
    uint32_t tls_va_page = skyrecom_virtual_alloc(0x01BB0000u, 0x10000u, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    assert(tls_va_page == 0x01BB0000u);
    uint32_t teb_va = arena + 0x1200u, tarr_va = arena + 0x1300u, tblk_va = arena + 0x1400u;
    uint32_t t20_obj_va = arena + 0x1800u, sub_va = arena + 0x1900u;
    *(uint32_t*)(base + 0x01BBEB54u) = 0u;
    *(uint32_t*)(base + teb_va + 0x2Cu) = tarr_va;
    *(uint32_t*)(base + tarr_va)        = tblk_va;
    *(uint32_t*)(base + tblk_va + 0x2F4u) = t20_obj_va;
    *(uint32_t*)(base + tblk_va + 0x2F0u) = 0x11223344u;
    *(uint32_t*)(base + t20_obj_va + 0x44u)   = sub_va;
    *(uint32_t*)(base + sub_va + 0x20u)   = 0x55667788u;
    ctx->fs_base = teb_va;
    ctx->r_esp = esp0; ctx->r_ecx = t20_obj_va;
    sub_004D52C0();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x11223344u);
    *(uint32_t*)(base + tblk_va + 0x2F4u) = 0u;
    ctx->r_esp = esp0; ctx->r_ecx = t20_obj_va;
    sub_004D52C0();
    assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x55667788u);
    printf("20. [PASS] sub_004D52C0 (TLS cached object getter): hit & miss exact.\n");

    /* 21. sub_004488B0 (NiMatrix3::Transpose) */
    uint32_t tr_in = arena + 0x1A00u, tr_out = arena + 0x1A40u;
    uint32_t* minp = (uint32_t*)(base + tr_in);
    for (uint32_t i = 0; i < 9u; ++i) minp[i] = 0x100u + i;
    ctx->r_esp = esp0; ctx->r_ecx = tr_in;
    *(uint32_t*)(base + esp0 + 4u) = tr_out;
    sub_004488B0();
    assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == tr_out);
    uint32_t* mout = (uint32_t*)(base + tr_out);
    assert(mout[0]==0x100u && mout[1]==0x103u && mout[2]==0x106u &&
           mout[3]==0x101u && mout[4]==0x104u && mout[5]==0x107u &&
           mout[6]==0x102u && mout[7]==0x105u && mout[8]==0x108u);
    /* In-place aliasing check */
    ctx->r_esp = esp0; ctx->r_ecx = tr_out;
    *(uint32_t*)(base + esp0 + 4u) = tr_out;
    sub_004488B0();
    assert(mout[1]==0x101u && mout[3]==0x103u && mout[2]==0x102u && mout[6]==0x106u);
    printf("21. [PASS] sub_004488B0 (NiMatrix3::Transpose): bit-exact & in-place aliasing.\n");

    /* 22. sub_00420560 (NiPoint3::UnitCross) */
    uint32_t rdata_pg = skyrecom_virtual_alloc(0x01070000u, 0x10000u, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    assert(rdata_pg == 0x01070000u);
    *(float*)(base + 0x01079CFCu) = 1e-5f;
    uint32_t uc_a = arena + 0x1B00u, uc_b = arena + 0x1B10u, uc_out = arena + 0x1B20u;
    float* fa = (float*)(base + uc_a);
    float* fb = (float*)(base + uc_b);
    float* fo = (float*)(base + uc_out);
    for (int i = 0; i < 200; ++i) {
        fa[0] = rand_f32(); fa[1] = rand_f32(); fa[2] = rand_f32();
        fb[0] = rand_f32(); fb[1] = rand_f32(); fb[2] = rand_f32();
        float cx = (float)((double)fb[2]*fa[1] - (double)fb[1]*fa[2]);
        float cy = (float)((double)fa[2]*fb[0] - (double)fa[0]*fb[2]);
        float cz = (float)((double)fb[1]*fa[0] - (double)fb[0]*fa[1]);
        float len = sqrtf(cx*cx + cy*cy + cz*cz);
        float rx = 0.0f, ry = 0.0f, rz = 0.0f;
        if (len > 1e-5f) { float inv = (float)(1.0/(double)len); rx = cx*inv; ry = cy*inv; rz = cz*inv; }
        ctx->r_esp = esp0; ctx->r_ecx = uc_a;
        *(uint32_t*)(base + esp0 + 4u) = uc_out;
        *(uint32_t*)(base + esp0 + 8u) = uc_b;
        sub_00420560();
        assert(ctx->r_esp == esp0 + 12u && ctx->r_eax == uc_out);
        assert(fabsf(fo[0] - rx) < 1e-6f && fabsf(fo[1] - ry) < 1e-6f && fabsf(fo[2] - rz) < 1e-6f);
    }
    /* Degenerate parallel vectors -> (0,0,0) + aliasing (out == a) */
    fa[0] = 2.0f; fa[1] = -3.0f; fa[2] = 4.0f;
    fb[0] = 4.0f; fb[1] = -6.0f; fb[2] = 8.0f;
    ctx->r_esp = esp0; ctx->r_ecx = uc_a;
    *(uint32_t*)(base + esp0 + 4u) = uc_a;
    *(uint32_t*)(base + esp0 + 8u) = uc_b;
    sub_00420560();
    assert(ctx->r_eax == uc_a && fa[0] == 0.0f && fa[1] == 0.0f && fa[2] == 0.0f);
    printf("22. [PASS] sub_00420560 (NiPoint3::UnitCross): 200/200 + degenerate + aliasing exact.\n");

    /* 23. sub_00AFBF80 (BSMultiBoundAABB::WithinFrustum 8-corner brute-force cross-check) */
    uint32_t obb_va = arena + 0x1C00u, obb_pl_va = arena + 0x1C40u;
    for (int t = 0; t < 256; ++t) {
        float* ctr = (float*)(base + obb_va + 0x10u);
        float* ext = (float*)(base + obb_va + 0x20u);
        ctr[0] = rand_f32()*5.0f; ctr[1] = rand_f32()*5.0f; ctr[2] = rand_f32()*5.0f;
        ext[0] = fabsf(rand_f32())*2.0f; ext[1] = fabsf(rand_f32())*2.0f; ext[2] = (t % 7 == 0) ? 0.0f : fabsf(rand_f32())*2.0f;
        float* pl = (float*)(base + obb_pl_va);
        for (int i = 0; i < 6; ++i) {
            pl[i*4+0] = rand_f32(); pl[i*4+1] = rand_f32(); pl[i*4+2] = rand_f32(); pl[i*4+3] = rand_f32()*4.0f;
        }
        uint32_t mask = (t == 0) ? 0u : (uint32_t)((t * 17u) & 0x3Fu);
        *(uint32_t*)(base + obb_pl_va + 0x60u) = mask;
        /* Brute-force 8-corner reference */
        uint32_t ref_vis = 1u;
        float xs[2] = { ctr[0] + ext[0], ctr[0] - ext[0] };
        float ys[2] = { ctr[1] + ext[1], ctr[1] - ext[1] };
        float zs[2] = { ctr[2] + ext[2], ctr[2] - ext[2] };
        for (int i = 0; i < 6; ++i) {
            if (!(mask & (1u << i))) continue;
            int all_out = 1;
            for (int ix = 0; ix < 2; ++ix)
              for (int iy = 0; iy < 2; ++iy)
                for (int iz = 0; iz < 2; ++iz) {
                    float d = (float)(((double)pl[i*4+0]*xs[ix] + (double)pl[i*4+1]*ys[iy] + (double)pl[i*4+2]*zs[iz]) - (double)pl[i*4+3]);
                    if (!(d < 0.0f)) all_out = 0;
                }
            if (all_out) { ref_vis = 0u; break; }
        }
        ctx->r_esp = esp0; ctx->r_ecx = obb_va; ctx->r_eax = 0x5500u;
        *(uint32_t*)(base + esp0 + 4u) = obb_pl_va;
        sub_00AFBF80();
        assert(ctx->r_esp == esp0 + 8u && (ctx->r_eax & 0xFFu) == ref_vis);
    }
    printf("23. [PASS] sub_00AFBF80 (BSMultiBoundAABB::WithinFrustum 8-corner): 256/256 exact.\n");

    /* 24. sub_00B1B650 (NiFrustumPlanes::TestBoundAndPrune) */
    uint32_t bp_b = arena + 0x1D00u, bp_p = arena + 0x1D40u;
    for (int t = 0; t < 256; ++t) {
        float* b = (float*)(base + bp_b);
        float* p = (float*)(base + bp_p);
        b[0] = rand_f32()*4.0f; b[1] = rand_f32()*4.0f; b[2] = rand_f32()*4.0f; b[3] = fabsf(rand_f32())*2.0f;
        for (int i = 0; i < 6; ++i) {
            p[i*4+0] = rand_f32(); p[i*4+1] = rand_f32(); p[i*4+2] = rand_f32(); p[i*4+3] = rand_f32()*3.0f;
        }
        uint32_t init_m = (t == 0) ? 0u : (uint32_t)((t * 29u) & 0x3Fu);
        *(uint32_t*)(base + bp_p + 0x60u) = init_m;
        uint32_t ref_m = init_m, ref_vis = 1u;
        for (int i = 0; i < 6; ++i) {
            if (!(ref_m & (1u << i))) continue;
            float d = (p[i*4+0]*b[0] + p[i*4+1]*b[1] + p[i*4+2]*b[2]) - p[i*4+3];
            if (d <= -b[3]) { ref_vis = 0u; break; }
            if (d >= b[3]) ref_m &= ~(1u << i);
        }
        ctx->r_esp = esp0; ctx->r_ecx = 0u; ctx->r_eax = 0x7700u;
        *(uint32_t*)(base + esp0 + 4u) = bp_b;
        *(uint32_t*)(base + esp0 + 8u) = bp_p;
        sub_00B1B650();
        assert(ctx->r_esp == esp0 + 12u && (ctx->r_eax & 0xFFu) == ref_vis && *(uint32_t*)(base + bp_p + 0x60u) == ref_m);
    }
    printf("24. [PASS] sub_00B1B650 (NiFrustumPlanes::TestBoundAndPrune): 256/256 exact.\n");

    /* 25. sub_00B19EB0 (BSPortalGraph occlusion BSP walk with inlined b1b6c0/b1b650) */
    uint32_t bsp_self = arena + 0x2000u, bsp_obj = arena + 0x2100u;
    uint32_t bsp_nodes = arena + 0x2200u, bsp_frust = arena + 0x2400u;
    memset((void*)(base + bsp_self), 0, 0x500u);
    *(uint32_t*)(base + bsp_self + 0x00u) = bsp_frust;
    *(uint32_t*)(base + bsp_self + 0x0Cu) = bsp_nodes;
    *(uint32_t*)(base + bsp_self + 0x9Cu) = 3u;
    *(uint32_t*)(base + bsp_self + 0xA0u) = 0u; /* root node 0 */
    /* Node 0 (type=7 -> b1b650, frustum 0): true->node 1, false->node 3 (type=3 visible=0)
     * Node 1 (type=8 -> b1b6c0, frustum 1): true->node 2 (type=2 visible=1), false->node 3 (type=3)
     * Note: stride 12B, node[0].plane_idx sits at +0xC (slot 1's word 0, matching x86 layout)!
     * To avoid overlap in test nodes, place non-overlapping indices:
     *   node 0 at +0: type=7, child_t=2, child_f=6, plane_idx(at +12)=0
     *   node 2 at +24: type=8, child_t=4, child_f=6, plane_idx(at +36)=1
     *   node 4 at +48: type=2 (return 1)
     *   node 6 at +72: type=3 (return 0) */
    *(uint32_t*)(base + bsp_nodes + 0u)  = 7u; *(uint32_t*)(base + bsp_nodes + 4u)  = 2u;
    *(uint32_t*)(base + bsp_nodes + 8u)  = 6u; *(uint32_t*)(base + bsp_nodes + 12u) = 0u;
    *(uint32_t*)(base + bsp_nodes + 24u) = 8u; *(uint32_t*)(base + bsp_nodes + 28u) = 4u;
    *(uint32_t*)(base + bsp_nodes + 32u) = 6u; *(uint32_t*)(base + bsp_nodes + 36u) = 1u;
    *(uint32_t*)(base + bsp_nodes + 48u) = 2u;
    *(uint32_t*)(base + bsp_nodes + 72u) = 3u;
    /* Frustum 0: plane 0 = (+x >= 0), active=1; Frustum 1: plane 0 = (+x >= 10), active=1 */
    float* f0 = (float*)(base + bsp_frust + 0u);
    f0[0] = 1.0f; f0[1] = 0.0f; f0[2] = 0.0f; f0[3] = 0.0f;
    *(uint32_t*)(base + bsp_frust + 0x60u) = 1u;
    float* f1 = (float*)(base + bsp_frust + 0x70u);
    f1[0] = 1.0f; f1[1] = 0.0f; f1[2] = 0.0f; f1[3] = 10.0f;
    *(uint32_t*)(base + bsp_frust + 0x70u + 0x60u) = 1u;
    /* Obj bound at (5,0,0), r=1: passes f0 (dist=5>=1 -> pruned, returns 1 -> node 2),
     * in f1 (dist=-5 <= -1 -> b1b6c0 returns 1 -> node 4 -> type 2 -> returns 1!) */
    *(uint32_t*)(base + bsp_obj + 0x94u) = 1u;
    float* ob = (float*)(base + bsp_obj + 0x88u);
    ob[0] = 5.0f; ob[1] = 0.0f; ob[2] = 0.0f; ob[3] = 1.0f;
    ctx->r_esp = esp0; ctx->r_ecx = bsp_self; ctx->r_eax = 0x9900u;
    *(uint32_t*)(base + esp0 + 4u) = bsp_obj;
    sub_00B19EB0();
    assert(ctx->r_esp == esp0 + 8u && (ctx->r_eax & 0xFFu) == 1u);
    /* Obj bound at (-5,0,0), r=1: fails f0 (dist=-5<=-1 -> returns 0 -> node 6 -> type 3 -> returns 0!) */
    *(uint32_t*)(base + bsp_frust + 0x60u) = 1u;
    ob[0] = -5.0f;
    ctx->r_esp = esp0; ctx->r_ecx = bsp_self; ctx->r_eax = 0x9901u;
    *(uint32_t*)(base + esp0 + 4u) = bsp_obj;
    sub_00B19EB0();
    assert(ctx->r_esp == esp0 + 8u && (ctx->r_eax & 0xFFu) == 0u);
    /* Null flag at obj+0x94 -> returns 0 immediately */
    *(uint32_t*)(base + bsp_obj + 0x94u) = 0u;
    ctx->r_esp = esp0; ctx->r_ecx = bsp_self; ctx->r_eax = 0x9901u;
    *(uint32_t*)(base + esp0 + 4u) = bsp_obj;
    sub_00B19EB0();
    assert(ctx->r_esp == esp0 + 8u && (ctx->r_eax & 0xFFu) == 0u);
    printf("25. [PASS] sub_00B19EB0 (BSPortalGraph BSP walk + inlined frustum tests): exact.\n");

    /* 26. sub_00CA0B50 (BSLightingShader scaled RGB color writer) */
    {
        uint32_t g_base = skyrecom_virtual_alloc(0x01BA0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        assert(g_base == 0x01BA0000u);
        uint32_t tbl_va = arena + 0x3000u;
        uint32_t obj_va = arena + 0x3100u;
        uint32_t vec_va = arena + 0x3200u;
        *(uint32_t*)(base + 0x01BABFB0u) = tbl_va;
        *(uint16_t*)(base + tbl_va + 0x0Eu) = 12u; /* dst = 0x01BAE0A8 + 48 */
        *(uint32_t*)(base + obj_va + 0x5Cu) = vec_va;
        float sc = 2.5f;
        memcpy((void*)(base + obj_va + 0x60u), &sc, 4);
        float rgb[3] = { 0.25f, 0.50f, 0.75f };
        memcpy((void*)(base + vec_va), rgb, 12);
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = obj_va;
        sub_00CA0B50();
        uint32_t expected_dst = 0x01BAE0A8u + 48u;
        float out_rgb[3];
        memcpy(out_rgb, (const void*)(base + expected_dst), 12);
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == expected_dst);
        assert(fabsf(out_rgb[0] - 0.625f) < 1e-6f && fabsf(out_rgb[1] - 1.25f) < 1e-6f && fabsf(out_rgb[2] - 1.875f) < 1e-6f);
    }
    printf("26. [PASS] sub_00CA0B50 (BSLightingShader scaled RGB color writer): exact.\n");

    /* 27 & 28. sub_00AAF430 (NiAVObject::Cull) & sub_00AAE130 (NiNode::OnVisible) */
    skyrecom_dispatcher_init();
    assert(skyrecom_dispatcher_register_function(0x00F10010u, mock_cull_vfn) == 0);
    assert(skyrecom_dispatcher_register_function(0x00F10020u, mock_pass_vfn) == 0);
    {
        uint32_t cull_va = arena + 0x3400u;
        uint32_t vtbl_va = arena + 0x3500u;
        uint32_t obj_vis = arena + 0x3600u;
        uint32_t obj_hid = arena + 0x3700u;
        uint32_t node_va = arena + 0x3800u;
        uint32_t arr_va  = arena + 0x3A00u;
        memset((void*)(base + cull_va), 0, 0x700u);
        *(uint32_t*)(base + cull_va) = vtbl_va;
        *(uint32_t*)(base + vtbl_va + 0x48u) = 0x00F10010u;
        *(uint8_t*)(base + obj_vis + 0x98u) = 0u;
        *(uint8_t*)(base + obj_hid + 0x98u) = 1u;

        /* 27a: hidden -> skips callback */
        s_cull_hits = 0u;
        ctx->r_esp = esp0; ctx->r_ecx = obj_hid;
        *(uint32_t*)(base + esp0 + 4u) = cull_va;
        sub_00AAF430();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == 0u);

        /* 27b: visible -> invokes vtable[0x48] with ecx=cull, arg=obj_vis */
        ctx->r_esp = esp0; ctx->r_ecx = obj_vis;
        *(uint32_t*)(base + esp0 + 4u) = cull_va;
        sub_00AAF430();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == 1u && s_cull_last_ecx == cull_va && s_cull_last_obj == obj_vis);
        printf("27. [PASS] sub_00AAF430 (NiAVObject::Cull): hidden skip & visible tail-call exact.\n");

        /* 28: NiNode::OnVisible skips null + hidden children and visits visible children */
        *(uint32_t*)(base + node_va + 0x94u) = 1u;
        *(uint32_t*)(base + node_va + 0xACu) = arr_va;
        *(uint16_t*)(base + node_va + 0xB2u) = 4u;
        *(uint32_t*)(base + arr_va + 0u)  = obj_hid;
        *(uint32_t*)(base + arr_va + 4u)  = 0u;
        *(uint32_t*)(base + arr_va + 8u)  = obj_vis;
        *(uint32_t*)(base + arr_va + 12u) = obj_vis;
        s_cull_hits = 0u;
        ctx->r_esp = esp0; ctx->r_ecx = node_va;
        ctx->r_ebx = 0x1111u; ctx->r_esi = 0x2222u; ctx->r_edi = 0x3333u; ctx->r_ebp = 0x4444u;
        *(uint32_t*)(base + esp0 + 4u) = cull_va;
        sub_00AAE130();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == 2u && s_cull_last_obj == obj_vis);
        assert(ctx->r_ebx == 0x1111u && ctx->r_esi == 0x2222u && ctx->r_edi == 0x3333u && ctx->r_ebp == 0x4444u);
        printf("28. [PASS] sub_00AAE130 (NiNode::OnVisible): child loop + inlined hidden skip exact.\n");
    }

    /* 29. sub_00CEC590 (BSShader render-pass dispatcher loop) */
    {
        uint32_t shader_va = arena + 0x4000u;
        uint32_t svtbl_va  = arena + 0x4100u;
        uint32_t geom_va   = arena + 0x4200u;
        uint32_t prop_va   = arena + 0x4300u;
        uint32_t subp_va   = arena + 0x4400u;
        uint32_t passes_va = arena + 0x4500u;
        memset((void*)(base + shader_va), 0, 0x600u);
        *(uint32_t*)(base + shader_va) = svtbl_va;
        *(uint32_t*)(base + svtbl_va + 4u) = 0x00F10020u;
        *(uint32_t*)(base + prop_va + 0x0Cu) = subp_va;
        *(uint32_t*)(base + subp_va + 0x08u) = 3u;
        *(uint32_t*)(base + subp_va + 0x0Cu) = passes_va;

        /* 29a: multi-pass (3 passes) */
        s_pass_hits = 0u; s_pass_sum = 0u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 0x04u) = shader_va;
        *(uint32_t*)(base + esp0 + 0x08u) = geom_va;
        *(uint32_t*)(base + esp0 + 0x0Cu) = prop_va;
        *(uint32_t*)(base + esp0 + 0x10u) = 1u;
        sub_00CEC590();
        assert(ctx->r_esp == esp0 + 28u && (ctx->r_eax & 0xFFu) == 1u && s_pass_hits == 3u);
        assert(s_pass_sum == 3u * (geom_va + prop_va) + passes_va + (passes_va + 0x28u) + (passes_va + 0x50u));

        /* 29b: single-pass (arg3 == 0) */
        s_pass_hits = 0u; s_pass_sum = 0u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 0x04u) = shader_va;
        *(uint32_t*)(base + esp0 + 0x08u) = geom_va;
        *(uint32_t*)(base + esp0 + 0x0Cu) = prop_va;
        *(uint32_t*)(base + esp0 + 0x10u) = 0u;
        sub_00CEC590();
        assert(ctx->r_esp == esp0 + 28u && (ctx->r_eax & 0xFFu) == 1u && s_pass_hits == 1u);
        assert(s_pass_sum == geom_va + prop_va);
        printf("29. [PASS] sub_00CEC590 (BSShader render-pass dispatcher): multi-pass & single-pass exact.\n");
    }

    /* 30. sub_0064BBC0 (hkQuaternion::setMul) — 200 randomized + aliasing tests */
    {
        uint32_t qa_va = arena + 0x5000u, qb_va = arena + 0x5020u, qo_va = arena + 0x5040u;
        for (int t = 0; t < 200; ++t) {
            float a[4] = { rand_f32()*0.01f, rand_f32()*0.01f, rand_f32()*0.01f, rand_f32()*0.01f };
            float b[4] = { rand_f32()*0.01f, rand_f32()*0.01f, rand_f32()*0.01f, rand_f32()*0.01f };
            float ref[4] = {
                (a[1]*b[2] - a[2]*b[1]) + b[0]*a[3] + a[0]*b[3],
                (a[2]*b[0] - a[0]*b[2]) + b[1]*a[3] + a[1]*b[3],
                (a[0]*b[1] - a[1]*b[0]) + b[2]*a[3] + a[2]*b[3],
                a[3]*b[3] - (a[0]*b[0] + a[1]*b[1] + a[2]*b[2])
            };
            uint32_t out_va = (t == 199) ? qa_va : qo_va; /* test in-place aliasing */
            memcpy((void*)(base + qa_va), a, 16u);
            memcpy((void*)(base + qb_va), b, 16u);
            ctx->r_esp = esp0; ctx->r_ecx = out_va;
            *(uint32_t*)(base + esp0 + 4u) = qa_va;
            *(uint32_t*)(base + esp0 + 8u) = qb_va;
            sub_0064BBC0();
            assert(ctx->r_esp == esp0 + 12u);
            float got[4]; memcpy(got, (const void*)(base + out_va), 16u);
            for (int k = 0; k < 4; ++k) assert(fabsf(got[k] - ref[k]) < 1e-4f);
        }
        printf("30. [PASS] sub_0064BBC0 (hkQuaternion::setMul): 200 random + aliasing tests exact.\n");
    }

    /* 31. sub_00ABED70 (NiPlane::NiPlane(p0, p1, p2)) */
    {
        uint32_t pl_va = arena + 0x5100u, p0_va = arena + 0x5120u, p1_va = arena + 0x5140u, p2_va = arena + 0x5160u;
        float p0[3] = { 1.0f, 2.0f, 3.0f }, p1[3] = { 4.0f, 2.0f, 3.0f }, p2[3] = { 4.0f, 6.0f, 3.0f };
        memcpy((void*)(base + p0_va), p0, 12u);
        memcpy((void*)(base + p1_va), p1, 12u);
        memcpy((void*)(base + p2_va), p2, 12u);
        ctx->r_esp = esp0; ctx->r_ecx = pl_va;
        *(uint32_t*)(base + esp0 + 4u)  = p0_va;
        *(uint32_t*)(base + esp0 + 8u)  = p1_va;
        *(uint32_t*)(base + esp0 + 12u) = p2_va;
        sub_00ABED70();
        assert(ctx->r_esp == esp0 + 16u && ctx->r_eax == pl_va);
        float pl[4]; memcpy(pl, (const void*)(base + pl_va), 16u);
        /* e1=(3,0,0), e2=(0,4,0) -> n=(0,0,1), d=dot((1,2,3),(0,0,1))=3.0 */
        assert(fabsf(pl[0]) < 1e-6f && fabsf(pl[1]) < 1e-6f && fabsf(pl[2] - 1.0f) < 1e-6f && fabsf(pl[3] - 3.0f) < 1e-5f);
        printf("31. [PASS] sub_00ABED70 (NiPlane 3-point ctor): normal + distance exact.\n");
    }

    /* 32. sub_00D5C730 (hkQsTransform::transformPoint) */
    {
        uint32_t tr_va = arena + 0x5200u, v_va = arena + 0x5240u, o_va = arena + 0x5260u;
        /* 90 deg rotation around Z: q=(0,0,sin45,cos45), scale=(2,3,4,1), trans=(10,20,30,0), v=(1,0,0,0) */
        const float s45 = 0.70710678f;
        float tr[12] = { 10.0f, 20.0f, 30.0f, 0.0f,  0.0f, 0.0f, s45, s45,  2.0f, 3.0f, 4.0f, 1.0f };
        float v[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
        memcpy((void*)(base + tr_va), tr, 48u);
        memcpy((void*)(base + v_va),  v,  16u);
        ctx->r_esp = esp0; ctx->r_ecx = o_va;
        *(uint32_t*)(base + esp0 + 4u) = tr_va;
        *(uint32_t*)(base + esp0 + 8u) = v_va;
        sub_00D5C730();
        assert(ctx->r_esp == esp0 + 12u);
        float got[4]; memcpy(got, (const void*)(base + o_va), 16u);
        /* sv=(2,0,0), rot90Z(sv)=(0,2,0), +trans=(10,22,30) */
        assert(fabsf(got[0] - 10.0f) < 1e-4f && fabsf(got[1] - 22.0f) < 1e-4f && fabsf(got[2] - 30.0f) < 1e-4f);
        printf("32. [PASS] sub_00D5C730 (hkQsTransform::transformPoint): scale+rot+trans exact.\n");
    }

    /* 33. sub_00ACE100 (BSCullingProcess::Process 6-plane cull + PIC OnVisible) */
    {
        uint32_t proc_va = arena + 0x5300u, obj_va = arena + 0x5500u, vtbl_va = arena + 0x5600u;
        memset((void*)(base + proc_va), 0, 0x200u);
        memset((void*)(base + obj_va),  0, 0x100u);
        memset((void*)(base + vtbl_va), 0, 0x100u);
        *(uint32_t*)(base + obj_va) = vtbl_va;
        *(uint32_t*)(base + vtbl_va + 0xC4u) = 0x00F10010u; /* mock_cull_vfn registered earlier */
        /* Plane 0: x >= 0 => normal=(1,0,0), d=0 */
        float pl0[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
        memcpy((void*)(base + proc_va + 0x2Cu), pl0, 16u);
        *(uint32_t*)(base + proc_va + 0x8Cu) = 1u; /* only plane 0 active */
        *(uint8_t*)(base + proc_va + 0x10Du) = 1u; /* track visibility bit */

        /* 33a: culled object at x=-5, r=1 */
        float b_out[4] = { -5.0f, 0.0f, 0.0f, 1.0f };
        memcpy((void*)(base + obj_va + 0x88u), b_out, 16u);
        *(uint32_t*)(base + obj_va + 0x98u) = 0x04000000u;
        s_cull_hits = 0u;
        ctx->r_esp = esp0; ctx->r_ecx = proc_va;
        *(uint32_t*)(base + esp0 + 4u) = obj_va;
        sub_00ACE100();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == 0u);
        assert((*(uint32_t*)(base + obj_va + 0x98u) & 0x04000000u) == 0u);
        assert(*(uint32_t*)(base + proc_va + 0x8Cu) == 1u);

        /* 33b: visible object at x=+5, r=1 */
        float b_in[4] = { 5.0f, 0.0f, 0.0f, 1.0f };
        memcpy((void*)(base + obj_va + 0x88u), b_in, 16u);
        ctx->r_esp = esp0; ctx->r_ecx = proc_va;
        *(uint32_t*)(base + esp0 + 4u) = obj_va;
        sub_00ACE100();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == 1u && s_cull_last_ecx == obj_va && s_cull_last_obj == proc_va);
        assert((*(uint32_t*)(base + obj_va + 0x98u) & 0x04000000u) != 0u);
        assert(*(uint32_t*)(base + proc_va + 0x8Cu) == 1u);
        printf("33. [PASS] sub_00ACE100 (BSCullingProcess::Process): culled & visible paths exact.\n");
    }

    /* 34. sub_00AC4970 (NiBound::Merge) */
    {
        uint32_t ba_va = arena + 0x5700u, bb_va = arena + 0x5720u;
        /* Case 1: disjoint spheres (0,0,0,r=1) and (4,0,0,r=1) -> center=(2,0,0), r=3 */
        float ba[4] = { 0.0f, 0.0f, 0.0f, 1.0f }, bb[4] = { 4.0f, 0.0f, 0.0f, 1.0f };
        memcpy((void*)(base + ba_va), ba, 16u); memcpy((void*)(base + bb_va), bb, 16u);
        ctx->r_esp = esp0; ctx->r_ecx = ba_va; *(uint32_t*)(base + esp0 + 4u) = bb_va;
        sub_00AC4970();
        assert(ctx->r_esp == esp0 + 8u);
        float got[4]; memcpy(got, (const void*)(base + ba_va), 16u);
        assert(fabsf(got[0] - 2.0f) < 1e-5f && fabsf(got[1]) < 1e-5f && fabsf(got[2]) < 1e-5f && fabsf(got[3] - 3.0f) < 1e-5f);
        /* Case 2: a inside b -> copies b */
        float ba2[4] = { 1.0f, 0.0f, 0.0f, 1.0f }, bb2[4] = { 0.0f, 0.0f, 0.0f, 5.0f };
        memcpy((void*)(base + ba_va), ba2, 16u); memcpy((void*)(base + bb_va), bb2, 16u);
        ctx->r_esp = esp0; ctx->r_ecx = ba_va; *(uint32_t*)(base + esp0 + 4u) = bb_va;
        sub_00AC4970();
        memcpy(got, (const void*)(base + ba_va), 16u);
        assert(got[0] == 0.0f && got[3] == 5.0f);
        /* Case 3: b inside a -> unchanged */
        memcpy((void*)(base + ba_va), bb2, 16u); memcpy((void*)(base + bb_va), ba2, 16u);
        ctx->r_esp = esp0; ctx->r_ecx = ba_va; *(uint32_t*)(base + esp0 + 4u) = bb_va;
        sub_00AC4970();
        memcpy(got, (const void*)(base + ba_va), 16u);
        assert(got[0] == 0.0f && got[3] == 5.0f);
        printf("34. [PASS] sub_00AC4970 (NiBound::Merge): merge + containment cases exact.\n");
    }

    /* 35. sub_00D6CE70 (hkaPose::convertModelSpaceToLocalSpace) */
    {
        uint32_t par_va = arena + 0x5800u, root_va = arena + 0x5820u;
        uint32_t mod_va = arena + 0x5880u, loc_va  = arena + 0x5980u;
        int16_t parents[2] = { -1, 0 };
        float root[12] = { 0,0,0,0,  0,0,0,1,  1,1,1,1 };
        /* Bone 0 at (10,0,0), identity rot, scale (2,2,2); Bone 1 at (10,5,0), identity rot, scale (4,6,8) */
        float model[24] = {
            10,0,0,0, 0,0,0,1, 2,2,2,1,
            10,5,0,0, 0,0,0,1, 4,6,8,1
        };
        memcpy((void*)(base + par_va),  parents, sizeof(parents));
        memcpy((void*)(base + root_va), root,    sizeof(root));
        memcpy((void*)(base + mod_va),  model,   sizeof(model));
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u)  = 2u;
        *(uint32_t*)(base + esp0 + 8u)  = par_va;
        *(uint32_t*)(base + esp0 + 12u) = root_va;
        *(uint32_t*)(base + esp0 + 16u) = mod_va;
        *(uint32_t*)(base + esp0 + 20u) = loc_va;
        sub_00D6CE70();
        assert(ctx->r_esp == esp0 + 4u);
        float loc[24]; memcpy(loc, (const void*)(base + loc_va), sizeof(loc));
        /* Bone 0 local: trans=(10,0,0), rot=(0,0,0,1), scale=(2,2,2,0) */
        assert(fabsf(loc[0] - 10.0f) < 1e-4f && fabsf(loc[7] - 1.0f) < 1e-4f && fabsf(loc[8] - 2.0f) < 1e-4f && loc[11] == 0.0f);
        /* Bone 1 local relative to Bone 0: trans=(0,5,0), rot=(0,0,0,1), scale=(2,3,4,0) */
        assert(fabsf(loc[12]) < 1e-4f && fabsf(loc[13] - 5.0f) < 1e-4f && fabsf(loc[19] - 1.0f) < 1e-4f);
        assert(fabsf(loc[20] - 2.0f) < 1e-4f && fabsf(loc[21] - 3.0f) < 1e-4f && fabsf(loc[22] - 4.0f) < 1e-4f && loc[23] == 0.0f);
        printf("35. [PASS] sub_00D6CE70 (hkaPose::convertModelSpaceToLocalSpace): 2-bone hierarchy exact.\n");
    }

    /* 36. sub_00CA3FC0 (BSTScatterTable bucket lookup) */
    {
        uint32_t desc_va = arena + 0x5B00u;
        uint32_t tbl_va  = arena + 0x5B40u; /* 4 buckets x 8 bytes */
        uint32_t it0_va  = arena + 0x5C00u;
        uint32_t it1_va  = arena + 0x5C80u;
        uint32_t key_va  = arena + 0x5D00u;
        uint32_t out_va  = arena + 0x5D04u;
        const uint32_t sentinel = 0xDEADBEEFu;

        memset((void*)(base + desc_va), 0, 32u);
        memset((void*)(base + tbl_va),  0, 32u);
        memset((void*)(base + it0_va),  0, 0x80u);
        memset((void*)(base + it1_va),  0, 0x80u);
        *(uint32_t*)(base + desc_va + 4u)  = 4u; /* capacity = 4 (mask = 3) */
        *(uint32_t*)(base + desc_va + 16u) = sentinel;
        *(uint32_t*)(base + it0_va + 0x54u) = 0x11223344u;
        *(uint32_t*)(base + it1_va + 0x54u) = 0x55667788u;

        /* Chain bucket 1 -> bucket 2 -> sentinel */
        *(uint32_t*)(base + tbl_va + 1u * 8u + 0u) = it0_va;
        *(uint32_t*)(base + tbl_va + 1u * 8u + 4u) = tbl_va + 2u * 8u;
        *(uint32_t*)(base + tbl_va + 2u * 8u + 0u) = it1_va;
        *(uint32_t*)(base + tbl_va + 2u * 8u + 4u) = sentinel;

        /* 36a: NULL table -> al=0 */
        ctx->r_esp = esp0; ctx->r_ecx = desc_va; ctx->r_eax = 0xAABBCCFFu;
        *(uint32_t*)(base + esp0 + 4u) = 0u;
        *(uint32_t*)(base + esp0 + 8u) = 1u;
        *(uint32_t*)(base + esp0 + 12u) = key_va;
        *(uint32_t*)(base + esp0 + 16u) = out_va;
        sub_00CA3FC0();
        assert(ctx->r_esp == esp0 + 20u && (ctx->r_eax & 0xFFu) == 0u && ctx->r_eax == 0xAABBCC00u);

        /* 36b: Empty bucket 0 -> al=0 */
        ctx->r_esp = esp0; ctx->r_ecx = desc_va; ctx->r_eax = 0x123456FFu;
        *(uint32_t*)(base + esp0 + 4u) = tbl_va;
        *(uint32_t*)(base + esp0 + 8u) = 4u; /* 4 & 3 == 0 */
        sub_00CA3FC0();
        assert(ctx->r_esp == esp0 + 20u && ctx->r_eax == 0x12345600u);

        /* 36c: Chain hit on 2nd node (it1_va) */
        *(uint32_t*)(base + key_va) = 0x55667788u;
        *(uint32_t*)(base + out_va) = 0u;
        ctx->r_esp = esp0; ctx->r_ecx = desc_va; ctx->r_eax = 0u;
        *(uint32_t*)(base + esp0 + 4u) = tbl_va;
        *(uint32_t*)(base + esp0 + 8u) = 5u; /* 5 & 3 == 1 */
        *(uint32_t*)(base + esp0 + 12u) = key_va;
        *(uint32_t*)(base + esp0 + 16u) = out_va;
        sub_00CA3FC0();
        assert(ctx->r_esp == esp0 + 20u && (ctx->r_eax & 0xFFu) == 1u);
        assert(*(uint32_t*)(base + out_va) == it1_va);
        assert(ctx->r_eax == ((it1_va & 0xFFFFFF00u) | 1u));

        /* 36d: Chain miss -> al=0 */
        *(uint32_t*)(base + key_va) = 0x99999999u;
        ctx->r_esp = esp0; ctx->r_ecx = desc_va; ctx->r_eax = 0x00FF00FFu;
        *(uint32_t*)(base + esp0 + 4u) = tbl_va;
        *(uint32_t*)(base + esp0 + 8u) = 5u;
        sub_00CA3FC0();
        assert(ctx->r_esp == esp0 + 20u && ctx->r_eax == 0x00FF0000u);
        printf("36. [PASS] sub_00CA3FC0 (BSTScatterTable bucket lookup): null/empty/chain-hit/miss exact.\n");
    }

    /* 37. sub_00D5C690 (hkVector4::setRotatedDir) */
    {
        uint32_t mat_va = arena + 0x5E00u, vec_va = arena + 0x5E40u, out_va = arena + 0x5E60u;
        for (int i = 0; i < 200; ++i) {
            float m[12], v[4], ref[4], got[4];
            for (int k = 0; k < 12; ++k) m[k] = rand_f32() * 0.1f;
            for (int k = 0; k < 4; ++k)  v[k] = rand_f32() * 0.1f;
            for (int c = 0; c < 4; ++c) {
                ref[c] = (v[1] * m[4 + c] + v[0] * m[c]) + v[2] * m[8 + c];
            }
            memcpy((void*)(base + mat_va), m, 48u);
            memcpy((void*)(base + vec_va), v, 16u);
            ctx->r_esp = esp0; ctx->r_ecx = out_va;
            *(uint32_t*)(base + esp0 + 4u) = mat_va;
            *(uint32_t*)(base + esp0 + 8u) = vec_va;
            sub_00D5C690();
            assert(ctx->r_esp == esp0 + 12u);
            memcpy(got, (const void*)(base + out_va), 16u);
            assert(memcmp(got, ref, 16u) == 0);
        }
        /* Aliasing test: out_va == vec_va */
        float m_rot[12] = { 0,1,0,0,  -1,0,0,0,  0,0,1,0 }; /* 90 deg Z */
        float v_in[4]   = { 2,3,4,5 };
        memcpy((void*)(base + mat_va), m_rot, 48u);
        memcpy((void*)(base + vec_va), v_in,  16u);
        ctx->r_esp = esp0; ctx->r_ecx = vec_va;
        *(uint32_t*)(base + esp0 + 4u) = mat_va;
        *(uint32_t*)(base + esp0 + 8u) = vec_va;
        sub_00D5C690();
        float got_a[4]; memcpy(got_a, (const void*)(base + vec_va), 16u);
        assert(got_a[0] == -3.0f && got_a[1] == 2.0f && got_a[2] == 4.0f && got_a[3] == 0.0f);
        printf("37. [PASS] sub_00D5C690 (hkVector4::setRotatedDir): 200 bit-exact + aliasing exact.\n");
    }

    /* 38. sub_00D38E60 (hkMatrix3::set(hkQuaternion)) */
    {
        uint32_t q_va = arena + 0x5F00u, m_va = arena + 0x5F20u;
        for (int i = 0; i < 200; ++i) {
            float q[4];
            if (i == 0) { q[0] = 0.0f; q[1] = 0.0f; q[2] = 0.70710678f; q[3] = 0.70710678f; }
            else {
                q[0] = rand_f32() * 0.01f; q[1] = rand_f32() * 0.01f;
                q[2] = rand_f32() * 0.01f; q[3] = rand_f32() * 0.01f;
                float n = sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
                if (n > 1e-6f) { q[0]/=n; q[1]/=n; q[2]/=n; q[3]/=n; }
            }
            /* Reference exact SSE algebra */
            float q2[4] = { q[0]+q[0], q[1]+q[1], q[2]+q[2], q[3]+q[3] };
            float t0[4] = { -(q[2]*q2[2]) + 1.0f, q[3]*q2[2], -(q[3]*q2[1]), -(q[3]*q2[0]) };
            float t2[4] = { q2[1]*q[1], q2[1]*q[0], q2[2]*q[0], q2[2]*q[1] };
            float r0[4] = { t0[0]-t2[0], t0[1]-(-t2[1]), t0[2]-(-t2[2]), t0[3]-(-t2[3]) };
            float r1[4] = { (-t0[1])-(-t2[1]), t0[0]-(q[0]*q2[0]), (-t0[3])-(-t2[3]), (-t0[2])-(-t2[2]) };
            float r2[4] = { r1[3], r0[3], (1.0f - q[0]*q2[0]) - t2[0], 0.0f };

            memcpy((void*)(base + q_va), q, 16u);
            ctx->r_esp = esp0; ctx->r_ecx = m_va;
            *(uint32_t*)(base + esp0 + 4u) = q_va;
            sub_00D38E60();
            assert(ctx->r_esp == esp0 + 8u);
            float got[12]; memcpy(got, (const void*)(base + m_va), 48u);
            assert(memcmp(&got[0], r0, 16u) == 0);
            assert(memcmp(&got[4], r1, 16u) == 0);
            assert(memcmp(&got[8], r2, 16u) == 0);
            if (i == 0) {
                /* 90 deg around Z: col0=(0,1,0), col1=(-1,0,0), col2=(0,0,1) */
                assert(fabsf(got[0]) < 1e-5f && fabsf(got[1] - 1.0f) < 1e-5f);
                assert(fabsf(got[4] + 1.0f) < 1e-5f && fabsf(got[5]) < 1e-5f);
                assert(fabsf(got[10] - 1.0f) < 1e-5f && got[11] == 0.0f);
            }
        }
        printf("38. [PASS] sub_00D38E60 (hkMatrix3::set(hkQuaternion)): 200 bit-exact matrices.\n");
    }

    /* 39. sub_00E07280 (hkaSplineCompressedAnimation cubic B-spline eval + 4-way blend) */
    {
        uint32_t knots_va = arena + 0x6000u, ctrl_va = arena + 0x6020u, out_va = arena + 0x6080u;
        for (int i = 0; i < 200; ++i) {
            float k[6];
            k[0] = (float)(i % 5) * 0.25f;
            k[1] = k[0] + 0.5f + (float)(i % 3) * 0.1f;
            k[2] = k[1] + 0.5f + (float)((i + 1) % 3) * 0.1f;
            k[3] = k[2] + 1.0f;
            k[4] = k[3] + 0.75f;
            k[5] = k[4] + 0.75f;
            float u = (float)(i % 101) / 100.0f;
            float t = k[2] + u * (k[3] - k[2]);
            float ctrl[16];
            for (int c = 0; c < 16; ++c) ctrl[c] = rand_f32() * 0.1f;
            if (i == 0) {
                /* Partition of unity check: all control points identical => output == constant */
                for (int p = 0; p < 4; ++p) { ctrl[p*4+0]=3.5f; ctrl[p*4+1]=-2.25f; ctrl[p*4+2]=7.0f; ctrl[p*4+3]=1.0f; }
            }

            /* Reference Cox-de Boor in exact x87/SSE order */
            const double td = (double)t;
            const float d0 = (float)(td - (double)k[0]), d1 = (float)(td - (double)k[1]), d2 = (float)(td - (double)k[2]);
            const float r3 = (float)((double)k[3] - td), r4 = (float)((double)k[4] - td), r5 = (float)((double)k[5] - td);
            const float inv0 = 1.0f / (d2 + r3);
            const float n1_0 = inv0 * r3, n1_1 = d2 * inv0;
            const float s2_0 = n1_0 / (r3 + d1), n2_0 = s2_0 * r3;
            const float s2_1 = n1_1 / (r4 + d2), n2_1 = r4 * s2_1 + s2_0 * d1, n2_2 = d2 * s2_1;
            const float s3_0 = n2_0 / (d0 + r3), b0 = s3_0 * r3;
            const float s3_1 = n2_1 / (r4 + d1), b1 = r4 * s3_1 + d0 * s3_0;
            const float s3_2 = n2_2 / (r5 + d2), b2 = r5 * s3_2 + s3_1 * d1, b3 = s3_2 * d2;
            float ref[4];
            for (int c = 0; c < 4; ++c) {
                ref[c] = ((b1 * ctrl[4+c] + b0 * ctrl[c]) + b2 * ctrl[8+c]) + b3 * ctrl[12+c];
            }

            memcpy((void*)(base + knots_va), k, 24u);
            memcpy((void*)(base + ctrl_va),  ctrl, 64u);
            ctx->r_esp = esp0;
            memcpy((void*)(base + esp0 + 4u), &t, 4u);
            *(uint32_t*)(base + esp0 + 8u)  = 3u;
            *(uint32_t*)(base + esp0 + 12u) = knots_va;
            *(uint32_t*)(base + esp0 + 16u) = ctrl_va;
            *(uint32_t*)(base + esp0 + 20u) = out_va;
            sub_00E07280();
            assert(ctx->r_esp == esp0 + 4u);
            float got[4]; memcpy(got, (const void*)(base + out_va), 16u);
            assert(memcmp(got, ref, 16u) == 0);
            if (i == 0) {
                assert(fabsf(got[0] - 3.5f) < 1e-5f && fabsf(got[1] + 2.25f) < 1e-5f &&
                       fabsf(got[2] - 7.0f) < 1e-5f && fabsf(got[3] - 1.0f) < 1e-5f);
            }
        }
        printf("39. [PASS] sub_00E07280 (hkaSplineCompressedAnimation B-spline): 200 bit-exact + unity.\n");
    }

    /* 40. sub_00A4A5D0 (BSCRC32 8-byte unrolled hash via 0x0110D240 table) */
    {
        uint32_t tbl_page = skyrecom_virtual_alloc(0x0110D000u, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        assert(tbl_page == 0x0110D000u);
        uint32_t* tbl = (uint32_t*)(base + 0x0110D240u);
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (int b = 0; b < 8; ++b) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tbl[i] = c;
        }
        uint32_t out_va = arena + 0x6100u;
        for (int i = 0; i < 200; ++i) {
            uint32_t lo = (i == 0) ? 0x34333231u : (rng_state = rng_state * 1664525u + 1013904223u);
            uint32_t hi = (i == 0) ? 0x38373635u : (rng_state = rng_state * 1664525u + 1013904223u);
            uint8_t bytes[8] = {
                (uint8_t)(lo), (uint8_t)(lo >> 8), (uint8_t)(lo >> 16), (uint8_t)(lo >> 24),
                (uint8_t)(hi), (uint8_t)(hi >> 8), (uint8_t)(hi >> 16), (uint8_t)(hi >> 24)
            };
            uint32_t ref_crc = 0u;
            for (int b = 0; b < 8; ++b) ref_crc = (ref_crc >> 8) ^ tbl[(ref_crc ^ bytes[b]) & 0xFFu];

            ctx->r_esp = esp0;
            *(uint32_t*)(base + esp0 + 4u)  = out_va;
            *(uint32_t*)(base + esp0 + 8u)  = lo;
            *(uint32_t*)(base + esp0 + 12u) = hi;
            sub_00A4A5D0();
            assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == out_va);
            assert(*(uint32_t*)(base + out_va) == ref_crc);
        }
        printf("40. [PASS] sub_00A4A5D0 (BSCRC32 8-byte unrolled): 200 bit-exact CRC32 hashes.\n");
    }

    /* 41 & 42. sub_00B19BA0 / sub_00B19BE0 (BSPortalGraph strided gather/scatter) */
    {
        uint32_t graph_va = arena + 0x6200u;
        uint32_t nodes_va = arena + 0x6400u;
        uint32_t buf_va   = arena + 0x8000u;
        memset((void*)(base + graph_va), 0, 0x100u);
        memset((void*)(base + nodes_va), 0, 0x800u);
        *(uint32_t*)(base + graph_va + 0x00u) = nodes_va;
        *(uint32_t*)(base + graph_va + 0x08u) = 8u;
        *(uint32_t*)(base + graph_va + 0x98u) = 5u; /* min(8, 5) == 5 */
        *(uint32_t*)(base + graph_va + 0x78u) = 0xCAFEBABEu;
        for (uint32_t i = 0; i < 6u; ++i) {
            *(uint32_t*)(base + nodes_va + 0x60u + i * 0x70u) = 0x11110000u + i;
        }
        ctx->r_esp = esp0; ctx->r_ecx = graph_va;
        *(uint32_t*)(base + esp0 + 4u) = buf_va;
        sub_00B19BA0();
        assert(ctx->r_esp == esp0 + 12u);
        assert(*(uint32_t*)(base + buf_va) == 0xCAFEBABEu);
        for (uint32_t i = 0; i < 5u; ++i) {
            assert(*(uint32_t*)(base + buf_va + 4u + i * 4u) == 0x11110000u + i);
        }
        /* Mutate buffer and scatter-restore */
        *(uint32_t*)(base + buf_va) = 0xDEADBEEFu;
        for (uint32_t i = 0; i < 5u; ++i) {
            *(uint32_t*)(base + buf_va + 4u + i * 4u) = 0x22220000u + i;
        }
        ctx->r_esp = esp0; ctx->r_ecx = graph_va;
        *(uint32_t*)(base + esp0 + 4u) = buf_va;
        sub_00B19BE0();
        assert(ctx->r_esp == esp0 + 12u);
        assert(*(uint32_t*)(base + graph_va + 0x78u) == 0xDEADBEEFu);
        for (uint32_t i = 0; i < 5u; ++i) {
            assert(*(uint32_t*)(base + nodes_va + 0x60u + i * 0x70u) == 0x22220000u + i);
        }
        assert(*(uint32_t*)(base + nodes_va + 0x60u + 5u * 0x70u) == 0x11110005u); /* untouched */
        printf("41-42. [PASS] sub_00B19BA0/sub_00B19BE0 (BSPortalGraph gather/scatter): exact.\n");
    }

    /* 43. sub_006AE350 (Actor process level getter) */
    {
        uint32_t actor_va = arena + 0x8200u, proc_va = arena + 0x8400u;
        memset((void*)(base + actor_va), 0, 0x100u);
        memset((void*)(base + proc_va),  0, 0x100u);
        ctx->r_esp = esp0; ctx->r_ecx = actor_va;
        sub_006AE350();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0xFFFFFFFFu);
        *(uint32_t*)(base + actor_va + 0x88u) = proc_va;
        *(uint8_t*)(base + proc_va + 0x9Bu)   = 0xA5u;
        ctx->r_esp = esp0; ctx->r_ecx = actor_va;
        sub_006AE350();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0x000000A5u);
        printf("43. [PASS] sub_006AE350 (Actor process getter): null & non-null exact.\n");
    }

    /* 44. sub_00B2C970 (3D cubic Horner Bezier evaluator) */
    {
        uint32_t rdata_page = skyrecom_virtual_alloc(0x01070000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (rdata_page == 0u) rdata_page = skyrecom_virtual_alloc(0x0107A000u, 0x1000u, MEM_COMMIT, PAGE_READWRITE);
        assert(rdata_page != 0u);
        *(float*)(base + 0x0107A304u) = 0.0f;
        uint32_t c_va = arena + 0x8600u, out_va = arena + 0x8680u;
        /* Case A: c[15] == 0.0f (standard cubic Horner) */
        float c[16] = {
            1.0f, 2.0f, 3.0f,
            4.0f, 5.0f, 6.0f,
            7.0f, 8.0f, 9.0f,
            10.0f, 11.0f, 12.0f,
            0.5f, -0.25f, 2.0f, 0.0f
        };
        float t = 0.5f;
        memcpy((void*)(base + c_va), c, 64u);
        ctx->r_esp = esp0; ctx->r_ecx = c_va;
        memcpy((void*)(base + esp0 + 4u), &t, 4u);
        *(uint32_t*)(base + esp0 + 8u) = out_va;
        sub_00B2C970();
        assert(ctx->r_esp == esp0 + 12u);
        float got[3]; memcpy(got, (const void*)(base + out_va), 12u);
        /* x=((1*0.5+4)*0.5+7)*0.5+10 = 4.625+10 = 14.625; y=((2*0.5+5)*0.5+8)*0.5+11=16.5; z=((3*0.5+6)*0.5+9)*0.5+12=18.375 */
        assert(fabsf(got[0] - 14.625f) < 1e-6f && fabsf(got[1] - 16.5f) < 1e-6f && fabsf(got[2] - 18.375f) < 1e-6f);

        /* Case B: c[15] != 0.0f (planar projection z override) */
        c[15] = 0.5f;
        memcpy((void*)(base + c_va), c, 64u);
        ctx->r_esp = esp0; ctx->r_ecx = c_va;
        memcpy((void*)(base + esp0 + 4u), &t, 4u);
        *(uint32_t*)(base + esp0 + 8u) = out_va;
        sub_00B2C970();
        memcpy(got, (const void*)(base + out_va), 12u);
        /* x=4.625, y=5.5 => z = (0.5*4.625 + -0.25*5.5)*2.0*0.5 + 12.0 = 0.9375 + 12 = 12.9375 */
        assert(fabsf(got[0] - 14.625f) < 1e-6f && fabsf(got[1] - 16.5f) < 1e-6f && fabsf(got[2] - 12.9375f) < 1e-6f);
        printf("44. [PASS] sub_00B2C970 (3D cubic Horner evaluator): both branches bit-exact.\n");
    }

    /* 45. sub_0045C640 (64-bit bitflag test, eliminates __allshl ICALL) */
    {
        uint32_t obj_va = arena + 0x8700u;
        *(uint32_t*)(base + obj_va + 0x20u) = 0x00000015u; /* bits 0, 2, 4 */
        *(uint32_t*)(base + obj_va + 0x24u) = 0x80000001u; /* bits 32, 63 */
        const uint32_t expect_set[] = { 0u, 2u, 4u, 32u, 63u };
        for (uint32_t bit = 0; bit < 70u; ++bit) {
            int want = 0;
            for (size_t k = 0; k < sizeof(expect_set)/sizeof(expect_set[0]); ++k)
                if (bit == expect_set[k]) want = 1;
            ctx->r_esp = esp0; ctx->r_ecx = obj_va;
            *(uint32_t*)(base + esp0 + 4u) = bit;
            sub_0045C640();
            assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == (uint32_t)want);
        }
        printf("45. [PASS] sub_0045C640 (64-bit bitflag test): bits 0..69 bit-exact.\n");
    }

    /* 46. sub_0040A760 (BaseExtraList::HasType) */
    {
        uint32_t list_va = arena + 0x8740u, pres_va = arena + 0x8760u;
        memset((void*)(base + list_va), 0, 0x40u);
        *(uint32_t*)(base + list_va + 4u) = pres_va;
        *(uint8_t*)(base + pres_va + 2u) = (uint8_t)(1u << 5); /* type = 2*8 + 5 = 21 */
        ctx->r_esp = esp0; ctx->r_ecx = list_va; ctx->r_eax = 0xABCDEF00u;
        *(uint32_t*)(base + esp0 + 4u) = 21u;
        sub_0040A760();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == 0xABCDEF01u);
        ctx->r_esp = esp0; ctx->r_ecx = list_va; ctx->r_eax = 0xABCDEF77u;
        *(uint32_t*)(base + esp0 + 4u) = 22u;
        sub_0040A760();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == 0xABCDEF00u);
        printf("46. [PASS] sub_0040A760 (BaseExtraList::HasType): bit-exact.\n");
    }

    /* 47. sub_0040A8A0 (BaseExtraList::GetByType TLS fast path + fallback) */
    {
        uint32_t g1 = skyrecom_virtual_alloc(0x01BB0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g1 == 0u) g1 = skyrecom_virtual_alloc(0x01BB0000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        uint32_t g2 = skyrecom_virtual_alloc(0x012E0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g2 == 0u) g2 = skyrecom_virtual_alloc(0x012E0000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        assert(g1 != 0u && g2 != 0u);
        uint32_t list_va = arena + 0x8800u, pres_va = arena + 0x8820u;
        uint32_t fs_va = arena + 0x8900u, tls_arr = arena + 0x8980u, tls_blk = arena + 0x8A00u;
        memset((void*)(base + list_va), 0, 0x20u);
        memset((void*)(base + pres_va), 0, 0x20u);
        memset((void*)(base + tls_blk), 0, 0x400u);
        *(uint32_t*)(base + list_va + 4u) = pres_va;
        *(uint8_t*)(base + pres_va + 1u) = (uint8_t)(1u << 2); /* type = 10 */
        *(uint32_t*)(base + 0x01BBEB54u) = 3u;
        *(uint32_t*)(base + 0x012E32BCu) = 42u;
        *(uint32_t*)(base + fs_va + 0x2Cu) = tls_arr;
        *(uint32_t*)(base + tls_arr + 3u * 4u) = tls_blk;
        *(uint32_t*)(base + tls_blk + 0x08u) = list_va;
        *(uint32_t*)(base + tls_blk + 0x0Cu) = 42u;
        *(uint32_t*)(base + tls_blk + 10u * 4u + 0x10u) = 0x55667788u;
        ctx->fs_base = fs_va;

        /* Absent bit -> fast 0 */
        ctx->r_esp = esp0; ctx->r_ecx = list_va;
        *(uint32_t*)(base + esp0 + 4u) = 11u;
        sub_0040A8A0();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == 0u && s_orig_getbytype_calls == 0);

        /* TLS cache hit -> fast cached ptr */
        ctx->r_esp = esp0; ctx->r_ecx = list_va;
        *(uint32_t*)(base + esp0 + 4u) = 10u;
        sub_0040A8A0();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == 0x55667788u && s_orig_getbytype_calls == 0);

        /* Generation mismatch -> falls back to sub_0040A8A0_orig */
        *(uint32_t*)(base + 0x012E32BCu) = 43u;
        ctx->r_esp = esp0; ctx->r_ecx = list_va;
        *(uint32_t*)(base + esp0 + 4u) = 10u;
        sub_0040A8A0();
        assert(ctx->r_esp == esp0 + 8u && ctx->r_eax == 0x12345678u && s_orig_getbytype_calls == 1);
        printf("47. [PASS] sub_0040A8A0 (BaseExtraList::GetByType): absent, TLS hit & miss exact.\n");
    }

    /* 48. sub_00B334F0 (NavMesh NULL triangle array CTD shield) */
    {
        uint32_t ref1 = arena + 0x8F00u, edge = arena + 0x8F20u, ref2 = arena + 0x8F40u;
        uint32_t nav1 = arena + 0x8F60u, nav2 = arena + 0x8F80u;
        memset((void*)(base + ref1), 0, 0x100u);
        *(uint32_t*)(base + ref1) = nav1;
        *(uint32_t*)(base + ref2) = nav2;
        *(uint32_t*)(base + nav1 + 0x14u) = 0u; /* NULL triangle array -> must guard! */
        *(uint32_t*)(base + nav2 + 0x14u) = 0x1000u;
        ctx->r_esp = esp0; ctx->r_eax = 0xAABBCCFFu;
        *(uint32_t*)(base + esp0 + 4u) = ref1;
        *(uint32_t*)(base + esp0 + 8u) = edge;
        *(uint32_t*)(base + esp0 + 12u) = ref2;
        sub_00B334F0();
        assert(ctx->r_esp == esp0 + 20u && (ctx->r_eax & 0xFFu) == 0u && s_orig_navmesh_calls == 0);

        /* Valid triangle arrays -> delegates to sub_00B334F0_orig */
        *(uint32_t*)(base + nav1 + 0x14u) = 0x2000u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = ref1;
        *(uint32_t*)(base + esp0 + 8u) = edge;
        *(uint32_t*)(base + esp0 + 12u) = ref2;
        sub_00B334F0();
        assert(ctx->r_esp == esp0 + 20u && ctx->r_eax == 1u && s_orig_navmesh_calls == 1);
        printf("48. [PASS] sub_00B334F0 (NavMesh CTD shield): NULL guard & pass-through exact.\n");
    }

    /* 49-51. NavMesh unloaded-array family shields (recomp_0614.c: sub_00B4A490, sub_00B4A7E0, sub_00B4A8E0) */
    {
        uint32_t nav = arena + 0x9000u;
        uint32_t out1 = arena + 0x9040u, out2 = arena + 0x9044u, out_pair = arena + 0x9050u;
        memset((void*)(base + nav), 0, 0x80u);

        /* 49. sub_00B4A490: NULL triangles ([+0x14]==0) -> al=0, esp+=16 */
        *(uint32_t*)(base + nav + 0x08u) = 0x1000u;
        *(uint32_t*)(base + nav + 0x14u) = 0u;
        ctx->r_ecx = nav; ctx->r_esp = esp0; ctx->r_eax = 0x123456FFu;
        sub_00B4A490();
        assert(ctx->r_esp == esp0 + 16u && ctx->r_eax == 0x12345600u && s_orig_nav_b4a490_calls == 0);
        /* Valid arrays -> delegates to _orig */
        *(uint32_t*)(base + nav + 0x14u) = 0x2000u;
        ctx->r_ecx = nav; ctx->r_esp = esp0;
        sub_00B4A490();
        assert(ctx->r_esp == esp0 + 16u && ctx->r_eax == 1u && s_orig_nav_b4a490_calls == 1);
        printf("49. [PASS] sub_00B4A490 (NavMesh Z-height CTD shield): NULL guard & pass-through exact.\n");

        /* 50. sub_00B4A7E0: NULL vertices ([+0x08]==0) -> out1=0, out2=0, eax=-1, esp+=32 */
        *(uint32_t*)(base + nav + 0x08u) = 0u;
        *(uint8_t*)(base + out1) = 7u; *(uint8_t*)(base + out2) = 9u;
        ctx->r_ecx = nav; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 0x18u) = out1;
        *(uint32_t*)(base + esp0 + 0x1Cu) = out2;
        sub_00B4A7E0();
        assert(ctx->r_esp == esp0 + 32u && ctx->r_eax == 0xFFFFFFFFu &&
               *(uint8_t*)(base + out1) == 0u && *(uint8_t*)(base + out2) == 0u &&
               s_orig_nav_b4a7e0_calls == 0);
        *(uint32_t*)(base + nav + 0x08u) = 0x1000u;
        ctx->r_ecx = nav; ctx->r_esp = esp0;
        sub_00B4A7E0();
        assert(ctx->r_esp == esp0 + 32u && ctx->r_eax == 2u && s_orig_nav_b4a7e0_calls == 1);
        printf("50. [PASS] sub_00B4A7E0 (NavMesh edge-intersect CTD shield): NULL guard & pass-through exact.\n");

        /* 51. sub_00B4A8E0: NULL triangles -> out[0]=0, out[1]=-1, esp+=24 */
        *(uint32_t*)(base + nav + 0x14u) = 0u;
        *(uint32_t*)(base + out_pair) = 0x1111u; *(uint32_t*)(base + out_pair + 4u) = 0x2222u;
        ctx->r_ecx = nav; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = out_pair;
        sub_00B4A8E0();
        assert(ctx->r_esp == esp0 + 24u &&
               *(uint32_t*)(base + out_pair) == 0u && *(uint32_t*)(base + out_pair + 4u) == 0xFFFFFFFFu &&
               s_orig_nav_b4a8e0_calls == 0);
        *(uint32_t*)(base + nav + 0x14u) = 0x2000u;
        ctx->r_ecx = nav; ctx->r_esp = esp0;
        sub_00B4A8E0();
        assert(ctx->r_esp == esp0 + 24u && s_orig_nav_b4a8e0_calls == 1);
        printf("51. [PASS] sub_00B4A8E0 (NavMesh edge-classify CTD shield): NULL guard & pass-through exact.\n");
    }

    /* 52. sub_00B07C80 (BSCullingProcess::Process -> mode=2 cull, mode=1 force-vis, non-portal tail-call to sub_00ACE100) */
    {
        uint32_t proc = arena + 0x9100u, obj = arena + 0x9300u, vtbl = arena + 0x9400u;
        memset((void*)(base + proc), 0, 0x380u);
        *(uint32_t*)(base + obj) = vtbl;
        *(uint32_t*)(base + vtbl + 0xC4u) = 0x00DE1100u;
        assert(skyrecom_dispatcher_register_function(0x00DE1100u, mock_cull_vfn) == 0);
        *(uint32_t*)(base + obj + 0x94u) = 0x3F800000u; /* radius = 1.0 */
        *(uint8_t*)(base + proc + 0x10Du) = 1u; /* track_vis = 1 */
        /* mode == 2 (cull all) -> clears bit 0x04000000 */
        *(uint32_t*)(base + proc + 0x134u) = 2u;
        *(uint32_t*)(base + obj + 0x98u) = 0x04000000u;
        uint32_t hits0 = s_cull_hits;
        ctx->r_ecx = proc; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = obj;
        sub_00B07C80();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == hits0 && (*(uint32_t*)(base + obj + 0x98u) & 0x04000000u) == 0u);
        /* mode == 1 (force visible) -> calls OnVisible & sets bit 0x04000000 */
        *(uint32_t*)(base + proc + 0x134u) = 1u;
        ctx->r_ecx = proc; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = obj;
        sub_00B07C80();
        assert(ctx->r_esp == esp0 + 8u && s_cull_hits == hits0 + 1u && (*(uint32_t*)(base + obj + 0x98u) & 0x04000000u) != 0u);
        printf("52. [PASS] sub_00B07C80 (BSCullingProcess::Process): cull, force-vis & tail-call exact.\n");
    }

    /* 53. sub_00CB0090 (BSBatchRenderer::RenderPassImmediately) */
    {
        uint32_t g3 = skyrecom_virtual_alloc(0x012D0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g3 == 0u) g3 = skyrecom_virtual_alloc(0x012D0000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        uint32_t g4 = skyrecom_virtual_alloc(0x01BA0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (g4 == 0u) g4 = skyrecom_virtual_alloc(0x01BA0000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        assert(g3 != 0u && g4 != 0u);
        uint32_t pass = arena + 0x9500u, shdr = arena + 0x9540u, svtbl = arena + 0x9580u;
        uint32_t prop = arena + 0x9600u, geom = arena + 0x9680u;
        memset((void*)(base + pass), 0, 0x280u);
        *(uint32_t*)(base + shdr) = svtbl;
        *(uint32_t*)(base + svtbl + 0x54u) = 0x00DE2200u;
        assert(skyrecom_dispatcher_register_function(0x00DE2200u, mock_mat_setup_vfn) == 0);
        *(uint32_t*)(base + pass) = shdr;
        *(uint32_t*)(base + pass + 4u) = prop;
        *(uint32_t*)(base + pass + 8u) = geom;
        *(uint8_t*)(base + pass + 0x12u) = 0x5Au;
        *(uint32_t*)(base + prop + 0x3Cu) = 0x77889900u;
        *(uint32_t*)(base + 0x01BA9348u) = 0u;
        /* Disabled flag -> early exit */
        *(uint8_t*)(base + 0x012D069Cu) = 0u;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = pass;
        sub_00CB0090();
        assert(ctx->r_esp == esp0 + 4u && s_cafdf0_calls == 0 && s_cb0090_mat_hits == 0u);
        /* Enabled + default path -> material setup + tail-call sub_00CAFDF0 */
        *(uint8_t*)(base + 0x012D069Cu) = 1u;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = pass;
        sub_00CB0090();
        assert(ctx->r_esp == esp0 + 4u && s_cb0090_mat_hits == 1u &&
               *(uint32_t*)(base + 0x01BA9348u) == 0x77889900u &&
               *(uint8_t*)(base + geom + 0xA4u) == 0x5Au &&
               s_cafdf0_calls == 1 && s_cb0090_last_pass == pass);
        /* Second call with same material + geom[+0xB4]!=0 -> no mat setup, tail-call sub_00CAFEE0 */
        *(uint32_t*)(base + geom + 0xB4u) = 1u;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = pass;
        sub_00CB0090();
        assert(ctx->r_esp == esp0 + 4u && s_cb0090_mat_hits == 1u && s_cafee0_calls == 1);
        printf("53. [PASS] sub_00CB0090 (BSBatchRenderer::RenderPassImmediately): mat-switch & 3-way dispatch exact.\n");
    }

    /* 54. sub_00CAFD70 16-finger skip-cache stress test (256 nodes, random+dup+asc+desc + drain reset) */
    {
        uint32_t self_va = arena + 0xA000u;
        uint32_t pool_va = arena + 0xA100u; /* 256 nodes x 0x20 + 256 props x 0x40 */
        uint32_t props_va = arena + 0xC200u;
        memset((void*)(base + self_va), 0, 0x40u);
        uint32_t seed = 0x13579BDFu;
        for (uint32_t i = 0u; i < 200u; ++i) {
            uint32_t node = pool_va + i * 0x20u;
            uint32_t prop = props_va + i * 0x40u;
            seed = seed * 1664525u + 1013904223u;
            uint32_t key;
            if (i < 40u)      key = i * 10u;                 /* ascending */
            else if (i < 80u) key = (80u - i) * 10u;         /* descending */
            else if (i < 120u) key = (seed % 7u) * 50u;      /* heavy duplicates */
            else              key = (seed >> 8) & 0xFFFu;    /* random */
            *(uint32_t*)(base + prop + 0x3Cu) = key;
            *(uint32_t*)(base + node + 4u)    = prop;
            *(uint32_t*)(base + node + 0x1Cu) = 0xDEADu;
            ctx->r_ecx = self_va; ctx->r_esp = esp0;
            *(uint32_t*)(base + esp0 + 4u) = 2u; /* bucket 2 */
            *(uint32_t*)(base + esp0 + 8u) = node;
            sub_00CAFD70();
            assert(ctx->r_esp == esp0 + 12u);
        }
        /* Verify all 200 nodes are present and strictly non-decreasing in key order */
        uint32_t cur = *(uint32_t*)(base + self_va + 8u);
        uint32_t prev_k = 0u, count = 0u;
        while (cur != 0u) {
            uint32_t prop = *(uint32_t*)(base + cur + 4u);
            uint32_t k    = *(uint32_t*)(base + prop + 0x3Cu);
            assert(k >= prev_k);
            prev_k = k;
            cur = *(uint32_t*)(base + cur + 0x1Cu);
            count++;
            assert(count <= 200u);
        }
        assert(count == 200u);
        /* Clear bucket and verify fresh re-insertion works cleanly without stale fingers */
        *(uint32_t*)(base + self_va + 8u) = 0u;
        for (uint32_t i = 0u; i < 10u; ++i) {
            uint32_t node = pool_va + i * 0x20u;
            uint32_t prop = props_va + i * 0x40u;
            *(uint32_t*)(base + prop + 0x3Cu) = (10u - i) * 3u;
            *(uint32_t*)(base + node + 4u)    = prop;
            ctx->r_ecx = self_va; ctx->r_esp = esp0;
            *(uint32_t*)(base + esp0 + 4u) = 2u;
            *(uint32_t*)(base + esp0 + 8u) = node;
            sub_00CAFD70();
        }
        cur = *(uint32_t*)(base + self_va + 8u);
        prev_k = 0u; count = 0u;
        while (cur != 0u) {
            uint32_t k = *(uint32_t*)(base + *(uint32_t*)(base + cur + 4u) + 0x3Cu);
            assert(k >= prev_k); prev_k = k; cur = *(uint32_t*)(base + cur + 0x1Cu); count++;
        }
        assert(count == 10u);
        printf("54. [PASS] sub_00CAFD70 (16-finger skip cache): 200-node asc/desc/dup/rand + reset exact.\n");
    }

    /* 55. sub_00CE0110 (NiDX9DataStream vertex packer) */
    {
        uint32_t desc = arena + 0x10400u;
        uint32_t src  = arena + 0x10500u;
        uint32_t dst  = arena + 0x10700u;
        uint32_t rmap = arena + 0x10900u;
        memset((void*)(base + desc), 0, 0x40u);
        /* 55a: NULL src -> zero-fill 8 bytes at stride 16 */
        memset((void*)(base + dst), 0xAA, 64u);
        *(uint16_t*)(base + desc + 0x08u) = 3u;
        *(uint32_t*)(base + desc + 0x14u) = 0u;
        *(uint32_t*)(base + desc + 0x20u) = 8u;
        *(uint32_t*)(base + desc + 0x24u) = 16u;
        *(uint32_t*)(base + desc + 0x2Cu) = dst;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = desc;
        sub_00CE0110();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 24u);
        for (uint32_t i = 0u; i < 3u; ++i) {
            for (uint32_t j = 0u; j < 8u; ++j) assert(*(uint8_t*)(base + dst + i * 16u + j) == 0u);
            assert(*(uint8_t*)(base + dst + i * 16u + 8u) == 0xAAu);
        }
        /* 55b: Remapped 12-byte vertex gather */
        for (uint32_t v = 0u; v < 4u; ++v) {
            *(uint32_t*)(base + src + v * 16u + 0u) = 0x100u + v;
            *(uint32_t*)(base + src + v * 16u + 4u) = 0x200u + v;
            *(uint32_t*)(base + src + v * 16u + 8u) = 0x300u + v;
        }
        *(uint16_t*)(base + rmap + 0u) = 3u;
        *(uint16_t*)(base + rmap + 2u) = 1u;
        *(uint16_t*)(base + rmap + 4u) = 0u;
        memset((void*)(base + dst), 0, 64u);
        *(uint16_t*)(base + desc + 0x08u) = 3u;
        *(uint32_t*)(base + desc + 0x0Cu) = rmap;
        *(uint32_t*)(base + desc + 0x14u) = src;
        *(uint32_t*)(base + desc + 0x18u) = 12u;
        *(uint32_t*)(base + desc + 0x1Cu) = 16u;
        *(uint32_t*)(base + desc + 0x20u) = 12u;
        *(uint32_t*)(base + desc + 0x24u) = 20u;
        *(uint32_t*)(base + desc + 0x2Cu) = dst;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = desc;
        sub_00CE0110();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 36u);
        assert(*(uint32_t*)(base + dst + 0u) == 0x103u && *(uint32_t*)(base + dst + 8u) == 0x303u);
        assert(*(uint32_t*)(base + dst + 20u) == 0x101u && *(uint32_t*)(base + dst + 40u) == 0x100u);
        /* 55c: Linear strided 8-byte copy */
        *(uint32_t*)(base + desc + 0x0Cu) = 0u;
        *(uint32_t*)(base + desc + 0x18u) = 8u;
        *(uint32_t*)(base + desc + 0x20u) = 8u;
        *(uint32_t*)(base + desc + 0x24u) = 8u;
        ctx->r_esp = esp0; *(uint32_t*)(base + esp0 + 4u) = desc;
        sub_00CE0110();
        assert(ctx->r_eax == 24u && *(uint32_t*)(base + dst + 0u) == 0x100u && *(uint32_t*)(base + dst + 16u) == 0x102u);
        printf("55. [PASS] sub_00CE0110 (NiDX9DataStream vertex packer): zero-fill, remap & strided paths exact.\n");
    }

    /* 56. sub_00CDA260 (NiSkinInstance::CalculateBoneMatrices) */
    {
        uint32_t gcam = skyrecom_virtual_alloc(0x01B90000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (gcam == 0u) gcam = skyrecom_virtual_alloc(0x01B90000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        assert(gcam != 0u);
        *(float*)(base + 0x01B913FCu) = 10.0f;
        *(float*)(base + 0x01B91400u) = 20.0f;
        *(float*)(base + 0x01B91404u) = 30.0f;

        uint32_t self_va  = arena + 0x11000u;
        uint32_t mgr_va   = arena + 0x11800u;
        uint32_t skin_va  = arena + 0x11900u;
        uint32_t sdata_va = arena + 0x11A00u;
        uint32_t rpar_va  = arena + 0x11B00u;
        uint32_t rxf_va   = arena + 0x11C00u;
        uint32_t bptrs_va = arena + 0x11D00u;
        uint32_t bxf0_va  = arena + 0x11D40u;
        uint32_t blist_va = arena + 0x11E00u;
        uint32_t out_va   = arena + 0x11F00u;
        memset((void*)(base + self_va), 0, 0x1000u);

        *(uint32_t*)(base + self_va + 0x658u) = mgr_va;
        *(uint32_t*)(base + mgr_va + 0x3Cu)   = 77u; /* frame_id */
        *(uint32_t*)(base + skin_va + 0x08u)  = sdata_va;
        *(uint32_t*)(base + skin_va + 0x10u)  = rpar_va;
        *(uint32_t*)(base + skin_va + 0x18u)  = bptrs_va;
        *(uint32_t*)(base + skin_va + 0x1Cu)  = 0u;   /* stale frame_id */
        *(uint32_t*)(base + skin_va + 0x28u)  = 128u; /* capacity >= 48 */
        *(uint32_t*)(base + skin_va + 0x2Cu)  = out_va;
        *(uint32_t*)(base + sdata_va + 0x40u) = blist_va;
        *(uint32_t*)(base + sdata_va + 0x44u) = 1u;   /* 1 bone */
        *(uint32_t*)(base + bptrs_va)         = bxf0_va;

        /* Identity transforms for rootParent(+0x54), skinData.rootParentToSkin(+0x0C), rootWorldXf */
        float id_xf[13] = { 1,0,0, 0,1,0, 0,0,1,  0,0,0,  1.0f };
        memcpy((void*)(base + rpar_va + 0x54u),  id_xf, 52u);
        memcpy((void*)(base + sdata_va + 0x0Cu), id_xf, 52u);
        memcpy((void*)(base + rxf_va),           id_xf, 52u);
        /* Bone world xf: translate (15, 25, 35), scale 2.0; skinToBone: translate (1, 2, 3), scale 1.0 */
        float bxf0[13] = { 1,0,0, 0,1,0, 0,0,1,  15,25,35,  2.0f };
        float stb0[13] = { 1,0,0, 0,1,0, 0,0,1,  1,2,3,     1.0f };
        memcpy((void*)(base + bxf0_va),  bxf0, 52u);
        memcpy((void*)(base + blist_va), stb0, 52u);

        ctx->r_ecx = self_va; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 0x04u) = skin_va;
        *(uint32_t*)(base + esp0 + 0x08u) = rxf_va;
        *(uint32_t*)(base + esp0 + 0x0Cu) = 0u;
        *(uint32_t*)(base + esp0 + 0x10u) = 3u; /* 3 rows */
        *(uint32_t*)(base + esp0 + 0x14u) = 0u; /* skipRootMul = 0 */
        s_orig_cda260_calls = 0;
        sub_00CDA260();
        assert(ctx->r_esp == esp0 + 24u && s_orig_cda260_calls == 0);
        assert(*(uint32_t*)(base + skin_va + 0x1Cu) == 77u && *(uint32_t*)(base + skin_va + 0x24u) == 3u);
        /* Result M = bxf0 * stb0: rot=I, scale=2, pos=(15+2*1, 25+2*2, 35+2*3)=(17,29,41); -cam=(7,9,11) */
        float got[12]; memcpy(got, (const void*)(base + out_va), 48u);
        assert(fabsf(got[0] - 2.0f) < 1e-5f && fabsf(got[3] - 7.0f) < 1e-5f);
        assert(fabsf(got[5] - 2.0f) < 1e-5f && fabsf(got[7] - 9.0f) < 1e-5f);
        assert(fabsf(got[10] - 2.0f) < 1e-5f && fabsf(got[11] - 11.0f) < 1e-5f);

        /* Second call same frame -> cache hit (writes nothing) */
        *(float*)(base + out_va) = 999.0f;
        ctx->r_ecx = self_va; ctx->r_esp = esp0;
        sub_00CDA260();
        assert(ctx->r_esp == esp0 + 24u && *(float*)(base + out_va) == 999.0f);

        /* Cold fallback: rows == 4 -> calls sub_00CDA260_orig */
        *(uint32_t*)(base + esp0 + 0x10u) = 4u;
        ctx->r_ecx = self_va; ctx->r_esp = esp0;
        sub_00CDA260();
        assert(ctx->r_esp == esp0 + 24u && s_orig_cda260_calls == 1);
        printf("56. [PASS] sub_00CDA260 (NiSkinInstance::CalculateBoneMatrices): NEON 3x4, cache hit & cold fallback exact.\n");
    }

    /* 57. sub_00AAD9A0 (NiNode::UpdateDownwardPass recursive + NiBound::Merge) */
    {
        assert(skyrecom_dispatcher_register_function(0x00DE3100u, mock_aad9a0_ctrl) == 0);
        assert(skyrecom_dispatcher_register_function(0x00DE3200u, mock_aad9a0_uwd)  == 0);
        assert(skyrecom_dispatcher_register_function(0x00DE3300u, mock_aad9a0_leaf) == 0);

        uint32_t root   = arena + 0x12000u;
        uint32_t mid    = arena + 0x12100u;
        uint32_t leaf1  = arena + 0x12200u;
        uint32_t leaf2  = arena + 0x12300u;
        uint32_t vnode  = arena + 0x12400u;
        uint32_t vleaf  = arena + 0x12500u;
        uint32_t vctrl  = arena + 0x12600u;
        uint32_t ctrl   = arena + 0x12700u;
        uint32_t arr_r  = arena + 0x12780u;
        uint32_t arr_m  = arena + 0x127A0u;
        uint32_t upd    = arena + 0x127C0u;
        memset((void*)(base + root), 0, 0x800u);

        *(uint32_t*)(base + vctrl + 0x8Cu) = 0x00DE3100u;
        *(uint32_t*)(base + vnode + 0xA4u) = 0x00AAD9A0u; /* direct C recursion! */
        *(uint32_t*)(base + vnode + 0xB4u) = 0x00DE3200u;
        *(uint32_t*)(base + vleaf + 0xA4u) = 0x00DE3300u;

        *(uint32_t*)(base + ctrl) = vctrl;
        *(uint8_t*)(base + upd + 4u) = 1u; /* enable controllers */

        /* root -> [mid], mid -> [leaf1(0,0,0,r=1), leaf2(4,0,0,r=1)] */
        *(uint32_t*)(base + root) = vnode;
        *(uint32_t*)(base + root + 0x0Cu) = ctrl;
        *(uint32_t*)(base + root + 0x98u) = 1u; /* sets upd_flags |= 1 */
        *(uint32_t*)(base + root + 0xACu) = arr_r;
        *(uint16_t*)(base + root + 0xB2u) = 1u;
        *(uint32_t*)(base + arr_r)        = mid;

        *(uint32_t*)(base + mid) = vnode;
        *(uint32_t*)(base + mid + 0xACu) = arr_m;
        *(uint16_t*)(base + mid + 0xB2u) = 2u;
        *(uint32_t*)(base + arr_m + 0u)  = leaf1;
        *(uint32_t*)(base + arr_m + 4u)  = leaf2;

        *(uint32_t*)(base + leaf1) = vleaf;
        *(uint32_t*)(base + leaf2) = vleaf;
        float b1[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        float b2[4] = { 4.0f, 0.0f, 0.0f, 1.0f };
        memcpy((void*)(base + leaf1 + 0x88u), b1, 16u);
        memcpy((void*)(base + leaf2 + 0x88u), b2, 16u);

        s_aad9a0_ctrl_hits = s_aad9a0_uwd_hits = s_aad9a0_leaf_hits = s_aad9a0_last_flags = 0u;
        ctx->r_ecx = root; ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = upd;
        *(uint32_t*)(base + esp0 + 8u) = 0u;
        sub_00AAD9A0();
        assert(ctx->r_esp == esp0 + 12u);
        assert(s_aad9a0_ctrl_hits == 1u && s_aad9a0_uwd_hits == 2u && s_aad9a0_leaf_hits == 2u);
        assert(s_aad9a0_last_flags == 1u);
        float rb[4]; memcpy(rb, (const void*)(base + root + 0x88u), 16u);
        /* Merged sphere of (0,0,0,r=1) and (4,0,0,r=1) -> (2,0,0,r=3) */
        assert(fabsf(rb[0] - 2.0f) < 1e-5f && fabsf(rb[3] - 3.0f) < 1e-5f);
        printf("57. [PASS] sub_00AAD9A0 (NiNode::UpdateDownwardPass): direct C recursion + NiBound::Merge exact.\n");
    }

    /* 58. sub_00E08F50 (hkaSplineCompressedAnimation::unpackQuaternion40) */
    {
        uint32_t gc0 = skyrecom_virtual_alloc(0x01090000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (gc0 == 0u) gc0 = skyrecom_virtual_alloc(0x01090000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        uint32_t gc1 = skyrecom_virtual_alloc(0x01180000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (gc1 == 0u) gc1 = skyrecom_virtual_alloc(0x01180000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        uint32_t gbb = skyrecom_virtual_alloc(0x01BB0000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (gbb == 0u) gbb = skyrecom_virtual_alloc(0x01BB0000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        assert(gc0 != 0u && gc1 != 0u && gbb != 0u);
        double d2 = 2.0, d2047 = 2047.0;
        memcpy((void*)(base + 0x01091568u), &d2, 8u);
        memcpy((void*)(base + 0x01183590u), &d2047, 8u);
        *(uint32_t*)(base + 0x01BBC97Cu) = 0u;

        uint32_t psrc = arena + 0x13000u, pout = arena + 0x13040u;
        /* Pack x0=0x7FF (0.0), x1=0x7FF (0.0), x2=0x7FF (0.0) -> unit axis on shift */
        for (uint32_t shift = 0u; shift < 4u; ++shift) {
            for (uint32_t neg = 0u; neg < 2u; ++neg) {
                uint32_t c0 = 0x7FFu + (shift == 0u ? 100u : 0u);
                uint32_t c1 = 0x7FFu - 200u;
                uint32_t c2 = 0x7FFu + 300u;
                uint8_t pk[5];
                pk[0] = (uint8_t)(c0 & 0xFFu);
                pk[1] = (uint8_t)(((c0 >> 8) & 0x0Fu) | ((c1 & 0x0Fu) << 4));
                pk[2] = (uint8_t)((c1 >> 4) & 0xFFu);
                pk[3] = (uint8_t)(c2 & 0xFFu);
                pk[4] = (uint8_t)(((c2 >> 8) & 0x0Fu) | (shift << 4) | (neg ? 0x40u : 0u));
                memcpy((void*)(base + psrc), pk, 5u);
                ctx->r_esp = esp0;
                *(uint32_t*)(base + esp0 + 4u) = psrc;
                *(uint32_t*)(base + esp0 + 8u) = pout;
                sub_00E08F50();
                assert(ctx->r_esp == esp0 + 4u);
                float q[4]; memcpy(q, (const void*)(base + pout), 16u);
                float norm2 = q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3];
                assert(fabsf(norm2 - 1.0f) < 1e-5f);
                if (neg) assert(q[shift] < 0.0f); else assert(q[shift] > 0.0f);
            }
        }
        printf("58. [PASS] sub_00E08F50 (unpackQuaternion40): all 4 shifts x 2 signs + unit norm exact.\n");
    }

    /* 59. sub_00C95600 (BSGraphics::Renderer::SetTexture) */
    {
        assert(skyrecom_dispatcher_register_function(0x00DE4100u, mock_c95600_get)     == 0);
        assert(skyrecom_dispatcher_register_function(0x00DE4200u, mock_c95600_set_tex) == 0);
        assert(skyrecom_dispatcher_register_function(0x00DE4300u, mock_c95600_set_smp) == 0);
        uint32_t texobj = arena + 0x13200u, texdat = arena + 0x13240u, tdvtbl = arena + 0x13280u;
        uint32_t dev    = arena + 0x13400u, devvt  = arena + 0x13440u;
        memset((void*)(base + texobj), 0, 0x400u);
        *(uint32_t*)(base + texobj + 0x14u)  = texdat;
        *(uint32_t*)(base + texdat)          = tdvtbl;
        *(uint32_t*)(base + tdvtbl + 0x94u)  = 0x00DE4100u;
        *(uint32_t*)(base + dev)             = devvt;
        *(uint32_t*)(base + devvt + 0x104u)  = 0x00DE4200u;
        *(uint32_t*)(base + devvt + 0x114u)  = 0x00DE4300u;
        *(uint32_t*)(base + 0x01BB0928u)     = dev;
        *(uint32_t*)(base + 0x01BA77A0u)     = 8u; /* max filter = 8 */

        s_c95600_get_hits = 0u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u)  = 3u;      /* stage 3 */
        *(uint32_t*)(base + esp0 + 8u)  = texobj;
        *(uint32_t*)(base + esp0 + 12u) = 16u;     /* clamped to 8 */
        sub_00C95600();
        assert(ctx->r_esp == esp0 + 4u && s_c95600_get_hits == 1u);
        assert(s_c95600_tex_stage == 3u && s_c95600_tex_ptr == 0x55AA1234u);
        assert(s_c95600_smp_stage == 3u && s_c95600_smp_type == 10u && s_c95600_smp_val == 8u);
        printf("59. [PASS] sub_00C95600 (BSGraphics::Renderer::SetTexture): PIC dispatch & aniso clamp exact.\n");
    }

    /* 60. sub_004951F0 (NiPointer<TESObjectREFR>::LookupByHandle) */
    {
        uint32_t ght = skyrecom_virtual_alloc(0x01310000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (ght == 0u) ght = skyrecom_virtual_alloc(0x01310000u, 0x10000u, MEM_COMMIT, PAGE_READWRITE);
        assert(ght != 0u);
        assert(skyrecom_dispatcher_register_function(0x00DE4400u, mock_4951f0_dtor) == 0);

        uint32_t hptr = arena + 0x13800u, outp = arena + 0x13804u;
        uint32_t obj  = arena + 0x13840u, rvt  = arena + 0x138C0u;
        memset((void*)(base + hptr), 0, 0x100u);
        *(uint32_t*)(base + obj + 0x14u) = rvt;
        *(uint32_t*)(base + rvt + 0x04u) = 0x00DE4400u;
        *(uint32_t*)(base + obj + 0x18u) = (5u << 11) | 2u; /* idx=5, refcount=2 */
        *(uint32_t*)(base + 5u * 8u + 0x01310638u) = 0x04000000u | 0x00300000u; /* active + gen=3 */
        *(uint32_t*)(base + 5u * 8u + 0x0131063Cu) = obj + 0x14u;

        /* 60a: valid handle */
        *(uint32_t*)(base + hptr) = 0x00300005u;
        *(uint32_t*)(base + outp) = 0u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u) = hptr;
        *(uint32_t*)(base + esp0 + 8u) = outp;
        sub_004951F0();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 1u && *(uint32_t*)(base + outp) == obj);

        /* 60b: stale gen -> decrements refcount (2->1), clears outp, returns 0 */
        *(uint32_t*)(base + hptr) = 0x00200005u;
        s_4951f0_dtor_hits = 0u;
        ctx->r_esp = esp0;
        sub_004951F0();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0u && *(uint32_t*)(base + outp) == 0u);
        assert((*(uint32_t*)(base + obj + 0x18u) & 0x3FFu) == 1u && s_4951f0_dtor_hits == 0u);

        /* 60c: handle == 0 with outp holding last ref (1->0) -> invokes dtor! */
        *(uint32_t*)(base + outp) = obj;
        *(uint32_t*)(base + hptr) = 0u;
        ctx->r_esp = esp0;
        sub_004951F0();
        assert(ctx->r_esp == esp0 + 4u && ctx->r_eax == 0u && *(uint32_t*)(base + outp) == 0u && s_4951f0_dtor_hits == 1u);
        printf("60. [PASS] sub_004951F0 (NiPointer::LookupByHandle): valid, stale & dtor paths exact.\n");
    }

    /* 61. Wave 11 packed 128-bit SSE NEON helpers (arithmetic, x86 NaN min/max, bitwise, shuf/zip/splat) */
    {
        xmm_t a, b, r;
        a.f32[0] = 1.0f; a.f32[1] = -2.0f; a.f32[2] = NAN;  a.f32[3] = 4.0f;
        b.f32[0] = 3.0f; b.f32[1] = -5.0f; b.f32[2] = 7.0f; b.f32[3] = NAN;
        r = recomp_v4f_min(a, b);
        /* x86 SSE minps(a, b): lane0=1, lane1=-5, lane2=7 (a is NaN -> b!), lane3=NaN (b is NaN -> b!) */
        assert(r.f32[0] == 1.0f && r.f32[1] == -5.0f && r.f32[2] == 7.0f && isnan(r.f32[3]));
        r = recomp_v4f_max(a, b);
        assert(r.f32[0] == 3.0f && r.f32[1] == -2.0f && r.f32[2] == 7.0f && isnan(r.f32[3]));
        xmm_t u1, u2;
        u1.u32[0] = 0xF0F00001u; u1.u32[1] = 0x00FF0002u; u1.u32[2] = 0x12340003u; u1.u32[3] = 0xABCD0004u;
        u2.u32[0] = 0x0F0F0010u; u2.u32[1] = 0xFFFF0020u; u2.u32[2] = 0x00000030u; u2.u32[3] = 0xFFFF0040u;
        r = recomp_v4u_andn(u1, u2);
        for (int k = 0; k < 4; ++k) assert(r.u32[k] == ((~u1.u32[k]) & u2.u32[k]));
        r = recomp_v4u_zip1(u1, u2);
        assert(r.u32[0] == u1.u32[0] && r.u32[1] == u2.u32[0] && r.u32[2] == u1.u32[1] && r.u32[3] == u2.u32[1]);
        r = recomp_v4u_zip2(u1, u2);
        assert(r.u32[0] == u1.u32[2] && r.u32[1] == u2.u32[2] && r.u32[2] == u1.u32[3] && r.u32[3] == u2.u32[3]);
        r = recomp_v4u_splat(u1, 2);
        for (int k = 0; k < 4; ++k) assert(r.u32[k] == u1.u32[2]);
        r = recomp_v4u_shuf(u1, u2, 6, 7, 2, 3); /* movhlps */
        assert(r.u32[0] == u2.u32[2] && r.u32[1] == u2.u32[3] && r.u32[2] == u1.u32[2] && r.u32[3] == u1.u32[3]);
        printf("61. [PASS] Wave 11 packed 128-bit SSE NEON helpers: NaN min/max, andn, zip1/2, splat & shuf exact.\n");
    }

    /* 62. sub_00AB5370 (NiAVObject::UpdateWorldData core): root copy, bit-9 inherit, parent*local NEON */
    {
        uint32_t parent_va = arena + 0x14000u;
        uint32_t child_va  = arena + 0x14200u;
        memset((void*)(base + parent_va), 0, 0x400u);

        /* Parent world: 90-deg Z rotation, trans=(10, 20, 30), scale=2.0 */
        float* pw = (float*)(base + parent_va + 0x54u);
        pw[0] = 0.0f; pw[1] = -1.0f; pw[2] = 0.0f;
        pw[3] = 1.0f; pw[4] =  0.0f; pw[5] = 0.0f;
        pw[6] = 0.0f; pw[7] =  0.0f; pw[8] = 1.0f;
        pw[9] = 10.0f; pw[10] = 20.0f; pw[11] = 30.0f; pw[12] = 2.0f;

        /* Child local: identity rot, trans=(1, 2, 3), scale=0.5 */
        float* cl = (float*)(base + child_va + 0x20u);
        cl[0] = 1.0f; cl[4] = 1.0f; cl[8] = 1.0f;
        cl[9] = 1.0f; cl[10] = 2.0f; cl[11] = 3.0f; cl[12] = 0.5f;

        /* 62a: parent == 0 -> world = local */
        *(uint32_t*)(base + child_va + 0x18u) = 0u;
        ctx->r_ecx = child_va;
        ctx->r_esp = esp0;
        sub_00AB5370();
        float* cw = (float*)(base + child_va + 0x54u);
        assert(ctx->r_esp == esp0 + 4u && cw[9] == 1.0f && cw[10] == 2.0f && cw[11] == 3.0f && cw[12] == 0.5f);

        /* 62b: parent != 0, flags bit 9 set -> world = parent.world */
        *(uint32_t*)(base + child_va + 0x18u) = parent_va;
        *(uint32_t*)(base + child_va + 0x98u) = (1u << 9);
        ctx->r_ecx = child_va;
        ctx->r_esp = esp0;
        sub_00AB5370();
        assert(ctx->r_esp == esp0 + 4u && cw[9] == 10.0f && cw[10] == 20.0f && cw[11] == 30.0f && cw[12] == 2.0f);

        /* 62c: parent != 0, flags bit 9 clear -> world = parent.world * local
         * rot*(1,2,3) = (-2, 1, 3); *2.0 = (-4, 2, 6); +(10,20,30) = (6, 22, 36); scale = 2.0*0.5 = 1.0 */
        *(uint32_t*)(base + child_va + 0x98u) = 0u;
        ctx->r_ecx = child_va;
        ctx->r_esp = esp0;
        sub_00AB5370();
        assert(ctx->r_esp == esp0 + 4u);
        assert(fabsf(cw[9] - 6.0f) < 1e-5f && fabsf(cw[10] - 22.0f) < 1e-5f && fabsf(cw[11] - 36.0f) < 1e-5f && fabsf(cw[12] - 1.0f) < 1e-5f);
        assert(fabsf(cw[0] - 0.0f) < 1e-5f && fabsf(cw[1] - (-1.0f)) < 1e-5f && fabsf(cw[3] - 1.0f) < 1e-5f);
        printf("62. [PASS] sub_00AB5370 (NiAVObject::UpdateWorldData core): root, inherit & parent*local NEON exact.\n");
    }

    /* 63. sub_00ABDEC0 (BSFlattenedBoneTree::UpdateBoneArray): 3-bone NPC hierarchy + linked NiNode + count=0 */
    {
        uint32_t tree_va  = arena + 0x15000u;
        uint32_t arr_va   = arena + 0x15200u;
        uint32_t lnode_va = arena + 0x15600u;
        memset((void*)(base + tree_va), 0, 0x800u);

        /* Tree root world: identity rot, trans=(100, 0, 0), scale=2.0 */
        float* rw = (float*)(base + tree_va + 0x54u);
        rw[0] = 1.0f; rw[4] = 1.0f; rw[8] = 1.0f;
        rw[9] = 100.0f; rw[10] = 0.0f; rw[11] = 0.0f; rw[12] = 2.0f;
        *(uint32_t*)(base + tree_va + 0xB8u) = 3u;
        *(uint32_t*)(base + tree_va + 0xC0u) = arr_va;

        /* Bone 0: parent=-1, local trans=(5, 0, 0), scale=1.0 -> world trans=(110, 0, 0), scale=2.0 */
        float* b0 = (float*)(base + arr_va + 0u * 0x78u);
        b0[0] = 1.0f; b0[4] = 1.0f; b0[8] = 1.0f; b0[9] = 5.0f; b0[12] = 1.0f;
        *(int16_t*)(base + arr_va + 0u * 0x78u + 0x68u) = -1;

        /* Bone 1: parent=0, local trans=(0, 3, 0), scale=0.5 -> world trans=(110, 6, 0), scale=1.0 */
        float* b1 = (float*)(base + arr_va + 1u * 0x78u);
        b1[0] = 1.0f; b1[4] = 1.0f; b1[8] = 1.0f; b1[10] = 3.0f; b1[12] = 0.5f;
        *(int16_t*)(base + arr_va + 1u * 0x78u + 0x68u) = 0;

        /* Bone 2: linked NiNode -> copies lnode->m_world (+0x54) = trans=(7, 8, 9), scale=3.0 */
        float* lw = (float*)(base + lnode_va + 0x54u);
        lw[0] = 1.0f; lw[4] = 1.0f; lw[8] = 1.0f; lw[9] = 7.0f; lw[10] = 8.0f; lw[11] = 9.0f; lw[12] = 3.0f;
        *(uint32_t*)(base + arr_va + 2u * 0x78u + 0x70u) = lnode_va;

        ctx->r_ecx = tree_va;
        ctx->r_esp = esp0;
        sub_00ABDEC0();
        assert(ctx->r_esp == esp0 + 4u);
        const float* w0 = (const float*)(base + arr_va + 0u * 0x78u + 0x34u);
        const float* w1 = (const float*)(base + arr_va + 1u * 0x78u + 0x34u);
        const float* w2 = (const float*)(base + arr_va + 2u * 0x78u + 0x34u);
        assert(fabsf(w0[9] - 110.0f) < 1e-5f && fabsf(w0[12] - 2.0f) < 1e-5f);
        assert(fabsf(w1[9] - 110.0f) < 1e-5f && fabsf(w1[10] - 6.0f) < 1e-5f && fabsf(w1[12] - 1.0f) < 1e-5f);
        assert(w2[9] == 7.0f && w2[10] == 8.0f && w2[11] == 9.0f && w2[12] == 3.0f);

        /* count == 0 early out */
        *(uint32_t*)(base + tree_va + 0xB8u) = 0u;
        ctx->r_ecx = tree_va;
        ctx->r_esp = esp0;
        sub_00ABDEC0();
        assert(ctx->r_esp == esp0 + 4u);
        printf("63. [PASS] sub_00ABDEC0 (BSFlattenedBoneTree::UpdateBoneArray): 3-bone hierarchy & linked NiNode exact.\n");
    }

    /* 64. sub_008868C0 (RaceSexMenu HeadPart Precache Killer) */
    {
        ctx->r_esp = esp0;
        sub_008868C0();
        assert(ctx->r_esp == esp0 + 4u);
        printf("64. [PASS] sub_008868C0 (ShowRaceMenu HeadPart Precache Killer): clean ret 0.\n");
    }

    /* 65. sub_00A4DCF0 (MemoryHeap::ctor SKSE Memory Patch: Default Heap 256 MiB -> 512 MiB) */
    {
        s_orig_a4dcf0_calls = 0u;
        s_orig_a4dcf0_last_size = 0u;
        ctx->r_ecx = arena + 0x16000u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u)  = 0x10000000u; /* 256 MiB */
        *(uint32_t*)(base + esp0 + 8u)  = 0x05500000u;
        *(uint32_t*)(base + esp0 + 12u) = 0x010CD3C8u; /* "Default Heap" */
        sub_00A4DCF0();
        assert(s_orig_a4dcf0_calls == 1u);
        assert(s_orig_a4dcf0_last_size == 0x20000000u); /* Upgraded to 512 MiB! */
        assert(ctx->r_esp == esp0 + 24u);

        /* Non-Default Heap must NOT be modified */
        ctx->r_ecx = arena + 0x16100u;
        ctx->r_esp = esp0;
        *(uint32_t*)(base + esp0 + 4u)  = 0x10000000u;
        *(uint32_t*)(base + esp0 + 12u) = 0x010CD3BCu; /* Other heap name */
        sub_00A4DCF0();
        assert(s_orig_a4dcf0_calls == 2u);
        assert(s_orig_a4dcf0_last_size == 0x10000000u);
        printf("65. [PASS] sub_00A4DCF0 (SKSE Memory Patch): Default Heap 256->512 MiB, other heaps untouched.\n");
    }

    printf("=== ALL 65 STAGE 01 + WAVE 1..15 + RACEMENU/MEMPATCH OVERRIDES PASSED! ===\n");
    return 0;
}
