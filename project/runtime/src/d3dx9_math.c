#include "skyrecom/d3dx9_math.h"
#include "skyrecom/memory.h"
#include "skyrecom/cpu_context.h"
#include <math.h>
#include <string.h>

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define SKYRECOM_D3DX_NEON 1
#else
#define SKYRECOM_D3DX_NEON 0
#endif

static inline uintptr_t d3dx_mem_base(void) {
#if defined(SKYRECOM_PINNED_REGS) && defined(__aarch64__)
    uintptr_t b;
    __asm__("mov %0, x27" : "=r"(b));
    if (__builtin_expect(b != 0u, 1)) return b;
#endif
    return (uintptr_t)g_mem_base;
}

static inline uint32_t d3dx_arg32_fast(uintptr_t base, uint32_t esp, int idx) {
    uint32_t va = esp + 4u + (uint32_t)(idx * 4);
    if (__builtin_expect(base != 0u && va >= 0x10000u, 1)) {
        uint32_t v;
        memcpy(&v, (const void*)(base + (uintptr_t)va), 4u);
        return v;
    }
    uint32_t* p = (uint32_t*)guest_to_host(va);
    return p ? *p : 0u;
}

static inline void* d3dx_ptr_fast(uintptr_t base, uint32_t va, uint32_t size, int is_write) {
    if (__builtin_expect(base != 0u && va >= 0x10000u && va <= (0xFFFF0000u - size), 1)) {
        return (void*)(base + (uintptr_t)va);
    }
    return guest_to_host_checked(va, size, is_write);
}

static inline void d3dx_ret_stdcall_ctx(SKYRECOM_CPU_CONTEXT* ctx, uint32_t ret_eax, int arg_bytes) {
    SKYRECOM_REG_EAX(ctx) = ret_eax;
    SKYRECOM_REG_ESP(ctx) += (uint32_t)(arg_bytes + 4);
}

void skyrecom_d3dx_vec3_transform_coord(SKYRECOM_D3DXVECTOR3* out,
                                        const SKYRECOM_D3DXVECTOR3* v,
                                        const SKYRECOM_D3DXMATRIX* m) {
    if (!out || !v || !m) return;
    float x = v->x, y = v->y, z = v->z;
    float rx = x * m->m[0][0] + y * m->m[1][0] + z * m->m[2][0] + m->m[3][0];
    float ry = x * m->m[0][1] + y * m->m[1][1] + z * m->m[2][1] + m->m[3][1];
    float rz = x * m->m[0][2] + y * m->m[1][2] + z * m->m[2][2] + m->m[3][2];
    float rw = x * m->m[0][3] + y * m->m[1][3] + z * m->m[2][3] + m->m[3][3];
    if (rw != 0.0f) {
        float inv = 1.0f / rw;
        rx *= inv;
        ry *= inv;
        rz *= inv;
    }
    out->x = rx;
    out->y = ry;
    out->z = rz;
}

void skyrecom_d3dx_vec3_transform_normal(SKYRECOM_D3DXVECTOR3* out,
                                         const SKYRECOM_D3DXVECTOR3* v,
                                         const SKYRECOM_D3DXMATRIX* m) {
    if (!out || !v || !m) return;
    float x = v->x, y = v->y, z = v->z;
    out->x = x * m->m[0][0] + y * m->m[1][0] + z * m->m[2][0];
    out->y = x * m->m[0][1] + y * m->m[1][1] + z * m->m[2][1];
    out->z = x * m->m[0][2] + y * m->m[1][2] + z * m->m[2][2];
}

void skyrecom_d3dx_vec3_normalize(SKYRECOM_D3DXVECTOR3* out,
                                  const SKYRECOM_D3DXVECTOR3* v) {
    if (!out || !v) return;
    float x = v->x, y = v->y, z = v->z;
    float len = sqrtf(x * x + y * y + z * z);
    if (len != 0.0f) {
        float inv = 1.0f / len;
        out->x = x * inv;
        out->y = y * inv;
        out->z = z * inv;
    } else {
        out->x = 0.0f;
        out->y = 0.0f;
        out->z = 0.0f;
    }
}

void skyrecom_d3dx_matrix_multiply(SKYRECOM_D3DXMATRIX* out,
                                   const SKYRECOM_D3DXMATRIX* m1,
                                   const SKYRECOM_D3DXMATRIX* m2) {
    if (!out || !m1 || !m2) return;
#if SKYRECOM_D3DX_NEON
    const float* a = &m1->m[0][0];
    const float* b = &m2->m[0][0];
    float32x4_t b0 = vld1q_f32(b + 0);
    float32x4_t b1 = vld1q_f32(b + 4);
    float32x4_t b2 = vld1q_f32(b + 8);
    float32x4_t b3 = vld1q_f32(b + 12);

    float32x4_t a0 = vld1q_f32(a + 0);
    float32x4_t a1 = vld1q_f32(a + 4);
    float32x4_t a2 = vld1q_f32(a + 8);
    float32x4_t a3 = vld1q_f32(a + 12);

    float32x4_t r0 = vmulq_laneq_f32(b0, a0, 0);
    r0 = vfmaq_laneq_f32(r0, b1, a0, 1);
    r0 = vfmaq_laneq_f32(r0, b2, a0, 2);
    r0 = vfmaq_laneq_f32(r0, b3, a0, 3);

    float32x4_t r1 = vmulq_laneq_f32(b0, a1, 0);
    r1 = vfmaq_laneq_f32(r1, b1, a1, 1);
    r1 = vfmaq_laneq_f32(r1, b2, a1, 2);
    r1 = vfmaq_laneq_f32(r1, b3, a1, 3);

    float32x4_t r2 = vmulq_laneq_f32(b0, a2, 0);
    r2 = vfmaq_laneq_f32(r2, b1, a2, 1);
    r2 = vfmaq_laneq_f32(r2, b2, a2, 2);
    r2 = vfmaq_laneq_f32(r2, b3, a2, 3);

    float32x4_t r3 = vmulq_laneq_f32(b0, a3, 0);
    r3 = vfmaq_laneq_f32(r3, b1, a3, 1);
    r3 = vfmaq_laneq_f32(r3, b2, a3, 2);
    r3 = vfmaq_laneq_f32(r3, b3, a3, 3);

    float* d = &out->m[0][0];
    vst1q_f32(d + 0,  r0);
    vst1q_f32(d + 4,  r1);
    vst1q_f32(d + 8,  r2);
    vst1q_f32(d + 12, r3);
#else
    SKYRECOM_D3DXMATRIX tmp;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            tmp.m[i][j] = m1->m[i][0] * m2->m[0][j] +
                          m1->m[i][1] * m2->m[1][j] +
                          m1->m[i][2] * m2->m[2][j] +
                          m1->m[i][3] * m2->m[3][j];
        }
    }
    *out = tmp;
#endif
}

void skyrecom_d3dx_matrix_multiply_transpose(SKYRECOM_D3DXMATRIX* out,
                                             const SKYRECOM_D3DXMATRIX* m1,
                                             const SKYRECOM_D3DXMATRIX* m2) {
    if (!out || !m1 || !m2) return;
#if SKYRECOM_D3DX_NEON
    /* Fused NEON 4x4 Multiply + Transpose directly in V-registers (zero intermediate buffer!) */
    const float* a = &m1->m[0][0];
    const float* b = &m2->m[0][0];
    float32x4_t b0 = vld1q_f32(b + 0);
    float32x4_t b1 = vld1q_f32(b + 4);
    float32x4_t b2 = vld1q_f32(b + 8);
    float32x4_t b3 = vld1q_f32(b + 12);

    float32x4_t a0 = vld1q_f32(a + 0);
    float32x4_t a1 = vld1q_f32(a + 4);
    float32x4_t a2 = vld1q_f32(a + 8);
    float32x4_t a3 = vld1q_f32(a + 12);

    float32x4_t r0 = vmulq_laneq_f32(b0, a0, 0);
    r0 = vfmaq_laneq_f32(r0, b1, a0, 1);
    r0 = vfmaq_laneq_f32(r0, b2, a0, 2);
    r0 = vfmaq_laneq_f32(r0, b3, a0, 3);

    float32x4_t r1 = vmulq_laneq_f32(b0, a1, 0);
    r1 = vfmaq_laneq_f32(r1, b1, a1, 1);
    r1 = vfmaq_laneq_f32(r1, b2, a1, 2);
    r1 = vfmaq_laneq_f32(r1, b3, a1, 3);

    float32x4_t r2 = vmulq_laneq_f32(b0, a2, 0);
    r2 = vfmaq_laneq_f32(r2, b1, a2, 1);
    r2 = vfmaq_laneq_f32(r2, b2, a2, 2);
    r2 = vfmaq_laneq_f32(r2, b3, a2, 3);

    float32x4_t r3 = vmulq_laneq_f32(b0, a3, 0);
    r3 = vfmaq_laneq_f32(r3, b1, a3, 1);
    r3 = vfmaq_laneq_f32(r3, b2, a3, 2);
    r3 = vfmaq_laneq_f32(r3, b3, a3, 3);

    float32x4_t t0 = vtrn1q_f32(r0, r1);
    float32x4_t t1 = vtrn2q_f32(r0, r1);
    float32x4_t t2 = vtrn1q_f32(r2, r3);
    float32x4_t t3 = vtrn2q_f32(r2, r3);

    float* d = &out->m[0][0];
    vst1q_f32(d + 0,  vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(t0), vreinterpretq_f64_f32(t2))));
    vst1q_f32(d + 4,  vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(t1), vreinterpretq_f64_f32(t3))));
    vst1q_f32(d + 8,  vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(t0), vreinterpretq_f64_f32(t2))));
    vst1q_f32(d + 12, vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(t1), vreinterpretq_f64_f32(t3))));
#else
    SKYRECOM_D3DXMATRIX prod;
    skyrecom_d3dx_matrix_multiply(&prod, m1, m2);
    skyrecom_d3dx_matrix_transpose(out, &prod);
#endif
}

void skyrecom_d3dx_matrix_transpose(SKYRECOM_D3DXMATRIX* out,
                                    const SKYRECOM_D3DXMATRIX* m) {
    if (!out || !m) return;
#if SKYRECOM_D3DX_NEON
    const float* s = &m->m[0][0];
    float32x4_t r0 = vld1q_f32(s + 0);
    float32x4_t r1 = vld1q_f32(s + 4);
    float32x4_t r2 = vld1q_f32(s + 8);
    float32x4_t r3 = vld1q_f32(s + 12);
    float32x4_t t0 = vtrn1q_f32(r0, r1);
    float32x4_t t1 = vtrn2q_f32(r0, r1);
    float32x4_t t2 = vtrn1q_f32(r2, r3);
    float32x4_t t3 = vtrn2q_f32(r2, r3);
    float* d = &out->m[0][0];
    vst1q_f32(d + 0,  vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(t0), vreinterpretq_f64_f32(t2))));
    vst1q_f32(d + 4,  vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(t1), vreinterpretq_f64_f32(t3))));
    vst1q_f32(d + 8,  vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(t0), vreinterpretq_f64_f32(t2))));
    vst1q_f32(d + 12, vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(t1), vreinterpretq_f64_f32(t3))));
#else
    SKYRECOM_D3DXMATRIX tmp;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            tmp.m[i][j] = m->m[j][i];
        }
    }
    *out = tmp;
#endif
}

int skyrecom_d3dx_matrix_inverse(SKYRECOM_D3DXMATRIX* out,
                                 float* out_det,
                                 const SKYRECOM_D3DXMATRIX* m) {
    if (!out || !m) return 0;
    const float* s = &m->m[0][0];
    double inv[16];

    inv[0] = (double)s[5]  * s[10] * s[15] - (double)s[5]  * s[11] * s[14] -
             (double)s[9]  * s[6]  * s[15] + (double)s[9]  * s[7]  * s[14] +
             (double)s[13] * s[6]  * s[11] - (double)s[13] * s[7]  * s[10];

    inv[4] = -(double)s[4]  * s[10] * s[15] + (double)s[4]  * s[11] * s[14] +
              (double)s[8]  * s[6]  * s[15] - (double)s[8]  * s[7]  * s[14] -
              (double)s[12] * s[6]  * s[11] + (double)s[12] * s[7]  * s[10];

    inv[8] = (double)s[4]  * s[9] * s[15] - (double)s[4]  * s[11] * s[13] -
             (double)s[8]  * s[5] * s[15] + (double)s[8]  * s[7]  * s[13] +
             (double)s[12] * s[5] * s[11] - (double)s[12] * s[7]  * s[9];

    inv[12] = -(double)s[4]  * s[9] * s[14] + (double)s[4]  * s[10] * s[13] +
               (double)s[8]  * s[5] * s[14] - (double)s[8]  * s[6]  * s[13] -
               (double)s[12] * s[5] * s[10] + (double)s[12] * s[6]  * s[9];

    double det = (double)s[0] * inv[0] + (double)s[1] * inv[4] +
                 (double)s[2] * inv[8] + (double)s[3] * inv[12];
    if (out_det) *out_det = (float)det;
    if (det == 0.0) return 0;

    inv[1] = -(double)s[1]  * s[10] * s[15] + (double)s[1]  * s[11] * s[14] +
              (double)s[9]  * s[2]  * s[15] - (double)s[9]  * s[3]  * s[14] -
              (double)s[13] * s[2]  * s[11] + (double)s[13] * s[3]  * s[10];

    inv[5] = (double)s[0]  * s[10] * s[15] - (double)s[0]  * s[11] * s[14] -
             (double)s[8]  * s[2]  * s[15] + (double)s[8]  * s[3]  * s[14] +
             (double)s[12] * s[2]  * s[11] - (double)s[12] * s[3]  * s[10];

    inv[9] = -(double)s[0]  * s[9] * s[15] + (double)s[0]  * s[11] * s[13] +
              (double)s[8]  * s[1] * s[15] - (double)s[8]  * s[3]  * s[13] -
              (double)s[12] * s[1] * s[11] + (double)s[12] * s[3]  * s[9];

    inv[13] = (double)s[0]  * s[9] * s[14] - (double)s[0]  * s[10] * s[13] -
              (double)s[8]  * s[1] * s[14] + (double)s[8]  * s[2]  * s[13] +
              (double)s[12] * s[1] * s[10] - (double)s[12] * s[2]  * s[9];

    inv[2] = (double)s[1]  * s[6] * s[15] - (double)s[1]  * s[7] * s[14] -
             (double)s[5]  * s[2] * s[15] + (double)s[5]  * s[3] * s[14] +
             (double)s[13] * s[2] * s[7]  - (double)s[13] * s[3] * s[6];

    inv[6] = -(double)s[0]  * s[6] * s[15] + (double)s[0]  * s[7] * s[14] +
              (double)s[4]  * s[2] * s[15] - (double)s[4]  * s[3] * s[14] -
              (double)s[12] * s[2] * s[7]  + (double)s[12] * s[3] * s[6];

    inv[10] = (double)s[0]  * s[5] * s[15] - (double)s[0]  * s[7] * s[13] -
              (double)s[4]  * s[1] * s[15] + (double)s[4]  * s[3] * s[13] +
              (double)s[12] * s[1] * s[7]  - (double)s[12] * s[3] * s[5];

    inv[14] = -(double)s[0]  * s[5] * s[14] + (double)s[0]  * s[6] * s[13] +
               (double)s[4]  * s[1] * s[14] - (double)s[4]  * s[2] * s[13] -
               (double)s[12] * s[1] * s[6]  + (double)s[12] * s[2] * s[5];

    inv[3] = -(double)s[1] * s[6] * s[11] + (double)s[1] * s[7] * s[10] +
              (double)s[5] * s[2] * s[11] - (double)s[5] * s[3] * s[10] -
              (double)s[9] * s[2] * s[7]  + (double)s[9] * s[3] * s[6];

    inv[7] = (double)s[0] * s[6] * s[11] - (double)s[0] * s[7] * s[10] -
             (double)s[4] * s[2] * s[11] + (double)s[4] * s[3] * s[10] +
             (double)s[8] * s[2] * s[7]  - (double)s[8] * s[3] * s[6];

    inv[11] = -(double)s[0] * s[5] * s[11] + (double)s[0] * s[7] * s[9] +
               (double)s[4] * s[1] * s[11] - (double)s[4] * s[3] * s[9] -
               (double)s[8] * s[1] * s[7]  + (double)s[8] * s[3] * s[5];

    inv[15] = (double)s[0] * s[5] * s[10] - (double)s[0] * s[6] * s[9] -
              (double)s[4] * s[1] * s[10] + (double)s[4] * s[2] * s[9] +
              (double)s[8] * s[1] * s[6]  - (double)s[8] * s[2] * s[5];

    double inv_det = 1.0 / det;
    float* dst = &out->m[0][0];
    for (int i = 0; i < 16; ++i) {
        dst[i] = (float)(inv[i] * inv_det);
    }
    return 1;
}

void skyrecom_d3dx_plane_normalize(SKYRECOM_D3DXPLANE* out, const SKYRECOM_D3DXPLANE* p) {
    if (!out || !p) return;
    float a = p->a, b = p->b, c = p->c, d = p->d;
    float len = sqrtf(a * a + b * b + c * c);
    if (len != 0.0f) {
        float inv = 1.0f / len;
        out->a = a * inv;
        out->b = b * inv;
        out->c = c * inv;
        out->d = d * inv;
    } else {
        out->a = 0.0f;
        out->b = 0.0f;
        out->c = 0.0f;
        out->d = 0.0f;
    }
}

void skyrecom_d3dx_plane_transform(SKYRECOM_D3DXPLANE* out,
                                   const SKYRECOM_D3DXPLANE* p,
                                   const SKYRECOM_D3DXMATRIX* m) {
    if (!out || !p || !m) return;
    float a = p->a, b = p->b, c = p->c, d = p->d;
    out->a = a * m->m[0][0] + b * m->m[1][0] + c * m->m[2][0] + d * m->m[3][0];
    out->b = a * m->m[0][1] + b * m->m[1][1] + c * m->m[2][1] + d * m->m[3][1];
    out->c = a * m->m[0][2] + b * m->m[1][2] + c * m->m[2][2] + d * m->m[3][2];
    out->d = a * m->m[0][3] + b * m->m[1][3] + c * m->m[2][3] + d * m->m[3][3];
}

void bridge_D3DXVec3TransformCoord(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t v_va   = d3dx_arg32_fast(base, esp, 1);
    uint32_t m_va   = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXVECTOR3* out = (SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, out_va, 12u, 1);
    const SKYRECOM_D3DXVECTOR3* v = (const SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, v_va, 12u, 0);
    const SKYRECOM_D3DXMATRIX*  m = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m_va, 64u, 0);
    if (out && v && m) skyrecom_d3dx_vec3_transform_coord(out, v, m);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 12);
}

void bridge_D3DXVec3TransformNormal(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t v_va   = d3dx_arg32_fast(base, esp, 1);
    uint32_t m_va   = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXVECTOR3* out = (SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, out_va, 12u, 1);
    const SKYRECOM_D3DXVECTOR3* v = (const SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, v_va, 12u, 0);
    const SKYRECOM_D3DXMATRIX*  m = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m_va, 64u, 0);
    if (out && v && m) skyrecom_d3dx_vec3_transform_normal(out, v, m);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 12);
}

void bridge_D3DXVec3Normalize(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t v_va   = d3dx_arg32_fast(base, esp, 1);
    SKYRECOM_D3DXVECTOR3* out = (SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, out_va, 12u, 1);
    const SKYRECOM_D3DXVECTOR3* v = (const SKYRECOM_D3DXVECTOR3*)d3dx_ptr_fast(base, v_va, 12u, 0);
    if (out && v) skyrecom_d3dx_vec3_normalize(out, v);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 8);
}

void bridge_D3DXMatrixMultiplyTranspose(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t m1_va  = d3dx_arg32_fast(base, esp, 1);
    uint32_t m2_va  = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXMATRIX* out = (SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, out_va, 64u, 1);
    const SKYRECOM_D3DXMATRIX* m1 = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m1_va, 64u, 0);
    const SKYRECOM_D3DXMATRIX* m2 = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m2_va, 64u, 0);
    if (out && m1 && m2) skyrecom_d3dx_matrix_multiply_transpose(out, m1, m2);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 12);
}

void bridge_D3DXMatrixInverse(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t det_va = d3dx_arg32_fast(base, esp, 1);
    uint32_t m_va   = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXMATRIX* out = (SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, out_va, 64u, 1);
    float* det = det_va ? (float*)d3dx_ptr_fast(base, det_va, 4u, 1) : NULL;
    const SKYRECOM_D3DXMATRIX* m = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m_va, 64u, 0);
    int ok = (out && m) ? skyrecom_d3dx_matrix_inverse(out, det, m) : 0;
    d3dx_ret_stdcall_ctx(ctx, ok ? out_va : 0u, 12);
}

void bridge_D3DXMatrixTranspose(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t m_va   = d3dx_arg32_fast(base, esp, 1);
    SKYRECOM_D3DXMATRIX* out = (SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, out_va, 64u, 1);
    const SKYRECOM_D3DXMATRIX* m = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m_va, 64u, 0);
    if (out && m) skyrecom_d3dx_matrix_transpose(out, m);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 8);
}

void bridge_D3DXPlaneNormalize(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t p_va   = d3dx_arg32_fast(base, esp, 1);
    SKYRECOM_D3DXPLANE* out = (SKYRECOM_D3DXPLANE*)d3dx_ptr_fast(base, out_va, 16u, 1);
    const SKYRECOM_D3DXPLANE* p = (const SKYRECOM_D3DXPLANE*)d3dx_ptr_fast(base, p_va, 16u, 0);
    if (out && p) skyrecom_d3dx_plane_normalize(out, p);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 8);
}

void bridge_D3DXPlaneTransform(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t p_va   = d3dx_arg32_fast(base, esp, 1);
    uint32_t m_va   = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXPLANE* out = (SKYRECOM_D3DXPLANE*)d3dx_ptr_fast(base, out_va, 16u, 1);
    const SKYRECOM_D3DXPLANE*  p = (const SKYRECOM_D3DXPLANE*)d3dx_ptr_fast(base, p_va, 16u, 0);
    const SKYRECOM_D3DXMATRIX* m = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m_va, 64u, 0);
    if (out && p && m) skyrecom_d3dx_plane_transform(out, p, m);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 12);
}

void bridge_D3DXMatrixMultiply(void) {
    SKYRECOM_CPU_CONTEXT* const ctx = skyrecom_cpu_ctx();
    const uintptr_t base = d3dx_mem_base();
    const uint32_t esp = SKYRECOM_REG_ESP(ctx);
    uint32_t out_va = d3dx_arg32_fast(base, esp, 0);
    uint32_t m1_va  = d3dx_arg32_fast(base, esp, 1);
    uint32_t m2_va  = d3dx_arg32_fast(base, esp, 2);
    SKYRECOM_D3DXMATRIX* out = (SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, out_va, 64u, 1);
    const SKYRECOM_D3DXMATRIX* m1 = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m1_va, 64u, 0);
    const SKYRECOM_D3DXMATRIX* m2 = (const SKYRECOM_D3DXMATRIX*)d3dx_ptr_fast(base, m2_va, 64u, 0);
    if (out && m1 && m2) skyrecom_d3dx_matrix_multiply(out, m1, m2);
    d3dx_ret_stdcall_ctx(ctx, out ? out_va : 0u, 12);
}
