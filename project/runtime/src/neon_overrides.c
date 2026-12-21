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
OV_DECL_AOT(sub_004A81B0);
OV_DECL_AOT(sub_00CAFEE0);
OV_DECL_AOT(sub_00CAF950);
OV_DECL_AOT(sub_00CAFDF0);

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

/* 17. sub_00AD21B0 — NiBound::Update(const NiBound& src, const NiTransform& xform) [__thiscall, ret 8] */
static inline void ov_leaf_sub_00AD21B0(skyrecom_gpr8_t* const ctx) {
    const uintptr_t base = OV_MEM_BASE;
    const uint32_t dst_va = SKYRECOM_REG_ECX(ctx);
    const uint32_t src_va = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 4u);
    const uint32_t xf_va  = ov_rd32(base, SKYRECOM_REG_ESP(ctx) + 8u);

    const float* s  = (const float*)(base + (uintptr_t)src_va);
    const float* xf = (const float*)(base + (uintptr_t)xf_va);
    float*       d  = (float*)(base + (uintptr_t)dst_va);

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
 *   9.71% of 6 SkyrimMain threads! Eliminates unlifted RECOMP_ICALL(0x0040A660) on TLS cache hits
 *   and fast-exits bit-absent queries in 4 instructions. Falls back to sub_0040A8A0_orig on miss. */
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
    /* Fast TLS ExtraData cache lookup (inlines sub_0040A660 valid-generation fast path) */
    const uint32_t tls_idx = ov_rd32(base, 0x01BBEB54u);
    const uint32_t tls_arr = ov_rd32(base, ctx->fs_base + 0x2Cu);
    if (__builtin_expect(tls_arr != 0u, 1)) {
        const uint32_t tls_block = ov_rd32(base, tls_arr + tls_idx * 4u);
        if (__builtin_expect(tls_block != 0u &&
                             ov_rd32(base, tls_block + 0x08u) == self_va &&
                             ov_rd32(base, tls_block + 0x0Cu) == ov_rd32(base, 0x012E32BCu) &&
                             type <= 0xB3u, 1)) {
            const uint32_t cached = ov_rd32(base, tls_block + type * 4u + 0x10u);
            if (__builtin_expect(cached != 0u, 1)) {
                SKYRECOM_REG_EAX(ctx) = cached;
                SKYRECOM_REG_ESP(ctx) = esp0 + 8u;
                return;
            }
        }
    }
    OV_CALL_AOT(sub_0040A8A0_orig);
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
/* Wave 16: PGO-driven leaf overrides */
OV_DEFINE_LEAF_EXPORT(sub_00401710)
OV_DEFINE_LEAF_EXPORT(sub_00F52483)
OV_DEFINE_LEAF_EXPORT(sub_00A4A570)
OV_DEFINE_LEAF_EXPORT(sub_00F5D180)
