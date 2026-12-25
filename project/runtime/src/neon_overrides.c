/* ============================================================================
 * SKYRECOM LE [OPT-04-EXP Stage 01 + Wave 1 + Onda 2] — Native ARM64 NEON & CRT Overrides
 *
 * Validated pure leaf/math/CRT hotspots (21 total, all verified bit/ulp-exact):
 *   1.  sub_00472580 — NiBound::WhichSide(const NiPlane&)          [NEON]
 *   2.  sub_00B1B6C0 — NiFrustumPlanes::TestBound (6 planes)       [NEON]
 *   3.  sub_00F52E30 — MSVC CRT memcpy/memmove                     [libc SIMD]
 *   4.  sub_00474CD0 — NiMatrix3::operator*(const NiPoint3&)       [NEON]
 *   5.  sub_00447ED0 — NiMatrix3::operator*(const NiMatrix3&)      [NEON]
 *   6.  sub_00F60C6C — MSVC CRT _hwcw / _ctrlfp (2.20% Main self)  [Native C]
 *   7.  sub_00F531CC — MSVC CRT fabs(double) (0.96% Main self)     [Native IEEE]
 *   8.  sub_00F52D70 — MSVC CRT _CIsqrt (0.62%+0.65% Workers)      [ARM64 fsqrt]
 *   9.  sub_00F52D84 — MSVC CRT sqrt(double) (0.76% Main self)     [ARM64 fsqrt]
 *   10. sub_00CEC220 — BSShader resource array validator (1.95%)   [Native C]
 *   11. sub_00AFC100 — BSMultiBoundAABB::WithinFrustum (3.98% cum) [NEON]
 *   12. sub_004EC9C0 — NiTransform::operator*(const NiTransform&)  [NEON]
 *   --- Onda 2 (simpleperf POCO X6 Pro top hotspots) ---
 *   13. sub_00F52240 — MSVC CRT memset                             [libc SIMD]
 *   14. sub_00CAFD70 — BSRenderPass sorted bucket insert (1.37%)   [Native C]
 *   15. sub_004D4310 — hkQuaternion::normalize (1.26% Worker1)     [NEON]
 *   16. sub_0040A4B0 — NiPoint3::Length (0.82% Main)               [ARM64 fsqrt]
 *   17. sub_00AD21B0 — NiBound::Update(NiBound, NiTransform) (0.8%) [NEON]
 *   18. sub_00D566A0 — hkPointerMap::getWithDefault (0.74% W1)     [Native C]
 *   19. sub_00B07B90 — BSCullingProcess::TestBaseVisibility        [NEON]
 *   20. sub_004D52C0 — Static PE TLS cached object getter (0.61%)  [Native C]
 *   21. sub_004488B0 — NiMatrix3::Transpose (0.54% Main)           [Bit-exact]
 * ============================================================================ */

#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#if defined(__ANDROID__)
#include <zlib.h>
#define SKYRECOM_HAS_NATIVE_ZLIB 1
#else
#define SKYRECOM_HAS_NATIVE_ZLIB 0
#endif

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_REGS)
#define OV_MEM_BASE (g_skyrecom_reg_mem)
#elif defined(__aarch64__) && !defined(_WIN32)
extern ptrdiff_t g_skyrecom_mem_base_local __attribute__((visibility("hidden")));
#define OV_MEM_BASE ((uintptr_t)g_skyrecom_mem_base_local)
#else
#define OV_MEM_BASE ((uintptr_t)g_mem_base)
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define SKYRECOM_HAS_NEON 1
#else
#define SKYRECOM_HAS_NEON 0
#endif

#if defined(SKYRECOM_SWIFTCALL_ABI)
#define OV_DECL_AOT(sym) extern SKYRECOM_AOT_DECL(sym)
static __attribute__((always_inline)) inline void ov_call_aot_fn(recomp_func_t fn) {
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    skyrecom_gpr8_t _gr = ((recomp_aot_func_t)fn)(
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi);
    _c->r_eax = _gr.r_eax; _c->r_ecx = _gr.r_ecx; _c->r_edx = _gr.r_edx; _c->r_ebx = _gr.r_ebx;
    _c->r_esp = _gr.r_esp; _c->r_ebp = _gr.r_ebp; _c->r_esi = _gr.r_esi; _c->r_edi = _gr.r_edi;
}
#define OV_CALL_AOT(fn) ov_call_aot_fn((recomp_func_t)(fn))
#define OV_DEFINE_EXPORT(sym) \
    SKYRECOM_AOT_DECL(sym) { \
        SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx(); \
        _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx; \
        _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi; \
        ov_body_##sym(); \
        return (skyrecom_gpr8_t){ \
            _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx, \
            _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi \
        }; \
    }
#define OV_DEFINE_LEAF_EXPORT(sym) \
    SKYRECOM_AOT_DECL(sym) { \
        skyrecom_gpr8_t _g = { l_eax, l_ecx, l_edx, l_ebx, l_esp, l_ebp, l_esi, l_edi }; \
        ov_leaf_##sym(&_g); \
        return _g; \
    }
#else
#define OV_DECL_AOT(sym) extern void sym(void)
#define OV_CALL_AOT(fn)  ((fn)())
#define OV_DEFINE_EXPORT(sym) void sym(void) { ov_body_##sym(); }
#define OV_DEFINE_LEAF_EXPORT(sym) void sym(void) { ov_leaf_##sym((skyrecom_gpr8_t*)skyrecom_cpu_ctx()); }
#endif

/* Exact fallback symbols (renamed from original AOT .o via llvm-objcopy --redefine-sym)
 * for rare NaN/Inf/negative-sqrt CRT exception paths. */
OV_DECL_AOT(sub_00F531CC_orig);
OV_DECL_AOT(sub_00F52D70_orig);
OV_DECL_AOT(sub_00F52D84_orig);
OV_DECL_AOT(sub_0040A8A0_orig);
OV_DECL_AOT(sub_00B334F0_orig);
OV_DECL_AOT(sub_00B4A490_orig);
OV_DECL_AOT(sub_00B4A7E0_orig);
OV_DECL_AOT(sub_00B4A8E0_orig);
OV_DECL_AOT(sub_00CDA260_orig);
OV_DECL_AOT(sub_00A4DCF0_orig);
OV_DECL_AOT(sub_00A49B80_orig);
OV_DECL_AOT(sub_00A4F0F0_orig);
OV_DECL_AOT(sub_00A49530_orig);
OV_DECL_AOT(sub_00A51C20_orig);
OV_DECL_AOT(sub_00A511B0_orig);
OV_DECL_AOT(sub_00A51280_orig);
OV_DECL_AOT(sub_00F52317_orig);
OV_DECL_AOT(sub_00F52591_orig);
OV_DECL_AOT(sub_00CB1E80_orig);
OV_DECL_AOT(sub_004A81B0);
OV_DECL_AOT(sub_006A67E0);
OV_DECL_AOT(sub_00AD2270);
OV_DECL_AOT(sub_00CAFEE0);
OV_DECL_AOT(sub_00CAF950);
OV_DECL_AOT(sub_00CAFDF0);
OV_DECL_AOT(sub_00CB1B90);
OV_DECL_AOT(sub_00CD7C20);
OV_DECL_AOT(sub_00D822B0);
OV_DECL_AOT(sub_00CEC590);
/* Wave 19 callees & fallback */
OV_DECL_AOT(sub_0074FFC0_orig);
OV_DECL_AOT(sub_00401710);
OV_DECL_AOT(sub_00AB5370);
OV_DECL_AOT(sub_00AC4970);
OV_DECL_AOT(sub_00A4A5D0);
OV_DECL_AOT(sub_00A4A570);
OV_DECL_AOT(sub_00B19BA0);
OV_DECL_AOT(sub_00B19EB0);
OV_DECL_AOT(sub_00B19BE0);
OV_DECL_AOT(sub_00CB6470);
OV_DECL_AOT(sub_00AAF450);
OV_DECL_AOT(sub_00CB1B40);
OV_DECL_AOT(sub_0043C670);
OV_DECL_AOT(sub_00B1FBA0);
OV_DECL_AOT(sub_00B07B50);
OV_DECL_AOT(sub_00C7A920);
OV_DECL_AOT(sub_00C76560);
OV_DECL_AOT(sub_0040A6B0);
OV_DECL_AOT(sub_00406430);
OV_DECL_AOT(sub_00406380);
OV_DECL_AOT(sub_00406580);
OV_DECL_AOT(sub_00691B30);
OV_DECL_AOT(sub_004C1610);
OV_DECL_AOT(sub_00C6C5A0);
OV_DECL_AOT(sub_00A48D60);
OV_DECL_AOT(sub_00A487B0);
OV_DECL_AOT(sub_00A49B40);
OV_DECL_AOT(sub_00A49B60);
OV_DECL_AOT(sub_00A49B50);
OV_DECL_AOT(sub_00A49AF0);
OV_DECL_AOT(sub_00A49AE0);
OV_DECL_AOT(sub_00A49D90);
OV_DECL_AOT(sub_00571340);
OV_DECL_AOT(sub_00571370);
OV_DECL_AOT(sub_008299E0);
OV_DECL_AOT(sub_00630070);
OV_DECL_AOT(sub_007B0480);
OV_DECL_AOT(sub_00F520BC);

static inline uint8_t ov_rd8(uintptr_t base, uint32_t va) {
    return *(const uint8_t*)(base + (uintptr_t)va);
}

static inline void ov_wr8(uintptr_t base, uint32_t va, uint8_t v) {
    *(uint8_t*)(base + (uintptr_t)va) = v;
}

static inline uint16_t ov_rd16(uintptr_t base, uint32_t va) {
    uint16_t v;
    memcpy(&v, (const void*)(base + (uintptr_t)va), 2);
    return v;
}

static inline uint32_t ov_rd32(uintptr_t base, uint32_t va) {
    uint32_t v;
    memcpy(&v, (const void*)(base + (uintptr_t)va), 4);
    return v;
}

static inline void ov_wr32(uintptr_t base, uint32_t va, uint32_t v) {
    memcpy((void*)(base + (uintptr_t)va), &v, 4);
}

/* 1. sub_00472580 — NiBound::WhichSide(const NiPlane& plane) */
static inline void ov_leaf_sub_00472580(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t bound_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t plane_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    const float* b = (const float*)(base + (uintptr_t)bound_va);
    const float* p = (const float*)(base + (uintptr_t)plane_va);

#if SKYRECOM_HAS_NEON
    float32x4_t vb = vld1q_f32(b);
    float32x4_t vp = vld1q_f32(p);
    const float r = vgetq_lane_f32(vb, 3);
    float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
    const float dist = vaddvq_f32(vmulq_f32(vb_m1, vp));
#else
    const float r = b[3];
    const float dist = (p[0] * b[0] + p[1] * b[1] + p[2] * b[2]) - p[3];
#endif

    uint32_t res;
    if (dist <= -r) {
        res = 2u;
    } else if (dist >= r) {
        res = 1u;
    } else {
        res = 0u;
    }

    SKYRECOM_REG_EAX(ctx) = res;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* 2. sub_00B1B6C0 — NiFrustumPlanes::TestBound(const NiBound* bound, NiFrustumPlanes* planes) */
static inline void ov_leaf_sub_00B1B6C0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t bound_va  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t planes_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    uint32_t active = ov_rd32(base, planes_va + 0x60u);
    if (__builtin_expect(active == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) += 12u;
        return;
    }

    const float* b = (const float*)(base + (uintptr_t)bound_va);
    const float* planes = (const float*)(base + (uintptr_t)planes_va);

#if SKYRECOM_HAS_NEON
    float32x4_t vb = vld1q_f32(b);
    const float r = vgetq_lane_f32(vb, 3);
    const float neg_r = -r;
    float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
#else
    const float bx = b[0], by = b[1], bz = b[2], r = b[3];
    const float neg_r = -r;
#endif

    uint32_t mask = active & 0x3Fu;
    while (mask != 0u) {
        uint32_t i = (uint32_t)__builtin_ctz(mask);
        uint32_t bit = 1u << i;
        mask &= ~bit;

        const float* p = planes + (i * 4u);
#if SKYRECOM_HAS_NEON
        const float dist = vaddvq_f32(vmulq_f32(vb_m1, vld1q_f32(p)));
#else
        const float dist = (p[0] * bx + p[1] * by + p[2] * bz) - p[3];
#endif
        if (__builtin_expect((dist <= neg_r) || !(dist >= r), 0)) {
            ov_wr32(base, planes_va + 0x60u, active);
            SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
            SKYRECOM_REG_ESP(ctx) += 12u;
            return;
        }
        active &= ~bit;
    }

    ov_wr32(base, planes_va + 0x60u, active);
    SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 3. sub_00F52E30 — MSVC CRT memcpy / memmove */
static inline void ov_leaf_sub_00F52E30(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t dst_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t src_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);
    const uint32_t count  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 12u);

    if (__builtin_expect(count != 0u && dst_va != src_va, 1)) {
        memmove((void*)(base + (uintptr_t)dst_va),
                (const void*)(base + (uintptr_t)src_va),
                (size_t)count);
    }

    SKYRECOM_REG_EAX(ctx) = dst_va;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 4. sub_00474CD0 — NiMatrix3::operator*(const NiPoint3& v) */
static inline void ov_leaf_sub_00474CD0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t mat_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t vec_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    const float* m = (const float*)(base + (uintptr_t)mat_va);
    const float* v = (const float*)(base + (uintptr_t)vec_va);
    float* out     = (float*)(base + (uintptr_t)out_va);

    const float vx = v[0], vy = v[1], vz = v[2];
#if SKYRECOM_HAS_NEON
    float32x4_t c0 = { m[0], m[3], m[6], 0.0f };
    float32x4_t c1 = { m[1], m[4], m[7], 0.0f };
    float32x4_t c2 = { m[2], m[5], m[8], 0.0f };
    float32x4_t r = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(c0, vx), c1, vy), c2, vz);
    out[0] = vgetq_lane_f32(r, 0);
    out[1] = vgetq_lane_f32(r, 1);
    out[2] = vgetq_lane_f32(r, 2);
#else
    const float r0 = m[0] * vx + m[1] * vy + m[2] * vz;
    const float r1 = m[3] * vx + m[4] * vy + m[5] * vz;
    const float r2 = m[6] * vx + m[7] * vy + m[8] * vz;
    out[0] = r0;
    out[1] = r1;
    out[2] = r2;
#endif

    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 5. sub_00447ED0 — NiMatrix3::operator*(const NiMatrix3& rhs) */
static inline void ov_leaf_sub_00447ED0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t a_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t b_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    const float* a = (const float*)(base + (uintptr_t)a_va);
    const float* b = (const float*)(base + (uintptr_t)b_va);
    float* out     = (float*)(base + (uintptr_t)out_va);

#if SKYRECOM_HAS_NEON
    float32x4_t b0 = { b[0], b[1], b[2], 0.0f };
    float32x4_t b1 = { b[3], b[4], b[5], 0.0f };
    float32x4_t b2 = { b[6], b[7], b[8], 0.0f };

    float32x4_t r0 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[0]), b1, a[1]), b2, a[2]);
    float32x4_t r1 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[3]), b1, a[4]), b2, a[5]);
    float32x4_t r2 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[6]), b1, a[7]), b2, a[8]);

    out[0] = vgetq_lane_f32(r0, 0); out[1] = vgetq_lane_f32(r0, 1); out[2] = vgetq_lane_f32(r0, 2);
    out[3] = vgetq_lane_f32(r1, 0); out[4] = vgetq_lane_f32(r1, 1); out[5] = vgetq_lane_f32(r1, 2);
    out[6] = vgetq_lane_f32(r2, 0); out[7] = vgetq_lane_f32(r2, 1); out[8] = vgetq_lane_f32(r2, 2);
#else
    float tmp[9];
    for (int r = 0; r < 3; ++r) {
        const float a0 = a[r * 3 + 0];
        const float a1 = a[r * 3 + 1];
        const float a2 = a[r * 3 + 2];
        tmp[r * 3 + 0] = a0 * b[0] + a1 * b[3] + a2 * b[6];
        tmp[r * 3 + 1] = a0 * b[1] + a1 * b[4] + a2 * b[7];
        tmp[r * 3 + 2] = a0 * b[2] + a1 * b[5] + a2 * b[8];
    }
    memcpy(out, tmp, sizeof(tmp));
#endif

    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 6. sub_00F60C6C — MSVC CRT _hwcw(uint32_t new_cw, uint32_t mask) [__cdecl] */
static inline void ov_body_sub_00F60C6C(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t new_val = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t mask    = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);
    const uint16_t old_cw  = ctx->fpu_cw;
    ctx->fpu_cw = (uint16_t)(((new_val & mask) | ((uint32_t)old_cw & ~mask)) & 0xFFFFu);
    SKYRECOM_REG_EAX(ctx)  = (uint32_t)(int32_t)(int16_t)old_cw;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 7. sub_00F531CC — MSVC CRT double __cdecl fabs(double x) */
static inline void ov_body_sub_00F531CC(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    uint64_t bits;
    memcpy(&bits, (const void*)(base + (uintptr_t)(SKYRECOM_REG_ESP(ctx) + 4u)), 8);
    if (__builtin_expect(((bits >> 52) & 0x7FFULL) == 0x7FFULL, 0)) {
        OV_CALL_AOT(sub_00F531CC_orig);
        return;
    }
    bits &= 0x7FFFFFFFFFFFFFFFULL;
    double res;
    memcpy(&res, &bits, 8);
    skyrecom_fp_push_ctx(ctx, res);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 8. sub_00F52D70 — MSVC CRT _CIsqrt (in-place ST(0) = sqrt(ST(0))) */
static inline void ov_body_sub_00F52D70(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    uint32_t t = (uint32_t)ctx->fp_top & 7u;
    double x = ctx->st[t];
    uint64_t bits;
    memcpy(&bits, &x, 8);
    if (__builtin_expect(((bits >> 52) & 0x7FFULL) == 0x7FFULL ||
                         ((bits & 0x8000000000000000ULL) != 0ULL && (bits & 0x7FFFFFFFFFFFFFFFULL) != 0ULL), 0)) {
        OV_CALL_AOT(sub_00F52D70_orig);
        return;
    }
    ctx->st[t] = sqrt(x);
    ctx->st_i64[t] = 0;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 9. sub_00F52D84 — MSVC CRT double __cdecl sqrt(double x) */
static inline void ov_body_sub_00F52D84(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    double x;
    memcpy(&x, (const void*)(base + (uintptr_t)(SKYRECOM_REG_ESP(ctx) + 4u)), 8);
    uint64_t bits;
    memcpy(&bits, &x, 8);
    if (__builtin_expect(((bits >> 52) & 0x7FFULL) == 0x7FFULL ||
                         ((bits & 0x8000000000000000ULL) != 0ULL && (bits & 0x7FFFFFFFFFFFFFFFULL) != 0ULL), 0)) {
        OV_CALL_AOT(sub_00F52D84_orig);
        return;
    }
    skyrecom_fp_push_ctx(ctx, sqrt(x));
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 10. sub_00CEC220 — BSShader resource pointer array non-null check (__thiscall, ret 0) */
static inline void ov_leaf_sub_00CEC220(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t count = ov_rd32(base, self_va + 0x1Cu);
    if (__builtin_expect(count == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) += 4u;
        return;
    }
    const uint32_t arr_va = ov_rd32(base, self_va + 0x24u);
    const uint32_t* arr = (const uint32_t*)(base + (uintptr_t)arr_va);
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t ptr_va = arr[i];
        if (__builtin_expect(ptr_va == 0u || ov_rd32(base, ptr_va + 8u) == 0u, 0)) {
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) += 4u;
            return;
        }
    }
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 11. sub_00AFC100 — BSMultiBoundAABB::WithinFrustum(const NiFrustumPlanes& planes) [__thiscall, ret 4]
 * Eliminates 18 calls to fabs(double) + 36 calls to _ctrlfp per single AABB frustum test! */
static inline void ov_leaf_sub_00AFC100(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t aabb_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t planes_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    uint32_t mask = ov_rd32(base, planes_va + 0x60u) & 0x3Fu;
    if (__builtin_expect(mask == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }

    const float* c = (const float*)(base + (uintptr_t)(aabb_va + 0x10u));
    const float* h = (const float*)(base + (uintptr_t)(aabb_va + 0x20u));
    const float* planes = (const float*)(base + (uintptr_t)planes_va);

#if SKYRECOM_HAS_NEON
    float32x4_t vc = { c[0], c[1], c[2], 0.0f };
    float32x4_t vh = { h[0], h[1], h[2], 0.0f };
#else
    const float cx = c[0], cy = c[1], cz = c[2];
    const float hx = h[0], hy = h[1], hz = h[2];
#endif

    while (mask != 0u) {
        uint32_t i = (uint32_t)__builtin_ctz(mask);
        mask &= ~(1u << i);
        const float* p = planes + (i * 4u);
#if SKYRECOM_HAS_NEON
        float32x4_t vp = vld1q_f32(p);
        float dot = vaddvq_f32(vmulq_f32(vc, vp));
        float rad = vaddvq_f32(vmulq_f32(vh, vabsq_f32(vp)));
        float d   = vgetq_lane_f32(vp, 3);
#else
        float dot = cx * p[0] + cy * p[1] + cz * p[2];
        float rad = hx * fabsf(p[0]) + hy * fabsf(p[1]) + hz * fabsf(p[2]);
        float d   = p[3];
#endif
        if ((double)d > ((double)dot - (double)rad)) {
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) += 8u;
            return;
        }
    }

    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* Shared aliasing-safe ARM64 NEON NiTransform::operator* (out = a * b, 52 bytes) */
static __attribute__((always_inline)) inline void ov_nitransform_mul_neon(
    const float* a, const float* b, float* out) {
    const float as = a[12];
    const float bs = b[12];
    const float atx = a[9], aty = a[10], atz = a[11];
    const float btx = b[9], bty = b[10], btz = b[11];

#if SKYRECOM_HAS_NEON
    float32x4_t b0 = { b[0], b[1], b[2], 0.0f };
    float32x4_t b1 = { b[3], b[4], b[5], 0.0f };
    float32x4_t b2 = { b[6], b[7], b[8], 0.0f };

    float32x4_t r0 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[0]), b1, a[1]), b2, a[2]);
    float32x4_t r1 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[3]), b1, a[4]), b2, a[5]);
    float32x4_t r2 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[6]), b1, a[7]), b2, a[8]);

    float32x4_t c0 = { a[0], a[3], a[6], 0.0f };
    float32x4_t c1 = { a[1], a[4], a[7], 0.0f };
    float32x4_t c2 = { a[2], a[5], a[8], 0.0f };
    float32x4_t at = { atx, aty, atz, 0.0f };
    float32x4_t rt = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(c0, btx), c1, bty), c2, btz);
    float32x4_t ot = vmlaq_n_f32(at, rt, as);

    out[0] = vgetq_lane_f32(r0, 0); out[1] = vgetq_lane_f32(r0, 1); out[2] = vgetq_lane_f32(r0, 2);
    out[3] = vgetq_lane_f32(r1, 0); out[4] = vgetq_lane_f32(r1, 1); out[5] = vgetq_lane_f32(r1, 2);
    out[6] = vgetq_lane_f32(r2, 0); out[7] = vgetq_lane_f32(r2, 1); out[8] = vgetq_lane_f32(r2, 2);
    out[9]  = vgetq_lane_f32(ot, 0);
    out[10] = vgetq_lane_f32(ot, 1);
    out[11] = vgetq_lane_f32(ot, 2);
    out[12] = as * bs;
#else
    float tmp[13];
    for (int r = 0; r < 3; ++r) {
        const float a0 = a[r * 3 + 0];
        const float a1 = a[r * 3 + 1];
        const float a2 = a[r * 3 + 2];
        tmp[r * 3 + 0] = a0 * b[0] + a1 * b[3] + a2 * b[6];
        tmp[r * 3 + 1] = a0 * b[1] + a1 * b[4] + a2 * b[7];
        tmp[r * 3 + 2] = a0 * b[2] + a1 * b[5] + a2 * b[8];
    }
    const float rx = a[0] * btx + a[1] * bty + a[2] * btz;
    const float ry = a[3] * btx + a[4] * bty + a[5] * btz;
    const float rz = a[6] * btx + a[7] * bty + a[8] * btz;
    tmp[9]  = atx + as * rx;
    tmp[10] = aty + as * ry;
    tmp[11] = atz + as * rz;
    tmp[12] = as * bs;
    memcpy(out, tmp, sizeof(tmp));
#endif
}

/* Shared inline NiAVObject::UpdateWorldData core (sub_00AB5370): zero calls, zero x87 FPU! */
static __attribute__((always_inline)) inline void ov_ab5370_inline(uintptr_t base, uint32_t self_va) {
    const uint32_t parent_va = ov_rd32(base, self_va + 0x18u);
    float* const dst_world = (float*)(base + (uintptr_t)(self_va + 0x54u));
    if (__builtin_expect(parent_va == 0u, 0)) {
        memcpy(dst_world, (const void*)(base + (uintptr_t)(self_va + 0x20u)), 52u);
    } else if (__builtin_expect(((ov_rd32(base, self_va + 0x98u) >> 9) & 1u) != 0u, 0)) {
        memcpy(dst_world, (const void*)(base + (uintptr_t)(parent_va + 0x54u)), 52u);
    } else {
        ov_nitransform_mul_neon(
            (const float*)(base + (uintptr_t)(parent_va + 0x54u)),
            (const float*)(base + (uintptr_t)(self_va + 0x20u)),
            dst_world);
    }
}

/* 12. sub_004EC9C0 — NiTransform::operator*(const NiTransform& rhs) [__thiscall, ret 8]
 * Inlines mat3*mat3 + mat3*vec3 + scale + translate in NEON (0 sub-calls, 0 rep movsd, aliasing-safe). */
static inline void ov_leaf_sub_004EC9C0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t a_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t b_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    ov_nitransform_mul_neon(
        (const float*)(base + (uintptr_t)a_va),
        (const float*)(base + (uintptr_t)b_va),
        (float*)(base + (uintptr_t)out_va));

    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 13. sub_00F52240 — MSVC CRT void* __cdecl memset(void* dst, int val, size_t count) */
static inline void ov_leaf_sub_00F52240(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t dst_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const int      val    = (int)(ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u) & 0xFFu);
    const uint32_t count  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 12u);

    if (__builtin_expect(count != 0u, 1)) {
        memset((void*)(base + (uintptr_t)dst_va), val, (size_t)count);
    }

    SKYRECOM_REG_EAX(ctx) = dst_va;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 14. sub_00CAFD70 — BSRenderPass sorted bucket linked-list insertion [__thiscall, ret 8]
 * Wave 10 ARM64 Liberation: _Thread_local 64-slot x 16-finger sorted skip cache!
 * Eliminates O(N^2) linked-list pointer chasing (4.85% Main in Markarth, 2.42% Whiterun, 1.62% Helgen).
 * Mathematical soundness guarantees:
 *  - Every finger satisfies f[i].key < key (STRICT inequality) so duplicate keys always insert
 *    at the exact first node with cur_key >= key (100% bit-exact list order).
 *  - Invalidated on: empty bucket (*link == 0), external head mutation (head_va != *link),
 *    t_cafd70_gen mismatch (bumped in sub_00CB0090 RenderPassImmediately), or live key mismatch. */
#define OV_CAFD70_SLOTS   64u
#define OV_CAFD70_FINGERS 16u

typedef struct {
    uint32_t node_va;
    uint32_t key;
} ov_cafd70_finger_t;

typedef struct {
    uint32_t self_va;
    uint32_t bucket;
    uint32_t head_va;
    uint32_t gen;
    uint32_t count;
    uint32_t ins;
    ov_cafd70_finger_t f[OV_CAFD70_FINGERS];
} ov_cafd70_slot_t;

static _Thread_local ov_cafd70_slot_t t_cafd70_cache[OV_CAFD70_SLOTS];
static _Thread_local uint32_t         t_cafd70_gen = 1u;

static inline void ov_cafd70_add_finger(ov_cafd70_slot_t* slot, uint32_t node_va, uint32_t key) {
    uint32_t cnt = slot->count;
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (slot->f[i].key == key) return;
    }
    if (cnt < OV_CAFD70_FINGERS) {
        uint32_t pos = cnt;
        while (pos > 0u && slot->f[pos - 1u].key > key) {
            slot->f[pos] = slot->f[pos - 1u];
            pos--;
        }
        slot->f[pos].node_va = node_va;
        slot->f[pos].key     = key;
        slot->count          = cnt + 1u;
    } else if (key > slot->f[OV_CAFD70_FINGERS - 1u].key) {
        /* Monotonic ascending tail advance -> O(1) for ascending insertions */
        slot->f[OV_CAFD70_FINGERS - 1u].node_va = node_va;
        slot->f[OV_CAFD70_FINGERS - 1u].key     = key;
    } else {
        /* Replace an interior finger (1..14) and restore sorted order */
        uint32_t victim = 1u + ((slot->ins >> 3) % (OV_CAFD70_FINGERS - 2u));
        slot->f[victim].node_va = node_va;
        slot->f[victim].key     = key;
        while (victim > 0u && slot->f[victim - 1u].key > slot->f[victim].key) {
            ov_cafd70_finger_t tmp = slot->f[victim];
            slot->f[victim] = slot->f[victim - 1u];
            slot->f[victim - 1u] = tmp;
            victim--;
        }
        while (victim + 1u < OV_CAFD70_FINGERS && slot->f[victim].key > slot->f[victim + 1u].key) {
            ov_cafd70_finger_t tmp = slot->f[victim];
            slot->f[victim] = slot->f[victim + 1u];
            slot->f[victim + 1u] = tmp;
            victim++;
        }
    }
}

static inline void ov_leaf_sub_00CAFD70(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t bucket  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t node_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    const uint32_t prop_va = ov_rd32(base, node_va + 4u);
    const uint32_t key     = ov_rd32(base, prop_va + 0x3Cu);

    uint32_t* const head_ptr = (uint32_t*)(base + (uintptr_t)(self_va + bucket * 4u));
    uint32_t* link = head_ptr;
    uint32_t  cur  = *head_ptr;

    const uint32_t sidx = ((self_va >> 4) ^ (bucket * 2654435761u >> 26)) & (OV_CAFD70_SLOTS - 1u);
    ov_cafd70_slot_t* const slot = &t_cafd70_cache[sidx];
    const uint32_t cur_gen = t_cafd70_gen;

    if (cur == 0u) {
        /* Empty bucket (fresh or just drained): reset slot and insert as sole head */
        *head_ptr = node_va;
        ov_wr32(base, node_va + 0x1Cu, 0u);
        const uint32_t prev_mask = ov_rd32(base, self_va + 0x14u);
        ov_wr32(base, self_va + 0x14u, prev_mask | (1u << (bucket & 31u)));
        slot->self_va       = self_va;
        slot->bucket        = bucket;
        slot->head_va       = node_va;
        slot->gen           = cur_gen;
        slot->count         = 1u;
        slot->ins           = 1u;
        slot->f[0].node_va  = node_va;
        slot->f[0].key      = key;
        SKYRECOM_REG_ESP(ctx) += 12u;
        return;
    }

    int slot_valid = (slot->self_va == self_va && slot->bucket == bucket &&
                      slot->head_va == cur && slot->gen == cur_gen);
    if (!slot_valid) {
        slot->self_va = self_va;
        slot->bucket  = bucket;
        slot->head_va = cur;
        slot->gen     = cur_gen;
        slot->count   = 0u;
        slot->ins     = 0u;
    } else if (slot->count > 0u) {
        /* Binary/reverse scan for largest finger with strict f.key < key */
        int best = -1;
        for (int i = (int)slot->count - 1; i >= 0; --i) {
            if (slot->f[i].key < key) {
                best = i;
                break;
            }
        }
        if (best >= 0) {
            const uint32_t fnode = slot->f[best].node_va;
            if (__builtin_expect(fnode != node_va && fnode >= 0x10000u, 1)) {
                const uint32_t fprop = ov_rd32(base, fnode + 4u);
                if (__builtin_expect(fprop >= 0x10000u && ov_rd32(base, fprop + 0x3Cu) == slot->f[best].key, 1)) {
                    link = (uint32_t*)(base + (uintptr_t)(fnode + 0x1Cu));
                    cur  = *link;
                } else {
                    /* Stale node detected — invalidate slot cleanly and walk from head */
                    slot->count = 0u;
                }
            }
        }
    }

    uint32_t steps = 0u;
    if (__builtin_expect(cur != 0u, 1)) {
        uint32_t cur_prop = ov_rd32(base, cur + 4u);
        uint32_t next     = ov_rd32(base, cur + 0x1Cu);
        for (;;) {
            if (next != 0u) {
                __builtin_prefetch((const void*)(base + (uintptr_t)next), 0, 1);
            }
            const uint32_t cur_key = ov_rd32(base, cur_prop + 0x3Cu);
            if (cur_key >= key) break;
            link = (uint32_t*)(base + (uintptr_t)(cur + 0x1Cu));
            cur  = next;
            steps++;
            if (cur == 0u) break;
            cur_prop = ov_rd32(base, cur + 4u);
            __builtin_prefetch((const void*)(base + (uintptr_t)(cur_prop + 0x3Cu)), 0, 1);
            next = ov_rd32(base, cur + 0x1Cu);
        }
    }

    *link = node_va;
    ov_wr32(base, node_va + 0x1Cu, cur);
    if (link == head_ptr) {
        slot->head_va = node_va;
    }
    slot->ins++;
    if (slot->count < OV_CAFD70_FINGERS || steps >= 4u) {
        ov_cafd70_add_finger(slot, node_va, key);
    }

    const uint32_t prev_mask = ov_rd32(base, self_va + 0x14u);
    ov_wr32(base, self_va + 0x14u, prev_mask | (1u << (bucket & 31u)));
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 15. sub_004D4310 — hkQuaternion::normalize() [__thiscall, ret 0] */
static inline void ov_leaf_sub_004D4310(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    float* q = (float*)(base + (uintptr_t)SKYRECOM_REG_ECX(ctx));

#if SKYRECOM_HAS_NEON
    float32x4_t vq  = vld1q_f32(q);
    float dot = vaddvq_f32(vmulq_f32(vq, vq));
    float inv = (dot == 0.0f) ? 0.0f : (1.0f / sqrtf(dot));
    vst1q_f32(q, vmulq_n_f32(vq, inv));
#else
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float dot = x * x + y * y + z * z + w * w;
    const float inv = (dot == 0.0f) ? 0.0f : (1.0f / sqrtf(dot));
    q[0] = x * inv;
    q[1] = y * inv;
    q[2] = z * inv;
    q[3] = w * inv;
#endif

    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 16. sub_0040A4B0 — NiPoint3::Length() [__thiscall, ret 0, returns float on x87 ST(0)] */
static inline void ov_body_sub_0040A4B0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const float* v = (const float*)(base + (uintptr_t)SKYRECOM_REG_ECX(ctx));

    const double sum = (double)v[0] * (double)v[0]
                     + (double)v[1] * (double)v[1]
                     + (double)v[2] * (double)v[2];
    const float len = (float)sqrt((double)(float)sum);
    uint32_t bits;
    memcpy(&bits, &len, 4);
    SKYRECOM_REG_EAX(ctx) = bits;
    skyrecom_fp_push_ctx(ctx, (double)len);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

static __attribute__((always_inline)) inline void ov_nibound_update_inline(
    float* const d, const float* const s, const float* const xf)
{
    const float sx = s[0], sy = s[1], sz = s[2], sr = s[3];
    const float sc = xf[12];
#if SKYRECOM_HAS_NEON
    float32x4_t c0  = { xf[0], xf[3], xf[6], 0.0f };
    float32x4_t c1  = { xf[1], xf[4], xf[7], 0.0f };
    float32x4_t c2  = { xf[2], xf[5], xf[8], 0.0f };
    float32x4_t pos = { xf[9], xf[10], xf[11], 0.0f };
    float32x4_t rv  = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(c0, sx), c1, sy), c2, sz);
    float32x4_t res = vmlaq_n_f32(pos, rv, sc);
    d[0] = vgetq_lane_f32(res, 0);
    d[1] = vgetq_lane_f32(res, 1);
    d[2] = vgetq_lane_f32(res, 2);
    d[3] = sr * sc;
#else
    const float rx = xf[0] * sx + xf[1] * sy + xf[2] * sz;
    const float ry = xf[3] * sx + xf[4] * sy + xf[5] * sz;
    const float rz = xf[6] * sx + xf[7] * sy + xf[8] * sz;
    d[0] = rx * sc + xf[9];
    d[1] = ry * sc + xf[10];
    d[2] = rz * sc + xf[11];
    d[3] = sr * sc;
#endif
}

/* 17. sub_00AD21B0 — NiBound::Update(const NiBound& src, const NiTransform& xform) [__thiscall, ret 8] */
static inline void ov_leaf_sub_00AD21B0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t dst_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t src_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t xf_va  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    ov_nibound_update_inline((float*)(base + (uintptr_t)dst_va),
                             (const float*)(base + (uintptr_t)src_va),
                             (const float*)(base + (uintptr_t)xf_va));

    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 18. sub_00D566A0 — hkPointerMap::getWithDefault(uint32_t key, uint32_t def) [__thiscall, ret 8] */
static inline void ov_leaf_sub_00D566A0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const int32_t  mask    = (int32_t)ov_rd32(base, self_va + 8u);
    const uint32_t def_val = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    if (__builtin_expect(mask <= 0, 0)) {
        SKYRECOM_REG_EAX(ctx) = def_val;
        SKYRECOM_REG_ESP(ctx) += 12u;
        return;
    }

    const uint32_t key   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t umask = (uint32_t)mask;
    const uint32_t* tbl  = (const uint32_t*)(base + (uintptr_t)ov_rd32(base, self_va));
    uint32_t idx = ((key >> 4) * 0x9E3779B1u) & umask;
    for (;;) {
        const uint32_t k = tbl[idx * 2u];
        if (k == 0xFFFFFFFFu) {
            SKYRECOM_REG_EAX(ctx) = def_val;
            break;
        }
        if (k == key) {
            SKYRECOM_REG_EAX(ctx) = tbl[idx * 2u + 1u];
            break;
        }
        idx = (idx + 1u) & umask;
    }
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 19. sub_00B07B90 — BSCullingProcess::TestBaseVisibility(const NiBound* bound) [__thiscall, ret 4]
 * Eliminates up to 6 AOT calls to sub_00472580 per culling check. */
static inline void ov_leaf_sub_00B07B90(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va  = SKYRECOM_REG_ECX(ctx);
    const uint32_t bound_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    uint32_t active = ov_rd32(base, self_va + 0x8Cu);
    uint32_t mask   = active & 0x3Fu;
    if (__builtin_expect(mask == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }

    const float* planes = (const float*)(base + (uintptr_t)(self_va + 0x2Cu));
    const float* b      = (const float*)(base + (uintptr_t)bound_va);

#if SKYRECOM_HAS_NEON
    float32x4_t vb    = vld1q_f32(b);
    const float r     = vgetq_lane_f32(vb, 3);
    const float neg_r = -r;
    float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
#else
    const float bx = b[0], by = b[1], bz = b[2], r = b[3];
    const float neg_r = -r;
#endif

    while (mask != 0u) {
        const uint32_t i   = (uint32_t)__builtin_ctz(mask);
        const uint32_t bit = 1u << i;
        mask &= ~bit;
        const float* p = planes + (i * 4u);
#if SKYRECOM_HAS_NEON
        const float dist = vaddvq_f32(vmulq_f32(vb_m1, vld1q_f32(p)));
#else
        const float dist = (p[0] * bx + p[1] * by + p[2] * bz) - p[3];
#endif
        if (dist <= neg_r) {
            ov_wr32(base, self_va + 0x8Cu, active);
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) += 8u;
            return;
        }
        if (dist >= r) {
            active &= ~bit;
        }
    }

    ov_wr32(base, self_va + 0x8Cu, active);
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* 20. sub_004D52C0 — Static PE TLS cached object getter [__thiscall, ret 0] */
static inline void ov_body_sub_004D52C0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
    const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
    const uint32_t tls_blk = ov_rd32(base, tls_arr + tls_idx * 4u);

    if (SKYRECOM_REG_ECX(ctx) == ov_rd32(base, tls_blk + 0x2F4u)) {
        SKYRECOM_REG_EAX(ctx) = ov_rd32(base, tls_blk + 0x2F0u);
    } else {
        const uint32_t sub = ov_rd32(base, SKYRECOM_REG_ECX(ctx) + 0x44u);
        SKYRECOM_REG_ECX(ctx) = sub;
        SKYRECOM_REG_EAX(ctx) = sub ? ov_rd32(base, sub + 0x20u) : 0u;
    }
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 21. sub_004488B0 — NiMatrix3::Transpose(NiMatrix3* out) [__thiscall, ret 4, bit-exact & aliasing-safe] */
static inline void ov_leaf_sub_004488B0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t in_va  = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    const uint32_t* m = (const uint32_t*)(base + (uintptr_t)in_va);
    uint32_t*       o = (uint32_t*)(base + (uintptr_t)out_va);

    const uint32_t m0 = m[0], m1 = m[1], m2 = m[2];
    const uint32_t m3 = m[3], m4 = m[4], m5 = m[5];
    const uint32_t m6 = m[6], m7 = m[7], m8 = m[8];

    o[0] = m0; o[1] = m3; o[2] = m6;
    o[3] = m1; o[4] = m4; o[5] = m7;
    o[6] = m2; o[7] = m5; o[8] = m8;

    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* ============================================================================
 * Onda 3 — Simpleperf POCO X6 Pro Main-Thread Culling & Vector Hotspots (22..25)
 * ============================================================================ */

/* 22. sub_00420560 — NiPoint3::UnitCross(NiPoint3* out, const NiPoint3* rhs) [__thiscall, ret 8]
 * Eliminates ~30 emulated x87 FPU ops + nested AOT call to sub_0040A4B0 (0.70% Main). */
static inline void ov_leaf_sub_00420560(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t a_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t b_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    const float* a = (const float*)(base + (uintptr_t)a_va);
    const float* b = (const float*)(base + (uintptr_t)b_va);
    float*       o = (float*)(base + (uintptr_t)out_va);

    const float ax = a[0], ay = a[1], az = a[2];
    const float bx = b[0], by = b[1], bz = b[2];

    const float cx = (float)((double)bz * (double)ay - (double)by * (double)az);
    const float cy = (float)((double)az * (double)bx - (double)ax * (double)bz);
    const float cz = (float)((double)by * (double)ax - (double)bx * (double)ay);

    const float len = sqrtf(cx * cx + cy * cy + cz * cz);
    uint32_t eps_bits = ov_rd32(base, 0x01079CFCu);
    float eps;
    memcpy(&eps, &eps_bits, 4);

    if (__builtin_expect(len > eps, 1)) {
        const float inv = (float)(1.0 / (double)len);
        o[0] = cx * inv;
        o[1] = cy * inv;
        o[2] = cz * inv;
    } else {
        o[0] = 0.0f;
        o[1] = 0.0f;
        o[2] = 0.0f;
    }

    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 23. sub_00AFBF80 — BSMultiBoundAABB::WithinFrustum(const NiFrustumPlanes* planes) [__thiscall, ret 4]
 * Replaces AOT call to sub_00AFBB70 (8 corners) + 48 emulated x87 FPU plane dots with exact
 * analytical p-vertex test per active plane (0.59% Main). */
static inline void ov_leaf_sub_00AFBF80(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t planes_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    const uint32_t active = ov_rd32(base, planes_va + 0x60u);
    uint32_t mask = active & 0x3Fu;
    if (__builtin_expect(mask == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }

    const float* ctr = (const float*)(base + (uintptr_t)(self_va + 0x10u));
    const float* ext = (const float*)(base + (uintptr_t)(self_va + 0x20u));
    const float ax0 = ctr[0] + ext[0], ax1 = ctr[0] - ext[0];
    const float ay0 = ctr[1] + ext[1], ay1 = ctr[1] - ext[1];
    const float az0 = ctr[2] + ext[2], az1 = ctr[2] - ext[2];
    const float hi_x = (ax0 >= ax1) ? ax0 : ax1, lo_x = (ax0 >= ax1) ? ax1 : ax0;
    const float hi_y = (ay0 >= ay1) ? ay0 : ay1, lo_y = (ay0 >= ay1) ? ay1 : ay0;
    const float hi_z = (az0 >= az1) ? az0 : az1, lo_z = (az0 >= az1) ? az1 : az0;

    const float* planes = (const float*)(base + (uintptr_t)planes_va);
    while (mask != 0u) {
        const uint32_t i = (uint32_t)__builtin_ctz(mask);
        mask &= ~(1u << i);
        const float* p = planes + (i * 4u);
        const float px = p[0], py = p[1], pz = p[2], pd = p[3];
        const float vx = (px >= 0.0f) ? hi_x : lo_x;
        const float vy = (py >= 0.0f) ? hi_y : lo_y;
        const float vz = (pz >= 0.0f) ? hi_z : lo_z;
        const float max_dist = (float)(((double)px * (double)vx + (double)py * (double)vy + (double)pz * (double)vz) - (double)pd);
        if (max_dist < 0.0f) {
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) += 8u;
            return;
        }
    }

    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* Shared inline NEON helpers for sub_00B1B650 & sub_00B19EB0 (hoisted NiBound across BSP walks) */
static inline uint32_t ov_frustum_test_b1b650(
    uintptr_t base,
#if SKYRECOM_HAS_NEON
    float32x4_t vb_m1,
#else
    float bx, float by, float bz,
#endif
    float r, float neg_r, uint32_t planes_va)
{
    uint32_t active = ov_rd32(base, planes_va + 0x60u);
    if (__builtin_expect(active == 0u, 0)) return 1u;
    uint32_t mask = active & 0x3Fu;
    const float* planes = (const float*)(base + (uintptr_t)planes_va);
    while (mask != 0u) {
        const uint32_t i   = (uint32_t)__builtin_ctz(mask);
        const uint32_t bit = 1u << i;
        mask &= ~bit;
        const float* p = planes + (i * 4u);
#if SKYRECOM_HAS_NEON
        const float dist = vaddvq_f32(vmulq_f32(vb_m1, vld1q_f32(p)));
#else
        const float dist = (p[0] * bx + p[1] * by + p[2] * bz) - p[3];
#endif
        if (dist <= neg_r) {
            ov_wr32(base, planes_va + 0x60u, active);
            return 0u;
        }
        if (dist >= r) {
            active &= ~bit;
        }
    }
    ov_wr32(base, planes_va + 0x60u, active);
    return 1u;
}

static inline uint32_t ov_frustum_test_b1b6c0(
    uintptr_t base,
#if SKYRECOM_HAS_NEON
    float32x4_t vb_m1,
#else
    float bx, float by, float bz,
#endif
    float r, float neg_r, uint32_t planes_va)
{
    uint32_t active = ov_rd32(base, planes_va + 0x60u);
    if (__builtin_expect(active == 0u, 0)) return 0u;
    uint32_t mask = active & 0x3Fu;
    const float* planes = (const float*)(base + (uintptr_t)planes_va);
    while (mask != 0u) {
        const uint32_t i   = (uint32_t)__builtin_ctz(mask);
        const uint32_t bit = 1u << i;
        mask &= ~bit;
        const float* p = planes + (i * 4u);
#if SKYRECOM_HAS_NEON
        const float dist = vaddvq_f32(vmulq_f32(vb_m1, vld1q_f32(p)));
#else
        const float dist = (p[0] * bx + p[1] * by + p[2] * bz) - p[3];
#endif
        if (__builtin_expect((dist <= neg_r) || !(dist >= r), 0)) {
            ov_wr32(base, planes_va + 0x60u, active);
            return 1u;
        }
        active &= ~bit;
    }
    ov_wr32(base, planes_va + 0x60u, active);
    return 0u;
}

/* 24. sub_00B1B650 — NiFrustumPlanes::TestBoundAndPrune(const NiBound* bound, NiFrustumPlanes* planes) [__thiscall, ret 8] */
static inline void ov_leaf_sub_00B1B650(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t bound_va  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t planes_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);
    const float* b = (const float*)(base + (uintptr_t)bound_va);
#if SKYRECOM_HAS_NEON
    float32x4_t vb    = vld1q_f32(b);
    const float r     = vgetq_lane_f32(vb, 3);
    float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
    uint32_t vis = ov_frustum_test_b1b650(base, vb_m1, r, -r, planes_va);
#else
    uint32_t vis = ov_frustum_test_b1b650(base, b[0], b[1], b[2], b[3], -b[3], planes_va);
#endif
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | vis;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 25. sub_00B19EB0 — BSPortalGraph occlusion BSP tree walk [__thiscall, ret 4]
 * Eliminates 1.06% self + millions of AOT calls to sub_00B1B6C0 (2.81% Main) & sub_00B1B650
 * by hoisting the invariant NiBound NEON vector outside the entire BSP traversal loop. */
static inline void ov_body_sub_00B19EB0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t obj_va  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    if (__builtin_expect(ov_rd32(base, obj_va + 0x94u) == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }
    if (__builtin_expect((int32_t)ov_rd32(base, self_va + 0x9Cu) <= 0, 0)) {
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }

    const uint32_t frustums_va = ov_rd32(base, self_va);
    const uint32_t nodes_va    = ov_rd32(base, self_va + 0xCu);
    uint32_t       idx         = ov_rd32(base, self_va + 0xA0u);
    const float*   b           = (const float*)(base + (uintptr_t)(obj_va + 0x88u));
#if SKYRECOM_HAS_NEON
    float32x4_t vb    = vld1q_f32(b);
    const float r     = vgetq_lane_f32(vb, 3);
    const float neg_r = -r;
    float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
#else
    const float bx = b[0], by = b[1], bz = b[2], r = b[3], neg_r = -r;
#endif

    for (;;) {
        const uint32_t node_va = nodes_va + idx * 12u;
        const uint32_t type    = ov_rd32(base, node_va);
        if (type == 2u) {
            SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
            SKYRECOM_REG_ESP(ctx) += 8u;
            return;
        }
        if (type == 3u) {
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) += 8u;
            return;
        }
        uint32_t pass = 0u;
        if (type == 8u) {
            const uint32_t f_va = frustums_va + ov_rd32(base, node_va + 0xCu) * 0x70u;
#if SKYRECOM_HAS_NEON
            pass = ov_frustum_test_b1b6c0(base, vb_m1, r, neg_r, f_va);
#else
            pass = ov_frustum_test_b1b6c0(base, bx, by, bz, r, neg_r, f_va);
#endif
        } else if (type == 7u) {
            const uint32_t f_va = frustums_va + ov_rd32(base, node_va + 0xCu) * 0x70u;
#if SKYRECOM_HAS_NEON
            pass = ov_frustum_test_b1b650(base, vb_m1, r, neg_r, f_va);
#else
            pass = ov_frustum_test_b1b650(base, bx, by, bz, r, neg_r, f_va);
#endif
        }
        idx = ov_rd32(base, node_va + (pass ? 4u : 8u));
    }
}

/* Lock-free 2-slot packed PIC resolver for native C overrides invoking guest virtual methods */
static inline recomp_func_t ov_resolve_pic(uint64_t* s0, uint64_t* s1, uint32_t va) {
    uint64_t c0 = __atomic_load_n(s0, __ATOMIC_RELAXED);
    if (__builtin_expect((uint32_t)c0 == va && c0 != 0u, 1)) {
        return (recomp_func_t)((intptr_t)&skyrecom_resolve_fast + (int64_t)(int32_t)(c0 >> 32));
    }
    uint64_t c1 = __atomic_load_n(s1, __ATOMIC_RELAXED);
    if (__builtin_expect((uint32_t)c1 == va && c1 != 0u, 1)) {
        return (recomp_func_t)((intptr_t)&skyrecom_resolve_fast + (int64_t)(int32_t)(c1 >> 32));
    }
    recomp_func_t fn = skyrecom_resolve_fast(va);
    if (__builtin_expect(fn != NULL, 1)) {
        intptr_t d = (intptr_t)fn - (intptr_t)&skyrecom_resolve_fast;
        if (d >= (intptr_t)(-2147483647 - 1) && d <= (intptr_t)2147483647) {
            uint64_t packed = ((uint64_t)(uint32_t)(int32_t)d << 32) | (uint64_t)va;
            if (c0 != 0u) __atomic_store_n(s1, c0, __ATOMIC_RELAXED);
            __atomic_store_n(s0, packed, __ATOMIC_RELAXED);
        }
    }
    return fn;
}

/* ============================================================================
 * Onda 4B: Top Creation Engine Renderer & Culling Hotspots (Whiterun simpleperf)
 * ============================================================================ */

/* 26. sub_00CA0B50 — BSLightingShader scaled RGB color writer to constant buffer (0.45% Main)
 * Eliminates 8 x87 stack push/pop/fxch ops + 6 stack spills per shader pass. */
static inline void ov_leaf_sub_00CA0B50(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t obj_va = ov_rd32(base, esp0 + 4u);
    const uint32_t scale_u32 = ov_rd32(base, obj_va + 0x60u);
    const uint32_t vec_va    = ov_rd32(base, obj_va + 0x5Cu);
    ov_wr32(base, esp0 + 4u, scale_u32); /* exact x86 stack arg overwrite */

    float scale;
    memcpy(&scale, &scale_u32, 4);
    const float* src = (const float*)(base + (uintptr_t)vec_va);
    const uint32_t tbl_ptr = ov_rd32(base, 0x01BABFB0u);
    uint16_t slot;
    memcpy(&slot, (const void*)(base + (uintptr_t)(tbl_ptr + 0x0Eu)), 2);
    const uint32_t dst_va = (uint32_t)slot * 4u + 0x01BAE0A8u;
    float* dst = (float*)(base + (uintptr_t)dst_va);

    /* Exact IEEE-754 double-rounded-to-float matching x87 fld+fmul+fstp */
    const double ds = (double)scale;
    const float r0 = (float)((double)src[0] * ds);
    const float r1 = (float)((double)src[1] * ds);
    const float r2 = (float)((double)src[2] * ds);
    dst[0] = r0;
    dst[1] = r1;
    dst[2] = r2;

    uint32_t u1, u2;
    memcpy(&u1, &r1, 4);
    memcpy(&u2, &r2, 4);
    SKYRECOM_REG_EAX(ctx) = dst_va;
    SKYRECOM_REG_EDX(ctx) = u1;
    SKYRECOM_REG_ECX(ctx) = u2;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 27. sub_00AAF430 — NiAVObject::Cull(NiCullingProcess* cull) (0.82% Main)
 * Eliminates 10-case switch(_itail_tgt) + RECOMP_ENTER/FLAGS overhead. */
static inline void ov_body_sub_00AAF430(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t obj_va = SKYRECOM_REG_ECX(ctx);
    if (*(const uint8_t*)(base + (uintptr_t)(obj_va + 0x98u)) & 1u) {
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t cull_va = ov_rd32(base, esp0 + 4u);
    const uint32_t vtbl_va = ov_rd32(base, cull_va);
    ov_wr32(base, esp0 + 4u, obj_va);
    SKYRECOM_REG_ECX(ctx) = cull_va;
    const uint32_t tgt_va = ov_rd32(base, vtbl_va + 0x48u);
    SKYRECOM_REG_EAX(ctx) = tgt_va;
    SKYRECOM_REG_EDX(ctx) = vtbl_va;

    static uint64_t s_aaf430_s0 = 0u, s_aaf430_s1 = 0u;
    recomp_func_t fn = ov_resolve_pic(&s_aaf430_s0, &s_aaf430_s1, tgt_va);
    if (__builtin_expect(fn != NULL, 1)) {
        OV_CALL_AOT(fn);
    } else {
        skyrecom_fatal_unresolved_target(tgt_va, 0x00AAF430u, 2, "sub_00AAF430: unresolved cull vtable target");
    }
}

/* 28. sub_00AAE130 — NiNode::OnVisible(NiCullingProcess* cull) (0.43% Main)
 * Loops child array in native C, inlining sub_00AAF430's (flags & 1) hidden-child skip
 * to avoid millions of guest stack pushes and AOT prologues per second. */
static inline void ov_body_sub_00AAE130(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t node_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);

    if (ov_rd32(base, node_va + 0x94u) == 0u &&
        ((ov_rd32(base, node_va + 0x98u) >> 11u) & 1u) == 0u) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    uint16_t count;
    memcpy(&count, (const void*)(base + (uintptr_t)(node_va + 0xB2u)), 2);
    if (count == 0u) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    const uint32_t cull_va   = ov_rd32(base, esp0 + 4u);
    const uint32_t saved_ebx = SKYRECOM_REG_EBX(ctx), saved_esi = SKYRECOM_REG_ESI(ctx);
    const uint32_t saved_edi = SKYRECOM_REG_EDI(ctx), saved_ebp = ctx->r_ebp;
    const uint32_t call_esp  = esp0 - 20u;

    static uint64_t s_aae130_s0 = 0u, s_aae130_s1 = 0u;
    for (uint32_t i = 0u; i < (uint32_t)count; ++i) {
        const uint32_t arr_va   = ov_rd32(base, node_va + 0xACu);
        const uint32_t child_va = ov_rd32(base, arr_va + i * 4u);
        if (!child_va) continue;
        /* Inlined sub_00AAF430 fast-skip for hidden/culled children (flags & 1) */
        if (*(const uint8_t*)(base + (uintptr_t)(child_va + 0x98u)) & 1u) continue;

        const uint32_t vtbl_va = ov_rd32(base, cull_va);
        const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0x48u);
        recomp_func_t fn = ov_resolve_pic(&s_aae130_s0, &s_aae130_s1, tgt_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, child_va);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = cull_va;
            SKYRECOM_REG_EAX(ctx) = tgt_va;
            SKYRECOM_REG_EDX(ctx) = vtbl_va;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(tgt_va, 0x00AAE130u, 1, "sub_00AAE130: unresolved child cull target");
        }
    }

    SKYRECOM_REG_EBX(ctx) = saved_ebx;
    SKYRECOM_REG_ESI(ctx) = saved_esi;
    SKYRECOM_REG_EDI(ctx) = saved_edi;
    ctx->r_ebp = saved_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 29. sub_00CEC590 — BSShader render-pass dispatcher loop (0.60% Main)
 * Native C multi-pass / single-pass shader render loop with 2-slot PIC. */
static inline void ov_body_sub_00CEC590(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t arg0 = ov_rd32(base, esp0 + 0x04u);
    const uint32_t arg1 = ov_rd32(base, esp0 + 0x08u);
    const uint32_t arg2 = ov_rd32(base, esp0 + 0x0Cu);
    const uint8_t  arg3 = *(const uint8_t*)(base + (uintptr_t)(esp0 + 0x10u));

    const uint32_t saved_ebx = SKYRECOM_REG_EBX(ctx), saved_esi = SKYRECOM_REG_ESI(ctx);
    const uint32_t saved_edi = SKYRECOM_REG_EDI(ctx), saved_ebp = ctx->r_ebp;
    const uint32_t call_esp  = esp0 - 32u;

    static uint64_t s_cec590_s0 = 0u, s_cec590_s1 = 0u;
    uint32_t sub_ptr = 0u;
    if (arg2 != 0u && arg3 != 0u && (sub_ptr = ov_rd32(base, arg2 + 0x0Cu)) != 0u) {
        uint32_t pass_va = ov_rd32(base, sub_ptr + 0x0Cu);
        if (ov_rd32(base, pass_va + 0x24u) != 0u) {
            SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
            SKYRECOM_REG_ESP(ctx) = esp0 + 28u;
            return;
        }
        const uint32_t cnt = ov_rd32(base, sub_ptr + 0x08u);
        for (uint32_t i = 0u; i < cnt; ++i) {
            const uint32_t vtbl_va = ov_rd32(base, arg0);
            const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0x04u);
            recomp_func_t fn = ov_resolve_pic(&s_cec590_s0, &s_cec590_s1, tgt_va);
            if (__builtin_expect(fn != NULL, 1)) {
                ov_wr32(base, call_esp,       0xDEAD0000u);
                ov_wr32(base, call_esp + 4u,  arg1);
                ov_wr32(base, call_esp + 8u,  arg2);
                ov_wr32(base, call_esp + 12u, pass_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = arg0;
                SKYRECOM_REG_EAX(ctx) = vtbl_va;
                SKYRECOM_REG_EDX(ctx) = tgt_va;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(tgt_va, 0x00CEC590u, 1, "sub_00CEC590: unresolved pass vtable target");
            }
            pass_va += 0x28u;
        }
        SKYRECOM_REG_EBX(ctx) = saved_ebx; SKYRECOM_REG_ESI(ctx) = saved_esi;
        SKYRECOM_REG_EDI(ctx) = saved_edi; ctx->r_ebp = saved_ebp;
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 28u;
        return;
    }

    if (ov_rd32(base, arg1 + 0x40u) != 0u) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 28u;
        return;
    }
    const uint32_t vtbl_va = ov_rd32(base, arg0);
    const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0x04u);
    recomp_func_t fn = ov_resolve_pic(&s_cec590_s0, &s_cec590_s1, tgt_va);
    if (__builtin_expect(fn != NULL, 1)) {
        ov_wr32(base, call_esp,       0xDEAD0000u);
        ov_wr32(base, call_esp + 4u,  arg1);
        ov_wr32(base, call_esp + 8u,  arg2);
        ov_wr32(base, call_esp + 12u, 0u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = arg0;
        SKYRECOM_REG_EAX(ctx) = tgt_va;
        SKYRECOM_REG_EDX(ctx) = vtbl_va;
        OV_CALL_AOT(fn);
    } else {
        skyrecom_fatal_unresolved_target(tgt_va, 0x00CEC590u, 1, "sub_00CEC590: unresolved single-pass vtable target");
    }
    SKYRECOM_REG_EBX(ctx) = saved_ebx; SKYRECOM_REG_ESI(ctx) = saved_esi;
    SKYRECOM_REG_EDI(ctx) = saved_edi; ctx->r_ebp = saved_ebp;
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 28u;
}

/* ============================================================================
 * Onda 5 — Markarth Heavy-Scene simpleperf NEON Overrides (6 new -> 35 total)
 *   30. sub_0064BBC0 — hkQuaternion::setMul(a, b)           [2.62% Workers, NEON]
 *   31. sub_00ABED70 — NiPlane::NiPlane(p0, p1, p2)         [2.03% Main, NEON]
 *   32. sub_00D5C730 — hkQsTransform::transformPoint        [1.28% Workers, NEON]
 *   33. sub_00ACE100 — BSCullingProcess::Process (6-plane)  [1.22% Main, NEON+PIC]
 *   34. sub_00AC4970 — NiBound::Merge(other)                [1.07% Workers, Native]
 *   35. sub_00D6CE70 — hkaPose::convertModelSpaceToLocal    [0.96% Workers, NEON]
 * ============================================================================ */

static inline void ov_quat_mul_f32(float out[4], const float a[4], const float b[4]) {
#if SKYRECOM_HAS_NEON
    /* Exact SSE match for sub_0064BBC0:
     *   xyz = cross(a.xyz, b.xyz) + b.xyz * a.w + a.xyz * b.w
     *   w   = a.w * b.w - (a.x*b.x + a.y*b.y + a.z*b.z) */
    const float32x4_t va = vld1q_f32(a);
    const float32x4_t vb = vld1q_f32(b);

    const float ax = a[0], ay = a[1], az = a[2], aw = a[3];
    const float bx = b[0], by = b[1], bz = b[2], bw = b[3];

    const float32x4_t a_yzx = { ay, az, ax, aw };
    const float32x4_t b_zxy = { bz, bx, by, bw };
    const float32x4_t a_zxy = { az, ax, ay, aw };
    const float32x4_t b_yzx = { by, bz, bx, bw };

    float32x4_t cross = vmlsq_f32(vmulq_f32(a_yzx, b_zxy), a_zxy, b_yzx);
    float32x4_t xyz = vfmaq_n_f32(vfmaq_n_f32(cross, vb, aw), va, bw);

    float32x4_t prod = vmulq_f32(va, vb);
    float dot3 = vgetq_lane_f32(prod, 0) + vgetq_lane_f32(prod, 1) + vgetq_lane_f32(prod, 2);
    float w = vgetq_lane_f32(prod, 3) - dot3;

    vst1q_f32(out, vsetq_lane_f32(w, xyz, 3));
#else
    const float ax = a[0], ay = a[1], az = a[2], aw = a[3];
    const float bx = b[0], by = b[1], bz = b[2], bw = b[3];
    out[0] = (ay * bz - az * by) + bx * aw + ax * bw;
    out[1] = (az * bx - ax * bz) + by * aw + ay * bw;
    out[2] = (ax * by - ay * bx) + bz * aw + az * bw;
    out[3] = aw * bw - (ax * bx + ay * by + az * bz);
#endif
}

static inline void ov_quat_rotate_vec4(float out[4], const float q[4], const float v[4]) {
    /* Exact SSE match for Havok hkVector4::_setRotatedDir(q, v):
     *   2 * ( cross(q.xyz, v.xyz) * q.w + (q.w*q.w - 0.5) * v + dot3(q, v) * q ) */
#if SKYRECOM_HAS_NEON
    const float32x4_t vq = vld1q_f32(q);
    const float32x4_t vv = vld1q_f32(v);
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float vx = v[0], vy = v[1], vz = v[2];

    const float32x4_t q_yzx = { qy, qz, qx, qw };
    const float32x4_t v_zxy = { vz, vx, vy, v[3] };
    const float32x4_t q_zxy = { qz, qx, qy, qw };
    const float32x4_t v_yzx = { vy, vz, vx, v[3] };

    float32x4_t cross = vmlsq_f32(vmulq_f32(q_yzx, v_zxy), q_zxy, v_yzx);
    float dot3 = qx * vx + qy * vy + qz * vz;
    float qw2_m_half = qw * qw - 0.5f;

    float32x4_t res = vfmaq_n_f32(vmulq_n_f32(vv, qw2_m_half), vq, dot3);
    res = vfmaq_n_f32(res, cross, qw);
    res = vaddq_f32(res, res);
    vst1q_f32(out, res);
#else
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float vx = v[0], vy = v[1], vz = v[2], vw = v[3];
    const float cx = qy * vz - qz * vy;
    const float cy = qz * vx - qx * vz;
    const float cz = qx * vy - qy * vx;
    const float dot3 = qx * vx + qy * vy + qz * vz;
    const float s = qw * qw - 0.5f;
    out[0] = 2.0f * (cx * qw + s * vx + dot3 * qx);
    out[1] = 2.0f * (cy * qw + s * vy + dot3 * qy);
    out[2] = 2.0f * (cz * qw + s * vz + dot3 * qz);
    out[3] = 2.0f * (s * vw + dot3 * qw);
#endif
}

/* 30. sub_0064BBC0 — hkQuaternion::setMul(const hkQuaternion* a, const hkQuaternion* b) [__thiscall, ret 8]
 * Replaces 688 bytes of scalar-emulated SSE with direct ARM64 NEON (2.62% Workers). */
static inline void ov_leaf_sub_0064BBC0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t out_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t a_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t b_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    float a[4], b[4], res[4];
    memcpy(a, (const void*)(base + (uintptr_t)a_va), 16u);
    memcpy(b, (const void*)(base + (uintptr_t)b_va), 16u);
    ov_quat_mul_f32(res, a, b);
    memcpy((void*)(base + (uintptr_t)out_va), res, 16u);

    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 31. sub_00ABED70 — NiPlane::NiPlane(p0, p1, p2) [__thiscall, ret 0xC, returns this]
 * Eliminates emulated x87 FPU stack + nested sub_00420560 call (2.03% Main). */
static inline void ov_leaf_sub_00ABED70(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t p0_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t p1_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);
    const uint32_t p2_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 12u);

    const float* p0 = (const float*)(base + (uintptr_t)p0_va);
    const float* p1 = (const float*)(base + (uintptr_t)p1_va);
    const float* p2 = (const float*)(base + (uintptr_t)p2_va);
    float* dst      = (float*)(base + (uintptr_t)this_va);

    const float e1x = p1[0] - p0[0], e1y = p1[1] - p0[1], e1z = p1[2] - p0[2];
    const float e2x = p2[0] - p1[0], e2y = p2[1] - p1[1], e2z = p2[2] - p1[2];

    const float cx = (float)((double)e2z * (double)e1y - (double)e2y * (double)e1z);
    const float cy = (float)((double)e1z * (double)e2x - (double)e1x * (double)e2z);
    const float cz = (float)((double)e2y * (double)e1x - (double)e2x * (double)e1y);

    const float len = sqrtf(cx * cx + cy * cy + cz * cz);
    uint32_t eps_bits = ov_rd32(base, 0x01079CFCu);
    float eps;
    memcpy(&eps, &eps_bits, 4);

    float nx, ny, nz;
    if (__builtin_expect(len > eps, 1)) {
        const float inv = (float)(1.0 / (double)len);
        nx = cx * inv;
        ny = cy * inv;
        nz = cz * inv;
    } else {
        nx = 0.0f; ny = 0.0f; nz = 0.0f;
    }

    dst[0] = nx;
    dst[1] = ny;
    dst[2] = nz;
    dst[3] = p0[1] * ny + p0[0] * nx + p0[2] * nz;

    SKYRECOM_REG_EAX(ctx) = this_va;
    SKYRECOM_REG_ESP(ctx) += 16u;
}

/* 32. sub_00D5C730 — hkQsTransform::transformPoint(out, t, v) [__thiscall, ret 8]
 * Replaces 988 bytes of scalar-emulated SSE with direct ARM64 NEON (1.28% Workers). */
static inline void ov_leaf_sub_00D5C730(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t out_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t t_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t v_va   = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    float trans[4], rot[4], scale[4], v[4], sv[4], rotated[4], res[4];
    const uint8_t* tp = (const uint8_t*)(base + (uintptr_t)t_va);
    memcpy(trans, tp + 0x00u, 16u);
    memcpy(rot,   tp + 0x10u, 16u);
    memcpy(scale, tp + 0x20u, 16u);
    memcpy(v, (const void*)(base + (uintptr_t)v_va), 16u);

#if SKYRECOM_HAS_NEON
    vst1q_f32(sv, vmulq_f32(vld1q_f32(scale), vld1q_f32(v)));
    ov_quat_rotate_vec4(rotated, rot, sv);
    vst1q_f32(res, vaddq_f32(vld1q_f32(trans), vld1q_f32(rotated)));
#else
    for (int i = 0; i < 4; ++i) sv[i] = scale[i] * v[i];
    ov_quat_rotate_vec4(rotated, rot, sv);
    for (int i = 0; i < 4; ++i) res[i] = trans[i] + rotated[i];
#endif
    memcpy((void*)(base + (uintptr_t)out_va), res, 16u);

    SKYRECOM_REG_ESP(ctx) += 12u;
}

/* 33. sub_00ACE100 — BSCullingProcess::Process(NiAVObject* obj) [__thiscall, ret 4]
 * Inlines 6-plane NEON frustum culling (eliminating up to 6x sub_00472580 AOT calls/node)
 * + 2-slot PIC virtual dispatch to OnVisible (+0xC4) (1.22% Main). */
static uint64_t s_ace100_s0 = 0u;
static uint64_t s_ace100_s1 = 0u;

static inline void ov_body_sub_00ACE100(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t proc_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t obj_va  = ov_rd32(base, esp0 + 4u);

    if (ov_rd32(base, obj_va + 0x94u) == 0u) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    uint32_t saved_mask = ov_rd32(base, proc_va + 0x8Cu);
    uint32_t mask = saved_mask;
    const float* b = (const float*)(base + (uintptr_t)(obj_va + 0x88u));
    const float* planes = (const float*)(base + (uintptr_t)(proc_va + 0x2Cu));

#if SKYRECOM_HAS_NEON
    const float32x4_t vb = vld1q_f32(b);
    const float r = vgetq_lane_f32(vb, 3);
    const float neg_r = -r;
    const float32x4_t vb_m1 = vsetq_lane_f32(-1.0f, vb, 3);
#else
    const float bx = b[0], by = b[1], bz = b[2], r = b[3], neg_r = -r;
#endif

    uint32_t i = 0u;
    for (; i < 6u; ++i) {
        uint32_t bit = 1u << i;
        if (mask & bit) {
            const float* p = planes + i * 4u;
#if SKYRECOM_HAS_NEON
            const float dist = vaddvq_f32(vmulq_f32(vb_m1, vld1q_f32(p)));
#else
            const float dist = (p[0] * bx + p[1] * by + p[2] * bz) - p[3];
#endif
            if (dist <= neg_r) {
                break; /* Culled (outside plane) */
            }
            if (dist >= r) {
                mask &= ~bit;
            }
        }
    }

    const uint8_t track_vis = *(const uint8_t*)(base + (uintptr_t)(proc_va + 0x10Du));
    if (i == 6u) {
        if (mask != saved_mask) {
            ov_wr32(base, proc_va + 0x8Cu, mask);
        }
        const uint32_t saved_ebx = SKYRECOM_REG_EBX(ctx);
        const uint32_t vtbl_va = ov_rd32(base, obj_va);
        const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0xC4u);
        recomp_func_t fn = ov_resolve_pic(&s_ace100_s0, &s_ace100_s1, tgt_va);
        if (__builtin_expect(fn != NULL, 1)) {
            uint32_t call_esp = esp0 - 16u;
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, proc_va);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = obj_va;
            SKYRECOM_REG_EDX(ctx) = vtbl_va;
            SKYRECOM_REG_EAX(ctx) = tgt_va;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(tgt_va, 0x00ACE100u, 1, "sub_00ACE100: unresolved OnVisible target");
        }
        SKYRECOM_REG_EBX(ctx) = saved_ebx;
        if (track_vis != 0u) {
            uint32_t flags = ov_rd32(base, obj_va + 0x98u);
            ov_wr32(base, obj_va + 0x98u, flags | 0x04000000u);
        }
        if (mask != saved_mask) {
            ov_wr32(base, proc_va + 0x8Cu, saved_mask);
        }
    } else if (track_vis != 0u) {
        uint32_t flags = ov_rd32(base, obj_va + 0x98u);
        ov_wr32(base, obj_va + 0x98u, flags & ~0x04000000u);
    }

    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 34. sub_00AC4970 — NiBound::Merge(const NiBound* other) [__thiscall, ret 4]
 * Eliminates emulated x87 FPU stack + fcompp/fnstsw branching (1.07% Workers). */
static inline void ov_nibound_merge_inline(float* a, const float* b) {
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    const float dist2 = dy * dy + dx * dx + dz * dz;
    const float dr = b[3] - a[3];
    const float dr2 = dr * dr;

    if (dr >= 0.0f) {
        if (dist2 <= dr2) {
            a[0] = b[0]; a[1] = b[1]; a[2] = b[2]; a[3] = b[3];
            return;
        }
    } else {
        if (dist2 <= dr2) {
            return;
        }
    }

    const float dist = sqrtf(dist2);
    if (dist > 1.0e-6f) {
        const float t = (dist - dr) / (2.0f * dist);
        a[0] = b[0] + dx * t;
        a[1] = b[1] + dy * t;
        a[2] = b[2] + dz * t;
    }
    a[3] = (float)(((double)dist + (double)b[3] + (double)a[3]) * 0.5);
}

static inline void ov_leaf_sub_00AC4970(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t this_va  = SKYRECOM_REG_ECX(ctx);
    const uint32_t other_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);

    ov_nibound_merge_inline((float*)(base + (uintptr_t)this_va),
                            (const float*)(base + (uintptr_t)other_va));

    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* 35. sub_00D6CE70 — hkaPose::convertModelSpaceToLocalSpace [__cdecl, ret]
 * Args: [esp+4]=numBones, [esp+8]=parentIndices, [esp+12]=rootTransform,
 *       [esp+16]=modelIn, [esp+20]=localOut.
 * Pure NEON skeleton loop with inlined quaternion multiply (0.96% Workers + cuts sub_0064BBC0 calls). */
static inline void ov_leaf_sub_00D6CE70(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);

    const int32_t  num_bones  = (int32_t)ov_rd32(base, esp0 + 4u);
    const uint32_t parents_va = ov_rd32(base, esp0 + 8u);
    const uint32_t root_va    = ov_rd32(base, esp0 + 12u);
    const uint32_t model_va   = ov_rd32(base, esp0 + 16u);
    const uint32_t local_va   = ov_rd32(base, esp0 + 20u);

    if (num_bones > 0) {
        const int16_t* parents = (const int16_t*)(base + (uintptr_t)parents_va);
        const uint8_t* root_p  = (const uint8_t*)(base + (uintptr_t)root_va);
        const uint8_t* model_p = (const uint8_t*)(base + (uintptr_t)model_va);
        uint8_t*       local_p = (uint8_t*)(base + (uintptr_t)local_va);

        for (int32_t i = 0; i < num_bones; ++i) {
            const int32_t pidx = (int32_t)parents[i];
            const uint8_t* parent = (pidx == -1) ? root_p : (model_p + (size_t)pidx * 48u);
            const uint8_t* child  = model_p + (size_t)i * 48u;
            uint8_t*       out    = local_p + (size_t)i * 48u;

            float pt[4], pq[4], ps[4], ct[4], cq[4], cs[4];
            memcpy(pt, parent + 0x00u, 16u);
            memcpy(pq, parent + 0x10u, 16u);
            memcpy(ps, parent + 0x20u, 16u);
            memcpy(ct, child  + 0x00u, 16u);
            memcpy(cq, child  + 0x10u, 16u);
            memcpy(cs, child  + 0x20u, 16u);

            /* inv_rot = conjugate(pq) = (-pq.x, -pq.y, -pq.z, +pq.w) */
            const float inv_rot[4] = { -pq[0], -pq[1], -pq[2], pq[3] };

            /* local.trans = rotate(inv_rot, child.trans) - rotate(inv_rot, parent.trans)
             *             = rotate(inv_rot, child.trans - parent.trans) */
            float dt[4], out_t[4];
#if SKYRECOM_HAS_NEON
            vst1q_f32(dt, vsubq_f32(vld1q_f32(ct), vld1q_f32(pt)));
#else
            dt[0] = ct[0] - pt[0]; dt[1] = ct[1] - pt[1];
            dt[2] = ct[2] - pt[2]; dt[3] = ct[3] - pt[3];
#endif
            ov_quat_rotate_vec4(out_t, inv_rot, dt);

            /* local.rot = quatMul(inv_rot, child.rot) */
            float out_q[4];
            ov_quat_mul_f32(out_q, inv_rot, cq);

            /* local.scale = child.scale * (1/ps.x, 1/ps.y, 1/ps.z, 0.0f) */
            float out_s[4];
            out_s[0] = cs[0] / ps[0];
            out_s[1] = cs[1] / ps[1];
            out_s[2] = cs[2] / ps[2];
            out_s[3] = 0.0f;

            memcpy(out + 0x00u, out_t, 16u);
            memcpy(out + 0x10u, out_q, 16u);
            memcpy(out + 0x20u, out_s, 16u);
        }
    }

    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* ============================================================================
 * Onda 4 (Native MALVYR 9 Master Plan) — 5 Universal ARMv8-A Leaf Overrides
 * (35 -> 40 total; strict -march=armv8-a -mtune=generic, zero optional ISA)
 *   36. sub_00CA3FC0 — BSTScatterTable shader/material bucket lookup (Main)
 *   37. sub_00D5C690 — hkVector4::setRotatedDir (Havok Workers, NEON)
 *   38. sub_00D38E60 — hkMatrix3::set(hkQuaternion) (Havok Workers, NEON)
 *   39. sub_00E07280 — hkaSplineCompressedAnimation B-spline blend (Workers, NEON)
 *   40. sub_00A4A5D0 — BSCRC32 8-byte unrolled hash (Workers, Native C)
 * ============================================================================ */

/* 36. sub_00CA3FC0 — BSTScatterTable bucket lookup (__thiscall, ret 0x10)
 *   ecx = this (table descriptor: +0x04 capacity, +0x10 sentinel)
 *   [esp+4]  = entries array base (table_va)
 *   [esp+8]  = hash
 *   [esp+12] = key_ptr (dereferenced -> target_key)
 *   [esp+16] = out_ptr (receives matched item pointer)
 *   Returns al=1 on match (eax=(item&~0xFF)|1), al=0 on miss. */
static inline void ov_leaf_sub_00CA3FC0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t table_va = ov_rd32(base, esp0 + 4u);

    if (__builtin_expect(table_va == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
        return;
    }

    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t mask = ov_rd32(base, self_va + 4u) - 1u;
    const uint32_t hash = ov_rd32(base, esp0 + 8u);
    uint32_t entry = table_va + ((mask & hash) << 3);

    if (__builtin_expect(ov_rd32(base, entry + 4u) == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
        return;
    }

    const uint32_t key_ptr = ov_rd32(base, esp0 + 12u);
    const uint32_t target_key = ov_rd32(base, key_ptr);
    const uint32_t sentinel = ov_rd32(base, self_va + 16u);

    do {
        const uint32_t item = ov_rd32(base, entry);
        if (ov_rd32(base, item + 0x54u) == target_key) {
            const uint32_t out_va = ov_rd32(base, esp0 + 16u);
            ov_wr32(base, out_va, item);
            SKYRECOM_REG_EAX(ctx) = (item & 0xFFFFFF00u) | 1u;
            SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
            return;
        }
        entry = ov_rd32(base, entry + 4u);
    } while (entry != sentinel);

    SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
}

/* 37. sub_00D5C690 — hkVector4::setRotatedDir(const hkMatrix3& r, const hkVector4& b)
 *   __thiscall (ecx = out float4), [esp+4] = mat (3 x float4 cols), [esp+8] = vec (float4), ret 8.
 *   Exact SSE order: (v.y * col1 + v.x * col0) + v.z * col2. */
static inline void ov_leaf_sub_00D5C690(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t mat_va = ov_rd32(base, esp0 + 4u);
    const uint32_t vec_va = ov_rd32(base, esp0 + 8u);

    float v[4], c0[4], c1[4], c2[4], res[4];
    memcpy(v,  (const void*)(base + (uintptr_t)vec_va), 16u);
    memcpy(c0, (const void*)(base + (uintptr_t)mat_va), 16u);
    memcpy(c1, (const void*)(base + (uintptr_t)(mat_va + 0x10u)), 16u);
    memcpy(c2, (const void*)(base + (uintptr_t)(mat_va + 0x20u)), 16u);

#if SKYRECOM_HAS_NEON
    float32x4_t vv  = vld1q_f32(v);
    float32x4_t vc0 = vld1q_f32(c0);
    float32x4_t vc1 = vld1q_f32(c1);
    float32x4_t vc2 = vld1q_f32(c2);
    float32x4_t acc = vaddq_f32(vmulq_laneq_f32(vc1, vv, 1), vmulq_laneq_f32(vc0, vv, 0));
    acc = vaddq_f32(acc, vmulq_laneq_f32(vc2, vv, 2));
    vst1q_f32(res, acc);
#else
    for (int i = 0; i < 4; ++i) {
        res[i] = (v[1] * c1[i] + v[0] * c0[i]) + v[2] * c2[i];
    }
#endif

    memcpy((void*)(base + (uintptr_t)out_va), res, 16u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* 38. sub_00D38E60 — hkMatrix3::set(const hkQuaternion& q)
 *   __thiscall (ecx = out hkMatrix3, 3 x float4 cols), [esp+4] = q (float4), ret 4.
 *   Bit-exact match to Havok SSE sequence including lane-3 scratch values in col0/col1 and 0.0f in col2[3]. */
static inline void ov_leaf_sub_00D38E60(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t q_va = ov_rd32(base, esp0 + 4u);

    float q[4];
    memcpy(q, (const void*)(base + (uintptr_t)q_va), 16u);

    float col0[4], col1[4], col2[4];
#if SKYRECOM_HAS_NEON
    static const uint32_t kMask820[4] = { 0x80000000u, 0u, 0x80000000u, 0x80000000u };
    static const uint32_t kMask830[4] = { 0u, 0x80000000u, 0x80000000u, 0x80000000u };
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float q2x = qx + qx, q2y = qy + qy, q2z = qz + qz;
    const float two_xx = qx * q2x;

    const float a0_arr[4] = { qz,  qw,  qw,  qw  };
    const float b0_arr[4] = { q2z, q2z, q2y, q2x };
    const float a2_arr[4] = { q2y, q2y, q2z, q2z };
    const float b2_arr[4] = { qy,  qx,  qx,  qy  };

    uint32x4_t m820 = vld1q_u32(kMask820);
    uint32x4_t m830 = vld1q_u32(kMask830);

    float32x4_t t0 = vmulq_f32(vld1q_f32(a0_arr), vld1q_f32(b0_arr));
    t0 = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(t0), m820));
    t0 = vsetq_lane_f32(vgetq_lane_f32(t0, 0) + 1.0f, t0, 0);

    float32x4_t t2 = vmulq_f32(vld1q_f32(a2_arr), vld1q_f32(b2_arr));
    const float two_yy = vgetq_lane_f32(t2, 0);
    float32x4_t t2x = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(t2), m830));

    float32x4_t vcol0 = vsubq_f32(t0, t2x);

    float32x4_t t0b = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(t0), m830));
    float32x4_t t2c = vsetq_lane_f32(two_xx, t2x, 0);
    float32x4_t vcol1 = vrev64q_f32(vsubq_f32(t0b, t2c));

    vst1q_f32(col0, vcol0);
    vst1q_f32(col1, vcol1);
    col2[0] = vgetq_lane_f32(vcol1, 3);
    col2[1] = vgetq_lane_f32(vcol0, 3);
    col2[2] = (1.0f - two_xx) - two_yy;
    col2[3] = 0.0f;
#else
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float q2x = qx + qx, q2y = qy + qy, q2z = qz + qz;
    const float two_xx = qx * q2x;
    const float two_yy = q2y * qy;
    const float two_zz = qz * q2z;
    const float two_wz = qw * q2z;
    const float two_wy = qw * q2y;
    const float two_wx = qw * q2x;
    const float two_xy = q2y * qx;
    const float two_xz = q2z * qx;
    const float two_yz = q2z * qy;

    const float t0_0 = (-two_zz) + 1.0f;
    const float t0_1 = two_wz;
    const float t0_2 = -two_wy;
    const float t0_3 = -two_wx;

    col0[0] = t0_0 - two_yy;
    col0[1] = t0_1 - (-two_xy);
    col0[2] = t0_2 - (-two_xz);
    col0[3] = t0_3 - (-two_yz);

    col1[0] = (-t0_1) - (-two_xy);
    col1[1] = t0_0 - two_xx;
    col1[2] = (-t0_3) - (-two_yz);
    col1[3] = (-t0_2) - (-two_xz);

    col2[0] = col1[3];
    col2[1] = col0[3];
    col2[2] = (1.0f - two_xx) - two_yy;
    col2[3] = 0.0f;
#endif

    memcpy((void*)(base + (uintptr_t)out_va),            col0, 16u);
    memcpy((void*)(base + (uintptr_t)(out_va + 0x10u)),  col1, 16u);
    memcpy((void*)(base + (uintptr_t)(out_va + 0x20u)),  col2, 16u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 39. sub_00E07280 — hkaSplineCompressedAnimation cubic B-spline basis eval + 4-way blend
 *   cdecl (ret):
 *     [esp+4]  = float t
 *     [esp+8]  = unused/pad (degree=3 unrolled)
 *     [esp+12] = const float* knots (6 floats: k[0..5])
 *     [esp+16] = const float4* ctrl (4 x float4 control points P[0..3])
 *     [esp+20] = float4* out
 *   Replaces 178 lines of x87 + scalar-broadcast SSE with 18 scalar FP ops + 4 NEON vector ops. */
static inline void ov_leaf_sub_00E07280(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);

    float t;
    memcpy(&t, (const void*)(base + (uintptr_t)(esp0 + 4u)), 4u);
    const uint32_t knots_va = ov_rd32(base, esp0 + 12u);
    const uint32_t ctrl_va  = ov_rd32(base, esp0 + 16u);
    const uint32_t out_va   = ov_rd32(base, esp0 + 20u);

    float k[6];
    memcpy(k, (const void*)(base + (uintptr_t)knots_va), 24u);

    const double td = (double)t;
    const float d0 = (float)(td - (double)k[0]);
    const float d1 = (float)(td - (double)k[1]);
    const float d2 = (float)(td - (double)k[2]);
    const float r3 = (float)((double)k[3] - td);
    const float r4 = (float)((double)k[4] - td);
    const float r5 = (float)((double)k[5] - td);

    const float inv0 = 1.0f / (d2 + r3);
    const float n1_0 = inv0 * r3 + 0.0f;
    const float n1_1 = d2 * inv0;

    const float s2_0 = n1_0 / (r3 + d1);
    const float n2_0 = s2_0 * r3 + 0.0f;
    const float s2_1 = n1_1 / (r4 + d2);
    const float n2_1 = r4 * s2_1 + s2_0 * d1;
    const float n2_2 = d2 * s2_1;

    const float s3_0 = n2_0 / (d0 + r3);
    const float b0   = s3_0 * r3 + 0.0f;
    const float s3_1 = n2_1 / (r4 + d1);
    const float b1   = r4 * s3_1 + d0 * s3_0;
    const float s3_2 = n2_2 / (r5 + d2);
    const float b2   = r5 * s3_2 + s3_1 * d1;
    const float b3   = s3_2 * d2;

    float p0[4], p1[4], p2[4], p3[4], res[4];
    memcpy(p0, (const void*)(base + (uintptr_t)ctrl_va),            16u);
    memcpy(p1, (const void*)(base + (uintptr_t)(ctrl_va + 0x10u)),  16u);
    memcpy(p2, (const void*)(base + (uintptr_t)(ctrl_va + 0x20u)),  16u);
    memcpy(p3, (const void*)(base + (uintptr_t)(ctrl_va + 0x30u)),  16u);

#if SKYRECOM_HAS_NEON
    float32x4_t acc = vaddq_f32(vmulq_n_f32(vld1q_f32(p1), b1), vmulq_n_f32(vld1q_f32(p0), b0));
    acc = vaddq_f32(acc, vmulq_n_f32(vld1q_f32(p2), b2));
    acc = vaddq_f32(acc, vmulq_n_f32(vld1q_f32(p3), b3));
    vst1q_f32(res, acc);
#else
    for (int i = 0; i < 4; ++i) {
        res[i] = ((b1 * p1[i] + b0 * p0[i]) + b2 * p2[i]) + b3 * p3[i];
    }
#endif

    memcpy((void*)(base + (uintptr_t)out_va), res, 16u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 40. sub_00A4A5D0 — BSCRC32 8-byte unrolled CRC32 over uint64_t (cdecl, ret)
 *   [esp+4]  = uint32_t* out_crc (also returned in eax)
 *   [esp+8]  = uint32_t lo
 *   [esp+12] = uint32_t hi
 *   Uses Skyrim's guest .rdata CRC32 lookup table at VA 0x0110D240.
 *   Universal ARMv8-A (no optional CRC32 ISA required; 8 L1 table lookups vs 281 lines of AOT shrd/flags). */
static inline void ov_leaf_sub_00A4A5D0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va = ov_rd32(base, esp0 + 4u);
    const uint32_t lo = ov_rd32(base, esp0 + 8u);
    const uint32_t hi = ov_rd32(base, esp0 + 12u);

    const uint32_t* const tbl = (const uint32_t*)(base + 0x0110D240u);
    uint32_t crc = tbl[lo & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (lo >> 8))  & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (lo >> 16)) & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (lo >> 24)) & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ hi)         & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (hi >> 8))  & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (hi >> 16)) & 0xFFu];
    crc = (crc >> 8) ^ tbl[(crc ^ (hi >> 24)) & 0xFFu];

    ov_wr32(base, out_va, crc);
    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 41. sub_00B19BE0 — BSPortalGraph visibility flag scatter restore (__thiscall, ret 8)
 *   ecx      = graph_obj*
 *   [esp+4]  = const uint32_t* saved_flags
 *   Restores [ecx+0x78] = saved[0], then n = min([ecx+8], [ecx+0x98]) flags at stride 0x70. */
static inline void ov_leaf_sub_00B19BE0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t obj_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t src_va = ov_rd32(base, esp0 + 4u);

    ov_wr32(base, obj_va + 0x78u, ov_rd32(base, src_va));
    const uint32_t a = ov_rd32(base, obj_va + 8u);
    const uint32_t b = ov_rd32(base, obj_va + 0x98u);
    const uint32_t n = (a < b) ? a : b;
    if (n != 0u) {
        const uint32_t* src = (const uint32_t*)(base + (uintptr_t)(src_va + 4u));
        uint8_t* dst = (uint8_t*)(base + (uintptr_t)(ov_rd32(base, obj_va) + 0x60u));
        for (uint32_t i = 0; i < n; ++i) {
            *(uint32_t*)(dst + (size_t)i * 0x70u) = src[i];
        }
    }
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* 42. sub_00B19BA0 — BSPortalGraph visibility flag gather save (__thiscall, ret 8)
 *   ecx      = graph_obj*
 *   [esp+4]  = uint32_t* out_flags
 *   Saves out[0] = [ecx+0x78], then gathers n = min([ecx+8], [ecx+0x98]) flags at stride 0x70. */
static inline void ov_leaf_sub_00B19BA0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t obj_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t dst_va = ov_rd32(base, esp0 + 4u);

    ov_wr32(base, dst_va, ov_rd32(base, obj_va + 0x78u));
    const uint32_t a = ov_rd32(base, obj_va + 8u);
    const uint32_t b = ov_rd32(base, obj_va + 0x98u);
    const uint32_t n = (a < b) ? a : b;
    if (n != 0u) {
        uint32_t* dst = (uint32_t*)(base + (uintptr_t)(dst_va + 4u));
        const uint8_t* src = (const uint8_t*)(base + (uintptr_t)(ov_rd32(base, obj_va) + 0x60u));
        for (uint32_t i = 0; i < n; ++i) {
            dst[i] = *(const uint32_t*)(src + (size_t)i * 0x70u);
        }
    }
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* 43. sub_006AE350 — Actor::GetProcessLevel / byte-flag getter (__thiscall, ret)
 *   ecx = Actor*; returns *(uint8_t*)(*(uint32_t*)(ecx+0x88) + 0x9B) or -1 if null. */
static inline void ov_leaf_sub_006AE350(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t p = ov_rd32(base, SKYRECOM_REG_ECX(ctx) + 0x88u);
    SKYRECOM_REG_EAX(ctx) = p ? (uint32_t)(*(const uint8_t*)(base + (uintptr_t)(p + 0x9Bu))) : 0xFFFFFFFFu;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 44. sub_00B2C970 — 3D cubic Horner trajectory / Bezier evaluator (__thiscall, ret 8)
 *   ecx     = const float c[16]
 *   [esp+4] = float t
 *   [esp+8] = float out[3]
 *   Replaces 105 lines of x87 fp_push/fp_pop stack emulation with exact rounded C FP math. */
static inline void ov_leaf_sub_00B2C970(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t obj_va = SKYRECOM_REG_ECX(ctx);
    float t;
    memcpy(&t, (const void*)(base + (uintptr_t)(esp0 + 4u)), 4u);
    const uint32_t out_va = ov_rd32(base, esp0 + 8u);

    float c[16];
    memcpy(c, (const void*)(base + (uintptr_t)obj_va), 64u);

    const double td = (double)t;
    float x = (float)((double)c[0] * td);
    float y = (float)((double)c[1] * td);
    float z = (float)((double)c[2] * td);

    x = (float)((double)c[3] + (double)x);
    y = (float)((double)c[4] + (double)y);
    z = (float)((double)c[5] + (double)z);

    x = (float)((double)x * td);
    y = (float)((double)y * td);
    z = (float)((double)z * td);

    x = (float)((double)c[6] + (double)x);
    y = (float)((double)c[7] + (double)y);
    z = (float)((double)c[8] + (double)z);

    x = (float)((double)x * td);
    y = (float)((double)y * td);
    z = (float)(td * (double)z);

    float cmp_val;
    memcpy(&cmp_val, (const void*)(base + 0x0107A304u), 4u);
    if (!(c[15] == cmp_val)) {
        z = (float)(((double)c[12] * (double)x + (double)c[13] * (double)y) * (double)c[14] * (double)c[15]);
    }

    float out[3];
    out[0] = (float)((double)c[9]  + (double)x);
    out[1] = (float)((double)c[10] + (double)y);
    out[2] = (float)((double)c[11] + (double)z);
    memcpy((void*)(base + (uintptr_t)out_va), out, 12u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* 45. sub_0045C640 — 64-bit bitflag test at [this+0x20..0x27] (__thiscall, ret 4)
 *   ecx     = obj*
 *   [esp+4] = uint32_t bit_index (MSVC __allshl uses low byte cl; cl >= 64 -> mask 0)
 *   Eliminates hot unlifted RECOMP_ICALL(0x00F54600) (__allshl) dispatch on Main (1.44%). */
static inline void ov_leaf_sub_0045C640(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t obj_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t bit = ov_rd32(base, esp0 + 4u) & 0xFFu;
    const uint64_t mask = (bit < 64u) ? (1ULL << bit) : 0ULL;
    const uint64_t val = ((uint64_t)ov_rd32(base, obj_va + 0x24u) << 32) | (uint64_t)ov_rd32(base, obj_va + 0x20u);
    SKYRECOM_REG_EAX(ctx) = ((val & mask) != 0ULL) ? 1u : 0u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 46. sub_0040A760 — BaseExtraList::HasType(uint32_t type) (__thiscall, ret 4)
 *   ecx     = BaseExtraList*
 *   [esp+4] = uint32_t type
 *   Pure leaf bitmask test preserving upper 24 bits of eax (matches xor al, al / setne al). */
static inline void ov_leaf_sub_0040A760(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t presence_va = ov_rd32(base, SKYRECOM_REG_ECX(ctx) + 4u);
    uint8_t res = 0u;
    if (presence_va != 0u) {
        const uint32_t type = ov_rd32(base, esp0 + 4u);
        const uint32_t byte_idx = type >> 3;
        if (byte_idx < 0x17u) {
            const uint8_t b = *(const uint8_t*)(base + (uintptr_t)(presence_va + byte_idx));
            res = (uint8_t)((b & (1u << (type & 7u))) != 0u);
        }
    }
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | (uint32_t)res;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 47. sub_0040A8A0 — BaseExtraList::GetByType(uint32_t type) (__thiscall, ret 4) [alias-hook]
 *   Wave 19 upgrade: handles BOTH TLS cache hits AND lock + linked-list miss walk natively with a
 *   2-slot lock-free PIC on node->vtable[4] (eliminates 0.60% Workers in sub_0040A8A0_orig!). */
static uint64_t s_40a8a0_s0 = 0u, s_40a8a0_s1 = 0u;

static inline void ov_body_sub_0040A8A0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t self_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t presence_va = ov_rd32(base, self_va + 4u);
    if (__builtin_expect(presence_va == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) = 0u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }
    const uint32_t type = ov_rd32(base, esp0 + 4u);
    const uint32_t byte_idx = type >> 3;
    if (__builtin_expect(byte_idx >= 0x17u, 0)) {
        SKYRECOM_REG_EAX(ctx) = 0u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }
    const uint8_t b = *(const uint8_t*)(base + (uintptr_t)(presence_va + byte_idx));
    if (__builtin_expect((b & (1u << (type & 7u))) == 0u, 1)) {
        SKYRECOM_REG_EAX(ctx) = 0u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }
    /* Fast TLS ExtraData cache lookup */
    const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
    const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
    if (__builtin_expect(tls_arr != 0u, 1)) {
        const uint32_t tls_block = ov_rd32(base, tls_arr + tls_idx * 4u);
        if (__builtin_expect(tls_block != 0u && ov_rd32(base, tls_block + 0x08u) == self_va, 0)) {
            if (__builtin_expect(ov_rd32(base, tls_block + 0x0Cu) != ov_rd32(base, 0x012E32BCu), 0)) {
                /* Rare generation rollover: let _orig call sub_0040A660 to clear TLS cache */
                OV_CALL_AOT(sub_0040A8A0_orig);
                return;
            }
            if (__builtin_expect(type <= 0xB3u, 1)) {
                const uint32_t cached = ov_rd32(base, tls_block + type * 4u + 0x10u);
                if (__builtin_expect(cached != 0u, 1)) {
                    SKYRECOM_REG_EAX(ctx) = cached;
                    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
                    return;
                }
            }
        }
    }
    /* Native miss path: acquire BSSpinLock(0x012E32D4), walk linked list with 2-slot PIC, cache & unlock */
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t call_esp = esp0 - 24u;
    ov_wr32(base, call_esp,      0xDEAD0000u);
    ov_wr32(base, call_esp + 4u, 0x010790E0u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = 0x012E32D4u;
    OV_CALL_AOT(sub_00401710);

    uint32_t found = 0u;
    uint32_t node = ov_rd32(base, self_va);
    while (node != 0u) {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, node) + 4u);
        recomp_func_t fn = ov_resolve_pic(&s_40a8a0_s0, &s_40a8a0_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp, 0xDEAD0000u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = node;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x0040A8A0u, 1, "sub_0040A8A0: GetType");
        }
        if (SKYRECOM_REG_EAX(ctx) == type) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, self_va);
            ov_wr32(base, call_esp + 8u, node);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            OV_CALL_AOT(sub_0040A6B0);
            found = node;
            break;
        }
        node = ov_rd32(base, node + 4u);
    }

    const uint32_t rc = ov_rd32(base, 0x012E32D8u) - 1u;
    ov_wr32(base, 0x012E32D8u, rc);
    if (rc == 0u) {
        uint32_t* lock_p = (uint32_t*)(base + 0x012E32D4u);
        uint32_t expected = __atomic_load_n(lock_p, __ATOMIC_RELAXED);
        __atomic_compare_exchange_n(lock_p, &expected, 0u, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = found;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 48. sub_00B334F0 — NavMesh triangle portal/edge test (__thiscall, ret 0x10) [alias-hook CTD shield]
 *   Guards against unloaded/NULL NavMesh triangle array ([navmesh+0x14] == 0) which otherwise
 *   crashes at NULL+0xC (seen with Skyrim Immersive Creatures / dynamic cell unload).
 *   Returns al=0, esp+=20 (identical to sub_00B334F0's own L_00B335B4 null-triangle return). */
static inline void ov_body_sub_00B334F0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t ref1_va = ov_rd32(base, esp0 + 4u);
    const uint32_t edge_va = ov_rd32(base, esp0 + 8u);
    const uint32_t ref2_va = ov_rd32(base, esp0 + 12u);
    if (__builtin_expect(ref1_va == 0u || edge_va == 0u || ref2_va == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
        return;
    }
    const uint32_t nav1_va = ov_rd32(base, ref1_va);
    const uint32_t nav2_va = ov_rd32(base, ref2_va);
    if (__builtin_expect(nav1_va == 0u || nav2_va == 0u ||
                         ov_rd32(base, nav1_va + 0x14u) == 0u ||
                         ov_rd32(base, nav2_va + 0x14u) == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 20u;
        return;
    }
    OV_CALL_AOT(sub_00B334F0_orig);
}

/* 49. sub_00B4A490 — BSNavmesh triangle Z-height barycentric query (__thiscall, ret 0xC) [alias-hook CTD shield]
 *   Guards against unloaded/NULL NavMesh triangles ([ecx+0x14]==0) or vertices ([ecx+0x8]==0)
 *   which otherwise dereference guest_va=0x00000000 (seen in skyrecom_session5.log with Immersive Creatures).
 *   Returns al=0, esp+=16 (identical to L_00B4A5EC failure exit). */
static inline void ov_body_sub_00B4A490(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t nav_va = SKYRECOM_REG_ECX(ctx);
    if (__builtin_expect(nav_va == 0u ||
                         ov_rd32(base, nav_va + 0x14u) == 0u ||
                         ov_rd32(base, nav_va + 0x08u) == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) &= 0xFFFFFF00u;
        SKYRECOM_REG_ESP(ctx) += 16u;
        return;
    }
    OV_CALL_AOT(sub_00B4A490_orig);
}

/* 50. sub_00B4A7E0 — BSNavmesh triangle edge intersection query (__thiscall, ret 0x1C) [alias-hook CTD shield]
 *   Sibling of sub_00B4A490 in recomp_0614.c: initializes out flags at [esp0+0x18] & [esp0+0x1C] to 0,
 *   then dereferences [ecx+0x14] (triangles) and [ecx+0x8] (vertices) without NULL checks.
 *   Returns eax=0xFFFFFFFF, esp+=32 when NavMesh arrays are unloaded. */
static inline void ov_body_sub_00B4A7E0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t nav_va = SKYRECOM_REG_ECX(ctx);
    if (__builtin_expect(nav_va == 0u ||
                         ov_rd32(base, nav_va + 0x14u) == 0u ||
                         ov_rd32(base, nav_va + 0x08u) == 0u, 0)) {
        const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
        const uint32_t out1_va = ov_rd32(base, esp0 + 0x18u);
        const uint32_t out2_va = ov_rd32(base, esp0 + 0x1Cu);
        if (out1_va) *(uint8_t*)(base + (uintptr_t)out1_va) = 0u;
        if (out2_va) *(uint8_t*)(base + (uintptr_t)out2_va) = 0u;
        SKYRECOM_REG_EAX(ctx) = 0xFFFFFFFFu;
        SKYRECOM_REG_ESP(ctx) = esp0 + 32u;
        return;
    }
    OV_CALL_AOT(sub_00B4A7E0_orig);
}

/* 51. sub_00B4A8E0 — BSNavmesh triangle edge classifier (__thiscall, ret 0x14) [alias-hook CTD shield]
 *   Sibling of sub_00B4A490 in recomp_0614.c: initializes [out]=0, [out+4]=0xFFFFFFFF (out=[esp0+4]),
 *   then dereferences [ecx+0x14] (triangles) and [ecx+0x8] (vertices) without NULL checks. */
static inline void ov_body_sub_00B4A8E0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t nav_va = SKYRECOM_REG_ECX(ctx);
    if (__builtin_expect(nav_va == 0u ||
                         ov_rd32(base, nav_va + 0x14u) == 0u ||
                         ov_rd32(base, nav_va + 0x08u) == 0u, 0)) {
        const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
        const uint32_t out_va = ov_rd32(base, esp0 + 4u);
        if (out_va) {
            ov_wr32(base, out_va, 0u);
            ov_wr32(base, out_va + 4u, 0xFFFFFFFFu);
        }
        SKYRECOM_REG_ESP(ctx) = esp0 + 24u;
        return;
    }
    OV_CALL_AOT(sub_00B4A8E0_orig);
}

/* 52. sub_00B07C80 — BSCullingProcess::Process(NiAVObject*) (__thiscall, ret 4)
 *   1.70%-1.84% of Primary Main across Helgen/Whiterun/Markarth.
 *   Eliminates unconditional 0x400-byte guest stack frame allocation on non-portal paths,
 *   tail-calls directly into native sub_00ACE100, and chains directly into sub_00B19BA0/EB0/BE0. */
static uint64_t s_b07c80_onvis_s0 = 0u, s_b07c80_onvis_s1 = 0u;
static uint64_t s_b07c80_tbv_s0   = 0u, s_b07c80_tbv_s1   = 0u;

static inline void ov_call_on_visible(SKYRECOM_CPU_CONTEXT* ctx, uintptr_t base,
                                      uint32_t esp_base, uint32_t obj_va, uint32_t proc_va) {
    const uint32_t vtbl_va = ov_rd32(base, obj_va);
    const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0xC4u);
    recomp_func_t fn = ov_resolve_pic(&s_b07c80_onvis_s0, &s_b07c80_onvis_s1, tgt_va);
    if (__builtin_expect(fn != NULL, 1)) {
        const uint32_t call_esp = esp_base - 16u;
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, proc_va);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = obj_va;
        SKYRECOM_REG_EDX(ctx) = vtbl_va;
        SKYRECOM_REG_EAX(ctx) = tgt_va;
        OV_CALL_AOT(fn);
    } else {
        skyrecom_fatal_unresolved_target(tgt_va, 0x00B07C80u, 1, "sub_00B07C80: unresolved OnVisible");
    }
}

static inline void ov_body_sub_00B07C80(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base    = OV_MEM_BASE;
    const uint32_t esp0     = SKYRECOM_REG_ESP(ctx);
    const uint32_t proc_va  = SKYRECOM_REG_ECX(ctx);
    const uint32_t obj_va   = ov_rd32(base, esp0 + 4u);

    uint32_t flags = ov_rd32(base, obj_va + 0x98u);
    if (ov_rd32(base, obj_va + 0x94u) == 0u && ((flags >> 11) & 1u) == 0u) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    const uint32_t mode = ov_rd32(base, proc_va + 0x134u);
    const uint8_t track_vis = *(const uint8_t*)(base + (uintptr_t)(proc_va + 0x10Du));
    if (mode == 2u) {
        if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, flags & 0xFBFFFFFFu);
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }
    if (mode == 1u) {
        const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
        ov_call_on_visible(ctx, base, esp0, obj_va, proc_va);
        SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
        if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) | 0x04000000u);
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    if (((flags >> 12) & 1u) != 0u && *(const uint8_t*)(base + (uintptr_t)(proc_va + 0x10Eu)) == 0u && mode != 4u) {
        if (((flags >> 20) & 1u) == 0u) {
            const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
            ov_call_on_visible(ctx, base, esp0, obj_va, proc_va);
            SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
            if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) | 0x04000000u);
        } else if (track_vis != 0u) {
            ov_wr32(base, obj_va + 0x98u, flags & 0xFBFFFFFFu);
        }
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    const uint32_t portal_va = ov_rd32(base, proc_va + 0x164u);
    if (portal_va != 0u && ov_rd32(base, portal_va + 0x9Cu) != 0u && mode != 3u) {
        if (((flags >> 11) & 1u) != 0u) {
            const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
            ov_call_on_visible(ctx, base, esp0, obj_va, proc_va);
            SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
            if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) | 0x04000000u);
            SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
            return;
        }
        const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
        const uint32_t buf_va = esp0 - 0x400u;
        const uint32_t call_esp = buf_va - 20u;
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, buf_va);
        ov_wr32(base, call_esp + 8u, 0x100u);
        SKYRECOM_REG_ECX(ctx) = portal_va;
        SKYRECOM_REG_ESP(ctx) = call_esp;
        ov_leaf_sub_00B19BA0((skyrecom_gpr8_t*)ctx);

        const uint32_t p2 = ov_rd32(base, proc_va + 0x164u);
        const uint32_t saved_planes = ov_rd32(base, proc_va + 0x8Cu);
        int visible = 1;
        if (*(const uint8_t*)(base + (uintptr_t)(p2 + 0xA4u)) == 0u) {
            const uint32_t vtbl_p = ov_rd32(base, proc_va);
            const uint32_t tbv_va = ov_rd32(base, vtbl_p + 0x60u);
            recomp_func_t fn_tbv = ov_resolve_pic(&s_b07c80_tbv_s0, &s_b07c80_tbv_s1, tbv_va);
            if (__builtin_expect(fn_tbv != NULL, 1)) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, obj_va + 0x88u);
                SKYRECOM_REG_ECX(ctx) = proc_va;
                SKYRECOM_REG_ESP(ctx) = call_esp;
                OV_CALL_AOT(fn_tbv);
                visible = (SKYRECOM_REG_EAX(ctx) & 0xFFu) != 0u;
            } else {
                skyrecom_fatal_unresolved_target(tbv_va, 0x00B07C80u, 1, "sub_00B07C80: unresolved TestBaseVisibility");
            }
        }
        if (visible) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, obj_va);
            SKYRECOM_REG_ECX(ctx) = ov_rd32(base, proc_va + 0x164u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            ov_body_sub_00B19EB0();
            visible = (SKYRECOM_REG_EAX(ctx) & 0xFFu) != 0u;
        }
        if (visible) {
            ov_call_on_visible(ctx, base, buf_va, obj_va, proc_va);
            if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) | 0x04000000u);
        } else if (track_vis != 0u) {
            ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) & 0xFBFFFFFFu);
        }

        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, buf_va);
        ov_wr32(base, call_esp + 8u, 0x100u);
        SKYRECOM_REG_ECX(ctx) = ov_rd32(base, proc_va + 0x164u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        ov_leaf_sub_00B19BE0((skyrecom_gpr8_t*)ctx);
        ov_wr32(base, proc_va + 0x8Cu, saved_planes);
        SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    if (((flags >> 11) & 1u) != 0u || ov_rd32(base, proc_va + 0x8Cu) == 0u) {
        const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
        ov_call_on_visible(ctx, base, esp0, obj_va, proc_va);
        SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
        if (track_vis != 0u) ov_wr32(base, obj_va + 0x98u, ov_rd32(base, obj_va + 0x98u) | 0x04000000u);
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    /* Fast path (majority of exterior/city objects): direct tail-call to native sub_00ACE100! */
    SKYRECOM_REG_ECX(ctx) = proc_va;
    SKYRECOM_REG_ESP(ctx) = esp0;
    ov_body_sub_00ACE100();
}

/* 53. sub_00CB0090 — BSBatchRenderer::RenderPassImmediately (__cdecl, ret)
 *   1.86%-2.44% of Primary Main across Helgen/Whiterun/Markarth.
 *   Direct native C + 2-slot PIC for material switch + zero-copy tail-call to sub_00CAFEE0/950/DF0. */
static uint64_t s_cb0090_mat_s0 = 0u, s_cb0090_mat_s1 = 0u;

static inline void ov_body_sub_00CB0090(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);

    /* Bump BSRenderPass finger-cache generation on render drain so stale nodes are never reused */
    t_cafd70_gen++;

    if (__builtin_expect(*(const uint8_t*)(base + 0x012D069Cu) == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
        return;
    }

    const uint32_t pass_va   = ov_rd32(base, esp0 + 4u);
    const uint32_t shader_va = ov_rd32(base, pass_va);
    const uint32_t prop_va   = ov_rd32(base, pass_va + 4u);
    const uint32_t geom_va   = ov_rd32(base, pass_va + 8u);
    const uint32_t mat_va    = prop_va ? ov_rd32(base, prop_va + 0x3Cu) : 0u;

    if (mat_va != ov_rd32(base, 0x01BA9348u)) {
        if (mat_va != 0u) {
            const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
            const uint32_t vtbl_va = ov_rd32(base, shader_va);
            const uint32_t tgt_va  = ov_rd32(base, vtbl_va + 0x54u);
            recomp_func_t fn = ov_resolve_pic(&s_cb0090_mat_s0, &s_cb0090_mat_s1, tgt_va);
            if (__builtin_expect(fn != NULL, 1)) {
                const uint32_t call_esp = esp0 - 16u;
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, mat_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = shader_va;
                SKYRECOM_REG_EAX(ctx) = vtbl_va;
                SKYRECOM_REG_EDX(ctx) = tgt_va;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(tgt_va, 0x00CB0090u, 1, "sub_00CB0090: unresolved material setup");
            }
            SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
            SKYRECOM_REG_ESP(ctx) = esp0;
        }
        ov_wr32(base, 0x01BA9348u, mat_va);
    }

    *(uint8_t*)(base + (uintptr_t)(geom_va + 0xA4u)) = *(const uint8_t*)(base + (uintptr_t)(pass_va + 0x12u));

    if (ov_rd32(base, geom_va + 0xB4u) != 0u) {
        OV_CALL_AOT(sub_00CAFEE0);
    } else if ((*(const uint8_t*)(base + (uintptr_t)(geom_va + 0xA5u)) & 8u) != 0u) {
        OV_CALL_AOT(sub_00CAF950);
    } else {
        OV_CALL_AOT(sub_00CAFDF0);
    }
}

/* ============================================================================
 * Wave 10 (Universal ARM64 CPU & Thermal Liberation — All-Map + NPC Crowds)
 *   54. sub_00CE0110 — NiDX9DataStream vertex buffer packer (NPC crowd killer #1)
 *   55. sub_00CDA260 — NiSkinInstance::CalculateBoneMatrices (NPC crowd killer #2)
 *   56. sub_00AAD9A0 — NiNode::UpdateDownwardPass (Cross-scene Worker hotspot)
 * ============================================================================ */

/* 54. sub_00CE0110 — NiDX9DataStream vertex attribute packer [__cdecl, ret]
 *   Eliminates 20,000+ per-vertex RECOMP_CALL(sub_00F52E30/sub_00F52240) per NPC mesh!
 *   [esp+4] = desc_va:
 *     +0x08 (u16) count
 *     +0x0C (u32) remap_va (optional u16[count] index remap table)
 *     +0x14 (u32) src_va   (0 => zero-fill dst)
 *     +0x18 (u32) copy_size
 *     +0x1C (u32) src_stride
 *     +0x20 (u32) out_size (accumulated into return value eax = count * out_size)
 *     +0x24 (u32) dst_stride
 *     +0x2C (u32) dst_va
 *   Returns eax = count * out_size. */
static inline void ov_leaf_sub_00CE0110(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t desc_va = ov_rd32(base, esp0 + 4u);

    uint16_t count16;
    memcpy(&count16, (const void*)(base + (uintptr_t)(desc_va + 0x08u)), 2u);
    const uint32_t count = (uint32_t)count16;
    if (__builtin_expect(count == 0u, 0)) {
        SKYRECOM_REG_EAX(ctx) = 0u;
        SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
        return;
    }

    const uint32_t remap_va   = ov_rd32(base, desc_va + 0x0Cu);
    const uint32_t src_va     = ov_rd32(base, desc_va + 0x14u);
    const uint32_t copy_size  = ov_rd32(base, desc_va + 0x18u);
    const uint32_t src_stride = ov_rd32(base, desc_va + 0x1Cu);
    const uint32_t out_size   = ov_rd32(base, desc_va + 0x20u);
    const uint32_t dst_stride = ov_rd32(base, desc_va + 0x24u);
    const uint32_t dst_va     = ov_rd32(base, desc_va + 0x2Cu);

    uint8_t* dst = (uint8_t*)(base + (uintptr_t)dst_va);

    if (__builtin_expect(src_va == 0u, 0)) {
        /* Path A: NULL source -> zero-fill out_size bytes per vertex */
        if (out_size == dst_stride) {
            memset(dst, 0, (size_t)count * (size_t)out_size);
        } else {
            for (uint32_t i = 0u; i < count; ++i) {
                memset(dst, 0, (size_t)out_size);
                dst += dst_stride;
            }
        }
    } else if (remap_va != 0u) {
        /* Path B: Indexed remap gather (very common on skinned NPC partitions!) */
        const uint8_t*  src   = (const uint8_t*)(base + (uintptr_t)src_va);
        const uint16_t* remap = (const uint16_t*)(base + (uintptr_t)remap_va);
        if (copy_size == 12u) {
            for (uint32_t i = 0u; i < count; ++i) {
                const uint8_t* s = src + (size_t)remap[i] * (size_t)src_stride;
                uint64_t v0; uint32_t v1;
                memcpy(&v0, s, 8u); memcpy(&v1, s + 8u, 4u);
                memcpy(dst, &v0, 8u); memcpy(dst + 8u, &v1, 4u);
                dst += dst_stride;
            }
        } else if (copy_size == 8u) {
            for (uint32_t i = 0u; i < count; ++i) {
                const uint8_t* s = src + (size_t)remap[i] * (size_t)src_stride;
                uint64_t v0;
                memcpy(&v0, s, 8u); memcpy(dst, &v0, 8u);
                dst += dst_stride;
            }
        } else if (copy_size == 16u) {
            for (uint32_t i = 0u; i < count; ++i) {
                const uint8_t* s = src + (size_t)remap[i] * (size_t)src_stride;
                memcpy(dst, s, 16u);
                dst += dst_stride;
            }
        } else if (copy_size == 4u) {
            for (uint32_t i = 0u; i < count; ++i) {
                const uint8_t* s = src + (size_t)remap[i] * (size_t)src_stride;
                uint32_t v0;
                memcpy(&v0, s, 4u); memcpy(dst, &v0, 4u);
                dst += dst_stride;
            }
        } else {
            for (uint32_t i = 0u; i < count; ++i) {
                const uint8_t* s = src + (size_t)remap[i] * (size_t)src_stride;
                memcpy(dst, s, (size_t)copy_size);
                dst += dst_stride;
            }
        }
    } else {
        /* Path C: Linear strided copy */
        const uint8_t* src = (const uint8_t*)(base + (uintptr_t)src_va);
        if (copy_size == src_stride && copy_size == dst_stride) {
            memcpy(dst, src, (size_t)count * (size_t)copy_size);
        } else if (copy_size == 12u) {
            for (uint32_t i = 0u; i < count; ++i) {
                uint64_t v0; uint32_t v1;
                memcpy(&v0, src, 8u); memcpy(&v1, src + 8u, 4u);
                memcpy(dst, &v0, 8u); memcpy(dst + 8u, &v1, 4u);
                src += src_stride; dst += dst_stride;
            }
        } else if (copy_size == 8u) {
            for (uint32_t i = 0u; i < count; ++i) {
                uint64_t v0;
                memcpy(&v0, src, 8u); memcpy(dst, &v0, 8u);
                src += src_stride; dst += dst_stride;
            }
        } else if (copy_size == 16u) {
            for (uint32_t i = 0u; i < count; ++i) {
                memcpy(dst, src, 16u);
                src += src_stride; dst += dst_stride;
            }
        } else if (copy_size == 4u) {
            for (uint32_t i = 0u; i < count; ++i) {
                uint32_t v0;
                memcpy(&v0, src, 4u); memcpy(dst, &v0, 4u);
                src += src_stride; dst += dst_stride;
            }
        } else {
            for (uint32_t i = 0u; i < count; ++i) {
                memcpy(dst, src, (size_t)copy_size);
                src += src_stride; dst += dst_stride;
            }
        }
    }

    SKYRECOM_REG_EAX(ctx) = count * out_size;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* Inline NEON helpers for NiTransform (13 floats: [0..8]=3x3 row-major rot, [9..11]=pos, [12]=scale) */
static inline void ov_nitransform_mul(float out[13], const float a[13], const float b[13]) {
    const float as = a[12], bs = b[12];
#if SKYRECOM_HAS_NEON
    float32x4_t b0 = { b[0], b[1], b[2], 0.0f };
    float32x4_t b1 = { b[3], b[4], b[5], 0.0f };
    float32x4_t b2 = { b[6], b[7], b[8], 0.0f };

    float32x4_t r0 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[0]), b1, a[1]), b2, a[2]);
    float32x4_t r1 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[3]), b1, a[4]), b2, a[5]);
    float32x4_t r2 = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(b0, a[6]), b1, a[7]), b2, a[8]);

    float32x4_t c0 = { a[0], a[3], a[6], 0.0f };
    float32x4_t c1 = { a[1], a[4], a[7], 0.0f };
    float32x4_t c2 = { a[2], a[5], a[8], 0.0f };
    float32x4_t at = { a[9], a[10], a[11], 0.0f };
    float32x4_t rt = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(c0, b[9]), c1, b[10]), c2, b[11]);
    float32x4_t ot = vmlaq_n_f32(at, rt, as);

    out[0] = vgetq_lane_f32(r0, 0); out[1] = vgetq_lane_f32(r0, 1); out[2] = vgetq_lane_f32(r0, 2);
    out[3] = vgetq_lane_f32(r1, 0); out[4] = vgetq_lane_f32(r1, 1); out[5] = vgetq_lane_f32(r1, 2);
    out[6] = vgetq_lane_f32(r2, 0); out[7] = vgetq_lane_f32(r2, 1); out[8] = vgetq_lane_f32(r2, 2);
    out[9]  = vgetq_lane_f32(ot, 0);
    out[10] = vgetq_lane_f32(ot, 1);
    out[11] = vgetq_lane_f32(ot, 2);
    out[12] = as * bs;
#else
    float tmp[13];
    for (int r = 0; r < 3; ++r) {
        const float a0 = a[r * 3 + 0], a1 = a[r * 3 + 1], a2 = a[r * 3 + 2];
        tmp[r * 3 + 0] = a0 * b[0] + a1 * b[3] + a2 * b[6];
        tmp[r * 3 + 1] = a0 * b[1] + a1 * b[4] + a2 * b[7];
        tmp[r * 3 + 2] = a0 * b[2] + a1 * b[5] + a2 * b[8];
    }
    const float rx = a[0] * b[9] + a[1] * b[10] + a[2] * b[11];
    const float ry = a[3] * b[9] + a[4] * b[10] + a[5] * b[11];
    const float rz = a[6] * b[9] + a[7] * b[10] + a[8] * b[11];
    tmp[9]  = a[9]  + as * rx;
    tmp[10] = a[10] + as * ry;
    tmp[11] = a[11] + as * rz;
    tmp[12] = as * bs;
    memcpy(out, tmp, sizeof(tmp));
#endif
}

static inline void ov_nitransform_invert(float out[13], const float in[13]) {
    /* Transpose 3x3 rotation, invert scale, compute t' = (R^T * (-t)) * inv_scale */
    out[0] = in[0]; out[1] = in[3]; out[2] = in[6];
    out[3] = in[1]; out[4] = in[4]; out[5] = in[7];
    out[6] = in[2]; out[7] = in[5]; out[8] = in[8];
    const float inv_s = 1.0f / in[12];
    const float nx = -in[9], ny = -in[10], nz = -in[11];
    out[9]  = (out[0] * nx + out[1] * ny + out[2] * nz) * inv_s;
    out[10] = (out[3] * nx + out[4] * ny + out[5] * nz) * inv_s;
    out[11] = (out[6] * nx + out[7] * ny + out[8] * nz) * inv_s;
    out[12] = inv_s;
}

/* 55. sub_00CDA260 — NiSkinInstance::CalculateBoneMatrices [__thiscall, ret 0x14]
 *   2.06% Main in Helgen NPC crowds + active on every skinned NPC/creature across Skyrim!
 *   Eliminates 2x RECOMP_CALL(sub_004EC9C0) + rep movsd + 35 x87 FPU ops per bone.
 *   Cold fallback to sub_00CDA260_orig when rowsPerBone != 3 or buffer needs realloc (need > cap). */
static inline void ov_body_sub_00CDA260(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base    = OV_MEM_BASE;
    const uint32_t esp0     = SKYRECOM_REG_ESP(ctx);
    const uint32_t self_va  = SKYRECOM_REG_ECX(ctx);
    const uint32_t skin_va  = ov_rd32(base, esp0 + 0x04u);
    const uint32_t rxf_va   = ov_rd32(base, esp0 + 0x08u);
    const uint32_t rows     = ov_rd32(base, esp0 + 0x10u);
    const uint8_t  skip_mul = *(const uint8_t*)(base + (uintptr_t)(esp0 + 0x14u));

    /* Fast frame-cache hit (sub_00CEB260 is literally MEM32(MEM32(self+0x658) + 0x3C)) */
    const uint32_t mgr_va   = ov_rd32(base, self_va + 0x658u);
    const uint32_t frame_id = ov_rd32(base, mgr_va + 0x3Cu);
    if (ov_rd32(base, skin_va + 0x1Cu) == frame_id && ov_rd32(base, skin_va + 0x24u) == rows) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 24u;
        return;
    }

    const uint32_t sdata_va = ov_rd32(base, skin_va + 0x08u);
    const uint32_t nbones   = ov_rd32(base, sdata_va + 0x44u);
    const uint32_t cap      = ov_rd32(base, skin_va + 0x28u);
    const uint32_t need     = (nbones * rows) << 4;

    /* Cold path: 4-row bone matrices or matrix buffer growth -> exact original code */
    if (__builtin_expect(rows != 3u || need > cap, 0)) {
        OV_CALL_AOT(sub_00CDA260_orig);
        return;
    }

    ov_wr32(base, skin_va + 0x1Cu, frame_id);
    ov_wr32(base, skin_va + 0x20u, nbones);
    ov_wr32(base, skin_va + 0x24u, 3u);
    if (__builtin_expect(nbones == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 24u;
        return;
    }

    /* Compute T_base = (*rxf_va) * (skinData.rootParentToSkin * Invert(rootParent->world)) */
    float t_base[13];
    if (skip_mul == 0u) {
        const uint32_t root_parent_va = ov_rd32(base, skin_va + 0x10u);
        float inv_root[13], t_tmp[13];
        ov_nitransform_invert(inv_root, (const float*)(base + (uintptr_t)(root_parent_va + 0x54u)));
        ov_nitransform_mul(t_tmp, (const float*)(base + (uintptr_t)(sdata_va + 0x0Cu)), inv_root);
        ov_nitransform_mul(t_base, (const float*)(base + (uintptr_t)rxf_va), t_tmp);
    }

    const uint32_t* bone_xfs  = (const uint32_t*)(base + (uintptr_t)ov_rd32(base, skin_va + 0x18u));
    const uint8_t*  bone_data = (const uint8_t*)(base + (uintptr_t)ov_rd32(base, sdata_va + 0x40u));
    float*          dst       = (float*)(base + (uintptr_t)ov_rd32(base, skin_va + 0x2Cu));

    const float cam_x = *(const float*)(base + 0x01B913FCu);
    const float cam_y = *(const float*)(base + 0x01B91400u);
    const float cam_z = *(const float*)(base + 0x01B91404u);

    for (uint32_t i = 0u; i < nbones; ++i) {
        const uint32_t bxf_va = bone_xfs[i];
        if (__builtin_expect(bxf_va != 0u, 1)) {
            float m[13];
            ov_nitransform_mul(m, (const float*)(base + (uintptr_t)bxf_va), (const float*)bone_data);
            if (skip_mul == 0u) {
                ov_nitransform_mul(m, t_base, m);
            }
            const float s = m[12];
#if SKYRECOM_HAS_NEON
            float32x4_t row0 = { m[0], m[1], m[2], 0.0f };
            float32x4_t row1 = { m[3], m[4], m[5], 0.0f };
            float32x4_t row2 = { m[6], m[7], m[8], 0.0f };
            row0 = vmulq_n_f32(row0, s);
            row1 = vmulq_n_f32(row1, s);
            row2 = vmulq_n_f32(row2, s);
            row0 = vsetq_lane_f32(m[9]  - cam_x, row0, 3);
            row1 = vsetq_lane_f32(m[10] - cam_y, row1, 3);
            row2 = vsetq_lane_f32(m[11] - cam_z, row2, 3);
            vst1q_f32(dst + 0, row0);
            vst1q_f32(dst + 4, row1);
            vst1q_f32(dst + 8, row2);
#else
            dst[0]  = m[0] * s; dst[1]  = m[1] * s; dst[2]  = m[2] * s; dst[3]  = m[9]  - cam_x;
            dst[4]  = m[3] * s; dst[5]  = m[4] * s; dst[6]  = m[5] * s; dst[7]  = m[10] - cam_y;
            dst[8]  = m[6] * s; dst[9]  = m[7] * s; dst[10] = m[8] * s; dst[11] = m[11] - cam_z;
#endif
        }
        bone_data += 0x4Cu;
        dst       += 12;
    }

    SKYRECOM_REG_ESP(ctx) = esp0 + 24u;
}

/* 56. sub_00AAD9A0 — NiNode::UpdateDownwardPass(NiUpdateData& ctx, uint32_t flags) [__thiscall, ret 8]
 *   1.49% Helgen / 1.71% Whiterun / 1.32% Markarth in Workers + cuts skyrecom_resolve_fast (1.00%)!
 *   Direct native C recursion when child->vtable[+0xA4] == 0x00AAD9A0, 2-slot PIC for UpdateWorldData
 *   (+0xB4) / controllers (+0x8C) / non-NiNode children, and inlined NiBound::Merge! */
static uint64_t s_aad9a0_ctrl_s0  = 0u, s_aad9a0_ctrl_s1  = 0u;
static uint64_t s_aad9a0_uwd_s0   = 0u, s_aad9a0_uwd_s1   = 0u;
static uint64_t s_aad9a0_child_s0 = 0u, s_aad9a0_child_s1 = 0u;

static void ov_aad9a0_impl(SKYRECOM_CPU_CONTEXT* ctx, uintptr_t base, uint32_t guest_esp,
                           uint32_t self_va, uint32_t upd_va, uint32_t upd_flags) {
    /* 1. Optional controller list update if (upd->flags & 1) */
    if ((*(const uint8_t*)(base + (uintptr_t)(upd_va + 4u)) & 1u) != 0u) {
        uint32_t ctrl_va = ov_rd32(base, self_va + 0x0Cu);
        while (ctrl_va != 0u) {
            const uint32_t cvtbl = ov_rd32(base, ctrl_va);
            const uint32_t cfn   = ov_rd32(base, cvtbl + 0x8Cu);
            recomp_func_t fn = ov_resolve_pic(&s_aad9a0_ctrl_s0, &s_aad9a0_ctrl_s1, cfn);
            if (__builtin_expect(fn != NULL, 1)) {
                const uint32_t call_esp = guest_esp - 24u;
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, upd_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = ctrl_va;
                SKYRECOM_REG_EAX(ctx) = cvtbl;
                SKYRECOM_REG_EDX(ctx) = cfn;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(cfn, 0x00AAD9A0u, 1, "sub_00AAD9A0: unresolved controller update");
            }
            ctrl_va = ov_rd32(base, ctrl_va + 0x30u);
        }
    }

    /* 2. self->UpdateWorldData(upd_va) via vtable[+0xB4]
     * Wave 15 fast-path: inline standard NiAVObject::UpdateWorldData (0x00AB53E0) when
     * m_collisionObject (+0x1C) == NULL (~95% of all scene & NPC skeleton nodes -> zero OV_CALL_AOT!). */
    {
        const uint32_t vtbl_va = ov_rd32(base, self_va);
        const uint32_t uwd_va  = ov_rd32(base, vtbl_va + 0xB4u);
        if (__builtin_expect(uwd_va == 0x00AB53E0u && ov_rd32(base, self_va + 0x1Cu) == 0u, 1)) {
            ov_ab5370_inline(base, self_va);
        } else {
            recomp_func_t fn = ov_resolve_pic(&s_aad9a0_uwd_s0, &s_aad9a0_uwd_s1, uwd_va);
            if (__builtin_expect(fn != NULL, 1)) {
                const uint32_t call_esp = guest_esp - 24u;
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, upd_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = self_va;
                SKYRECOM_REG_EAX(ctx) = vtbl_va;
                SKYRECOM_REG_EDX(ctx) = uwd_va;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(uwd_va, 0x00AAD9A0u, 1, "sub_00AAD9A0: unresolved UpdateWorldData");
            }
        }
    }

    /* 3. Propagate hidden/culled bit 0 into upd_flags */
    uint32_t node_flags = ov_rd32(base, self_va + 0x98u);
    if ((node_flags & 1u) != 0u) {
        upd_flags |= 1u;
    }

    uint16_t num_children16;
    memcpy(&num_children16, (const void*)(base + (uintptr_t)(self_va + 0xB2u)), 2u);
    const uint32_t num_children = (uint32_t)num_children16;
    if (num_children == 0u) {
        if (((node_flags >> 13) & 1u) == 0u) {
            ov_wr32(base, self_va + 0x94u, 0u);
        }
        return;
    }

    uint32_t i = 0u;
    /* Phase 1: if not fixed-bound (bit 13 == 0), reset radius=0 and find first child with radius!=0 */
    if (((node_flags >> 13) & 1u) == 0u) {
        ov_wr32(base, self_va + 0x94u, 0u);
        while (i < num_children) {
            const uint32_t arr_va   = ov_rd32(base, self_va + 0xACu);
            const uint32_t child_va = ov_rd32(base, arr_va + i * 4u);
            if (child_va != 0u) {
                const uint32_t cvtbl = ov_rd32(base, child_va);
                const uint32_t cfn   = ov_rd32(base, cvtbl + 0xA4u);
                if (cfn == 0x00AAD9A0u) {
                    ov_aad9a0_impl(ctx, base, guest_esp - 24u, child_va, upd_va, upd_flags);
                } else {
                    recomp_func_t fn = ov_resolve_pic(&s_aad9a0_child_s0, &s_aad9a0_child_s1, cfn);
                    if (__builtin_expect(fn != NULL, 1)) {
                        const uint32_t call_esp = guest_esp - 24u;
                        ov_wr32(base, call_esp,      0xDEAD0000u);
                        ov_wr32(base, call_esp + 4u, upd_va);
                        ov_wr32(base, call_esp + 8u, upd_flags);
                        SKYRECOM_REG_ESP(ctx) = call_esp;
                        SKYRECOM_REG_ECX(ctx) = child_va;
                        SKYRECOM_REG_EAX(ctx) = cvtbl;
                        SKYRECOM_REG_EDX(ctx) = cfn;
                        OV_CALL_AOT(fn);
                    } else {
                        skyrecom_fatal_unresolved_target(cfn, 0x00AAD9A0u, 1, "sub_00AAD9A0: unresolved child UpdateDownwardPass");
                    }
                }
                if (ov_rd32(base, child_va + 0x94u) != 0u) {
                    memcpy((void*)(base + (uintptr_t)(self_va + 0x88u)),
                           (const void*)(base + (uintptr_t)(child_va + 0x88u)), 16u);
                    i++;
                    break;
                }
            }
            i++;
        }
    }

    /* Phase 2: update remaining children and merge bounds inline */
    while (i < num_children) {
        const uint32_t arr_va   = ov_rd32(base, self_va + 0xACu);
        const uint32_t child_va = ov_rd32(base, arr_va + i * 4u);
        if (child_va != 0u) {
            const uint32_t cvtbl = ov_rd32(base, child_va);
            const uint32_t cfn   = ov_rd32(base, cvtbl + 0xA4u);
            if (cfn == 0x00AAD9A0u) {
                ov_aad9a0_impl(ctx, base, guest_esp - 24u, child_va, upd_va, upd_flags);
            } else {
                recomp_func_t fn = ov_resolve_pic(&s_aad9a0_child_s0, &s_aad9a0_child_s1, cfn);
                if (__builtin_expect(fn != NULL, 1)) {
                    const uint32_t call_esp = guest_esp - 24u;
                    ov_wr32(base, call_esp,      0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u, upd_va);
                    ov_wr32(base, call_esp + 8u, upd_flags);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = child_va;
                    SKYRECOM_REG_EAX(ctx) = cvtbl;
                    SKYRECOM_REG_EDX(ctx) = cfn;
                    OV_CALL_AOT(fn);
                } else {
                    skyrecom_fatal_unresolved_target(cfn, 0x00AAD9A0u, 1, "sub_00AAD9A0: unresolved child UpdateDownwardPass");
                }
            }
            if (((ov_rd32(base, self_va + 0x98u) >> 13) & 1u) == 0u &&
                ov_rd32(base, child_va + 0x94u) != 0u) {
                ov_nibound_merge_inline((float*)(base + (uintptr_t)(self_va + 0x88u)),
                                        (const float*)(base + (uintptr_t)(child_va + 0x88u)));
            }
        }
        i++;
    }
}

static inline void ov_body_sub_00AAD9A0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base      = OV_MEM_BASE;
    const uint32_t  esp0      = SKYRECOM_REG_ESP(ctx);
    const uint32_t  self_va   = SKYRECOM_REG_ECX(ctx);
    const uint32_t  upd_va    = ov_rd32(base, esp0 + 4u);
    const uint32_t  upd_flags = ov_rd32(base, esp0 + 8u);
    const uint32_t  s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;

    ov_aad9a0_impl(ctx, base, esp0, self_va, upd_va, upd_flags);

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* ============================================================================
 * Wave 11 (NPC Animation + Renderer Texture Bind + Handle Lookup Native Overrides)
 *   57. sub_00E08F50 — hkaSplineCompressedAnimation::unpackQuaternion40 (1.89% Helgen Workers)
 *   58. sub_00C95600 — BSGraphics::Renderer::SetTexture (1.21% Helgen, 1.15% Markarth Main)
 *   59. sub_004951F0 — NiPointer<TESObjectREFR>::LookupByHandle (1.10% Helgen, 0.84% Whiterun Workers)
 * ============================================================================ */

/* 57. sub_00E08F50 — hkaSplineCompressedAnimation::unpackQuaternion40 [__cdecl, ret]
 *   [esp+4] = src_va (5 packed bytes: 3x12-bit signed + 2-bit shift + 1-bit sign)
 *   [esp+8] = out_va (float[4] hkQuaternion)
 *   Replaces 206 lines of x86 byte-shifts + 15 x87 FPU ops + RECOMP_CALL(sub_00F52D70)
 *   with ~18 native ARM64 hardware instructions! */
static inline void ov_leaf_sub_00E08F50(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t  esp0 = SKYRECOM_REG_ESP(ctx);

    if (__builtin_expect((*(const uint8_t*)(base + 0x01BBC97Cu) & 1u) == 0u, 0)) {
        ov_wr32(base, 0x01BBC97Cu, ov_rd32(base, 0x01BBC97Cu) | 1u);
        double c0, c1;
        memcpy(&c0, (const void*)(base + 0x01091568u), 8u);
        memcpy(&c1, (const void*)(base + 0x01183590u), 8u);
        float inv = (float)(1.0 / ((double)(float)sqrt(c0) * c1));
        memcpy((void*)(base + 0x01BBC978u), &inv, 4u);
    }

    const uint32_t src_va = ov_rd32(base, esp0 + 4u);
    const uint32_t out_va = ov_rd32(base, esp0 + 8u);
    const uint8_t* b      = (const uint8_t*)(base + (uintptr_t)src_va);
    float*         out    = (float*)(base + (uintptr_t)out_va);

    const uint32_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4];
    const int32_t x0 = (int32_t)(int16_t)((b0 | ((b1 & 0x0Fu) << 8)) & 0xFFFFu) - 0x7FF;
    const int32_t x1 = (int32_t)(int16_t)(((b1 >> 4) | (b2 << 4)) & 0xFFFFu) - 0x7FF;
    const int32_t x2 = (int32_t)(int16_t)((b3 | ((b4 & 0x0Fu) << 8)) & 0xFFFFu) - 0x7FF;
    const uint32_t shift = (b4 >> 4) & 3u;

    float scale;
    memcpy(&scale, (const void*)(base + 0x01BBC978u), 4u);

    float q[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    uint32_t idx = (shift == 0u) ? 1u : 0u;
    q[idx] = (float)x0 * scale;
    idx++; if (idx == shift) idx++;
    q[idx] = (float)x1 * scale;
    idx++; if (idx == shift) idx++;
    q[idx] = (float)x2 * scale;

    const double rem_d = 1.0
        - (double)q[0] * (double)q[0]
        - (double)q[1] * (double)q[1]
        - (double)q[2] * (double)q[2]
        - (double)q[3] * (double)q[3];
    const float rem = (float)rem_d;
    float w = (rem > 0.0f) ? sqrtf(rem) : 0.0f;
    if ((b4 & 0x40u) != 0u) w = -w;
    q[shift] = w;

    memcpy(out, q, 16u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 58. sub_00C95600 — BSGraphics::Renderer::SetTexture(stage, texObj, filterMode) [__cdecl, ret]
 *   1.21% Helgen / 1.15% Markarth Main. Uses 2-slot PICs for GetD3DTexture, SetTexture & SetSamplerState. */
static uint64_t s_c95600_get_s0 = 0u, s_c95600_get_s1 = 0u;
static uint64_t s_c95600_tex_s0 = 0u, s_c95600_tex_s1 = 0u;
static uint64_t s_c95600_smp_s0 = 0u, s_c95600_smp_s1 = 0u;

static inline void ov_body_sub_00C95600(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t  esp0 = SKYRECOM_REG_ESP(ctx);

    const uint32_t tex_obj = ov_rd32(base, esp0 + 8u);
    if (__builtin_expect(tex_obj == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
        return;
    }
    const uint32_t tex_data = ov_rd32(base, tex_obj + 0x14u);
    if (__builtin_expect(tex_data == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
        return;
    }

    const uint32_t stage      = ov_rd32(base, esp0 + 4u);
    const uint32_t filter_req = ov_rd32(base, esp0 + 12u);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t call_esp   = esp0 - 24u;

    /* 1. d3dTex = tex_data->vtable[+0x94]() */
    const uint32_t td_vtbl = ov_rd32(base, tex_data);
    const uint32_t get_va  = ov_rd32(base, td_vtbl + 0x94u);
    recomp_func_t fn_get   = ov_resolve_pic(&s_c95600_get_s0, &s_c95600_get_s1, get_va);
    if (__builtin_expect(fn_get == NULL, 0)) {
        skyrecom_fatal_unresolved_target(get_va, 0x00C95600u, 1, "sub_00C95600: unresolved GetD3DTexture");
    }
    ov_wr32(base, call_esp, 0xDEAD0000u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = tex_data;
    SKYRECOM_REG_EDX(ctx) = td_vtbl;
    SKYRECOM_REG_EAX(ctx) = get_va;
    OV_CALL_AOT(fn_get);
    const uint32_t d3d_tex = SKYRECOM_REG_EAX(ctx);

    /* 2. g_D3DDevice->SetTexture(stage, d3d_tex) [vtable + 0x104, stdcall] */
    const uint32_t dev_va   = ov_rd32(base, 0x01BB0928u);
    const uint32_t dev_vtbl = ov_rd32(base, dev_va);
    const uint32_t set_tex  = ov_rd32(base, dev_vtbl + 0x104u);
    recomp_func_t fn_tex    = ov_resolve_pic(&s_c95600_tex_s0, &s_c95600_tex_s1, set_tex);
    if (__builtin_expect(fn_tex == NULL, 0)) {
        skyrecom_fatal_unresolved_target(set_tex, 0x00C95600u, 1, "sub_00C95600: unresolved SetTexture");
    }
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  dev_va);
    ov_wr32(base, call_esp + 8u,  stage);
    ov_wr32(base, call_esp + 12u, d3d_tex);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = dev_va;
    SKYRECOM_REG_EDX(ctx) = set_tex;
    OV_CALL_AOT(fn_tex);

    /* 3. g_D3DDevice->SetSamplerState(stage, 10, min(filter_req, g_maxAniso)) [vtable + 0x114] */
    const uint32_t max_flt = ov_rd32(base, 0x01BA77A0u);
    const uint32_t mode    = (filter_req < max_flt) ? filter_req : max_flt;
    const uint32_t dev2    = ov_rd32(base, 0x01BB0928u);
    const uint32_t dvtbl2  = ov_rd32(base, dev2);
    const uint32_t set_smp = ov_rd32(base, dvtbl2 + 0x114u);
    recomp_func_t fn_smp   = ov_resolve_pic(&s_c95600_smp_s0, &s_c95600_smp_s1, set_smp);
    if (__builtin_expect(fn_smp == NULL, 0)) {
        skyrecom_fatal_unresolved_target(set_smp, 0x00C95600u, 1, "sub_00C95600: unresolved SetSamplerState");
    }
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  dev2);
    ov_wr32(base, call_esp + 8u,  stage);
    ov_wr32(base, call_esp + 12u, 10u);
    ov_wr32(base, call_esp + 16u, mode);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = dev2;
    SKYRECOM_REG_EAX(ctx) = set_smp;
    OV_CALL_AOT(fn_smp);

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 59. sub_004951F0 — NiPointer<TESObjectREFR>::LookupByHandle(handlePtr, outPtr) [__cdecl, ret]
 *   1.10% Helgen / 0.84% Whiterun Workers. Direct native handle-table lookup + inline release. */
static uint64_t s_4951f0_dtor_s0 = 0u, s_4951f0_dtor_s1 = 0u;

static inline void ov_body_sub_004951F0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t  esp0 = SKYRECOM_REG_ESP(ctx);

    const uint32_t handle_ptr = ov_rd32(base, esp0 + 4u);
    const uint32_t out_ptr    = ov_rd32(base, esp0 + 8u);
    const uint32_t handle     = ov_rd32(base, handle_ptr);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;

    int valid = 0;
    if (__builtin_expect(handle != 0u, 1)) {
        const uint32_t gen = handle & 0x03F00000u;
        const uint32_t idx = handle & 0x000FFFFFu;
        const uint32_t entry_ptr = ov_rd32(base, idx * 8u + 0x0131063Cu);
        const uint32_t obj_va    = entry_ptr ? (entry_ptr - 0x14u) : 0u;

        /* Assign smart pointer via sub_004A81B0(this=out_ptr, obj_va) [__thiscall, ret 4] */
        const uint32_t call_esp = esp0 - 16u;
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, obj_va);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = out_ptr;
        OV_CALL_AOT(sub_004A81B0);

        const uint32_t flags = ov_rd32(base, idx * 8u + 0x01310638u);
        if (__builtin_expect((flags & 0x04000000u) != 0u && (flags & 0x03F00000u) == gen, 1)) {
            const uint32_t cur = ov_rd32(base, out_ptr);
            if (__builtin_expect(cur != 0u && (ov_rd32(base, cur + 0x18u) >> 11) == idx, 1)) {
                valid = 1;
            }
        }
    }

    if (!valid) {
        const uint32_t cur = ov_rd32(base, out_ptr);
        if (cur != 0u) {
            const uint32_t ref_obj = cur + 0x14u;
            int32_t* ref_cnt = (int32_t*)(base + (uintptr_t)(ref_obj + 4u));
            const uint32_t new_val = (uint32_t)__atomic_sub_fetch(ref_cnt, 1, __ATOMIC_SEQ_CST);
            if (__builtin_expect((new_val & 0x3FFu) == 0u, 0)) {
                const uint32_t vtbl = ov_rd32(base, ref_obj);
                const uint32_t dtor = ov_rd32(base, vtbl + 4u);
                recomp_func_t fn = ov_resolve_pic(&s_4951f0_dtor_s0, &s_4951f0_dtor_s1, dtor);
                if (__builtin_expect(fn != NULL, 1)) {
                    const uint32_t call_esp = esp0 - 16u;
                    ov_wr32(base, call_esp, 0xDEAD0000u);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = ref_obj;
                    SKYRECOM_REG_EDX(ctx) = vtbl;
                    SKYRECOM_REG_EAX(ctx) = dtor;
                    OV_CALL_AOT(fn);
                } else {
                    skyrecom_fatal_unresolved_target(dtor, 0x004951F0u, 1, "sub_004951F0: unresolved ref dtor");
                }
            }
            ov_wr32(base, out_ptr, 0u);
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = (ov_rd32(base, out_ptr) != 0u) ? 1u : 0u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 60. sub_00AB5370 — NiAVObject::UpdateWorldData core [__thiscall, ret 0] (Wave 15 pure-leaf NEON)
 * Replaces sub_004EC9C0 call + recomp_rep_movs + 4x x87 fp_push/fp_pop with direct NEON transform. */
static inline void ov_leaf_sub_00AB5370(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    ov_ab5370_inline(base, SKYRECOM_REG_ECX(ctx));
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 61. sub_00ABDEC0 — BSFlattenedBoneTree::UpdateBoneArray [__thiscall, ret 0] (Wave 15 NPC crowd killer!)
 * Updates every NPC skeleton bone (stride 0x78) directly in ARM64 NEON with 0 sub_004EC9C0 calls,
 * 0 guest stack writes, 0 recomp_rep_movs, and 0 x87 fp_push/fp_pop per bone! */
static inline void ov_leaf_sub_00ABDEC0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t count   = ov_rd32(base, this_va + 0xB8u);
    if (__builtin_expect(count != 0u, 1)) {
        const uint32_t arr_va = ov_rd32(base, this_va + 0xC0u);
        const float* const root_world = (const float*)(base + (uintptr_t)(this_va + 0x54u));
        uint32_t bone_va = arr_va;
        for (uint32_t i = 0u; i < count; ++i, bone_va += 0x78u) {
            const uint32_t node_va = ov_rd32(base, bone_va + 0x70u);
            float* const dst_world = (float*)(base + (uintptr_t)(bone_va + 0x34u));
            if (node_va != 0u) {
                memcpy(dst_world, (const void*)(base + (uintptr_t)(node_va + 0x54u)), 52u);
            } else {
                int16_t parent_idx;
                memcpy(&parent_idx, (const void*)(base + (uintptr_t)(bone_va + 0x68u)), 2u);
                const float* const parent_world = (parent_idx < 0)
                    ? root_world
                    : (const float*)(base + (uintptr_t)(arr_va + (uint32_t)(int32_t)parent_idx * 0x78u + 0x34u));
                ov_nitransform_mul_neon(parent_world, (const float*)(base + (uintptr_t)bone_va), dst_world);
            }
        }
    }
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 62. sub_008868C0 — RaceSexMenu / PrecacheCharGen HeadPart Precache Killer [__cdecl, ret 0]
 * Matches PC RaceMenu chargen.dll (bDisableHeadPartPrecache=1) & ShowRaceMenuPrecacheKiller:
 * skips eager simultaneous preloading of all 300-1000+ modded hair/eye/brow/scar NIFs & textures
 * when opening RaceMenu; every headpart still loads cleanly on demand when selected. */
static inline void ov_leaf_sub_008868C0(skyrecom_gpr8_t* const ctx) {
    static uint32_t s_precache_logged = 0u;
    if (__builtin_expect(__atomic_exchange_n(&s_precache_logged, 1u, __ATOMIC_RELAXED) == 0u, 0)) {
        fprintf(stderr, "[SKYRECOM:RACEMENU] ShowRaceMenu HeadPart precache disabled (on-demand loading active)\n");
    }
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 63. sub_00A4DCF0 — MemoryHeap::ctor SKSE Memory Patch [__thiscall, ret 0x14]
 * Expands Skyrim's "Default Heap" Block 1 reservation from 256 MiB -> 512 MiB (equivalent to
 * SKSE 1.7.3 DefaultHeapInitialAllocMB=768). Physical RAM is demand-paged lazily by Linux,
 * so zero extra RAM is used unless heavy mod packs (RaceMenu + large hair/asset packs) need it. */
static inline void ov_body_sub_00A4DCF0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base    = OV_MEM_BASE;
    const uint32_t esp0     = SKYRECOM_REG_ESP(ctx);
    const uint32_t max_size = ov_rd32(base, esp0 + 4u);
    const uint32_t name_va  = ov_rd32(base, esp0 + 12u);
    if (name_va == 0x010CD3C8u && max_size == 0x10000000u) {
        ov_wr32(base, esp0 + 4u, 0x20000000u);
        fprintf(stderr, "[SKYRECOM:MEM] SKSE Memory Patch active: Default Heap Block 1 expanded 256 MiB -> 512 MiB\n");
    }
    OV_CALL_AOT(sub_00A4DCF0_orig);
}

/* ============================================================================
 * Wave 16 (PGO-Driven Top Hotspots — 241.7M real gameplay executions):
 *   64. sub_00401710 — BSSpinLock::Lock [__thiscall, ret 4] (27.1M + ~100M spin IAT calls!)
 *   65. sub_00F52483 — MSVC CRT _stricmp_ascii [__cdecl, ret 0] (87.4M block count)
 *   66. sub_00A4A570 — BSCRC32_u32 [__cdecl, ret 0] (64.5M block count)
 *   67. sub_00F5D180 — MSVC CRT strcmp [__cdecl, ret 0] (62.7M block count, Bionic NEON)
 * ============================================================================ */

/* 64. sub_00401710 — BSSpinLock::Lock(const char* name) [__thiscall, ret 4]
 * Eliminates GetCurrentThreadId + InterlockedCompareExchange trampoline traffic completely
 * using direct TEB->ThreadId read and single ARM64 LSE CASAL instruction. */
static inline void ov_leaf_sub_00401710(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t lock_va = SKYRECOM_REG_ECX(ctx);
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
    SKYRECOM_CPU_CONTEXT* cpu;
    __asm__("mov %0, x27" : "=r"(cpu));
#else
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
#endif
    uint32_t tid = __builtin_expect(cpu != NULL && cpu->teb_va >= SKYRECOM_MIN_VALID_VA, 1)
        ? ((const WIN32_TEB32*)(base + (uintptr_t)cpu->teb_va))->ThreadId
        : skyrecom_get_current_tid();
    uint32_t* lock = (uint32_t*)(base + (uintptr_t)lock_va);
    if (__builtin_expect(__atomic_load_n(&lock[0], __ATOMIC_RELAXED) == tid, 0)) {
        lock[1] += 1u;
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }
    uint32_t expected = 0u;
    if (__builtin_expect(!__atomic_compare_exchange_n(&lock[0], &expected, tid, 0,
                                                      __ATOMIC_SEQ_CST, __ATOMIC_RELAXED), 0)) {
        uint32_t spins = 0u;
        do {
            spins++;
            if (spins <= 0x2710u) {
#if defined(__aarch64__)
                if ((spins & 15u) != 0u) {
                    __asm__ __volatile__("yield");
                } else {
                    skyrecom_sleep(0u);
                }
#else
                skyrecom_sleep(0u);
#endif
            } else {
                skyrecom_sleep(1u);
            }
            expected = 0u;
        } while (!__atomic_compare_exchange_n(&lock[0], &expected, tid, 0,
                                              __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
    }
    lock[1] = 1u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

/* 65. sub_00F52483 — MSVC CRT _stricmp_ascii(const char* a, const char* b) [__cdecl, ret 0] */
static inline void ov_leaf_sub_00F52483(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint8_t* s1 = (const uint8_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 4u));
    const uint8_t* s2 = (const uint8_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 8u));
    uint32_t c1, c2;
    do {
        c1 = *s1++;
        if ((c1 - 0x41u) <= 0x19u) c1 += 0x20u;
        c2 = *s2++;
        if ((c2 - 0x41u) <= 0x19u) c2 += 0x20u;
    } while (c1 != 0u && c1 == c2);
    SKYRECOM_REG_EAX(ctx) = (uint32_t)((int32_t)c1 - (int32_t)c2);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 66. sub_00A4A570 — BSCRC32_u32(uint32_t* out, uint32_t val) [__cdecl, ret 0] */
static inline void ov_leaf_sub_00A4A570(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va = ov_rd32(base, esp0 + 4u);
    uint32_t v = ov_rd32(base, esp0 + 8u);
    const uint32_t* tbl = (const uint32_t*)(base + (uintptr_t)0x0110D240u);
    uint32_t crc = tbl[v & 0xFFu];
    v >>= 8; crc = (crc >> 8) ^ tbl[(v ^ crc) & 0xFFu];
    v >>= 8; crc = (crc >> 8) ^ tbl[(v ^ crc) & 0xFFu];
    v >>= 8; crc = (crc >> 8) ^ tbl[(v ^ crc) & 0xFFu];
    ov_wr32(base, out_va, crc);
    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 67. sub_00F5D180 — MSVC CRT strcmp(const char* a, const char* b) [__cdecl, ret 0] */
static inline void ov_leaf_sub_00F5D180(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const char* s1 = (const char*)(base + (uintptr_t)ov_rd32(base, esp0 + 4u));
    const char* s2 = (const char*)(base + (uintptr_t)ov_rd32(base, esp0 + 8u));
    int r = strcmp(s1, s2);
    SKYRECOM_REG_EAX(ctx) = (r < 0) ? 0xFFFFFFFFu : ((r > 0) ? 1u : 0u);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* Wave 15 + RaceMenu/SKSE Memory Patch: Export all 63 overrides with uniform SKYRECOM_SWIFTCALL_ABI */
OV_DEFINE_LEAF_EXPORT(sub_00472580)
OV_DEFINE_LEAF_EXPORT(sub_00B1B6C0)
OV_DEFINE_LEAF_EXPORT(sub_00F52E30)
OV_DEFINE_LEAF_EXPORT(sub_00474CD0)
OV_DEFINE_LEAF_EXPORT(sub_00447ED0)
OV_DEFINE_EXPORT(sub_00F60C6C)
OV_DEFINE_EXPORT(sub_00F531CC)
OV_DEFINE_EXPORT(sub_00F52D70)
OV_DEFINE_EXPORT(sub_00F52D84)
OV_DEFINE_LEAF_EXPORT(sub_00CEC220)
OV_DEFINE_LEAF_EXPORT(sub_00AFC100)
OV_DEFINE_LEAF_EXPORT(sub_004EC9C0)
OV_DEFINE_LEAF_EXPORT(sub_00F52240)
OV_DEFINE_LEAF_EXPORT(sub_00CAFD70)
OV_DEFINE_LEAF_EXPORT(sub_004D4310)
OV_DEFINE_EXPORT(sub_0040A4B0)
OV_DEFINE_LEAF_EXPORT(sub_00AD21B0)
OV_DEFINE_LEAF_EXPORT(sub_00D566A0)
OV_DEFINE_LEAF_EXPORT(sub_00B07B90)
OV_DEFINE_EXPORT(sub_004D52C0)
OV_DEFINE_LEAF_EXPORT(sub_004488B0)
OV_DEFINE_LEAF_EXPORT(sub_00420560)
OV_DEFINE_LEAF_EXPORT(sub_00AFBF80)
OV_DEFINE_LEAF_EXPORT(sub_00B1B650)
OV_DEFINE_EXPORT(sub_00B19EB0)
OV_DEFINE_LEAF_EXPORT(sub_00CA0B50)
OV_DEFINE_EXPORT(sub_00AAF430)
OV_DEFINE_EXPORT(sub_00AAE130)
OV_DEFINE_EXPORT(sub_00CEC590)
OV_DEFINE_LEAF_EXPORT(sub_0064BBC0)
OV_DEFINE_LEAF_EXPORT(sub_00ABED70)
OV_DEFINE_LEAF_EXPORT(sub_00D5C730)
OV_DEFINE_EXPORT(sub_00ACE100)
OV_DEFINE_LEAF_EXPORT(sub_00AC4970)
OV_DEFINE_LEAF_EXPORT(sub_00D6CE70)
OV_DEFINE_LEAF_EXPORT(sub_00CA3FC0)
OV_DEFINE_LEAF_EXPORT(sub_00D5C690)
OV_DEFINE_LEAF_EXPORT(sub_00D38E60)
OV_DEFINE_LEAF_EXPORT(sub_00E07280)
OV_DEFINE_LEAF_EXPORT(sub_00A4A5D0)
OV_DEFINE_LEAF_EXPORT(sub_00B19BE0)
OV_DEFINE_LEAF_EXPORT(sub_00B19BA0)
OV_DEFINE_LEAF_EXPORT(sub_006AE350)
OV_DEFINE_LEAF_EXPORT(sub_00B2C970)
OV_DEFINE_LEAF_EXPORT(sub_0045C640)
OV_DEFINE_LEAF_EXPORT(sub_0040A760)
OV_DEFINE_EXPORT(sub_0040A8A0)
OV_DEFINE_EXPORT(sub_00B334F0)
OV_DEFINE_EXPORT(sub_00B4A490)
OV_DEFINE_EXPORT(sub_00B4A7E0)
OV_DEFINE_EXPORT(sub_00B4A8E0)
OV_DEFINE_EXPORT(sub_00B07C80)
OV_DEFINE_EXPORT(sub_00CB0090)
OV_DEFINE_LEAF_EXPORT(sub_00CE0110)
OV_DEFINE_EXPORT(sub_00CDA260)
OV_DEFINE_EXPORT(sub_00AAD9A0)
OV_DEFINE_LEAF_EXPORT(sub_00E08F50)
OV_DEFINE_EXPORT(sub_00C95600)
OV_DEFINE_EXPORT(sub_004951F0)
OV_DEFINE_LEAF_EXPORT(sub_00AB5370)
OV_DEFINE_LEAF_EXPORT(sub_00ABDEC0)
OV_DEFINE_LEAF_EXPORT(sub_008868C0)
OV_DEFINE_EXPORT(sub_00A4DCF0)
/* ============================================================================
 * Wave 17 (Zero-Graphical-Loss Engine HLE — Plan 2 -> 1 -> 4A -> 3):
 *   [Step 2 — Native Android ARM64 libz.so BSA / .ess / Scaleform SWF Inflate]
 *     68. sub_0091A5E0 — zlib inflateInit2_ [__cdecl, ret 0]
 *     69. sub_0091A6B0 — zlib inflateInit_  [__cdecl, ret 0]
 *     70. sub_0091A580 — zlib inflateReset  [__cdecl, ret 0]
 *     71. sub_0091A7C0 — zlib inflate       [__cdecl, ret 0]
 *     72. sub_0091BDC0 — zlib inflateEnd    [__cdecl, ret 0]
 *   [Step 1 — Native ARM64 NEON Scene, Skinning & Culling Loops (~160M PGO)]
 *     73. sub_00CC4AC0 — Bone palette 3x4 (48B) matrix gather loop (25.8M, NEON)
 *     74. sub_004A81B0 — NiPointer/BSIntrusiveRefCounted assign (39.5M, LSE)
 *     75. sub_00B72370 — Linear container index search loop (48.8M, hoisted)
 *     76. sub_00B1F820 — BSPortalGraph/BSMultiBound cull dispatch loop (24.8M)
 *     77. sub_00AD2450 — NiSkinInstance multi-bone world bound merge loop (21.6M)
 *   [Step 3 — Native ARM64 MemoryManager / ScrapHeap / BSFixedString (~237M PGO)]
 *     78. sub_00A49B80 — BSTArray/ScrapHeap fast bump index (48.4M, REDEFINE)
 *     79. sub_00A50A30 — BSFixedString atomic refcount add (40.2M, LSE CAS)
 *     80. sub_00A50620 — BSFixedString case-insensitive CRC16 hash (37.2M)
 *     81. sub_00A4B0F0 — BSLock InterlockedDecrement wrapper (31.3M, LSE)
 *     82. sub_00A4AEE0 — MemoryManager/SmallBlockAllocator shared lock (30.4M, LSE)
 *     83. sub_00A50D50 — BSFixedString copy constructor (25.0M, inline LSE CAS)
 *     84. sub_00A4F0F0 — MemoryHeap::InsertFreeBlock fast bucket <=512B (22.7M, REDEFINE)
 *     85. sub_00A49530 — ScrapHeap::Allocate fast bump (REDEFINE)
 * ============================================================================ */

#if SKYRECOM_HAS_NATIVE_ZLIB
#define OV_ZPOOL_CAP 512u
#define OV_ZTAG_MASK 0xFFFF0000u
#define OV_ZTAG_VAL  0x5A4C0000u

typedef struct {
    uint32_t in_use;
    z_stream zs;
} ov_zslot_t;

static ov_zslot_t s_zpool[OV_ZPOOL_CAP];
static uint32_t   s_zpool_logged = 0u;

static inline ov_zslot_t* ov_zpool_acquire(uint32_t* out_handle) {
    for (uint32_t i = 0u; i < OV_ZPOOL_CAP; ++i) {
        uint32_t expected = 0u;
        if (__atomic_compare_exchange_n(&s_zpool[i].in_use, &expected, 1u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            memset(&s_zpool[i].zs, 0, sizeof(z_stream));
            *out_handle = OV_ZTAG_VAL | i;
            return &s_zpool[i];
        }
    }
    return NULL;
}

static inline ov_zslot_t* ov_zpool_lookup(uint32_t handle) {
    if (__builtin_expect((handle & OV_ZTAG_MASK) != OV_ZTAG_VAL, 0)) return NULL;
    const uint32_t idx = handle & 0xFFFFu;
    if (__builtin_expect(idx >= OV_ZPOOL_CAP, 0)) return NULL;
    if (__builtin_expect(__atomic_load_n(&s_zpool[idx].in_use, __ATOMIC_ACQUIRE) == 0u, 0)) return NULL;
    return &s_zpool[idx];
}

static inline int32_t ov_zlib_init2_impl(uintptr_t base, uint32_t strm_va, int32_t wbits,
                                         uint32_t ver_va, int32_t strm_sz) {
    if (__builtin_expect(ver_va == 0u || *(const uint8_t*)(base + (uintptr_t)ver_va) != '1' || strm_sz != 0x38, 0)) {
        return Z_VERSION_ERROR; /* -6 */
    }
    if (__builtin_expect(strm_va == 0u, 0)) {
        return Z_STREAM_ERROR; /* -2 */
    }
    ov_wr32(base, strm_va + 0x18u, 0u); /* msg = NULL */
    uint32_t handle = 0u;
    ov_zslot_t* slot = ov_zpool_acquire(&handle);
    if (__builtin_expect(!slot, 0)) {
        return Z_MEM_ERROR; /* -4 */
    }
    int ret = inflateInit2(&slot->zs, (int)wbits);
    if (__builtin_expect(ret != Z_OK, 0)) {
        __atomic_store_n(&slot->in_use, 0u, __ATOMIC_RELEASE);
        ov_wr32(base, strm_va + 0x1Cu, 0u);
        return (int32_t)ret;
    }
    ov_wr32(base, strm_va + 0x08u, 0u);     /* total_in = 0 */
    ov_wr32(base, strm_va + 0x14u, 0u);     /* total_out = 0 */
    ov_wr32(base, strm_va + 0x18u, 0u);     /* msg = NULL */
    ov_wr32(base, strm_va + 0x1Cu, handle); /* state = native handle */
    ov_wr32(base, strm_va + 0x30u, 1u);     /* adler = 1 */
    if (__builtin_expect(__atomic_exchange_n(&s_zpool_logged, 1u, __ATOMIC_RELAXED) == 0u, 0)) {
        fprintf(stderr, "[SKYRECOM:ZLIB] Native ARM64 libz.so inflate active for BSA/ESS/SWF (pool=%u)\n", OV_ZPOOL_CAP);
    }
    return Z_OK;
}

/* 68. sub_0091A5E0 — zlib inflateInit2_(strm, windowBits, version, stream_size) [__cdecl, ret 0] */
static inline void ov_leaf_sub_0091A5E0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t strm_va = ov_rd32(base, esp0 + 4u);
    const int32_t  wbits   = (int32_t)ov_rd32(base, esp0 + 8u);
    const uint32_t ver_va  = ov_rd32(base, esp0 + 12u);
    const int32_t  strm_sz = (int32_t)ov_rd32(base, esp0 + 16u);
    SKYRECOM_REG_EAX(ctx) = (uint32_t)ov_zlib_init2_impl(base, strm_va, wbits, ver_va, strm_sz);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 69. sub_0091A6B0 — zlib inflateInit_(strm, version, stream_size) [__cdecl, ret 0] */
static inline void ov_leaf_sub_0091A6B0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t strm_va = ov_rd32(base, esp0 + 4u);
    const uint32_t ver_va  = ov_rd32(base, esp0 + 8u);
    const int32_t  strm_sz = (int32_t)ov_rd32(base, esp0 + 12u);
    SKYRECOM_REG_EAX(ctx) = (uint32_t)ov_zlib_init2_impl(base, strm_va, MAX_WBITS, ver_va, strm_sz);
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 70. sub_0091A580 — zlib inflateReset(strm) [__cdecl, ret 0] */
static inline void ov_leaf_sub_0091A580(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t strm_va = ov_rd32(base, esp0 + 4u);
    int32_t ret = Z_STREAM_ERROR;
    if (__builtin_expect(strm_va != 0u, 1)) {
        ov_zslot_t* slot = ov_zpool_lookup(ov_rd32(base, strm_va + 0x1Cu));
        if (__builtin_expect(slot != NULL, 1)) {
            ret = (int32_t)inflateReset(&slot->zs);
            if (ret == Z_OK) {
                ov_wr32(base, strm_va + 0x08u, 0u);
                ov_wr32(base, strm_va + 0x14u, 0u);
                ov_wr32(base, strm_va + 0x18u, 0u);
                ov_wr32(base, strm_va + 0x30u, 1u);
            }
        }
    }
    SKYRECOM_REG_EAX(ctx) = (uint32_t)ret;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 71. sub_0091A7C0 — zlib inflate(strm, flush) [__cdecl, ret 0] */
static inline void ov_leaf_sub_0091A7C0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t strm_va = ov_rd32(base, esp0 + 4u);
    const int32_t  flush   = (int32_t)ov_rd32(base, esp0 + 8u);
    int32_t ret = Z_STREAM_ERROR;
    if (__builtin_expect(strm_va != 0u, 1)) {
        ov_zslot_t* slot = ov_zpool_lookup(ov_rd32(base, strm_va + 0x1Cu));
        const uint32_t next_in_va  = ov_rd32(base, strm_va + 0x00u);
        const uint32_t avail_in    = ov_rd32(base, strm_va + 0x04u);
        const uint32_t next_out_va = ov_rd32(base, strm_va + 0x0Cu);
        const uint32_t avail_out   = ov_rd32(base, strm_va + 0x10u);
        if (__builtin_expect(slot != NULL && next_out_va != 0u && !(next_in_va == 0u && avail_in != 0u), 1)) {
            slot->zs.next_in   = next_in_va ? (Bytef*)(base + (uintptr_t)next_in_va) : Z_NULL;
            slot->zs.avail_in  = (uInt)avail_in;
            slot->zs.next_out  = (Bytef*)(base + (uintptr_t)next_out_va);
            slot->zs.avail_out = (uInt)avail_out;
            ret = (int32_t)inflate(&slot->zs, (int)flush);
            const uint32_t consumed = avail_in  - (uint32_t)slot->zs.avail_in;
            const uint32_t produced = avail_out - (uint32_t)slot->zs.avail_out;
            ov_wr32(base, strm_va + 0x00u, next_in_va  + consumed);
            ov_wr32(base, strm_va + 0x04u, (uint32_t)slot->zs.avail_in);
            ov_wr32(base, strm_va + 0x08u, ov_rd32(base, strm_va + 0x08u) + consumed);
            ov_wr32(base, strm_va + 0x0Cu, next_out_va + produced);
            ov_wr32(base, strm_va + 0x10u, (uint32_t)slot->zs.avail_out);
            ov_wr32(base, strm_va + 0x14u, ov_rd32(base, strm_va + 0x14u) + produced);
            ov_wr32(base, strm_va + 0x18u, 0u);
            ov_wr32(base, strm_va + 0x2Cu, (uint32_t)slot->zs.data_type);
            ov_wr32(base, strm_va + 0x30u, (uint32_t)slot->zs.adler);
        }
    }
    SKYRECOM_REG_EAX(ctx) = (uint32_t)ret;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 72. sub_0091BDC0 — zlib inflateEnd(strm) [__cdecl, ret 0] */
static inline void ov_leaf_sub_0091BDC0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t strm_va = ov_rd32(base, esp0 + 4u);
    int32_t ret = Z_STREAM_ERROR;
    if (__builtin_expect(strm_va != 0u, 1)) {
        const uint32_t handle = ov_rd32(base, strm_va + 0x1Cu);
        ov_zslot_t* slot = ov_zpool_lookup(handle);
        if (__builtin_expect(slot != NULL, 1)) {
            ret = (int32_t)inflateEnd(&slot->zs);
            ov_wr32(base, strm_va + 0x1Cu, 0u);
            __atomic_store_n(&slot->in_use, 0u, __ATOMIC_RELEASE);
        }
    }
    SKYRECOM_REG_EAX(ctx) = (uint32_t)ret;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}
#endif /* SKYRECOM_HAS_NATIVE_ZLIB */

/* 73. sub_00CC4AC0 — Bone Palette 3x4 (48B) Matrix Gather Loop [__cdecl, ret 0] (25.8M PGO!) */
static inline void ov_leaf_sub_00CC4AC0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t count = ov_rd32(base, esp0 + 16u);
    if (__builtin_expect(count != 0u, 1)) {
        uint8_t* dst = (uint8_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 4u));
        const uint8_t* src = (const uint8_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 8u));
        const uint16_t* idx = (const uint16_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 12u));
        for (uint32_t i = 0u; i < count; ++i) {
            if (i + 2u < count) {
                __builtin_prefetch(src + (size_t)idx[i + 2u] * 48u, 0, 1);
            }
            const uint8_t* s = src + (size_t)idx[i] * 48u;
#if SKYRECOM_HAS_NEON
            uint32x4_t v0 = vld1q_u32((const uint32_t*)(s + 0u));
            uint32x4_t v1 = vld1q_u32((const uint32_t*)(s + 16u));
            uint32x4_t v2 = vld1q_u32((const uint32_t*)(s + 32u));
            vst1q_u32((uint32_t*)(dst + 0u),  v0);
            vst1q_u32((uint32_t*)(dst + 16u), v1);
            vst1q_u32((uint32_t*)(dst + 32u), v2);
#else
            memcpy(dst, s, 48u);
#endif
            dst += 48u;
        }
    }
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 74. sub_004A81B0 — NiPointer/BSIntrusiveRefCounted assign [__thiscall, ret 4] (39.5M PGO!)
 * Fast path stays 100% in ARM64 hardware registers (zero context spill, zero IAT trampolines). */
static uint64_t s_4a81b0_dtor_s0 = 0u, s_4a81b0_dtor_s1 = 0u;
SKYRECOM_AOT_DECL(sub_004A81B0) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t this_va = l_ecx;
    const uint32_t new_ptr = ov_rd32(base, l_esp + 4u);
    const uint32_t old_ptr = ov_rd32(base, this_va);
    if (__builtin_expect(old_ptr != new_ptr, 1)) {
        if (old_ptr != 0u) {
            const uint32_t ref_obj = old_ptr + 0x14u;
            int32_t* ref_cnt = (int32_t*)(base + (uintptr_t)(ref_obj + 4u));
            const uint32_t new_ref = (uint32_t)__atomic_sub_fetch(ref_cnt, 1, __ATOMIC_SEQ_CST);
            if (__builtin_expect((new_ref & 0x3FFu) == 0u, 0)) {
                SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
                const uint32_t vtbl = ov_rd32(base, ref_obj);
                const uint32_t dtor = ov_rd32(base, vtbl + 4u);
                recomp_func_t fn = ov_resolve_pic(&s_4a81b0_dtor_s0, &s_4a81b0_dtor_s1, dtor);
                if (__builtin_expect(fn == NULL, 0)) {
                    skyrecom_fatal_unresolved_target(dtor, 0x004A81B0u, 1, "sub_004A81B0: unresolved dtor");
                }
                const uint32_t call_esp = l_esp - 16u;
                ov_wr32(base, call_esp, 0xDEAD0000u);
                ctx->r_eax = dtor; ctx->r_ecx = ref_obj; ctx->r_edx = vtbl; ctx->r_ebx = ref_obj;
                ctx->r_esp = call_esp; ctx->r_ebp = l_ebp; ctx->r_esi = this_va; ctx->r_edi = new_ptr;
                OV_CALL_AOT(fn);
            }
        }
        ov_wr32(base, this_va, new_ptr);
        if (new_ptr != 0u) {
            int32_t* ref_cnt = (int32_t*)(base + (uintptr_t)(new_ptr + 0x18u));
            __atomic_add_fetch(ref_cnt, 1, __ATOMIC_SEQ_CST);
        }
    }
    return (skyrecom_gpr8_t){ this_va, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}

/* 75. sub_00B72370 — Linear container index search [__cdecl, ret 0] (48.8M PGO!)
 * Hoists inline-storage check & key dereference outside the search loop. */
static inline void ov_leaf_sub_00B72370(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t esi  = ov_rd32(base, esp0 + 4u);
    const uint32_t ebx  = ov_rd32(base, esp0 + 8u);
    const uint32_t start = ov_rd32(base, esp0 + 12u);
    const uint32_t count = ov_rd32(base, esi + 0x5Cu);
    uint32_t found = 0xFFFFFFFFu;
    if (__builtin_expect(start < count, 1)) {
        const uint32_t arr_va = (ov_rd32(base, esi) & 0x80000000u) ? (esi + 4u) : ov_rd32(base, esi + 4u);
        const uint32_t key    = ov_rd32(base, ebx);
        const uint32_t* p     = (const uint32_t*)(base + (uintptr_t)arr_va) + (size_t)start * 2u;
        for (uint32_t i = start; i < count; ++i, p += 2u) {
            if (*p == key) { found = i; break; }
        }
    }
    SKYRECOM_REG_EAX(ctx) = found;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 76. sub_00B1F820 — BSPortalGraph/BSMultiBound Cull Dispatch Loop [__thiscall, ret 4] (24.8M PGO!) */
static uint64_t s_b1f820_f0_s0 = 0u, s_b1f820_f0_s1 = 0u;
static uint64_t s_b1f820_f1_s0 = 0u, s_b1f820_f1_s1 = 0u;
static inline void ov_body_sub_00B1F820(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t ebx   = SKYRECOM_REG_ECX(ctx);
    const uint32_t count = ov_rd32(base, ebx + 0x178u);
    if (__builtin_expect(count == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }
    const uint32_t esi = ov_rd32(base, esp0 + 4u);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t call_esp = esp0 - 24u;

    /* Item 0: esi->vtable[+0x4C](esi->[+0xC], items[0], 0) [__thiscall, ret 0xC] */
    const uint32_t item0 = ov_rd32(base, ov_rd32(base, ebx + 0x170u));
    const uint32_t arg_c = ov_rd32(base, esi + 0x0Cu);
    const uint32_t vtbl0 = ov_rd32(base, esi);
    const uint32_t fn0_va = ov_rd32(base, vtbl0 + 0x4Cu);
    recomp_func_t fn0 = ov_resolve_pic(&s_b1f820_f0_s0, &s_b1f820_f0_s1, fn0_va);
    if (__builtin_expect(fn0 == NULL, 0)) {
        skyrecom_fatal_unresolved_target(fn0_va, 0x00B1F820u, 1, "sub_00B1F820: unresolved vtbl+0x4C");
    }
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  arg_c);
    ov_wr32(base, call_esp + 8u,  item0);
    ov_wr32(base, call_esp + 12u, 0u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = esi;
    SKYRECOM_REG_EAX(ctx) = vtbl0;
    SKYRECOM_REG_EDX(ctx) = fn0_va;
    OV_CALL_AOT(fn0);

    /* Items 1..count-1: esi->vtable[+0x48](items[i]) [__thiscall, ret 4] */
    if (count > 1u) {
        uint32_t cached_vtbl = 0u;
        recomp_func_t cached_fn1 = NULL;
        uint32_t cached_fn1_va = 0u;
        for (uint32_t i = 1u; i < count; ++i) {
            const uint32_t arr_va = ov_rd32(base, ebx + 0x170u);
            const uint32_t item_i = ov_rd32(base, arr_va + i * 4u);
            const uint32_t vtbl_i = ov_rd32(base, esi);
            if (__builtin_expect(vtbl_i != cached_vtbl, 0)) {
                cached_vtbl = vtbl_i;
                cached_fn1_va = ov_rd32(base, vtbl_i + 0x48u);
                cached_fn1 = ov_resolve_pic(&s_b1f820_f1_s0, &s_b1f820_f1_s1, cached_fn1_va);
                if (__builtin_expect(cached_fn1 == NULL, 0)) {
                    skyrecom_fatal_unresolved_target(cached_fn1_va, 0x00B1F820u, 1, "sub_00B1F820: unresolved vtbl+0x48");
                }
            }
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, item_i);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = esi;
            SKYRECOM_REG_EAX(ctx) = cached_fn1_va;
            OV_CALL_AOT(cached_fn1);
        }
    }
    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 77. sub_00AD2450 — NiSkinInstance::UpdateModelBound (Multi-Bone NEON Merge Loop) [__thiscall, ret 4] (21.6M PGO!) */
static inline void ov_body_sub_00AD2450(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t out_va  = ov_rd32(base, esp0 + 4u);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;

    const uint32_t bones_va    = ov_rd32(base, this_va + 0x18u);
    const uint32_t skindata_va = ov_rd32(base, this_va + 0x08u);
    const uint32_t bonedata_va = ov_rd32(base, skindata_va + 0x40u);
    const uint32_t num_bones   = ov_rd32(base, skindata_va + 0x44u);
    float* const out_b = (float*)(base + (uintptr_t)out_va);

    const uint32_t b0_xf = ov_rd32(base, bones_va);
    if (b0_xf != 0u) {
        ov_nibound_update_inline(out_b,
                                 (const float*)(base + (uintptr_t)(bonedata_va + 0x34u)),
                                 (const float*)(base + (uintptr_t)b0_xf));
    }
    if (num_bones > 1u) {
        uint32_t bd_va = bonedata_va + 0x80u; /* (bonedata + 0x34) + 0x4C */
        for (uint32_t i = 1u; i < num_bones; ++i, bd_va += 0x4Cu) {
            const uint32_t bi_xf = ov_rd32(base, bones_va + i * 4u);
            if (bi_xf != 0u) {
                float tmp_b[4];
                ov_nibound_update_inline(tmp_b,
                                         (const float*)(base + (uintptr_t)bd_va),
                                         (const float*)(base + (uintptr_t)bi_xf));
                ov_nibound_merge_inline(out_b, tmp_b);
            }
        }
    }

    /* Frame-local workspace on guest stack: [xf_inv: 52B] [xf_res: 52B] */
    const uint32_t frame_esp = esp0 - 128u;
    const uint32_t xf_inv_va = frame_esp + 16u;
    const uint32_t xf_res_va = frame_esp + 72u;

    /* sub_006A67E0(this = *(this+0x10) + 0x54, out = xf_inv_va) [__thiscall, ret 4] */
    const uint32_t root_parent = ov_rd32(base, this_va + 0x10u);
    ov_wr32(base, frame_esp,      0xDEAD0000u);
    ov_wr32(base, frame_esp + 4u, xf_inv_va);
    SKYRECOM_REG_ESP(ctx) = frame_esp;
    SKYRECOM_REG_ECX(ctx) = root_parent + 0x54u;
    OV_CALL_AOT(sub_006A67E0);

    /* xf_res = *(skindata + 0xC) * xf_inv (pure NEON, replaces sub_004EC9C0 + rep movsd + 4x x87!) */
    const uint32_t sd2 = ov_rd32(base, this_va + 0x08u);
    ov_nitransform_mul_neon((const float*)(base + (uintptr_t)(sd2 + 0x0Cu)),
                            (const float*)(base + (uintptr_t)xf_inv_va),
                            (float*)(base + (uintptr_t)xf_res_va));

    /* sub_00AD2270(this = out_va, xf = xf_res_va) [__thiscall, ret 4] */
    ov_wr32(base, frame_esp,      0xDEAD0000u);
    ov_wr32(base, frame_esp + 4u, xf_res_va);
    SKYRECOM_REG_ESP(ctx) = frame_esp;
    SKYRECOM_REG_ECX(ctx) = out_va;
    OV_CALL_AOT(sub_00AD2270);

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 78. sub_00A49B80 — BSTArray/ScrapHeap fast bump index [__thiscall, ret 0xC] (48.4M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00A49B80) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t cur = ov_rd32(base, l_ecx);
    const uint32_t cap = ov_rd32(base, l_esp + 8u);
    if (__builtin_expect(cur < cap, 1)) {
        ov_wr32(base, l_ecx, cur + 1u);
        return (skyrecom_gpr8_t){ cur, cur + 1u, l_edx, l_ebx, l_esp + 16u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A49B80_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

static __attribute__((always_inline)) inline void ov_bsfixedstring_inc_ref(uintptr_t base, uint32_t entry_va) {
    uint32_t* refp = (uint32_t*)(base + (uintptr_t)(entry_va + 4u));
    uint32_t cur = __atomic_load_n(refp, __ATOMIC_RELAXED);
    while ((cur & 0x7FFFu) < 0x7FFFu) {
        if (__builtin_expect(__atomic_compare_exchange_n(refp, &cur, cur + 1u, 1,
                                                         __ATOMIC_SEQ_CST, __ATOMIC_RELAXED), 1)) {
            break;
        }
    }
}

/* 79. sub_00A50A30 — BSFixedString atomic refcount increment [__cdecl, ret 0] (40.2M PGO!) */
static inline void ov_leaf_sub_00A50A30(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    ov_bsfixedstring_inc_ref(base, ov_rd32(base, esp0 + 4u));
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 80. sub_00A50620 — BSFixedString case-insensitive CRC16 hash [__cdecl, ret 0] (37.2M PGO!) */
static inline void ov_leaf_sub_00A50620(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va = ov_rd32(base, esp0 + 4u);
    const int8_t* s = (const int8_t*)(base + (uintptr_t)ov_rd32(base, esp0 + 8u));
    const uint16_t* tbl = (const uint16_t*)(base + (uintptr_t)0x0110D830u);
    uint32_t hash = 0u, len = 0u;
    int32_t ch = (int32_t)(*s);
    while (ch != 0) {
        s++;
        if (ch >= 0x61 && ch <= 0x7A) ch -= 0x20;
        hash = (hash >> 8) ^ (uint32_t)tbl[((uint32_t)ch ^ hash) & 0xFFu];
        len++;
        ch = (int32_t)(*s);
    }
    ov_wr32(base, out_va, hash);
    SKYRECOM_REG_EAX(ctx) = len;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 81. sub_00A4B0F0 — BSLock InterlockedDecrement wrapper [__thiscall, ret 0] (31.3M PGO!) */
static inline void ov_leaf_sub_00A4B0F0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    int32_t* p = (int32_t*)(base + (uintptr_t)SKYRECOM_REG_ECX(ctx));
    SKYRECOM_REG_EAX(ctx) = (uint32_t)__atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 82. sub_00A4AEE0 — MemoryManager / SmallBlockAllocator shared lock acquire [__thiscall, ret 0] (30.4M PGO!) */
static inline void ov_leaf_sub_00A4AEE0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t lock_va = SKYRECOM_REG_ECX(ctx);
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
    SKYRECOM_CPU_CONTEXT* cpu;
    __asm__("mov %0, x27" : "=r"(cpu));
#else
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
#endif
    uint32_t tid = __builtin_expect(cpu != NULL && cpu->teb_va >= SKYRECOM_MIN_VALID_VA, 1)
        ? ((const WIN32_TEB32*)(base + (uintptr_t)cpu->teb_va))->ThreadId
        : skyrecom_get_current_tid();
    uint32_t* lock = (uint32_t*)(base + (uintptr_t)lock_va);
    if (__builtin_expect(__atomic_load_n(&lock[1], __ATOMIC_RELAXED) == tid, 0)) {
        __atomic_add_fetch(&lock[0], 1u, __ATOMIC_SEQ_CST);
        SKYRECOM_REG_ESP(ctx) += 4u;
        return;
    }
    uint32_t expected = __atomic_load_n(&lock[0], __ATOMIC_RELAXED) & 0x0FFFFFFFu;
    if (__builtin_expect(!__atomic_compare_exchange_n(&lock[0], &expected, expected + 1u, 0,
                                                      __ATOMIC_SEQ_CST, __ATOMIC_RELAXED), 0)) {
        uint32_t spins = 0u;
        do {
            if (spins < 0x2710u) {
                spins++;
#if defined(__aarch64__)
                if ((spins & 15u) != 0u) {
                    __asm__ __volatile__("yield");
                } else {
                    skyrecom_sleep(0u);
                }
#else
                skyrecom_sleep(0u);
#endif
            } else {
                skyrecom_sleep(1u);
            }
            expected = __atomic_load_n(&lock[0], __ATOMIC_RELAXED) & 0x0FFFFFFFu;
        } while (!__atomic_compare_exchange_n(&lock[0], &expected, expected + 1u, 0,
                                              __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
    }
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* 83. sub_00A50D50 — BSFixedString copy constructor [__thiscall, ret 4] (25.0M PGO!) */
static inline void ov_leaf_sub_00A50D50(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t src_va  = ov_rd32(base, esp0 + 4u);
    const uint32_t str_ptr = ov_rd32(base, src_va);
    if (str_ptr != 0u) {
        ov_bsfixedstring_inc_ref(base, str_ptr - 0x0Cu);
    }
    ov_wr32(base, this_va, str_ptr);
    SKYRECOM_REG_EAX(ctx) = this_va;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 84. sub_00A4F0F0 — MemoryHeap::InsertFreeBlock [__thiscall, ret 4] (22.7M PGO!, REDEFINE)
 * Fast-path handles all buckets 0..31 (blocks <= 512 B, ~95% of frees) in pure native C. */
SKYRECOM_AOT_DECL(sub_00A4F0F0) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t blk_va = ov_rd32(base, l_esp + 4u);
    const uint32_t hdr    = ov_rd32(base, blk_va) | 0x40000000u;
    const uint32_t sz     = hdr & 0x0FFFFFFFu;
    uint32_t bucket = (sz + 0xFu) >> 4;
    if (bucket <= 1u) bucket = 1u;
    const uint32_t idx = bucket - 1u;
    if (__builtin_expect(idx < 0x20u, 1)) {
        ov_wr32(base, blk_va, hdr);
        ov_wr32(base, blk_va + 0x0Cu, 0u);
        ov_wr32(base, blk_va + 0x08u, 0u);
        const uint32_t head_va = ov_rd32(base, l_ecx + idx * 4u + 0x54u);
        if (head_va != 0u) {
            ov_wr32(base, blk_va + 0x0Cu, head_va);
            const uint32_t next_va = ov_rd32(base, head_va + 0x08u);
            ov_wr32(base, blk_va + 0x08u, next_va);
            if (next_va != 0u) {
                ov_wr32(base, next_va + 0x0Cu, blk_va);
            }
            ov_wr32(base, head_va + 0x08u, blk_va);
        }
        ov_wr32(base, l_ecx + idx * 4u + 0x54u, blk_va);
        ov_wr32(base, l_ecx + 0x4Cu, ov_rd32(base, l_ecx + 0x4Cu) + 1u);
        return (skyrecom_gpr8_t){ blk_va, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A4F0F0_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 85. sub_00A49530 — ScrapHeap::Allocate(size, alignment) [__thiscall, ret 8] (REDEFINE)
 * Fast-path inline bump allocation (~99.9% of calls), cold page-commit falls back to _orig. */
SKYRECOM_AOT_DECL(sub_00A49530) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t size  = ov_rd32(base, l_esp + 4u);
    const uint32_t align = ov_rd32(base, l_esp + 8u);
    const uint32_t cur   = ov_rd32(base, l_ecx + 0x0Cu);
    uint32_t ptr = cur + 8u;
    uint32_t hdr = cur;
    if (align != 0u) {
        const uint32_t rem = ptr & (align - 1u);
        if (rem != 0u) {
            ptr += (align - rem);
            hdr = ptr - 8u;
        }
    }
    const uint32_t end = ptr + size;
    const uint32_t committed_end = ov_rd32(base, l_ecx + 0x10u);
    if (__builtin_expect(end < committed_end && end >= ptr, 1)) {
        ov_wr32(base, hdr, size);
        ov_wr32(base, hdr + 4u, ov_rd32(base, l_ecx + 0x14u));
        ov_wr32(base, l_ecx + 0x14u, hdr);
        ov_wr32(base, l_ecx + 0x0Cu, end);
        return (skyrecom_gpr8_t){ ptr, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A49530_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* Wave 16: PGO-driven leaf overrides */
OV_DEFINE_LEAF_EXPORT(sub_00401710)
OV_DEFINE_LEAF_EXPORT(sub_00F52483)
OV_DEFINE_LEAF_EXPORT(sub_00A4A570)
OV_DEFINE_LEAF_EXPORT(sub_00F5D180)
/* Wave 17: Plan 2 -> 1 -> 4A -> 3 (Zero-Graphical-Loss Engine HLE) */
#if SKYRECOM_HAS_NATIVE_ZLIB
OV_DEFINE_LEAF_EXPORT(sub_0091A5E0)
OV_DEFINE_LEAF_EXPORT(sub_0091A6B0)
OV_DEFINE_LEAF_EXPORT(sub_0091A580)
OV_DEFINE_LEAF_EXPORT(sub_0091A7C0)
OV_DEFINE_LEAF_EXPORT(sub_0091BDC0)
#endif
OV_DEFINE_LEAF_EXPORT(sub_00CC4AC0)
OV_DEFINE_LEAF_EXPORT(sub_00B72370)
OV_DEFINE_EXPORT(sub_00B1F820)
OV_DEFINE_EXPORT(sub_00AD2450)
OV_DEFINE_LEAF_EXPORT(sub_00A50A30)
OV_DEFINE_LEAF_EXPORT(sub_00A50620)
OV_DEFINE_LEAF_EXPORT(sub_00A4B0F0)
OV_DEFINE_LEAF_EXPORT(sub_00A4AEE0)
OV_DEFINE_LEAF_EXPORT(sub_00A50D50)

/* ============================================================================
 * Wave 18 — Pure ARM64 / NEON CPU Acceleration (Main Thread + Havok Workers + Core)
 *
 * 16 simpleperf + PGO-driven native overrides (>320M real gameplay executions):
 *   86. sub_00CE3E00 — NiDX9DataStream vertex attribute packer (0.75% Main, 0 icalls)
 *   87. sub_00C1B1A0 — Havok hkbBlenderGenerator / hkaPose NEON bone blend (0.68% W1, 398 XMM)
 *   88. sub_00D77490 — Havok hkQsTransform translation NEON scale (19.4M PGO, leaf)
 *   89. sub_00486C20 — NiMatrix3::TransposeTimes(out, vec, mat) NEON (27.6M PGO, leaf)
 *   90. sub_004322E0 — Linked-list 32-bit key -> 16-bit value lookup (25.5M PGO, leaf)
 *   91. sub_00E1D3F0 — Havok 64-bit pair quicksort (16.1M PGO, leaf)
 *   92. sub_00A51C20 — BSFixedString::Release atomic CAS fast path (44.3M PGO, REDEFINE)
 *   93. sub_00A511B0 — BSFixedString::~BSFixedString inline CAS fast path (29.7M PGO, REDEFINE)
 *   94. sub_00A51280 — BSFixedString::operator= inline CAS fast path (17.8M PGO, REDEFINE)
 *   95. sub_00F52317 — MSVC CRT memcpy_s -> Bionic NEON memcpy (26.0M PGO, REDEFINE)
 *   96. sub_00F52591 — MSVC CRT _stricmp inline ASCII fast path (16.1M PGO, REDEFINE)
 *   97. sub_00CB1E80 — BSTScatterTable::InsertOrFind fast path (23.8M PGO, REDEFINE)
 *   98. sub_00C937A0 — BSGeometry shader check + 2-slot lock-free PICs (0.96% Main + 21.0M)
 *   99. sub_00CAFDF0 — BSBatchRenderer render-pass execute + 2-slot PICs (0.70% Main)
 *  100. sub_00B1FAE0 — BSCullingProcess bound dispatch + PICs + inline array bump (0.52% Main)
 *  101. sub_00D82FE0 — Havok hkaPose::accessBoneModelSpace NEON (38.7M PGO, 415 XMM)
 * ============================================================================ */

/* 86. sub_00CE3E00 — NiDX9DataStream vertex attribute packer [__cdecl, ret 0] (0.75% Main!) */
static inline void ov_leaf_sub_00CE3E00(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t desc  = ov_rd32(base, esp0 + 4u);

    const uint32_t src_base = ov_rd32(base, desc + 0x14u);
    const uint32_t idx_arr  = ov_rd32(base, desc + 0x0Cu);
    uint32_t       dst_va   = ov_rd32(base, desc + 0x2Cu);
    const uint32_t count    = (uint32_t)ov_rd16(base, desc + 0x08u);
    const uint32_t elem_sz  = ov_rd32(base, desc + 0x20u);
    const uint32_t dst_str  = ov_rd32(base, desc + 0x24u);
    uint32_t       total    = 0u;

    if (__builtin_expect(src_base == 0u, 0)) {
        for (uint32_t i = 0u; i < count; ++i) {
            memset((void*)(base + (uintptr_t)dst_va), 0, elem_sz);
            dst_va += dst_str;
            total  += elem_sz;
        }
    } else if (count != 0u) {
        uint16_t raw_len = (uint16_t)(ov_rd16(base, desc + 0x04u) - 0x18u);
        const uint32_t copy_len = (raw_len > 4u) ? 4u : (uint32_t)raw_len;
        const uint32_t pad_len  = 4u - copy_len;
        const uint32_t src_str  = ov_rd32(base, desc + 0x1Cu);

        if (idx_arr != 0u) {
            const uint16_t* idxs = (const uint16_t*)(base + (uintptr_t)idx_arr);
            if (__builtin_expect(copy_len == 4u, 1)) {
                for (uint32_t i = 0u; i < count; ++i) {
                    const uint32_t s = src_base + (uint32_t)((int32_t)(uint32_t)idxs[i] * (int32_t)src_str);
                    ov_wr32(base, dst_va, ov_rd32(base, s));
                    dst_va += dst_str;
                }
            } else {
                for (uint32_t i = 0u; i < count; ++i) {
                    const uint32_t s = src_base + (uint32_t)((int32_t)(uint32_t)idxs[i] * (int32_t)src_str);
                    uint8_t* dp = (uint8_t*)(base + (uintptr_t)dst_va);
                    memcpy(dp, (const void*)(base + (uintptr_t)s), copy_len);
                    memset(dp + copy_len, 0, pad_len);
                    dst_va += dst_str;
                }
            }
            total = count * elem_sz;
        } else {
            uint32_t s = src_base;
            if (__builtin_expect(copy_len == 4u, 1)) {
                for (uint32_t i = 0u; i < count; ++i) {
                    ov_wr32(base, dst_va, ov_rd32(base, s));
                    s      += src_str;
                    dst_va += dst_str;
                }
            } else {
                for (uint32_t i = 0u; i < count; ++i) {
                    uint8_t* dp = (uint8_t*)(base + (uintptr_t)dst_va);
                    memcpy(dp, (const void*)(base + (uintptr_t)s), copy_len);
                    memset(dp + copy_len, 0, pad_len);
                    s      += src_str;
                    dst_va += dst_str;
                }
            }
            total = count * elem_sz;
        }
    }

    SKYRECOM_REG_EAX(ctx) = total;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 87. sub_00C1B1A0 — Havok hkbBlenderGenerator / hkaPose NEON bone blend [__cdecl, ret 0] (0.68% W1!) */
static __attribute__((always_inline)) inline void ov_hkqs_blend_add_neon(
    float* __restrict dst_qst, const float* __restrict src_qst, float w)
{
#if SKYRECOM_HAS_NEON
    float32x4_t dp = vld1q_f32(dst_qst);
    float32x4_t sp = vld1q_f32(src_qst);
    float32x4_t ds = vld1q_f32(dst_qst + 8);
    float32x4_t ss = vld1q_f32(src_qst + 8);
    float32x4_t dr = vld1q_f32(dst_qst + 4);
    float32x4_t sr = vld1q_f32(src_qst + 4);
    vst1q_f32(dst_qst,     vfmaq_n_f32(dp, sp, w));
    vst1q_f32(dst_qst + 8, vfmaq_n_f32(ds, ss, w));
    float32x4_t prod = vmulq_f32(sr, dr);
    float dot_q = vaddvq_f32(prod);
    /* x86 fcom(0.0, dot_q) -> test ah, 0x41 (C0|C3): if 0.0 <= dot_q or NaN keep +w, else -w */
    float qw = (dot_q < 0.0f) ? -w : w;
    vst1q_f32(dst_qst + 4, vfmaq_n_f32(dr, sr, qw));
#else
    for (int k = 0; k < 4; ++k) dst_qst[k]     += src_qst[k] * w;
    for (int k = 0; k < 4; ++k) dst_qst[8 + k] += src_qst[8 + k] * w;
    float dot_q = src_qst[4]*dst_qst[4] + src_qst[5]*dst_qst[5] + src_qst[6]*dst_qst[6] + src_qst[7]*dst_qst[7];
    float qw = (dot_q < 0.0f) ? -w : w;
    for (int k = 0; k < 4; ++k) dst_qst[4 + k] += src_qst[4 + k] * qw;
#endif
}

static inline void ov_leaf_sub_00C1B1A0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);

    const uint32_t dst_va       = ov_rd32(base, esp0 + 0x04u);
    const uint32_t dstw_va      = ov_rd32(base, esp0 + 0x08u);
    const uint32_t dstmask_va   = ov_rd32(base, esp0 + 0x0Cu);
    const uint32_t srcmask_va   = ov_rd32(base, esp0 + 0x10u);
    const uint32_t outflag_va   = ov_rd32(base, esp0 + 0x14u);
    const int32_t  num_bones    = (int32_t)ov_rd32(base, esp0 + 0x18u);
    const uint32_t src_va       = ov_rd32(base, esp0 + 0x1Cu);
    uint32_t       w_bits       = ov_rd32(base, esp0 + 0x20u);
    float          weight;
    memcpy(&weight, &w_bits, 4u);
    const uint32_t perbonew_va  = ov_rd32(base, esp0 + 0x24u);
    int32_t        num_perbonew = (int32_t)ov_rd32(base, esp0 + 0x28u);

    if (num_bones < num_perbonew) num_perbonew = num_bones;

    const uint32_t* src_bits = (const uint32_t*)(base + (uintptr_t)ov_rd32(base, srcmask_va));
    float*       dst_qst  = (float*)(base + (uintptr_t)dst_va);
    const float* src_qst  = (const float*)(base + (uintptr_t)src_va);
    float*       dst_w    = (float*)(base + (uintptr_t)dstw_va);
    const float* pb_w     = perbonew_va ? (const float*)(base + (uintptr_t)perbonew_va) : NULL;

    const uint32_t all_valid = (src_bits[num_bones >> 5] >> (num_bones & 31)) & 1u;
    if (all_valid != 0u) {
        int32_t i = 0;
        for (; i < num_perbonew; ++i) {
            const float w = pb_w[i] * weight;
            ov_hkqs_blend_add_neon(dst_qst + (size_t)i * 12u, src_qst + (size_t)i * 12u, w);
            dst_w[i] += w;
        }
        for (; i < num_bones; ++i) {
            ov_hkqs_blend_add_neon(dst_qst + (size_t)i * 12u, src_qst + (size_t)i * 12u, weight);
            dst_w[i] += weight;
        }
        *(uint8_t*)(base + (uintptr_t)outflag_va) |= 1u;
    } else {
        const int32_t num_words = (int32_t)ov_rd32(base, srcmask_va + 4u);
        const int32_t max_bits  = (int32_t)ov_rd32(base, srcmask_va + 0x0Cu);
        uint32_t*     dst_bits  = (uint32_t*)(base + (uintptr_t)ov_rd32(base, dstmask_va));
        int32_t       bit_base  = 0;
        for (int32_t wi = 0; wi < num_words; ++wi) {
            const uint32_t word = src_bits[wi];
            for (int32_t bi = 0; bi < 4; ++bi) {
                if (bit_base >= max_bits) break;
                const uint32_t byte_mask = (word >> (bi * 8)) & 0xFFu;
                const int32_t  chunk_end = bit_base + 8;
                if (byte_mask == 0xFFu) {
                    const int32_t end_pb = (num_perbonew < chunk_end) ? num_perbonew : chunk_end;
                    const int32_t end_nb = (num_bones    < chunk_end) ? num_bones    : chunk_end;
                    int32_t i = bit_base;
                    for (; i < end_pb; ++i) {
                        const float w = pb_w[i] * weight;
                        ov_hkqs_blend_add_neon(dst_qst + (size_t)i * 12u, src_qst + (size_t)i * 12u, w);
                        dst_w[i] += w;
                        dst_bits[i >> 5] |= (1u << (i & 31));
                    }
                    for (; i < end_nb; ++i) {
                        ov_hkqs_blend_add_neon(dst_qst + (size_t)i * 12u, src_qst + (size_t)i * 12u, weight);
                        dst_w[i] += weight;
                        dst_bits[i >> 5] |= (1u << (i & 31));
                    }
                } else if (byte_mask != 0u) {
                    const int32_t end_nb = (num_bones < chunk_end) ? num_bones : chunk_end;
                    for (int32_t i = bit_base; i < end_nb; ++i) {
                        if ((byte_mask >> (i - bit_base)) & 1u) {
                            const float w = (i < num_perbonew) ? (pb_w[i] * weight) : weight;
                            ov_hkqs_blend_add_neon(dst_qst + (size_t)i * 12u, src_qst + (size_t)i * 12u, w);
                            dst_w[i] += w;
                            dst_bits[i >> 5] |= (1u << (i & 31));
                        }
                    }
                }
                bit_base = chunk_end;
            }
        }
    }

    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 88. sub_00D77490 — Havok hkQsTransform translation NEON scale [__cdecl, ret 0] (19.4M PGO!) */
static inline void ov_leaf_sub_00D77490(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const int32_t  count = (int32_t)ov_rd32(base, esp0 + 12u);
    if (__builtin_expect(count > 0, 1)) {
        const uint32_t s_bits = ov_rd32(base, esp0 + 4u);
        float scale;
        memcpy(&scale, &s_bits, 4u);
        float* ptr = (float*)(base + (uintptr_t)ov_rd32(base, esp0 + 8u));
#if SKYRECOM_HAS_NEON
        float32x4_t vs = vdupq_n_f32(scale);
        for (int32_t i = 0; i < count; ++i, ptr += 12) {
            vst1q_f32(ptr, vmulq_f32(vld1q_f32(ptr), vs));
        }
#else
        for (int32_t i = 0; i < count; ++i, ptr += 12) {
            ptr[0] *= scale; ptr[1] *= scale; ptr[2] *= scale; ptr[3] *= scale;
        }
#endif
    }
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 89. sub_00486C20 — NiMatrix3::TransposeTimes(out, vec, mat) [__cdecl, ret 0] (27.6M PGO!)
 * Replaces 36-byte guest stack scratchpad + sub_004488B0(Transpose) + sub_00474CD0(Mat*Vec) with 3 NEON FMAs! */
static inline void ov_leaf_sub_00486C20(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t out_va  = ov_rd32(base, esp0 + 4u);
    const uint32_t vec_va  = ov_rd32(base, esp0 + 8u);
    const uint32_t mat_va  = ov_rd32(base, esp0 + 12u);

    const float* m = (const float*)(base + (uintptr_t)mat_va);
    const float* v = (const float*)(base + (uintptr_t)vec_va);
    float* out     = (float*)(base + (uintptr_t)out_va);
    const float vx = v[0], vy = v[1], vz = v[2];
#if SKYRECOM_HAS_NEON
    float32x4_t r0 = { m[0], m[1], m[2], 0.0f };
    float32x4_t r1 = { m[3], m[4], m[5], 0.0f };
    float32x4_t r2 = { m[6], m[7], m[8], 0.0f };
    float32x4_t r  = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(r0, vx), r1, vy), r2, vz);
    out[0] = vgetq_lane_f32(r, 0);
    out[1] = vgetq_lane_f32(r, 1);
    out[2] = vgetq_lane_f32(r, 2);
#else
    const float o0 = m[0] * vx + m[3] * vy + m[6] * vz;
    const float o1 = m[1] * vx + m[4] * vy + m[7] * vz;
    const float o2 = m[2] * vx + m[5] * vy + m[8] * vz;
    out[0] = o0; out[1] = o1; out[2] = o2;
#endif
    SKYRECOM_REG_EAX(ctx) = out_va;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 90. sub_004322E0 — Linked-list 32-bit key -> 16-bit value lookup [__thiscall, ret 4] (25.5M PGO!) */
static inline void ov_leaf_sub_004322E0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t key   = ov_rd32(base, esp0 + 4u);
    uint32_t node        = SKYRECOM_REG_ECX(ctx) + 0xC0u;
    while (node != 0u) {
        const uint32_t entry = ov_rd32(base, node);
        if (entry == 0u) break;
        if (ov_rd32(base, entry) == key) {
            SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFF0000u) | (uint32_t)ov_rd16(base, entry + 4u);
            SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
            return;
        }
        node = ov_rd32(base, node + 4u);
    }
    SKYRECOM_REG_EAX(ctx) = 0u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 91. sub_00E1D3F0 — Havok 64-bit pair quicksort [__cdecl, ret 0] (16.1M PGO!) */
static void ov_quicksort_u32pair(uint32_t* arr, int32_t lo, int32_t hi) {
    while (lo < hi) {
        const int32_t  mid   = (lo + hi) >> 1;
        const uint64_t pivot = ((uint64_t)arr[(size_t)mid * 2u] << 32) | (uint64_t)arr[(size_t)mid * 2u + 1u];
        int32_t i = lo;
        int32_t j = hi;
        for (;;) {
            while ((((uint64_t)arr[(size_t)i * 2u] << 32) | (uint64_t)arr[(size_t)i * 2u + 1u]) < pivot) ++i;
            while (pivot < (((uint64_t)arr[(size_t)j * 2u] << 32) | (uint64_t)arr[(size_t)j * 2u + 1u])) --j;
            if (j < i) break;
            if (j != i) {
                const uint32_t a0 = arr[(size_t)i * 2u],     a1 = arr[(size_t)i * 2u + 1u];
                arr[(size_t)i * 2u]     = arr[(size_t)j * 2u];
                arr[(size_t)i * 2u + 1u] = arr[(size_t)j * 2u + 1u];
                arr[(size_t)j * 2u]     = a0;
                arr[(size_t)j * 2u + 1u] = a1;
            }
            ++i;
            --j;
            if (i > j) break;
        }
        if (lo < j) ov_quicksort_u32pair(arr, lo, j);
        lo = i;
    }
}

static inline void ov_leaf_sub_00E1D3F0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t arr_va = ov_rd32(base, esp0 + 4u);
    const int32_t  lo     = (int32_t)ov_rd32(base, esp0 + 8u);
    const int32_t  hi     = (int32_t)ov_rd32(base, esp0 + 12u);
    if (__builtin_expect(arr_va != 0u && lo <= hi, 1)) {
        ov_quicksort_u32pair((uint32_t*)(base + (uintptr_t)arr_va), lo, hi);
    }
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* Shared BSFixedString atomic release fast-path helper (returns 1 if handled, 0 if cnt==1/uninit -> _orig) */
static __attribute__((always_inline)) inline int ov_bsfixedstring_try_fast_release(uintptr_t base, uint32_t str_va) {
    if (str_va == 0u) return 1;
    if (__builtin_expect((ov_rd8(base, 0x01B8AF9Cu) & 1u) == 0u, 0)) return 0;
    if (__builtin_expect(ov_rd8(base, 0x01B8AF98u) == 0u, 0)) return 1;
    uint32_t* refp = (uint32_t*)(base + (uintptr_t)(str_va - 0x0Cu + 4u));
    uint32_t cur = __atomic_load_n(refp, __ATOMIC_RELAXED);
    for (;;) {
        const uint32_t cnt = cur & 0x7FFFu;
        if (cnt >= 0x7FFFu) return 1; /* Pinned/eternal string */
        if (cnt == 1u) return 0;      /* Last reference -> cold unlink & free in _orig */
        if (__builtin_expect(__atomic_compare_exchange_n(refp, &cur, cur - 1u, 1,
                                                         __ATOMIC_SEQ_CST, __ATOMIC_RELAXED), 1)) {
            return 1;
        }
    }
}

/* 92. sub_00A51C20 — BSFixedString::Release(const char** pStr) [__cdecl, ret 0] (44.3M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00A51C20) {
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t pstr_va = ov_rd32(base, l_esp + 4u);
    const uint32_t str_va  = ov_rd32(base, pstr_va);
    if (__builtin_expect(ov_bsfixedstring_try_fast_release(base, str_va), 1)) {
        ov_wr32(base, pstr_va, 0u);
        return (skyrecom_gpr8_t){ l_eax, l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A51C20_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 93. sub_00A511B0 — BSFixedString::~BSFixedString() [__thiscall, ret 0] (29.7M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00A511B0) {
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t str_va = ov_rd32(base, l_ecx);
    if (__builtin_expect(ov_bsfixedstring_try_fast_release(base, str_va), 1)) {
        ov_wr32(base, l_ecx, 0u);
        return (skyrecom_gpr8_t){ l_eax, l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A511B0_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 94. sub_00A51280 — BSFixedString::operator=(const BSFixedString&) [__thiscall, ret 4] (17.8M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00A51280) {
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t rhs_va  = ov_rd32(base, l_esp + 4u);
    const uint32_t new_str = ov_rd32(base, rhs_va);
    const uint32_t old_str = ov_rd32(base, l_ecx);
    if (new_str == old_str) {
        return (skyrecom_gpr8_t){ l_ecx, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
    }
    if (__builtin_expect(ov_bsfixedstring_try_fast_release(base, old_str), 1)) {
        if (new_str != 0u) {
            ov_bsfixedstring_inc_ref(base, new_str - 0x0Cu);
        }
        ov_wr32(base, l_ecx, new_str);
        return (skyrecom_gpr8_t){ l_ecx, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00A51280_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 95. sub_00F52317 — MSVC CRT memcpy_s [__cdecl, ret 0] (26.0M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00F52317) {
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t dst_va = ov_rd32(base, l_esp + 4u);
    const uint32_t dst_sz = ov_rd32(base, l_esp + 8u);
    const uint32_t src_va = ov_rd32(base, l_esp + 12u);
    const uint32_t count  = ov_rd32(base, l_esp + 16u);
    if (count == 0u) {
        return (skyrecom_gpr8_t){ 0u, l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
    }
    if (__builtin_expect(dst_va != 0u && src_va != 0u && dst_sz >= count, 1)) {
        memcpy((void*)(base + (uintptr_t)dst_va), (const void*)(base + (uintptr_t)src_va), count);
        return (skyrecom_gpr8_t){ 0u, l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00F52317_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 96. sub_00F52591 — MSVC CRT _stricmp [__cdecl, ret 0] (16.1M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00F52591) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t a_va  = ov_rd32(base, l_esp + 4u);
    const uint32_t b_va  = ov_rd32(base, l_esp + 8u);
    if (__builtin_expect(ov_rd32(base, 0x01BBEBC0u) == 0u && a_va != 0u && b_va != 0u, 1)) {
        const uint8_t* a = (const uint8_t*)(base + (uintptr_t)a_va);
        const uint8_t* b = (const uint8_t*)(base + (uintptr_t)b_va);
        uint32_t ca, cb;
        do {
            ca = *a++;
            cb = *b++;
            if (ca != cb) {
                if ((uint32_t)(ca - 0x41u) <= 25u) ca += 0x20u;
                if ((uint32_t)(cb - 0x41u) <= 25u) cb += 0x20u;
                if (ca != cb) break;
            }
        } while (ca != 0u);
        return (skyrecom_gpr8_t){ (uint32_t)((int32_t)ca - (int32_t)cb), l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00F52591_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 97. sub_00CB1E80 — BSTScatterTable::InsertOrFind [__thiscall, ret 0x14] (23.8M PGO!, REDEFINE) */
SKYRECOM_AOT_DECL(sub_00CB1E80) {
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t tbl_va  = ov_rd32(base, l_esp + 4u);
    if (__builtin_expect(tbl_va == 0u, 0)) {
        return (skyrecom_gpr8_t){ 0u, l_ecx, l_edx, l_ebx, l_esp + 24u, l_ebp, l_esi, l_edi };
    }
    const uint32_t hash    = ov_rd32(base, l_esp + 8u);
    const uint32_t key_ptr = ov_rd32(base, l_esp + 12u);
    const uint32_t val_ptr = ov_rd32(base, l_esp + 16u);
    const uint32_t out_ptr = ov_rd32(base, l_esp + 20u);
    const uint32_t mask    = ov_rd32(base, l_ecx + 4u) - 1u;
    const uint32_t slot_va = tbl_va + (hash & mask) * 12u;
    const uint32_t next0   = ov_rd32(base, slot_va + 8u);
    if (next0 == 0u) {
        ov_wr32(base, slot_va,      ov_rd32(base, key_ptr));
        ov_wr32(base, slot_va + 4u, ov_rd32(base, val_ptr));
        ov_wr32(base, slot_va + 8u, ov_rd32(base, l_ecx + 0x10u));
        ov_wr32(base, l_ecx + 8u,   ov_rd32(base, l_ecx + 8u) - 1u);
        return (skyrecom_gpr8_t){ 1u, l_ecx, l_edx, l_ebx, l_esp + 24u, l_ebp, l_esi, l_edi };
    }
    const uint32_t key      = ov_rd32(base, key_ptr);
    const uint32_t sentinel = ov_rd32(base, l_ecx + 0x10u);
    uint32_t cur = slot_va;
    for (;;) {
        if (ov_rd32(base, cur) == key) {
            ov_wr32(base, out_ptr, ov_rd32(base, cur + 4u));
            return (skyrecom_gpr8_t){ 0xFFFFFFFFu, l_ecx, l_edx, l_ebx, l_esp + 24u, l_ebp, l_esi, l_edi };
        }
        cur = ov_rd32(base, cur + 8u);
        if (cur == sentinel) break;
    }
    SKYRECOM_CPU_CONTEXT* const _c = skyrecom_cpu_ctx();
    _c->r_eax = l_eax; _c->r_ecx = l_ecx; _c->r_edx = l_edx; _c->r_ebx = l_ebx;
    _c->r_esp = l_esp; _c->r_ebp = l_ebp; _c->r_esi = l_esi; _c->r_edi = l_edi;
    OV_CALL_AOT(sub_00CB1E80_orig);
    return (skyrecom_gpr8_t){
        _c->r_eax, _c->r_ecx, _c->r_edx, _c->r_ebx,
        _c->r_esp, _c->r_ebp, _c->r_esi, _c->r_edi
    };
}

/* 98. sub_00C937A0 — BSGeometry shader property check + indirect dispatch [__thiscall, ret 4] (0.96% Main!) */
static uint64_t s_c937a0_rtti_s0 = 0u, s_c937a0_rtti_s1 = 0u;
static uint64_t s_c937a0_disp_s0 = 0u, s_c937a0_disp_s1 = 0u;

static inline void ov_body_sub_00C937A0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t  esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t  s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t  this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t  geom   = ov_rd32(base, esp0 + 4u);
    const uint32_t  prop   = ov_rd32(base, geom + 0xB4u);
    const uint32_t  call_esp = esp0 - 24u;

    if (prop != 0u) {
        const uint32_t vtbl = ov_rd32(base, prop);
        const uint32_t fn_va = ov_rd32(base, vtbl + 8u);
        recomp_func_t fn = ov_resolve_pic(&s_c937a0_rtti_s0, &s_c937a0_rtti_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp, 0xDEAD0000u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = prop;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00C937A0u, 1, "sub_00C937A0: rtti");
        }
        if (SKYRECOM_REG_EAX(ctx) == 0x01B924D8u && ov_rd8(base, prop + 0x40u) == 0u) {
            SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
            SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
            SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
            return;
        }
    }

    const uint32_t sh_prop = ov_rd32(base, geom + 0xACu);
    if (sh_prop == 0u) {
        SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
        SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    const uint32_t mode   = ov_rd32(base, this_v + 0x1A8u);
    const uint32_t tgt_va = ov_rd32(base, mode * 4u + 0x01BA83E0u);
    recomp_func_t  fn2    = ov_resolve_pic(&s_c937a0_disp_s0, &s_c937a0_disp_s1, tgt_va);
    if (__builtin_expect(fn2 != NULL, 1)) {
        ov_wr32(base, call_esp,       0xDEAD0000u);
        ov_wr32(base, call_esp + 4u,  this_v);
        ov_wr32(base, call_esp + 8u,  geom);
        ov_wr32(base, call_esp + 12u, sh_prop);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        OV_CALL_AOT(fn2);
    } else {
        skyrecom_fatal_unresolved_target(tgt_va, 0x00C937A0u, 1, "sub_00C937A0: dispatch");
    }

    const uint32_t pass_mask = ov_rd32(base, this_v + 0x1B4u);
    const uint32_t pass_idx  = ov_rd32(base, this_v + 0x1B0u);
    const uint32_t sh_prop2  = ov_rd32(base, geom + 0xACu);
    if (pass_idx != 0u) {
        const uint32_t sub = ov_rd32(base, sh_prop2 + 0x38u);
        if (sub != 0u) {
            if (pass_idx == 0xFFFFu) {
                const uint32_t prev = ov_rd32(base, sub + 0x10u);
                ov_wr32(base, sub + 0x10u, 0u);
                if (prev != 0u) {
                    ov_wr32(base, sh_prop2 + 0x1Cu, 0x7FFFFFFFu);
                }
            } else {
                ov_wr32(base, sub + 0x10u, ov_rd32(base, sub + 0x10u) | pass_mask);
            }
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 99. sub_00CAFDF0 — BSBatchRenderer render-pass execute + 2-slot PICs [__cdecl, ret 0] (0.70% Main!) */
static uint64_t s_cafdf0_geom_s0 = 0u, s_cafdf0_geom_s1 = 0u;
static uint64_t s_cafdf0_shdr_s0 = 0u, s_cafdf0_shdr_s1 = 0u;

static inline void ov_body_sub_00CAFDF0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t  esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t  s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;

    const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
    const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
    const uint32_t tls_obj = ov_rd32(base, tls_arr + tls_idx * 4u);
    const uint32_t old_tag = ov_rd32(base, tls_obj + 0x4ACu);
    const uint32_t rend    = ov_rd32(base, 0x01B913F0u);
    const uint32_t pass    = ov_rd32(base, esp0 + 4u);
    ov_wr32(base, tls_obj + 0x4ACu, 0x1Au);

    const uint8_t  flag10  = ov_rd8(base, pass + 0x10u);
    const uint32_t shader  = ov_rd32(base, pass);
    const uint32_t geom    = ov_rd32(base, pass + 8u);
    const uint32_t geom_b0 = ov_rd32(base, geom + 0xB0u);
    if (flag10 == 0x0Bu) {
        ov_wr8(base, geom + 0x100u, 1u);
    }

    const uint32_t call_esp = esp0 - 40u;
    /* 1. sub_00CEC590(this=rend->64C, rend->650, geom_b0, 0, 0, 0, 0) [__thiscall, ret 0x18] */
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  ov_rd32(base, rend + 0x650u));
    ov_wr32(base, call_esp + 8u,  geom_b0);
    ov_wr32(base, call_esp + 12u, 0u);
    ov_wr32(base, call_esp + 16u, 0u);
    ov_wr32(base, call_esp + 20u, 0u);
    ov_wr32(base, call_esp + 24u, 0u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = ov_rd32(base, rend + 0x64Cu);
    OV_CALL_AOT(sub_00CEC590);

    /* 2. sub_00CB1B90(pass, shader, arg2, arg1) [__cdecl, ret 0] */
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  pass);
    ov_wr32(base, call_esp + 8u,  shader);
    ov_wr32(base, call_esp + 12u, ov_rd32(base, esp0 + 12u));
    ov_wr32(base, call_esp + 16u, ov_rd32(base, esp0 + 8u));
    SKYRECOM_REG_ESP(ctx) = call_esp;
    OV_CALL_AOT(sub_00CB1B90);

    /* 3. sub_00CD7C20(this=rend, shader->10, geom_b0) [__thiscall, ret 8] */
    ov_wr32(base, call_esp,      0xDEAD0000u);
    ov_wr32(base, call_esp + 4u, ov_rd32(base, shader + 0x10u));
    ov_wr32(base, call_esp + 8u, geom_b0);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = rend;
    OV_CALL_AOT(sub_00CD7C20);

    /* 4. geom->vtable[0xD4](rend) [__thiscall, ret 4] */
    {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, geom) + 0xD4u);
        recomp_func_t fn = ov_resolve_pic(&s_cafdf0_geom_s0, &s_cafdf0_geom_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, rend);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = geom;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00CAFDF0u, 1, "sub_00CAFDF0: geom vD4");
        }
    }

    /* 5. shader->vtable[0x60](pass) [__thiscall, ret 4] */
    {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, shader) + 0x60u);
        recomp_func_t fn = ov_resolve_pic(&s_cafdf0_shdr_s0, &s_cafdf0_shdr_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, pass);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = shader;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00CAFDF0u, 1, "sub_00CAFDF0: shader v60");
        }
    }

    if (ov_rd8(base, pass + 0x10u) == 0x0Bu) {
        ov_wr8(base, geom + 0x100u, 0u);
    }
    ov_wr32(base, tls_obj + 0x4ACu, old_tag);

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 100. sub_00B1FAE0 — BSCullingProcess bound dispatch + PICs + inline array bump [__thiscall, ret 4] (0.52% Main!) */
static uint64_t s_b1fae0_v1c_s0 = 0u, s_b1fae0_v1c_s1 = 0u;
static uint64_t s_b1fae0_v50_s0 = 0u, s_b1fae0_v50_s1 = 0u;

static inline void ov_body_sub_00B1FAE0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t  esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t  s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t  this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t  obj_va = ov_rd32(base, esp0 + 4u);
    const uint32_t  call_esp = esp0 - 32u;

    const uint32_t fn1_va = ov_rd32(base, ov_rd32(base, obj_va) + 0x1Cu);
    recomp_func_t  fn1    = ov_resolve_pic(&s_b1fae0_v1c_s0, &s_b1fae0_v1c_s1, fn1_va);
    if (__builtin_expect(fn1 != NULL, 1)) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = obj_va;
        OV_CALL_AOT(fn1);
    } else {
        skyrecom_fatal_unresolved_target(fn1_va, 0x00B1FAE0u, 1, "sub_00B1FAE0: v1C");
    }

    const uint32_t res = SKYRECOM_REG_EAX(ctx);
    if (res != 0u) {
        const uint32_t fn2_va = ov_rd32(base, ov_rd32(base, this_v) + 0x50u);
        recomp_func_t  fn2    = ov_resolve_pic(&s_b1fae0_v50_s0, &s_b1fae0_v50_s1, fn2_va);
        if (__builtin_expect(fn2 != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, res);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn2);
        } else {
            skyrecom_fatal_unresolved_target(fn2_va, 0x00B1FAE0u, 1, "sub_00B1FAE0: v50");
        }
    } else {
        const uint32_t arr_va = this_v + 0x170u;
        const uint32_t cap    = ov_rd32(base, arr_va + 4u);
        const uint32_t cur    = ov_rd32(base, arr_va + 8u);
        uint32_t idx;
        if (__builtin_expect(cur < cap, 1)) {
            ov_wr32(base, arr_va + 8u, cur + 1u);
            idx = cur;
        } else {
            const uint32_t tmp_va = call_esp + 16u;
            ov_wr32(base, tmp_va,         0x01077640u);
            ov_wr32(base, tmp_va + 4u,    arr_va);
            ov_wr32(base, call_esp,       0xDEAD0000u);
            ov_wr32(base, call_esp + 4u,  tmp_va);
            ov_wr32(base, call_esp + 8u,  cap);
            ov_wr32(base, call_esp + 12u, 4u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = arr_va + 8u;
            OV_CALL_AOT(sub_00A49B80);
            idx = SKYRECOM_REG_EAX(ctx);
        }
        if (__builtin_expect(idx != 0xFFFFFFFFu, 1)) {
            const uint32_t slot = ov_rd32(base, arr_va) + idx * 4u;
            if (slot != 0u) ov_wr32(base, slot, obj_va);
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 101. sub_00D82FE0 — Havok hkaPose::accessBoneModelSpace NEON [__thiscall, ret 8] (38.7M PGO, 415 XMM!) */
static __attribute__((always_inline)) inline void ov_hkqs_set_mul_inv_neon(
    float* __restrict out_local, const float* __restrict parent_model, const float* __restrict child_model)
{
    const float* pp = parent_model;
    const float* pq = parent_model + 4;
    const float* ps = parent_model + 8;
    const float* cp = child_model;
    const float* cq = child_model + 4;
    const float* cs = child_model + 8;

    /* q_inv = (-pq.x, -pq.y, -pq.z, pq.w) */
    const float qinv[4] = { -pq[0], -pq[1], -pq[2], pq[3] };
    const float qw = pq[3];
    const float qw2_mhalf = qw * qw - 0.5f;

    /* inv_pos = -rotate(q_inv, pp) = -2 * (dot3(pp, pq)*pq + (qw^2 - 0.5)*pp + qw*cross(pp, pq)) */
    const float dot_p = pp[0]*pq[0] + pp[1]*pq[1] + pp[2]*pq[2];
    const float cx1 = pp[1]*pq[2] - pp[2]*pq[1];
    const float cy1 = pp[2]*pq[0] - pp[0]*pq[2];
    const float cz1 = pp[0]*pq[1] - pp[1]*pq[0];
    const float ipx = -2.0f * (dot_p * pq[0] + qw2_mhalf * pp[0] + qw * cx1);
    const float ipy = -2.0f * (dot_p * pq[1] + qw2_mhalf * pp[1] + qw * cy1);
    const float ipz = -2.0f * (dot_p * pq[2] + qw2_mhalf * pp[2] + qw * cz1);
    const float ipw = -2.0f * (dot_p * pq[3] + qw2_mhalf * pp[3]);

    /* rot_child = rotate(q_inv, cp) = 2 * (dot3(cp, q_inv)*q_inv + (qw^2 - 0.5)*cp + qw*cross(q_inv, cp)) */
    const float dot_c = cp[0]*qinv[0] + cp[1]*qinv[1] + cp[2]*qinv[2];
    const float cx2 = qinv[1]*cp[2] - qinv[2]*cp[1];
    const float cy2 = qinv[2]*cp[0] - qinv[0]*cp[2];
    const float cz2 = qinv[0]*cp[1] - qinv[1]*cp[0];
    out_local[0] = 2.0f * (dot_c * qinv[0] + qw2_mhalf * cp[0] + qw * cx2) + ipx;
    out_local[1] = 2.0f * (dot_c * qinv[1] + qw2_mhalf * cp[1] + qw * cy2) + ipy;
    out_local[2] = 2.0f * (dot_c * qinv[2] + qw2_mhalf * cp[2] + qw * cz2) + ipz;
    out_local[3] = 2.0f * (dot_c * qinv[3] + qw2_mhalf * cp[3])            + ipw;

    /* local_rot = q_inv * child_rot (inline, zero sub_0064BBC0 call!) */
    ov_quat_mul_f32(out_local + 4, qinv, cq);

    /* local_scale = child_scale * (1/ps.x, 1/ps.y, 1/ps.z, 0.0) */
    out_local[8]  = cs[0] / ps[0];
    out_local[9]  = cs[1] / ps[1];
    out_local[10] = cs[2] / ps[2];
    out_local[11] = 0.0f;
}

static inline void ov_body_sub_00D82FE0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base     = OV_MEM_BASE;
    const uint32_t  esp0     = SKYRECOM_REG_ESP(ctx);
    const uint32_t  s_ebx    = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t  this_va  = SKYRECOM_REG_ECX(ctx);
    const int32_t   bone_idx = (int32_t)ov_rd32(base, esp0 + 4u);
    const uint32_t  prop_mod = ov_rd32(base, esp0 + 8u);
    const uint32_t  call_esp = esp0 - 16u;

    const uint32_t skel_va   = ov_rd32(base, this_va);
    const int32_t  num_bones = (int32_t)ov_rd32(base, skel_va + 0x1Cu);
    const uint32_t par_va    = ov_rd32(base, skel_va + 0x0Cu);
    const int16_t* parents   = (const int16_t*)(base + (uintptr_t)par_va);

    if (prop_mod == 0u) {
        for (int32_t i = bone_idx + 1; i < num_bones; ++i) {
            if ((int32_t)parents[i] == bone_idx) {
                uint32_t flg_va = ov_rd32(base, this_va + 0x1Cu);
                if (ov_rd8(base, flg_va + (uint32_t)i * 4u) & 2u) {
                    ov_wr32(base, call_esp,      0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u, (uint32_t)i);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = this_va;
                    OV_CALL_AOT(sub_00D822B0);
                    flg_va = ov_rd32(base, this_va + 0x1Cu);
                }
                ov_wr32(base, flg_va + (uint32_t)i * 4u, 1u);
                ov_wr8(base, this_va + 0x29u, 0u);
            }
        }
    } else {
        uint32_t flg_va = ov_rd32(base, this_va + 0x1Cu);
        ov_wr32(base, flg_va + (uint32_t)bone_idx * 4u, ov_rd32(base, flg_va + (uint32_t)bone_idx * 4u) | 4u);
        for (int32_t i = bone_idx + 1; i < num_bones; ++i) {
            const int16_t p = parents[i];
            if (p != -1) {
                flg_va = ov_rd32(base, this_va + 0x1Cu);
                if (ov_rd8(base, flg_va + (uint32_t)(int32_t)p * 4u) & 4u) {
                    if (ov_rd8(base, flg_va + (uint32_t)i * 4u) & 1u) {
                        const uint32_t model_arr = ov_rd32(base, this_va + 0x10u);
                        uint32_t parent_m_va;
                        if (ov_rd8(base, flg_va + (uint32_t)(int32_t)p * 4u) & 2u) {
                            ov_wr32(base, call_esp,      0xDEAD0000u);
                            ov_wr32(base, call_esp + 4u, (uint32_t)(int32_t)p);
                            SKYRECOM_REG_ESP(ctx) = call_esp;
                            SKYRECOM_REG_ECX(ctx) = this_va;
                            OV_CALL_AOT(sub_00D822B0);
                            parent_m_va = SKYRECOM_REG_EAX(ctx);
                        } else {
                            parent_m_va = model_arr + (uint32_t)(int32_t)p * 48u;
                        }
                        const uint32_t local_arr = ov_rd32(base, this_va + 0x04u);
                        ov_hkqs_set_mul_inv_neon(
                            (float*)(base + (uintptr_t)(local_arr + (uint32_t)i * 48u)),
                            (const float*)(base + (uintptr_t)parent_m_va),
                            (const float*)(base + (uintptr_t)(model_arr + (uint32_t)i * 48u)));
                        flg_va = ov_rd32(base, this_va + 0x1Cu);
                        ov_wr32(base, flg_va + (uint32_t)i * 4u, ov_rd32(base, flg_va + (uint32_t)i * 4u) & ~1u);
                    }
                    ov_wr32(base, flg_va + (uint32_t)i * 4u, ov_rd32(base, flg_va + (uint32_t)i * 4u) | 4u);
                    ov_wr8(base, this_va + 0x28u, 0u);
                }
            }
        }
        flg_va = ov_rd32(base, this_va + 0x1Cu);
        uint32_t* flgs = (uint32_t*)(base + (uintptr_t)flg_va);
        for (int32_t i = bone_idx + 1; i < num_bones; ++i) {
            if (flgs[i] & 4u) flgs[i] = (flgs[i] & ~4u) | 2u;
        }
    }

    uint32_t flg_va = ov_rd32(base, this_va + 0x1Cu);
    if (ov_rd8(base, flg_va + (uint32_t)bone_idx * 4u) & 2u) {
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, (uint32_t)bone_idx);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = this_va;
        OV_CALL_AOT(sub_00D822B0);
        flg_va = ov_rd32(base, this_va + 0x1Cu);
    }
    ov_wr32(base, flg_va + (uint32_t)bone_idx * 4u, 1u);
    ov_wr8(base, this_va + 0x29u, 0u);

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = ov_rd32(base, this_va + 0x10u) + (uint32_t)bone_idx * 48u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* Wave 18 exports */
OV_DEFINE_LEAF_EXPORT(sub_00CE3E00)
OV_DEFINE_LEAF_EXPORT(sub_00C1B1A0)
OV_DEFINE_LEAF_EXPORT(sub_00D77490)
OV_DEFINE_LEAF_EXPORT(sub_00486C20)
OV_DEFINE_LEAF_EXPORT(sub_004322E0)
OV_DEFINE_LEAF_EXPORT(sub_00E1D3F0)
OV_DEFINE_EXPORT(sub_00C937A0)
OV_DEFINE_EXPORT(sub_00CAFDF0)
OV_DEFINE_EXPORT(sub_00B1FAE0)
OV_DEFINE_EXPORT(sub_00D82FE0)

/* ============================================================================
 * Wave 19 — 10.5-Min Live simpleperf CPU Acceleration (Main + Workers + AI O(1))
 *
 * 13 new native ARM64 / NEON / PIC overrides (#102-#114) + #47 upgrade:
 *  102. sub_00C6EF20 — Render-pass freelist pop + sub_00CB6470 (0.46% Main)
 *  103. sub_00AAE1D0 — NiNode::GetObjectByName + 2-slot PIC (0.65% Main)
 *  104. sub_00C92D40 — BSShaderAccumulator pass enqueue + 2 PICs (0.72% Main)
 *  105. sub_00B1F9B0 — BSCullingProcess::AppendToVisibleArray inline bump (0.73% Main)
 *  106. sub_00C76A60 — Recursive NiAVObject tree check + 3 PICs (0.65% Main)
 *  107. sub_00B07F40 — BSCullingProcess::Process wrapper + 2 PICs (0.43% Main)
 *  108. sub_00AB53E0 — Tail vtable[0x88] dispatch + 2-slot PIC (0.55% Workers)
 *  109. sub_00406580 — BSTScatterTable insert loop (0.46% Workers)
 *  110. sub_004A9180 — BSPointerHandle::GetPtr lookup + atomic dec + PIC (0.83% Workers)
 *  111. sub_004C2C80 — Visibility/bound check + PIC + native float (0.72% Workers)
 *  112. sub_00AADD00 — NiNode::UpdateWorldBound + 2 PICs + 16B copy (0.94% Workers)
 *  113. sub_00AADB00 — NiNode::UpdateSelectedDownwardPass + 3 PICs (1.09% Workers)
 *  114. sub_0074FFC0 — AI ProcessLists O(N^2) -> O(1) hash-set dedup (1.68% Workers, REDEFINE)
 * ============================================================================ */

/* 102. sub_00C6EF20 — Render-pass freelist pop [__thiscall, ret 4] (0.46% Main) */
static inline void ov_body_sub_00C6EF20(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t pool  = SKYRECOM_REG_ECX(ctx);
    const uint32_t dst_p = ov_rd32(base, esp0 + 4u);
    const uint32_t node  = ov_rd32(base, pool);
    ov_wr32(base, pool, ov_rd32(base, node + 0x18u));

    const uint32_t call_esp = esp0 - 16u;
    ov_wr32(base, call_esp,      0xDEAD0000u);
    ov_wr32(base, call_esp + 4u, ov_rd32(base, dst_p));
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = node;
    OV_CALL_AOT(sub_00CB6470);

    ov_wr32(base, dst_p, node);
    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = node;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 103. sub_00AAE1D0 — NiNode::GetObjectByName [__thiscall, ret 4] (0.65% Main) */
static uint64_t s_aae1d0_s0 = 0u, s_aae1d0_s1 = 0u;

static inline void ov_body_sub_00AAE1D0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx   = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v  = SKYRECOM_REG_ECX(ctx);
    const uint32_t name_va = ov_rd32(base, esp0 + 4u);
    const uint32_t call_esp = esp0 - 16u;

    ov_wr32(base, call_esp,      0xDEAD0000u);
    ov_wr32(base, call_esp + 4u, name_va);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = this_v;
    OV_CALL_AOT(sub_00AAF450);

    uint32_t res = SKYRECOM_REG_EAX(ctx);
    if (res == 0u) {
        uint32_t cnt = (uint32_t)ov_rd16(base, this_v + 0xB2u);
        for (uint32_t i = 0u; i < cnt; ++i) {
            const uint32_t arr = ov_rd32(base, this_v + 0xACu);
            const uint32_t child = ov_rd32(base, arr + i * 4u);
            if (child != 0u) {
                const uint32_t fn_va = ov_rd32(base, ov_rd32(base, child) + 0x9Cu);
                recomp_func_t fn = ov_resolve_pic(&s_aae1d0_s0, &s_aae1d0_s1, fn_va);
                if (__builtin_expect(fn != NULL, 1)) {
                    ov_wr32(base, call_esp,      0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u, name_va);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = child;
                    OV_CALL_AOT(fn);
                } else {
                    skyrecom_fatal_unresolved_target(fn_va, 0x00AAE1D0u, 1, "sub_00AAE1D0: v9C");
                }
                if (SKYRECOM_REG_EAX(ctx) != 0u) {
                    res = SKYRECOM_REG_EAX(ctx);
                    break;
                }
            }
            cnt = (uint32_t)ov_rd16(base, this_v + 0xB2u);
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = res;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 104. sub_00C92D40 — BSShaderAccumulator pass enqueue + 2 PICs [__cdecl, ret 0] (0.72% Main) */
static uint64_t s_c92d40_v94_s0 = 0u, s_c92d40_v94_s1 = 0u;
static uint64_t s_c92d40_v04_s0 = 0u, s_c92d40_v04_s1 = 0u;

static inline void ov_body_sub_00C92D40(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t arg0  = ov_rd32(base, esp0 + 4u);
    const uint32_t arg1  = ov_rd32(base, esp0 + 8u);
    const uint32_t prop  = ov_rd32(base, esp0 + 12u);

    if (__builtin_expect((ov_rd32(base, prop + 0x20u) & 0x04000000u) == 0u, 1)) {
        const uint32_t call_esp = esp0 - 28u;
        const uint32_t fn1_va = ov_rd32(base, ov_rd32(base, prop) + 0x94u);
        recomp_func_t fn1 = ov_resolve_pic(&s_c92d40_v94_s0, &s_c92d40_v94_s1, fn1_va);
        if (__builtin_expect(fn1 != NULL, 1)) {
            ov_wr32(base, call_esp,       0xDEAD0000u);
            ov_wr32(base, call_esp + 4u,  arg1);
            ov_wr32(base, call_esp + 8u,  ov_rd32(base, arg0 + 0x1A8u));
            ov_wr32(base, call_esp + 12u, arg0);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = prop;
            OV_CALL_AOT(fn1);
        } else {
            skyrecom_fatal_unresolved_target(fn1_va, 0x00C92D40u, 1, "sub_00C92D40: v94");
        }
        ov_wr32(base, prop + 0x40u, ov_rd32(base, 0x01BA76A8u));

        const uint32_t list_ptr = SKYRECOM_REG_EAX(ctx);
        if (list_ptr != 0u) {
            uint32_t node = ov_rd32(base, list_ptr);
            if (node != 0u) {
                const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
                const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
                const uint32_t tls_obj = ov_rd32(base, tls_arr + tls_idx * 4u);
                do {
                    const uint32_t slot  = ov_rd32(base, tls_obj + 0x5ECu);
                    const uint32_t batch = ov_rd32(base, arg0 + slot * 4u + 0x184u);
                    if (ov_rd8(base, node + 0x10u) == 0x0Au) {
                        ov_wr32(base, call_esp,       0xDEAD0000u);
                        ov_wr32(base, call_esp + 4u,  node);
                        ov_wr32(base, call_esp + 8u,  0x0Cu);
                        ov_wr32(base, call_esp + 12u, 0u);
                        SKYRECOM_REG_ESP(ctx) = call_esp;
                        SKYRECOM_REG_ECX(ctx) = batch;
                        OV_CALL_AOT(sub_00CB1B40);
                    } else {
                        const uint32_t fn2_va = ov_rd32(base, ov_rd32(base, batch) + 4u);
                        recomp_func_t fn2 = ov_resolve_pic(&s_c92d40_v04_s0, &s_c92d40_v04_s1, fn2_va);
                        if (__builtin_expect(fn2 != NULL, 1)) {
                            ov_wr32(base, call_esp,      0xDEAD0000u);
                            ov_wr32(base, call_esp + 4u, node);
                            ov_wr32(base, call_esp + 8u, ov_rd32(base, node + 0x0Cu));
                            SKYRECOM_REG_ESP(ctx) = call_esp;
                            SKYRECOM_REG_ECX(ctx) = batch;
                            OV_CALL_AOT(fn2);
                        } else {
                            skyrecom_fatal_unresolved_target(fn2_va, 0x00C92D40u, 1, "sub_00C92D40: v04");
                        }
                    }
                    node = ov_rd32(base, node + 0x18u);
                } while (node != 0u);
            }
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | 1u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 105. sub_00B1F9B0 — BSCullingProcess::AppendToVisibleArray [__thiscall, ret 4] (0.73% Main) */
static inline void ov_body_sub_00B1F9B0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base   = OV_MEM_BASE;
    const uint32_t esp0    = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx   = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v  = SKYRECOM_REG_ECX(ctx);
    const uint32_t geom    = ov_rd32(base, esp0 + 4u);
    const uint32_t call_esp = esp0 - 32u;

    if (ov_rd8(base, this_v + 0x1B9u) != 0u) {
        const uint32_t idx_b4 = ov_rd32(base, this_v + 0x1B4u);
        if (idx_b4 == 0xFFFFFFFFu) {
            const uint32_t tmp = call_esp + 20u;
            ov_wr32(base, this_v + 0x1B4u, ov_rd32(base, this_v + 0x184u));
            ov_wr32(base, tmp, ov_rd32(base, this_v + 0x178u));
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, tmp);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x17Cu;
            OV_CALL_AOT(sub_0043C670);

            ov_wr32(base, tmp, ov_rd32(base, this_v + 0x178u));
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, tmp);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x188u;
            OV_CALL_AOT(sub_0043C670);

            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, this_v + 0x1B0u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x194u;
            OV_CALL_AOT(sub_0043C670);

            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, this_v + 0x1B8u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x1A0u;
            OV_CALL_AOT(sub_00B1FBA0);
        } else {
            const uint32_t p = ov_rd32(base, this_v + 0x188u) + idx_b4 * 4u;
            ov_wr32(base, p, ov_rd32(base, p) + 1u);
        }
    }

    /* Inline BSTArray fast bump (eliminates sub_00A49B80 call on 99.9% of visible geometries!) */
    const uint32_t arr_va = this_v + 0x170u;
    const uint32_t cap    = ov_rd32(base, arr_va + 4u);
    const uint32_t cur    = ov_rd32(base, arr_va + 8u);
    uint32_t idx;
    if (__builtin_expect(cur < cap, 1)) {
        ov_wr32(base, arr_va + 8u, cur + 1u);
        idx = cur;
    } else {
        const uint32_t tmp_va = call_esp + 16u;
        ov_wr32(base, tmp_va,         0x01077640u);
        ov_wr32(base, tmp_va + 4u,    arr_va);
        ov_wr32(base, call_esp,       0xDEAD0000u);
        ov_wr32(base, call_esp + 4u,  tmp_va);
        ov_wr32(base, call_esp + 8u,  cap);
        ov_wr32(base, call_esp + 12u, 4u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = arr_va + 8u;
        OV_CALL_AOT(sub_00A49B80);
        idx = SKYRECOM_REG_EAX(ctx);
    }
    if (__builtin_expect(idx != 0xFFFFFFFFu, 1)) {
        const uint32_t slot = ov_rd32(base, arr_va) + idx * 4u;
        if (slot != 0u) ov_wr32(base, slot, geom);
    }

    const uint32_t pass_idx = ov_rd32(base, this_v + 0x1ACu);
    if (pass_idx != 0u) {
        const uint32_t sh  = ov_rd32(base, geom + 0xACu);
        const uint32_t sub = ov_rd32(base, sh + 0x38u);
        if (sub != 0u) {
            if (pass_idx == 0xFFFFu) {
                const uint32_t prev = ov_rd32(base, sub + 0x10u);
                ov_wr32(base, sub + 0x10u, 0u);
                if (prev != 0u) ov_wr32(base, sh + 0x1Cu, 0x7FFFFFFFu);
            } else {
                ov_wr32(base, sub + 0x10u, ov_rd32(base, sub + 0x10u) | (1u << ((pass_idx - 1u) & 31u)));
            }
        }
    }

    if (ov_rd32(base, this_v + 0x168u) != 0u) {
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, geom);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = this_v;
        OV_CALL_AOT(sub_00B07B50);
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 106. sub_00C76A60 — Recursive NiAVObject tree check + 3 PICs [__cdecl, ret 0] (0.65% Main) */
static uint64_t s_c76a60_v0c_s0 = 0u, s_c76a60_v0c_s1 = 0u;
static uint64_t s_c76a60_v10_s0 = 0u, s_c76a60_v10_s1 = 0u;
static uint64_t s_c76a60_v1c_s0 = 0u, s_c76a60_v1c_s1 = 0u;

static uint8_t ov_c76a60_rec(
    SKYRECOM_CPU_CONTEXT* const ctx, uintptr_t base, uint32_t call_esp,
    uint32_t obj, uint32_t a1, uint32_t a2, uint32_t a3)
{
    if (obj == 0u) return 1u;
    const uint32_t fn0c_va = ov_rd32(base, ov_rd32(base, obj) + 0x0Cu);
    recomp_func_t fn0c = ov_resolve_pic(&s_c76a60_v0c_s0, &s_c76a60_v0c_s1, fn0c_va);
    if (__builtin_expect(fn0c != NULL, 1)) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = obj;
        OV_CALL_AOT(fn0c);
    } else {
        skyrecom_fatal_unresolved_target(fn0c_va, 0x00C76A60u, 1, "sub_00C76A60: v0C");
    }
    const uint32_t node = SKYRECOM_REG_EAX(ctx);
    if (node == 0u || ov_rd32(base, obj + 0x94u) == 0u || (ov_rd8(base, obj + 0x98u) & 1u) != 0u) {
        return 0u;
    }

    const uint32_t fn10_va = ov_rd32(base, ov_rd32(base, node) + 0x10u);
    recomp_func_t fn10 = ov_resolve_pic(&s_c76a60_v10_s0, &s_c76a60_v10_s1, fn10_va);
    if (__builtin_expect(fn10 != NULL, 1)) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = node;
        OV_CALL_AOT(fn10);
    } else {
        skyrecom_fatal_unresolved_target(fn10_va, 0x00C76A60u, 1, "sub_00C76A60: v10");
    }
    if (SKYRECOM_REG_EAX(ctx) != 0u) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = SKYRECOM_REG_EAX(ctx);
        OV_CALL_AOT(sub_00C7A920);
        const uint32_t sub_obj = SKYRECOM_REG_EAX(ctx);
        if (sub_obj == 0u) return 1u;
        return (uint8_t)(ov_c76a60_rec(ctx, base, call_esp - 24u, sub_obj, a1, a2, a3) & 1u);
    }

    uint8_t acc = 1u;
    uint32_t cnt = (uint32_t)ov_rd16(base, node + 0xB2u);
    for (uint32_t i = 0u; i < cnt; ++i) {
        const uint32_t child = ov_rd32(base, ov_rd32(base, node + 0xACu) + i * 4u);
        if (child != 0u) {
            const uint32_t fn1c_va = ov_rd32(base, ov_rd32(base, child) + 0x1Cu);
            recomp_func_t fn1c = ov_resolve_pic(&s_c76a60_v1c_s0, &s_c76a60_v1c_s1, fn1c_va);
            if (__builtin_expect(fn1c != NULL, 1)) {
                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = child;
                OV_CALL_AOT(fn1c);
            } else {
                skyrecom_fatal_unresolved_target(fn1c_va, 0x00C76A60u, 1, "sub_00C76A60: v1C");
            }
            if (SKYRECOM_REG_EAX(ctx) != 0u) {
                ov_wr32(base, call_esp,       0xDEAD0000u);
                ov_wr32(base, call_esp + 4u,  child);
                ov_wr32(base, call_esp + 8u,  a1);
                ov_wr32(base, call_esp + 12u, a2);
                ov_wr32(base, call_esp + 16u, a3);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                OV_CALL_AOT(sub_00C76560);
                acc &= (uint8_t)SKYRECOM_REG_EAX(ctx);
            } else {
                acc &= ov_c76a60_rec(ctx, base, call_esp - 24u, child, a1, a2, a3);
            }
        }
        cnt = (uint32_t)ov_rd16(base, node + 0xB2u);
    }
    return acc;
}

static inline void ov_body_sub_00C76A60(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t obj   = ov_rd32(base, esp0 + 4u);
    const uint32_t a1    = ov_rd32(base, esp0 + 8u);
    const uint32_t a2    = ov_rd32(base, esp0 + 12u);
    const uint32_t a3    = ov_rd32(base, esp0 + 16u);
    const uint8_t  res   = ov_c76a60_rec(ctx, base, esp0 - 24u, obj, a1, a2, a3);
    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | (uint32_t)res;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 107. sub_00B07F40 — BSCullingProcess::Process wrapper + 2 PICs [__thiscall, ret 4] (0.43% Main) */
static uint64_t s_b07f40_v54_s0 = 0u, s_b07f40_v54_s1 = 0u;
static uint64_t s_b07f40_v60_s0 = 0u, s_b07f40_v60_s1 = 0u;

static inline void ov_body_sub_00B07F40(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t obj    = ov_rd32(base, esp0 + 4u);

    const uint32_t flags = ov_rd32(base, obj + 0x98u);
    if (__builtin_expect(ov_rd32(base, obj + 0x94u) == 0u && ((flags >> 11) & 1u) == 0u, 0)) {
        SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
        return;
    }

    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t mode = ov_rd32(base, this_v + 0x134u);
    const uint32_t call_esp = esp0 - 24u;

    if (mode == 2u) {
        goto done_b07f40;
    }
    if (mode == 1u) {
        const uint32_t fn54_va = ov_rd32(base, ov_rd32(base, this_v) + 0x54u);
        recomp_func_t fn54 = ov_resolve_pic(&s_b07f40_v54_s0, &s_b07f40_v54_s1, fn54_va);
        if (__builtin_expect(fn54 != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, obj);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn54);
        } else {
            skyrecom_fatal_unresolved_target(fn54_va, 0x00B07F40u, 1, "sub_00B07F40: v54 m1");
        }
        goto done_b07f40;
    }

    if (((flags >> 12) & 1u) != 0u && ov_rd8(base, this_v + 0x10Eu) == 0u && mode != 4u) {
        if (((flags >> 20) & 1u) != 0u) goto done_b07f40;
        const uint32_t fn54_va = ov_rd32(base, ov_rd32(base, this_v) + 0x54u);
        recomp_func_t fn54 = ov_resolve_pic(&s_b07f40_v54_s0, &s_b07f40_v54_s1, fn54_va);
        if (__builtin_expect(fn54 != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, obj);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn54);
        } else {
            skyrecom_fatal_unresolved_target(fn54_va, 0x00B07F40u, 1, "sub_00B07F40: v54 f12");
        }
        goto done_b07f40;
    }

    const uint32_t pgraph = ov_rd32(base, this_v + 0x164u);
    if (pgraph != 0u && ov_rd32(base, pgraph + 0x9Cu) != 0u && mode != 3u) {
        if (((flags >> 11) & 1u) != 0u) {
            const uint32_t fn54_va = ov_rd32(base, ov_rd32(base, this_v) + 0x54u);
            recomp_func_t fn54 = ov_resolve_pic(&s_b07f40_v54_s0, &s_b07f40_v54_s1, fn54_va);
            if (__builtin_expect(fn54 != NULL, 1)) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, obj);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = this_v;
                OV_CALL_AOT(fn54);
            } else {
                skyrecom_fatal_unresolved_target(fn54_va, 0x00B07F40u, 1, "sub_00B07F40: v54 pg");
            }
            goto done_b07f40;
        }
        /* PortalGraph save/test/restore (allocates 0x400 guest scratch only when needed!) */
        const uint32_t buf_va   = esp0 - 0x400u;
        const uint32_t pg_cesp  = buf_va - 24u;
        ov_wr32(base, pg_cesp,      0xDEAD0000u);
        ov_wr32(base, pg_cesp + 4u, buf_va);
        ov_wr32(base, pg_cesp + 8u, 0x100u);
        SKYRECOM_REG_ESP(ctx) = pg_cesp;
        SKYRECOM_REG_ECX(ctx) = pgraph;
        OV_CALL_AOT(sub_00B19BA0);

        const uint32_t saved_8c = ov_rd32(base, this_v + 0x8Cu);
        uint8_t vis = 1u;
        if (ov_rd8(base, ov_rd32(base, this_v + 0x164u) + 0xA4u) == 0u) {
            const uint32_t fn60_va = ov_rd32(base, ov_rd32(base, this_v) + 0x60u);
            recomp_func_t fn60 = ov_resolve_pic(&s_b07f40_v60_s0, &s_b07f40_v60_s1, fn60_va);
            if (__builtin_expect(fn60 != NULL, 1)) {
                ov_wr32(base, pg_cesp,      0xDEAD0000u);
                ov_wr32(base, pg_cesp + 4u, obj + 0x88u);
                SKYRECOM_REG_ESP(ctx) = pg_cesp;
                SKYRECOM_REG_ECX(ctx) = this_v;
                OV_CALL_AOT(fn60);
                vis = (uint8_t)SKYRECOM_REG_EAX(ctx);
            } else {
                skyrecom_fatal_unresolved_target(fn60_va, 0x00B07F40u, 1, "sub_00B07F40: v60 pg");
            }
        }
        if (vis != 0u) {
            ov_wr32(base, pg_cesp,      0xDEAD0000u);
            ov_wr32(base, pg_cesp + 4u, obj);
            SKYRECOM_REG_ESP(ctx) = pg_cesp;
            SKYRECOM_REG_ECX(ctx) = ov_rd32(base, this_v + 0x164u);
            OV_CALL_AOT(sub_00B19EB0);
            if ((SKYRECOM_REG_EAX(ctx) & 0xFFu) != 0u) {
                const uint32_t fn54_va = ov_rd32(base, ov_rd32(base, this_v) + 0x54u);
                recomp_func_t fn54 = ov_resolve_pic(&s_b07f40_v54_s0, &s_b07f40_v54_s1, fn54_va);
                if (__builtin_expect(fn54 != NULL, 1)) {
                    ov_wr32(base, pg_cesp,      0xDEAD0000u);
                    ov_wr32(base, pg_cesp + 4u, obj);
                    SKYRECOM_REG_ESP(ctx) = pg_cesp;
                    SKYRECOM_REG_ECX(ctx) = this_v;
                    OV_CALL_AOT(fn54);
                } else {
                    skyrecom_fatal_unresolved_target(fn54_va, 0x00B07F40u, 1, "sub_00B07F40: v54 pg2");
                }
            }
        }
        ov_wr32(base, pg_cesp,      0xDEAD0000u);
        ov_wr32(base, pg_cesp + 4u, buf_va);
        ov_wr32(base, pg_cesp + 8u, 0x100u);
        SKYRECOM_REG_ESP(ctx) = pg_cesp;
        SKYRECOM_REG_ECX(ctx) = ov_rd32(base, this_v + 0x164u);
        OV_CALL_AOT(sub_00B19BE0);
        ov_wr32(base, this_v + 0x8Cu, saved_8c);
        goto done_b07f40;
    }

    if (((flags >> 11) & 1u) == 0u && ov_rd32(base, this_v + 0x8Cu) != 0u) {
        const uint32_t fn60_va = ov_rd32(base, ov_rd32(base, this_v) + 0x60u);
        recomp_func_t fn60 = ov_resolve_pic(&s_b07f40_v60_s0, &s_b07f40_v60_s1, fn60_va);
        if (__builtin_expect(fn60 != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, obj + 0x88u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn60);
        } else {
            skyrecom_fatal_unresolved_target(fn60_va, 0x00B07F40u, 1, "sub_00B07F40: v60");
        }
        if ((SKYRECOM_REG_EAX(ctx) & 0xFFu) == 0u) goto done_b07f40;
    }

    {
        const uint32_t fn54_va = ov_rd32(base, ov_rd32(base, this_v) + 0x54u);
        recomp_func_t fn54 = ov_resolve_pic(&s_b07f40_v54_s0, &s_b07f40_v54_s1, fn54_va);
        if (__builtin_expect(fn54 != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, obj);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn54);
        } else {
            skyrecom_fatal_unresolved_target(fn54_va, 0x00B07F40u, 1, "sub_00B07F40: v54");
        }
    }

done_b07f40:
    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 108. sub_00AB53E0 — Tail vtable[0x88] dispatch + 2-slot PIC [__thiscall, ret 4] (0.55% Workers) */
static uint64_t s_ab53e0_s0 = 0u, s_ab53e0_s1 = 0u;

static inline void ov_body_sub_00AB53E0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t self  = SKYRECOM_REG_ECX(ctx);
    const uint32_t obj   = ov_rd32(base, self + 0x1Cu);
    if (__builtin_expect(obj != 0u, 1)) {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, obj) + 0x88u);
        recomp_func_t fn = ov_resolve_pic(&s_ab53e0_s0, &s_ab53e0_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            SKYRECOM_REG_ECX(ctx) = obj;
            SKYRECOM_REG_EAX(ctx) = obj;
            OV_CALL_AOT(fn);
            return;
        }
        skyrecom_fatal_unresolved_target(fn_va, 0x00AB53E0u, 1, "sub_00AB53E0: v88");
    }
    const uint32_t call_esp = esp0 - 12u;
    ov_wr32(base, call_esp, 0xDEAD0000u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = self;
    OV_CALL_AOT(sub_00AB5370);
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 109. sub_00406580 — BSTScatterTable insert loop [__thiscall, ret 0xC] (0.46% Workers) */
static inline void ov_body_sub_00406580(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t key_va = ov_rd32(base, esp0 + 4u);
    const uint32_t arg2   = ov_rd32(base, esp0 + 8u);
    const uint32_t arg3   = ov_rd32(base, esp0 + 12u);

    const uint32_t hash_slot = esp0 - 8u;
    const uint32_t call_esp  = esp0 - 36u;
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  hash_slot);
    ov_wr32(base, call_esp + 8u,  ov_rd32(base, key_va));
    ov_wr32(base, call_esp + 12u, ov_rd32(base, key_va + 4u));
    SKYRECOM_REG_ESP(ctx) = call_esp;
    OV_CALL_AOT(sub_00A4A5D0);
    const uint32_t hash = ov_rd32(base, hash_slot);

    for (;;) {
        ov_wr32(base, call_esp,       0xDEAD0000u);
        ov_wr32(base, call_esp + 4u,  ov_rd32(base, this_v + 0x18u));
        ov_wr32(base, call_esp + 8u,  hash);
        ov_wr32(base, call_esp + 12u, key_va);
        ov_wr32(base, call_esp + 16u, arg2);
        ov_wr32(base, call_esp + 20u, arg3);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = this_v;
        OV_CALL_AOT(sub_00406430);
        if ((SKYRECOM_REG_EAX(ctx) & 0xFFu) != 0u) break;
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = this_v;
        OV_CALL_AOT(sub_00406380);
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 16u;
}

/* 110. sub_004A9180 — BSPointerHandle::GetPtr lookup + atomic dec + PIC [__cdecl, ret 0] (0.83% Workers) */
static uint64_t s_4a9180_s0 = 0u, s_4a9180_s1 = 0u;

static inline void ov_body_sub_004A9180(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base     = OV_MEM_BASE;
    const uint32_t esp0      = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx     = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t h_ptr     = ov_rd32(base, esp0 + 4u);
    const uint32_t out_ptr   = ov_rd32(base, esp0 + 8u);
    const uint32_t call_esp  = esp0 - 16u;
    const uint32_t h         = ov_rd32(base, h_ptr);

    if (h != 0u) {
        const uint32_t gen = h & 0x03F00000u;
        const uint32_t idx = h & 0x000FFFFFu;
        const uint32_t raw = ov_rd32(base, idx * 8u + 0x0131063Cu);
        const uint32_t obj = (raw != 0u) ? (raw - 0x14u) : 0u;

        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, obj);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = out_ptr;
        OV_CALL_AOT(sub_004A81B0);

        const uint32_t entry = ov_rd32(base, idx * 8u + 0x01310638u);
        if (__builtin_expect((entry & 0x04000000u) != 0u && (entry & 0x03F00000u) == gen, 1)) {
            const uint32_t cur = ov_rd32(base, out_ptr);
            if (__builtin_expect((ov_rd32(base, cur + 0x18u) >> 11) == idx, 1)) {
                SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
                SKYRECOM_REG_EAX(ctx) = (cur != 0u) ? 1u : 0u;
                SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
                return;
            }
        }
        ov_wr32(base, h_ptr, 0u);
    }

    const uint32_t cur = ov_rd32(base, out_ptr);
    if (cur != 0u) {
        const uint32_t ref_obj = cur + 0x14u;
        uint32_t* refp = (uint32_t*)(base + (uintptr_t)(ref_obj + 4u));
        const uint32_t new_val = __atomic_sub_fetch(refp, 1u, __ATOMIC_SEQ_CST);
        if ((new_val & 0x3FFu) == 0u) {
            const uint32_t fn_va = ov_rd32(base, ov_rd32(base, ref_obj) + 4u);
            recomp_func_t fn = ov_resolve_pic(&s_4a9180_s0, &s_4a9180_s1, fn_va);
            if (__builtin_expect(fn != NULL, 1)) {
                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = ref_obj;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(fn_va, 0x004A9180u, 1, "sub_004A9180: dtor");
            }
        }
        ov_wr32(base, out_ptr, 0u);
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = (ov_rd32(base, out_ptr) != 0u) ? 1u : 0u;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 111. sub_004C2C80 — Visibility/bound check + PIC + native float [__cdecl, ret 0] (0.72% Workers) */
static uint64_t s_4c2c80_s0 = 0u, s_4c2c80_s1 = 0u;

static inline void ov_body_sub_004C2C80(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t esp0  = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t obj   = ov_rd32(base, esp0 + 4u);
    const uint32_t scratch = esp0 - 16u;
    const uint32_t call_esp = esp0 - 32u;

    const uint32_t fn_va = ov_rd32(base, ov_rd32(base, obj) + 0x14u);
    recomp_func_t fn = ov_resolve_pic(&s_4c2c80_s0, &s_4c2c80_s1, fn_va);
    if (__builtin_expect(fn != NULL, 1)) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = obj;
        OV_CALL_AOT(fn);
    } else {
        skyrecom_fatal_unresolved_target(fn_va, 0x004C2C80u, 1, "sub_004C2C80: v14");
    }

    const uint32_t node = SKYRECOM_REG_EAX(ctx);
    uint8_t res = 0u;
    if (node != 0u && (ov_rd8(base, node + 0xA5u) & 0x24u) != 0u) {
        res = 1u;
    } else {
        const uint32_t flags = ov_rd32(base, obj + 0x98u);
        if ((flags & (1u << 26)) != 0u) {
            if (node == 0u) {
                res = 1u;
            } else {
                float v;
                memcpy(&v, (const void*)(base + (uintptr_t)(node + 0xC0u)), 4u);
                res = (v > 0.0f) ? 1u : 0u;
            }
        } else if ((flags & (1u << 29)) == 0u) {
            if (node == 0u || ov_rd32(base, node + 0x94u) == 0u) {
                res = 1u;
            } else {
                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                OV_CALL_AOT(sub_00691B30);
                const uint32_t cam = SKYRECOM_REG_EAX(ctx);

                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, cam);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = scratch;
                OV_CALL_AOT(sub_004C1610);

                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, ov_rd32(base, node + 0x9Cu));
                ov_wr32(base, call_esp + 8u, scratch);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = node;
                OV_CALL_AOT(sub_00C6C5A0);

                float v;
                memcpy(&v, (const void*)(base + (uintptr_t)(node + 0xC0u)), 4u);
                res = (v > 0.0f) ? 1u : 0u;
            }
        } else {
            res = (node != 0u && ov_rd32(base, node + 0x94u) == 0u) ? 1u : 0u;
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_EAX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0xFFFFFF00u) | (uint32_t)res;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* 112. sub_00AADD00 — NiNode::UpdateWorldBound + 2 PICs + 16B copy [__thiscall, ret 4] (0.94% Workers) */
static uint64_t s_aadd00_vb4_s0 = 0u, s_aadd00_vb4_s1 = 0u;
static uint64_t s_aadd00_vb8_s0 = 0u, s_aadd00_vb8_s1 = 0u;

static inline void ov_body_sub_00AADD00(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t arg    = ov_rd32(base, esp0 + 4u);
    const uint32_t call_esp = esp0 - 16u;

    if ((ov_rd32(base, this_v + 0x98u) & 4u) != 0u) {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, this_v) + 0xB4u);
        recomp_func_t fn = ov_resolve_pic(&s_aadd00_vb4_s0, &s_aadd00_vb4_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, arg);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00AADD00u, 1, "sub_00AADD00: vB4");
        }
    }

    const uint32_t cnt = (uint32_t)ov_rd16(base, this_v + 0xB2u);
    uint32_t i = 0u;
    if ((ov_rd32(base, this_v + 0x98u) & 0x2000u) == 0u) {
        ov_wr32(base, this_v + 0x94u, 0u);
        for (; i < cnt; ++i) {
            const uint32_t child = ov_rd32(base, ov_rd32(base, this_v + 0xACu) + i * 4u);
            if (child == 0u) continue;
            const uint32_t fn_va = ov_rd32(base, ov_rd32(base, child) + 0xB8u);
            recomp_func_t fn = ov_resolve_pic(&s_aadd00_vb8_s0, &s_aadd00_vb8_s1, fn_va);
            if (__builtin_expect(fn != NULL, 1)) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, arg);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = child;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(fn_va, 0x00AADD00u, 1, "sub_00AADD00: vB8a");
            }
            if (ov_rd32(base, child + 0x94u) != 0u) {
                memcpy((void*)(base + (uintptr_t)(this_v + 0x88u)),
                       (const void*)(base + (uintptr_t)(child + 0x88u)), 16u);
                ++i;
                break;
            }
        }
    }

    for (; i < cnt; ++i) {
        const uint32_t child = ov_rd32(base, ov_rd32(base, this_v + 0xACu) + i * 4u);
        if (child == 0u) continue;
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, child) + 0xB8u);
        recomp_func_t fn = ov_resolve_pic(&s_aadd00_vb8_s0, &s_aadd00_vb8_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, arg);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = child;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00AADD00u, 1, "sub_00AADD00: vB8b");
        }
        if ((ov_rd32(base, this_v + 0x98u) & 0x2000u) == 0u && ov_rd32(base, child + 0x94u) != 0u) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, child + 0x88u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x88u;
            OV_CALL_AOT(sub_00AC4970);
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
}

/* 113. sub_00AADB00 — NiNode::UpdateSelectedDownwardPass + 3 PICs [__thiscall, ret 8] (1.09% Workers) */
static uint64_t s_aadb00_v8c_s0 = 0u, s_aadb00_v8c_s1 = 0u;
static uint64_t s_aadb00_vb4_s0 = 0u, s_aadb00_vb4_s1 = 0u;
static uint64_t s_aadb00_vac_s0 = 0u, s_aadb00_vac_s1 = 0u;

static inline void ov_body_sub_00AADB00(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v = SKYRECOM_REG_ECX(ctx);
    const uint32_t udata  = ov_rd32(base, esp0 + 4u);
    uint32_t       uflags = ov_rd32(base, esp0 + 8u);
    const uint32_t call_esp = esp0 - 20u;

    const uint8_t saved_bit0 = (uint8_t)(ov_rd8(base, udata + 4u) & 1u);
    if ((ov_rd32(base, this_v + 0x98u) & 8u) != 0u) {
        ov_wr32(base, udata + 4u, ov_rd32(base, udata + 4u) | 1u);
    } else {
        ov_wr32(base, udata + 4u, ov_rd32(base, udata + 4u) & ~1u);
    }

    if ((ov_rd8(base, udata + 4u) & 1u) != 0u) {
        uint32_t ctrl = ov_rd32(base, this_v + 0x0Cu);
        while (ctrl != 0u) {
            const uint32_t fn_va = ov_rd32(base, ov_rd32(base, ctrl) + 0x8Cu);
            recomp_func_t fn = ov_resolve_pic(&s_aadb00_v8c_s0, &s_aadb00_v8c_s1, fn_va);
            if (__builtin_expect(fn != NULL, 1)) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, udata);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = ctrl;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(fn_va, 0x00AADB00u, 1, "sub_00AADB00: v8C");
            }
            ctrl = ov_rd32(base, ctrl + 0x30u);
        }
    }

    if (saved_bit0 != 0u) {
        ov_wr32(base, udata + 4u, ov_rd32(base, udata + 4u) | 1u);
    } else {
        ov_wr32(base, udata + 4u, ov_rd32(base, udata + 4u) & ~1u);
    }

    const uint8_t do_bound = (uint8_t)(((~ov_rd32(base, udata + 4u)) >> 1) & 1u);
    if ((ov_rd32(base, this_v + 0x98u) & 4u) != 0u && do_bound != 0u) {
        const uint32_t fn_va = ov_rd32(base, ov_rd32(base, this_v) + 0xB4u);
        recomp_func_t fn = ov_resolve_pic(&s_aadb00_vb4_s0, &s_aadb00_vb4_s1, fn_va);
        if (__builtin_expect(fn != NULL, 1)) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, udata);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v;
            OV_CALL_AOT(fn);
        } else {
            skyrecom_fatal_unresolved_target(fn_va, 0x00AADB00u, 1, "sub_00AADB00: vB4");
        }
    }

    if ((ov_rd8(base, this_v + 0x98u) & 1u) != 0u) {
        uflags |= 1u;
    }

    const uint32_t cnt = (uint32_t)ov_rd16(base, this_v + 0xB2u);
    uint32_t i = 0u;
    if ((ov_rd32(base, this_v + 0x98u) & 0x2000u) == 0u) {
        if (do_bound != 0u) ov_wr32(base, this_v + 0x94u, 0u);
        for (; i < cnt; ++i) {
            const uint32_t child = ov_rd32(base, ov_rd32(base, this_v + 0xACu) + i * 4u);
            if (child == 0u) continue;
            const uint32_t cflags = ov_rd32(base, child + 0x98u);
            if ((cflags & 2u) != 0u) {
                const uint32_t voff = ((cflags & 0x10u) != 0u) ? 0xACu : 0xA8u;
                const uint32_t fn_va = ov_rd32(base, ov_rd32(base, child) + voff);
                recomp_func_t fn = ov_resolve_pic(&s_aadb00_vac_s0, &s_aadb00_vac_s1, fn_va);
                if (__builtin_expect(fn != NULL, 1)) {
                    ov_wr32(base, call_esp,      0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u, udata);
                    ov_wr32(base, call_esp + 8u, uflags);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = child;
                    OV_CALL_AOT(fn);
                } else {
                    skyrecom_fatal_unresolved_target(fn_va, 0x00AADB00u, 1, "sub_00AADB00: vA8/ACa");
                }
            }
            if (ov_rd32(base, child + 0x94u) != 0u && do_bound != 0u) {
                memcpy((void*)(base + (uintptr_t)(this_v + 0x88u)),
                       (const void*)(base + (uintptr_t)(child + 0x88u)), 16u);
                ++i;
                break;
            }
        }
    }

    for (; i < cnt; ++i) {
        const uint32_t child = ov_rd32(base, ov_rd32(base, this_v + 0xACu) + i * 4u);
        if (child == 0u) continue;
        const uint32_t cflags = ov_rd32(base, child + 0x98u);
        if ((cflags & 2u) != 0u) {
            const uint32_t voff = ((cflags & 0x10u) != 0u) ? 0xACu : 0xA8u;
            const uint32_t fn_va = ov_rd32(base, ov_rd32(base, child) + voff);
            recomp_func_t fn = ov_resolve_pic(&s_aadb00_vac_s0, &s_aadb00_vac_s1, fn_va);
            if (__builtin_expect(fn != NULL, 1)) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, udata);
                ov_wr32(base, call_esp + 8u, uflags);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = child;
                OV_CALL_AOT(fn);
            } else {
                skyrecom_fatal_unresolved_target(fn_va, 0x00AADB00u, 1, "sub_00AADB00: vA8/ACb");
            }
        }
        if ((ov_rd32(base, this_v + 0x98u) & 0x2000u) == 0u && ov_rd32(base, child + 0x94u) != 0u) {
            ov_wr32(base, call_esp,      0xDEAD0000u);
            ov_wr32(base, call_esp + 4u, child + 0x88u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = this_v + 0x88u;
            OV_CALL_AOT(sub_00AC4970);
        }
    }

    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 12u;
}

/* 114. sub_0074FFC0 — AI ProcessLists update with O(1) hash-set dedup [__thiscall, ret 0] (1.68% Workers, REDEFINE) */
static inline void ov_body_sub_0074FFC0(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base  = OV_MEM_BASE;
    if (__builtin_expect((ov_rd8(base, 0x01B39E0Cu) & 1u) == 0u, 0)) {
        OV_CALL_AOT(sub_0074FFC0_orig);
        return;
    }

    const uint32_t esp0   = SKYRECOM_REG_ESP(ctx);
    const uint32_t s_ebx  = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = ctx->r_ebp;
    const uint32_t this_v = SKYRECOM_REG_ECX(ctx);

    /* Save/set TLS profiler tag */
    const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
    const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
    const uint32_t tls_obj = ov_rd32(base, tls_arr + tls_idx * 4u);
    const uint32_t old_tag = ov_rd32(base, tls_obj + 0x4ACu);
    ov_wr32(base, tls_obj + 0x4ACu, 0x66u);

    /* Guest stack scratch layout (128B below esp0, 8B-aligned) */
    const uint32_t frame     = (esp0 - 0x80u) & ~7u;
    const uint32_t arr_va    = frame + 0x00u; /* 16B outer ScrapHeap BSTArray */
    const uint32_t inner_va  = frame + 0x10u; /* 16B inner ScrapHeap BSTArray */
    const uint32_t pair_va   = frame + 0x20u; /* 8B pair (key) */
    const uint32_t tmp_va    = frame + 0x28u; /* 8B allocator proxy */
    const uint32_t hash_va   = frame + 0x30u; /* 4B hash out */
    const uint32_t actor_va  = frame + 0x34u; /* 4B actor key */
    const uint32_t obj_va    = frame + 0x38u; /* 4B new obj ptr */
    const uint32_t bool1_va  = frame + 0x3Cu; /* 1B out flag */
    const uint32_t bool2_va  = frame + 0x3Du; /* 1B out flag */
    const uint32_t bool3_va  = frame + 0x3Eu; /* 1B out flag */
    const uint32_t call_esp  = frame - 32u;

    /* Acquire ProcessLists BSSpinLock at this_v + 0x238 */
    const uint32_t lock_va = this_v + 0x238u;
    ov_wr32(base, call_esp,      0xDEAD0000u);
    ov_wr32(base, call_esp + 4u, 0u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = lock_va;
    OV_CALL_AOT(sub_00401710);

    /* Init outer ScrapHeap array with capacity 0x80 */
    ov_wr32(base, arr_va,      0u);
    ov_wr32(base, arr_va + 4u, 0u);
    ov_wr32(base, arr_va + 8u, 0u);
    ov_wr32(base, call_esp, 0xDEAD0000u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = arr_va + 0x0Cu;
    OV_CALL_AOT(sub_00A49B40);

    ov_wr32(base, tmp_va,         0x0107A47Cu);
    ov_wr32(base, tmp_va + 4u,    arr_va);
    ov_wr32(base, call_esp,       0xDEAD0000u);
    ov_wr32(base, call_esp + 4u,  tmp_va);
    ov_wr32(base, call_esp + 8u,  0x80u);
    ov_wr32(base, call_esp + 12u, 4u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = arr_va + 0x0Cu;
    OV_CALL_AOT(sub_00A49B60);

    /* Clear static scatter table 0x01B39DF0 */
    const uint32_t st_buf = ov_rd32(base, 0x01B39E08u);
    uint32_t st_cap = 0u;
    if (st_buf != 0u) {
        st_cap = ov_rd32(base, 0x01B39DF4u);
        uint32_t* p = (uint32_t*)(base + (uintptr_t)(st_buf + 8u));
        for (uint32_t k = 0u; k < st_cap; ++k, p += 4) {
            if (*p != 0u) *p = 0u;
        }
    } else {
        ov_wr32(base, 0x01B39DF4u, 0u);
    }
    ov_wr32(base, 0x01B39DF8u, st_cap);
    ov_wr32(base, 0x01B39DFCu, st_cap);

    /* Native O(1) open-addressing hash set for actor deduplication (replaces O(N^2) linear scan!) */
    uint32_t ht[1024];
    memset(ht, 0, sizeof(ht));
    int ht_overflow = 0;

    uint32_t cur_va = (ov_rd32(base, this_v + 0x340u) != 0u) ? ov_rd32(base, this_v + 0x338u) : 0u;
    for (;;) {
        const uint32_t n_ent  = ov_rd32(base, this_v + 0x340u);
        const uint32_t end_va = (n_ent != 0u) ? (ov_rd32(base, this_v + 0x338u) + n_ent * 12u) : 0u;
        if (cur_va == end_va) break;

        const uint32_t p0    = ov_rd32(base, cur_va);
        const uint32_t actor = ov_rd32(base, p0 + 4u);
        if (actor != 0u) {
            int seen = 0;
            if (__builtin_expect(!ht_overflow, 1)) {
                uint32_t slot = (actor * 2654435761u) >> 22;
                for (;;) {
                    const uint32_t v = ht[slot];
                    if (v == actor) { seen = 1; break; }
                    if (v == 0u) {
                        ht[slot] = actor;
                        break;
                    }
                    slot = (slot + 1u) & 1023u;
                }
            } else {
                const uint32_t cnt = ov_rd32(base, arr_va + 0x0Cu);
                const uint32_t* dp = (const uint32_t*)(base + (uintptr_t)ov_rd32(base, arr_va + 4u));
                for (uint32_t k = 0u; k < cnt; ++k) {
                    if (dp[k] == actor) { seen = 1; break; }
                }
            }
            if (!seen) {
                const uint32_t cap = ov_rd32(base, arr_va + 8u);
                const uint32_t cnt = ov_rd32(base, arr_va + 0x0Cu);
                if (cnt >= 512u) ht_overflow = 1;
                uint32_t idx;
                if (__builtin_expect(cnt < cap, 1)) {
                    ov_wr32(base, arr_va + 0x0Cu, cnt + 1u);
                    idx = cnt;
                } else {
                    ov_wr32(base, tmp_va,         0x0107A47Cu);
                    ov_wr32(base, tmp_va + 4u,    arr_va);
                    ov_wr32(base, call_esp,       0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u,  tmp_va);
                    ov_wr32(base, call_esp + 8u,  cap);
                    ov_wr32(base, call_esp + 12u, 4u);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = arr_va + 0x0Cu;
                    OV_CALL_AOT(sub_00A49B80);
                    idx = SKYRECOM_REG_EAX(ctx);
                }
                if (idx != 0xFFFFFFFFu) {
                    const uint32_t slot_va = ov_rd32(base, arr_va + 4u) + idx * 4u;
                    if (slot_va != 0u) ov_wr32(base, slot_va, actor);
                }
            }
        }

        ov_wr32(base, pair_va,      ov_rd32(base, cur_va));
        ov_wr32(base, pair_va + 4u, ov_rd32(base, cur_va + 4u));
        ov_wr32(base, call_esp,       0xDEAD0000u);
        ov_wr32(base, call_esp + 4u,  pair_va);
        ov_wr32(base, call_esp + 8u,  pair_va);
        ov_wr32(base, call_esp + 12u, bool1_va);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = 0x01B39DF0u;
        OV_CALL_AOT(sub_00406580);

        cur_va += 12u;
    }

    /* Second pass: update per-actor entries in scatter table this_v + 0x348 */
    const uint32_t map_va = this_v + 0x348u;
    for (uint32_t idx = 0u; idx < ov_rd32(base, arr_va + 0x0Cu); ++idx) {
        const uint32_t actor = ov_rd32(base, ov_rd32(base, arr_va + 4u) + idx * 4u);
        ov_wr32(base, actor_va, actor);
        ov_wr32(base, call_esp,      0xDEAD0000u);
        ov_wr32(base, call_esp + 4u, hash_va);
        ov_wr32(base, call_esp + 8u, actor);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        OV_CALL_AOT(sub_00A4A570);
        const uint32_t hval = ov_rd32(base, hash_va);

        uint32_t found_entry = 0u;
        const uint32_t tbl = ov_rd32(base, map_va + 0x18u);
        if (tbl != 0u) {
            const uint32_t mask = ov_rd32(base, map_va + 4u) - 1u;
            uint32_t cur = tbl + (hval & mask) * 12u;
            if (ov_rd32(base, cur + 8u) != 0u) {
                const uint32_t sent = ov_rd32(base, map_va + 0x10u);
                for (;;) {
                    if (ov_rd32(base, cur) == actor) { found_entry = cur; break; }
                    cur = ov_rd32(base, cur + 8u);
                    if (cur == sent) break;
                }
            }
        }

        if (found_entry != 0u) {
            const uint32_t list_obj = ov_rd32(base, found_entry + 4u);
            const uint32_t flag7 = (uint32_t)(ov_rd8(base, this_v + 0x724u) >> 7);
            ov_wr32(base, call_esp,       0xDEAD0000u);
            ov_wr32(base, call_esp + 4u,  list_obj);
            ov_wr32(base, call_esp + 8u,  0x01B39DECu);
            ov_wr32(base, call_esp + 12u, flag7);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = actor;
            OV_CALL_AOT(sub_00571370);

            if (ov_rd32(base, list_obj + 8u) == 0u) {
                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, hash_va);
                ov_wr32(base, call_esp + 8u, actor);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                OV_CALL_AOT(sub_00A4A570);

                ov_wr32(base, call_esp,       0xDEAD0000u);
                ov_wr32(base, call_esp + 4u,  ov_rd32(base, map_va + 0x18u));
                ov_wr32(base, call_esp + 8u,  ov_rd32(base, hash_va));
                ov_wr32(base, call_esp + 12u, actor_va);
                ov_wr32(base, call_esp + 16u, bool2_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = map_va;
                OV_CALL_AOT(sub_00630070);

                if (ov_rd32(base, list_obj) != 0u) {
                    ov_wr32(base, call_esp, 0xDEAD0000u);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = list_obj;
                    OV_CALL_AOT(sub_00A49D90);
                    ov_wr32(base, list_obj + 8u, 0u);
                }
                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = list_obj + 8u;
                OV_CALL_AOT(sub_00A49B50);

                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = list_obj;
                OV_CALL_AOT(sub_00A49AE0);

                ov_wr32(base, call_esp,      0xDEAD0000u);
                ov_wr32(base, call_esp + 4u, list_obj);
                ov_wr32(base, call_esp + 8u, 0u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = 0x01B418B0u;
                OV_CALL_AOT(sub_00A487B0);
            }
        } else {
            ov_wr32(base, inner_va,      0u);
            ov_wr32(base, inner_va + 4u, 0u);
            ov_wr32(base, inner_va + 8u, 0u);
            ov_wr32(base, call_esp, 0xDEAD0000u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = inner_va + 0x0Cu;
            OV_CALL_AOT(sub_00A49B40);

            ov_wr32(base, tmp_va,         0x0107A47Cu);
            ov_wr32(base, tmp_va + 4u,    inner_va);
            ov_wr32(base, call_esp,       0xDEAD0000u);
            ov_wr32(base, call_esp + 4u,  tmp_va);
            ov_wr32(base, call_esp + 8u,  0x10u);
            ov_wr32(base, call_esp + 12u, 4u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = inner_va + 0x0Cu;
            OV_CALL_AOT(sub_00A49B60);

            ov_wr32(base, call_esp,       0xDEAD0000u);
            ov_wr32(base, call_esp + 4u,  inner_va);
            ov_wr32(base, call_esp + 8u,  0x01B39DECu);
            ov_wr32(base, call_esp + 12u, 0u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = actor;
            OV_CALL_AOT(sub_00571340);

            if (ov_rd32(base, inner_va + 0x0Cu) != 0u) {
                ov_wr32(base, call_esp,       0xDEAD0000u);
                ov_wr32(base, call_esp + 4u,  0x0Cu);
                ov_wr32(base, call_esp + 8u,  0u);
                ov_wr32(base, call_esp + 12u, 0u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = 0x01B418B0u;
                OV_CALL_AOT(sub_00A48D60);
                uint32_t new_obj = SKYRECOM_REG_EAX(ctx);
                if (new_obj != 0u) {
                    ov_wr32(base, call_esp,      0xDEAD0000u);
                    ov_wr32(base, call_esp + 4u, inner_va);
                    SKYRECOM_REG_ESP(ctx) = call_esp;
                    SKYRECOM_REG_ECX(ctx) = new_obj;
                    OV_CALL_AOT(sub_008299E0);
                    new_obj = SKYRECOM_REG_EAX(ctx);
                }
                ov_wr32(base, obj_va, new_obj);
                ov_wr32(base, call_esp,       0xDEAD0000u);
                ov_wr32(base, call_esp + 4u,  actor_va);
                ov_wr32(base, call_esp + 8u,  obj_va);
                ov_wr32(base, call_esp + 12u, bool3_va);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = map_va;
                OV_CALL_AOT(sub_007B0480);
            }

            if (ov_rd32(base, inner_va + 4u) != 0u) {
                ov_wr32(base, call_esp, 0xDEAD0000u);
                SKYRECOM_REG_ESP(ctx) = call_esp;
                SKYRECOM_REG_ECX(ctx) = inner_va;
                OV_CALL_AOT(sub_00A49AF0);
                ov_wr32(base, inner_va + 0x0Cu, 0u);
            }
            ov_wr32(base, call_esp, 0xDEAD0000u);
            SKYRECOM_REG_ESP(ctx) = call_esp;
            SKYRECOM_REG_ECX(ctx) = inner_va + 0x0Cu;
            OV_CALL_AOT(sub_00A49B50);
        }
    }

    ov_wr8(base, this_v + 0x724u, (uint8_t)(ov_rd8(base, this_v + 0x724u) & 0x7Fu));
    if (ov_rd32(base, arr_va + 4u) != 0u) {
        ov_wr32(base, call_esp, 0xDEAD0000u);
        SKYRECOM_REG_ESP(ctx) = call_esp;
        SKYRECOM_REG_ECX(ctx) = arr_va;
        OV_CALL_AOT(sub_00A49AF0);
        ov_wr32(base, arr_va + 0x0Cu, 0u);
    }
    ov_wr32(base, call_esp, 0xDEAD0000u);
    SKYRECOM_REG_ESP(ctx) = call_esp;
    SKYRECOM_REG_ECX(ctx) = arr_va + 0x0Cu;
    OV_CALL_AOT(sub_00A49B50);

    /* Release BSSpinLock at lock_va */
    const uint32_t rc = ov_rd32(base, lock_va + 4u) - 1u;
    ov_wr32(base, lock_va + 4u, rc);
    if (rc == 0u) {
        uint32_t* lock_p = (uint32_t*)(base + (uintptr_t)lock_va);
        uint32_t expected = __atomic_load_n(lock_p, __ATOMIC_RELAXED);
        __atomic_compare_exchange_n(lock_p, &expected, 0u, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }

    ov_wr32(base, tls_obj + 0x4ACu, old_tag);
    SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi; ctx->r_ebp = s_ebp;
    SKYRECOM_REG_ESP(ctx) = esp0 + 4u;
}

/* Wave 19 exports */
OV_DEFINE_EXPORT(sub_00C6EF20)
OV_DEFINE_EXPORT(sub_00AAE1D0)
OV_DEFINE_EXPORT(sub_00C92D40)
OV_DEFINE_EXPORT(sub_00B1F9B0)
OV_DEFINE_EXPORT(sub_00C76A60)
OV_DEFINE_EXPORT(sub_00B07F40)
OV_DEFINE_EXPORT(sub_00AB53E0)
OV_DEFINE_EXPORT(sub_00406580)
OV_DEFINE_EXPORT(sub_004A9180)
OV_DEFINE_EXPORT(sub_004C2C80)
OV_DEFINE_EXPORT(sub_00AADD00)
OV_DEFINE_EXPORT(sub_00AADB00)
OV_DEFINE_EXPORT(sub_0074FFC0)
