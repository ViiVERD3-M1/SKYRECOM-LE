#define CINTERFACE
#define COBJMACROS
#define NOMINMAX

#include "skyrecom/types.h"
#include <d3d9.h>
#include "skyrecom/graphics_interface.h"
#include "skyrecom/malvyr_native_bridge.h"
#include "skyrecom/d3d9_guest_abi.h"
#include "skyrecom/d3dx9_hlsl.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/window.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#if !defined(_WIN32)
#include <dlfcn.h>
#include <time.h>
#include <sched.h>
#include <unistd.h>
#endif
#define D3D9_TRACE_LOG(...) fprintf(stderr, __VA_ARGS__)

/* ============================================================================
 * Constants, Locks & Provider State
 * ============================================================================ */

#define MAX_D3D9_WRAPPERS      16384u
#define MAX_D3D9_LOCK_SLOTS    16u
#define MAX_D3D9_HWND_MAPS     32u
#define MAX_D3D9_VTBL_METHODS  128u
#define MAX_D3D9_HDC_MAPS      32u

typedef struct {
    int      active;
    int      pool_slot; /* -1 = wrapper-owned VirtualAlloc, >= 0 = borrowed from s_lock_pool */
    uint32_t sub_key; /* face*64 + level (or 0 for VB/IB/Surface) */
    void*    native_ptr;
    uint32_t offset;
    uint32_t bytes;
    uint32_t flags;
    uint32_t shadow_va;
    uint32_t shadow_cap;
} d3d9_lock_slot_t;

typedef struct {
    int                   in_use;
    uint32_t              generation;
    skyrecom_d3d9_iface_t iface;
    void*                 native_obj;
    uint32_t              guest_va;
    uint32_t              guest_refcount;
    uint32_t              usage;
    uint32_t              buf_size;
    uint32_t              fmt;
    uint32_t              cached_rt_fmt;
    uint8_t               rt_fmt_valid;
    uint8_t               zero_copy_backing;
    uint64_t              written_mask;
    d3d9_lock_slot_t      locks[MAX_D3D9_LOCK_SLOTS];
} d3d9_wrapper_t;

/* Onda 1: Transient staging pool for non-dynamic texture/VB/IB locks.
 * Eliminates VirtualAlloc/mprotect storms during cell streaming and avoids permanent
 * 32-bit guest VA bloat from keeping shadow buffers on static assets after Unlock. */
#define D3D9_LOCK_POOL_SLOTS     8u
#define D3D9_LOCK_POOL_MAX_BYTES (8u * 1024u * 1024u)
typedef struct {
    int      in_use;
    uint32_t shadow_va;
    uint32_t shadow_cap;
} d3d9_lock_pool_entry_t;
static d3d9_lock_pool_entry_t s_lock_pool[D3D9_LOCK_POOL_SLOTS];

typedef struct {
    uint32_t guest_hwnd;
    void*    native_window;
} d3d9_hwnd_map_t;

static volatile int s_bridge_lock = 0;
static inline void bridge_lock(void) {
    while (__atomic_exchange_n(&s_bridge_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        /* wait */
    }
}
static inline void bridge_unlock(void) {
    __atomic_store_n(&s_bridge_lock, 0, __ATOMIC_RELEASE);
}

static int                       s_initialized = 0;
static graphics_backend_type_t   s_backend     = GRAPHICS_BACKEND_MALVYR_9;
static void*                     s_backend_dl  = NULL;
static pfn_Direct3DCreate9       s_pfn_create9 = NULL;
static pfn_SkyRecomD3D9SetNativeWindow s_pfn_set_win = NULL;
static pfn_SkyRecomD3D9SetSDLWindow s_pfn_set_sdl_win = NULL;
static pfn_D3DPERF_SetOptions    s_pfn_perf    = NULL;
static pfn_SkyRecomD3D9SetVulkanLibrary s_pfn_set_vk_lib = NULL;
static pfn_SkyRecomD3D9GetVulkanLibrary s_pfn_get_vk_lib = NULL;
static pfn_SkyRecomD3D9GetShaderCacheProgress s_pfn_shader_prog = NULL;
static pfn_SkyRecomD3D9SetPostFx s_pfn_post_fx = NULL;
typedef void (*pfn_SkyRecomD3D9ReportFrameSleepNs)(int64_t sleep_ns);
static pfn_SkyRecomD3D9SetHudMode s_pfn_set_hud = NULL;
static pfn_SkyRecomD3D9ReportFrameSleepNs s_pfn_report_sleep_ns = NULL;
static pfn_SkyRecomD3D9GetPerfStats s_pfn_perf_stats = NULL;
static const malvyr_native_v1_t* s_m9_native   = NULL;
static void*                     s_vk_lib_handle = NULL;
static int                       s_provider_explicit = 0;

static void*                     s_native_window = NULL;
static void*                     s_sdl_window = NULL;
static void*                     s_sdl_synced_ptr = NULL;
static void*                     s_native_synced_ptr = NULL;
static d3d9_hwnd_map_t           s_hwnd_maps[MAX_D3D9_HWND_MAPS];
static char                      s_state_cache_dir[512];
static char                      s_bcn_cache_dir[512];

static d3d9_wrapper_t            s_wrappers[MAX_D3D9_WRAPPERS];
/* Wave 1: Compact 128 KiB L2-resident native pointer table (26x denser than 3.41 MB s_wrappers[]) */
static void*                     s_wrapper_native[MAX_D3D9_WRAPPERS];
static uint32_t                  s_arena_va = 0u;
static uint32_t                  s_vtbl_va[SKYRECOM_D3D9_IFACE_COUNT];
static uint32_t                  s_objs_base_va = 0u;
static int                       s_thunks_registered = 0;
static uint32_t                  s_next_thunk_idx = 0u;

/* OPT-01: O(1) open-addressed native pointer -> wrapper index hash table (backward-shift delete, zero tombstones) */
#define D3D9_PTR_HT_SIZE 32768u
#define D3D9_PTR_HT_MASK (D3D9_PTR_HT_SIZE - 1u)
static uint16_t                  s_ptr_ht[D3D9_PTR_HT_SIZE];
static uint32_t                  s_wrapper_free_hint = 0u;
static uint32_t                  s_tex_err_log_count = 0u;

static inline int d3d9_tex_err_should_log(void) {
    return __atomic_fetch_add(&s_tex_err_log_count, 1u, __ATOMIC_RELAXED) < 32u;
}

/* OPT-01: Spec-safe IDirect3DDevice9 Guest-Side State Cache & Deduplication */
#define D3D9_CACHE_MAX_RS       256u
#define D3D9_CACHE_MAX_SAMPLERS 20u /* 0..15 PS + 16..19 mapped from 256..259 VS */
#define D3D9_CACHE_MAX_SSTATES  16u
#define D3D9_CACHE_MAX_TSS_STG  8u
#define D3D9_CACHE_MAX_TSS_TYP  34u
#define D3D9_CACHE_MAX_STREAMS  8u
#define D3D9_CACHE_MAX_VS_CONST 256u
#define D3D9_CACHE_MAX_PS_CONST 224u

typedef struct {
    IDirect3DDevice9* dev;
    uint32_t          dev_va;
    int               in_state_block;
    uint8_t           rs_valid[D3D9_CACHE_MAX_RS];
    uint32_t          rs_val[D3D9_CACHE_MAX_RS];
    uint8_t           ss_valid[D3D9_CACHE_MAX_SAMPLERS][D3D9_CACHE_MAX_SSTATES];
    uint32_t          ss_val[D3D9_CACHE_MAX_SAMPLERS][D3D9_CACHE_MAX_SSTATES];
    uint8_t           tex_valid[D3D9_CACHE_MAX_SAMPLERS];
    void*             tex_val[D3D9_CACHE_MAX_SAMPLERS];
    uint32_t          tex_va[D3D9_CACHE_MAX_SAMPLERS];
    uint8_t           tss_valid[D3D9_CACHE_MAX_TSS_STG][D3D9_CACHE_MAX_TSS_TYP];
    uint32_t          tss_val[D3D9_CACHE_MAX_TSS_STG][D3D9_CACHE_MAX_TSS_TYP];
    uint8_t           vs_valid, ps_valid, vd_valid, ib_valid, fvf_valid;
    void*             vs_val;
    uint32_t          vs_va;
    void*             ps_val;
    uint32_t          ps_va;
    void*             vd_val;
    uint32_t          vd_va;
    void*             ib_val;
    uint32_t          ib_va;
    uint32_t          fvf_val;
    uint8_t           stream_valid[D3D9_CACHE_MAX_STREAMS];
    void*             stream_vb[D3D9_CACHE_MAX_STREAMS];
    uint32_t          stream_vb_va[D3D9_CACHE_MAX_STREAMS];
    uint32_t          stream_off[D3D9_CACHE_MAX_STREAMS];
    uint32_t          stream_stride[D3D9_CACHE_MAX_STREAMS];
    uint64_t          vsc_valid_mask[4];
    uint32_t          vsc_bits[D3D9_CACHE_MAX_VS_CONST][4] __attribute__((aligned(16)));
    uint64_t          psc_valid_mask[4];
    uint32_t          psc_bits[D3D9_CACHE_MAX_PS_CONST][4] __attribute__((aligned(16)));
    /* Onda 2: Dirty VS/PS constant coalescing bounds (lo > hi => clean) */
    uint16_t          vsc_dirty_lo;
    uint16_t          vsc_dirty_hi;
    uint16_t          psc_dirty_lo;
    uint16_t          psc_dirty_hi;
    /* Bridge v5: Deferred bind bitmask (MALVYR_PKT_STREAM0|INDICES|DECL|VS|PS) */
    uint32_t          m9_pkt_dirty;
    uint64_t          calls_total;
    uint64_t          hits_total;
    uint64_t          hits_rs, hits_ss, hits_tex, hits_vsc, hits_psc, hits_other;
} d3d9_state_cache_t;

static inline int d3d9_vec4_neq(const void* a, const void* b) {
#if defined(__aarch64__)
    uint64x2_t va = vreinterpretq_u64_u8(vld1q_u8((const uint8_t*)a));
    uint64x2_t vb = vreinterpretq_u64_u8(vld1q_u8((const uint8_t*)b));
    uint64x2_t x  = veorq_u64(va, vb);
    return (vgetq_lane_u64(x, 0) | vgetq_lane_u64(x, 1)) != 0ULL;
#else
    uint64_t a0, a1, b0, b1;
    memcpy(&a0, a, 8);
    memcpy(&a1, (const uint8_t*)a + 8, 8);
    memcpy(&b0, b, 8);
    memcpy(&b1, (const uint8_t*)b + 8, 8);
    return ((a0 ^ b0) | (a1 ^ b1)) != 0ULL;
#endif
}

static inline void d3d9_const_mark_valid(uint64_t mask[4], UINT start, UINT cnt) {
    UINT rem = cnt;
    UINT pos = start;
    while (rem > 0u) {
        UINT word = pos >> 6;
        UINT bit  = pos & 63u;
        UINT take = 64u - bit;
        if (take > rem) take = rem;
        uint64_t bits = (take == 64u) ? ~0ULL : (((1ULL << take) - 1ULL) << bit);
        mask[word] |= bits;
        pos += take;
        rem -= take;
    }
}

static d3d9_state_cache_t s_sc;

static inline void d3d9_sc_flush_pending_binds(IDirect3DDevice9* dev) {
    uint32_t dm = s_sc.m9_pkt_dirty;
    if (__builtin_expect(dm == 0u, 1)) return;
    s_sc.m9_pkt_dirty = 0u;
    if (!dev || !s_m9_native || s_m9_native->api_version < 5u || !s_m9_native->sync_bound_packet) return;
    malvyr_draw_packet_t pkt;
    pkt.dirty_mask     = dm;
    pkt.stream0_offset = s_sc.stream_off[0];
    pkt.stream0_stride = s_sc.stream_stride[0];
    pkt.stream0_vb     = s_sc.stream_vb[0];
    pkt.indices_ib     = s_sc.ib_val;
    pkt.vertex_decl    = s_sc.vd_val;
    pkt.vertex_shader  = s_sc.vs_val;
    pkt.pixel_shader   = s_sc.ps_val;
    s_m9_native->sync_bound_packet(dev, &pkt);
}

static inline void d3d9_sc_reset(IDirect3DDevice9* dev) {
    IDirect3DDevice9* prev_dev = s_sc.dev;
    if (prev_dev && s_sc.m9_pkt_dirty) {
        d3d9_sc_flush_pending_binds(prev_dev);
    }
    uint64_t ct = s_sc.calls_total, ht = s_sc.hits_total;
    uint64_t hr = s_sc.hits_rs, hs = s_sc.hits_ss, hx = s_sc.hits_tex;
    uint64_t hv = s_sc.hits_vsc, hp = s_sc.hits_psc, ho = s_sc.hits_other;
    if (dev != NULL && dev == prev_dev) {
        /* Preserve live VS/PS constant bank values when resetting same device (e.g. EndStateBlock)
         * so MALVYR 9 direct external constant bank remains 100% in sync! */
        s_sc.dev_va = 0u;
        s_sc.in_state_block = 0;
        memset(s_sc.rs_valid, 0, sizeof(s_sc.rs_valid));
        memset(s_sc.ss_valid, 0, sizeof(s_sc.ss_valid));
        memset(s_sc.tex_valid, 0, sizeof(s_sc.tex_valid));
        memset(s_sc.tss_valid, 0, sizeof(s_sc.tss_valid));
        memset(s_sc.vsc_valid_mask, 0, sizeof(s_sc.vsc_valid_mask));
        memset(s_sc.psc_valid_mask, 0, sizeof(s_sc.psc_valid_mask));
        memset(s_sc.stream_valid, 0, sizeof(s_sc.stream_valid));
        s_sc.ib_valid = 0u; s_sc.vs_valid = 0u; s_sc.ps_valid = 0u;
        s_sc.vd_valid = 0u; s_sc.fvf_valid = 0u;
    } else {
        if (prev_dev && s_m9_native && s_m9_native->api_version >= 4u && s_m9_native->bind_const_banks) {
            s_m9_native->bind_const_banks(prev_dev, NULL, NULL);
        }
        memset(&s_sc, 0, sizeof(s_sc));
    }
    s_sc.dev = dev;
    s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
    s_sc.vsc_dirty_hi = 0u;
    s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
    s_sc.psc_dirty_hi = 0u;
    s_sc.calls_total = ct; s_sc.hits_total = ht;
    s_sc.hits_rs = hr; s_sc.hits_ss = hs; s_sc.hits_tex = hx;
    s_sc.hits_vsc = hv; s_sc.hits_psc = hp; s_sc.hits_other = ho;
    if (dev && s_m9_native && s_m9_native->api_version >= 4u && s_m9_native->bind_const_banks) {
        s_m9_native->bind_const_banks(dev, (const float*)s_sc.vsc_bits, (const float*)s_sc.psc_bits);
    }
}

static inline int d3d9_const_range_valid(const uint64_t mask[4], uint32_t lo, uint32_t hi) {
    uint32_t pos = lo;
    while (pos <= hi) {
        uint32_t word = pos >> 6;
        uint32_t bit  = pos & 63u;
        uint32_t take = 64u - bit;
        uint32_t rem  = (hi - pos) + 1u;
        if (take > rem) take = rem;
        uint64_t bits = (take == 64u) ? ~0ULL : (((1ULL << take) - 1ULL) << bit);
        if ((mask[word] & bits) != bits) return 0;
        pos += take;
    }
    return 1;
}

static inline void d3d9_sc_flush_dirty_consts(IDirect3DDevice9* dev) {
    if (__builtin_expect(s_sc.m9_pkt_dirty != 0u, 0)) {
        d3d9_sc_flush_pending_binds(dev);
    }
    int has_vs = (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi);
    int has_ps = (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi);
    if (__builtin_expect(!has_vs && !has_ps, 1)) return;
    uint32_t vs_start = 0u, vs_cnt = 0u, ps_start = 0u, ps_cnt = 0u;
    const float* vs_ptr = NULL;
    const float* ps_ptr = NULL;
    if (has_vs) {
        vs_start = s_sc.vsc_dirty_lo;
        vs_cnt   = (uint32_t)(s_sc.vsc_dirty_hi - s_sc.vsc_dirty_lo) + 1u;
        vs_ptr   = (const float*)s_sc.vsc_bits[vs_start];
        s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
        s_sc.vsc_dirty_hi = 0u;
    }
    if (has_ps) {
        ps_start = s_sc.psc_dirty_lo;
        ps_cnt   = (uint32_t)(s_sc.psc_dirty_hi - s_sc.psc_dirty_lo) + 1u;
        ps_ptr   = (const float*)s_sc.psc_bits[ps_start];
        s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
        s_sc.psc_dirty_hi = 0u;
    }
    if (!dev) return;
    if (s_m9_native && s_m9_native->api_version >= 2u && s_m9_native->flush_consts_raw) {
        s_m9_native->flush_consts_raw(dev, vs_start, vs_cnt, vs_ptr, ps_start, ps_cnt, ps_ptr);
    } else {
        if (vs_cnt) dev->lpVtbl->SetVertexShaderConstantF(dev, vs_start, vs_ptr, vs_cnt);
        if (ps_cnt) dev->lpVtbl->SetPixelShaderConstantF(dev, ps_start, ps_ptr, ps_cnt);
    }
}

static inline void d3d9_sc_stage_vsc(IDirect3DDevice9* dev, uint32_t first, uint32_t last) {
    if (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi) {
        uint32_t cur_lo = s_sc.vsc_dirty_lo;
        uint32_t cur_hi = s_sc.vsc_dirty_hi;
        uint32_t new_lo = (first < cur_lo) ? first : cur_lo;
        uint32_t new_hi = (last  > cur_hi) ? last  : cur_hi;
        int need_flush = ((new_hi - new_lo) > 48u);
        if (!need_flush && first > cur_hi + 1u) {
            need_flush = !d3d9_const_range_valid(s_sc.vsc_valid_mask, cur_hi + 1u, first - 1u);
        } else if (!need_flush && last + 1u < cur_lo) {
            need_flush = !d3d9_const_range_valid(s_sc.vsc_valid_mask, last + 1u, cur_lo - 1u);
        }
        if (need_flush) {
            d3d9_sc_flush_dirty_consts(dev);
            s_sc.vsc_dirty_lo = (uint16_t)first;
            s_sc.vsc_dirty_hi = (uint16_t)last;
            return;
        }
        s_sc.vsc_dirty_lo = (uint16_t)new_lo;
        s_sc.vsc_dirty_hi = (uint16_t)new_hi;
    } else {
        s_sc.vsc_dirty_lo = (uint16_t)first;
        s_sc.vsc_dirty_hi = (uint16_t)last;
    }
}

static inline void d3d9_sc_stage_psc(IDirect3DDevice9* dev, uint32_t first, uint32_t last) {
    if (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi) {
        uint32_t cur_lo = s_sc.psc_dirty_lo;
        uint32_t cur_hi = s_sc.psc_dirty_hi;
        uint32_t new_lo = (first < cur_lo) ? first : cur_lo;
        uint32_t new_hi = (last  > cur_hi) ? last  : cur_hi;
        int need_flush = ((new_hi - new_lo) > 48u);
        if (!need_flush && first > cur_hi + 1u) {
            need_flush = !d3d9_const_range_valid(s_sc.psc_valid_mask, cur_hi + 1u, first - 1u);
        } else if (!need_flush && last + 1u < cur_lo) {
            need_flush = !d3d9_const_range_valid(s_sc.psc_valid_mask, last + 1u, cur_lo - 1u);
        }
        if (need_flush) {
            d3d9_sc_flush_dirty_consts(dev);
            s_sc.psc_dirty_lo = (uint16_t)first;
            s_sc.psc_dirty_hi = (uint16_t)last;
            return;
        }
        s_sc.psc_dirty_lo = (uint16_t)new_lo;
        s_sc.psc_dirty_hi = (uint16_t)new_hi;
    } else {
        s_sc.psc_dirty_lo = (uint16_t)first;
        s_sc.psc_dirty_hi = (uint16_t)last;
    }
}

static inline void d3d9_sc_invalidate_wrapper(void* native_obj, uint32_t guest_va) {
    if (!native_obj && guest_va == 0u) return;
    if (!s_sc.dev) return;
    if (native_obj && native_obj == (void*)s_sc.dev) {
        d3d9_sc_reset(NULL);
        return;
    }
    for (uint32_t i = 0; i < D3D9_CACHE_MAX_SAMPLERS; ++i) {
        if (s_sc.tex_valid[i] &&
            ((native_obj && s_sc.tex_val[i] == native_obj) || (guest_va != 0u && s_sc.tex_va[i] == guest_va))) {
            __atomic_store_n(&s_sc.tex_valid[i], 0u, __ATOMIC_RELEASE);
        }
    }
    if (s_sc.vs_valid && ((native_obj && s_sc.vs_val == native_obj) || (guest_va && s_sc.vs_va == guest_va))) s_sc.vs_valid = 0u;
    if (s_sc.ps_valid && ((native_obj && s_sc.ps_val == native_obj) || (guest_va && s_sc.ps_va == guest_va))) s_sc.ps_valid = 0u;
    if (s_sc.vd_valid && ((native_obj && s_sc.vd_val == native_obj) || (guest_va && s_sc.vd_va == guest_va))) s_sc.vd_valid = 0u;
    if (s_sc.ib_valid && ((native_obj && s_sc.ib_val == native_obj) || (guest_va && s_sc.ib_va == guest_va))) s_sc.ib_valid = 0u;
    for (uint32_t i = 0; i < D3D9_CACHE_MAX_STREAMS; ++i) {
        if (s_sc.stream_valid[i] &&
            ((native_obj && s_sc.stream_vb[i] == native_obj) || (guest_va && s_sc.stream_vb_va[i] == guest_va))) {
            s_sc.stream_valid[i] = 0u;
        }
    }
}

static inline int d3d9_sc_sampler_slot(uint32_t s) {
    if (__builtin_expect(s < 16u, 1)) return (int)s;
    if (s >= 256u && s < 260u) return (int)(16u + (s - 256u));
    return -1;
}

static inline int d3d9_sc_can_use(IDirect3DDevice9* dev) {
    if (__builtin_expect(!dev || s_sc.in_state_block, 0)) return 0;
    if (__builtin_expect(s_sc.dev != dev, 0)) {
        d3d9_sc_reset(dev);
    }
    return 1;
}

static inline d3d9_wrapper_t* unwrap_guest(uint32_t guest_va);
static inline void* unwrap_native(uint32_t guest_va);

static inline IDirect3DDevice9* d3d9_unwrap_dev_fast(uint32_t dev_va) {
    if (__builtin_expect(s_sc.dev != NULL && s_sc.dev_va == dev_va, 1)) {
        return s_sc.dev;
    }
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(dev_va);
    if (dev && s_sc.dev == dev) {
        s_sc.dev_va = dev_va;
    }
    return dev;
}

static inline uint32_t d3d9_ptr_hash(const void* p) {
    uintptr_t v = (uintptr_t)p;
    v ^= v >> 16;
    v *= (uintptr_t)0x9E3779B97F4A7C15ULL;
    return (uint32_t)((v >> 32) ^ v) & D3D9_PTR_HT_MASK;
}

static void d3d9_ptr_ht_insert_locked(void* native_ptr, uint32_t idx) {
    uint32_t h = d3d9_ptr_hash(native_ptr);
    for (uint32_t step = 0; step < D3D9_PTR_HT_SIZE; ++step) {
        uint32_t pos = (h + step) & D3D9_PTR_HT_MASK;
        uint16_t cur = s_ptr_ht[pos];
        if (cur == 0u) {
            s_ptr_ht[pos] = (uint16_t)(idx + 1u);
            return;
        }
        if (s_wrappers[cur - 1u].native_obj == native_ptr) {
            s_ptr_ht[pos] = (uint16_t)(idx + 1u);
            return;
        }
    }
}

static int d3d9_ptr_ht_find_locked(void* native_ptr) {
    uint32_t h = d3d9_ptr_hash(native_ptr);
    for (uint32_t step = 0; step < D3D9_PTR_HT_SIZE; ++step) {
        uint32_t pos = (h + step) & D3D9_PTR_HT_MASK;
        uint16_t cur = s_ptr_ht[pos];
        if (cur == 0u) return -1;
        uint32_t idx = (uint32_t)(cur - 1u);
        if (s_wrappers[idx].in_use && s_wrappers[idx].native_obj == native_ptr) {
            return (int)idx;
        }
    }
    return -1;
}

static void d3d9_ptr_ht_remove_locked(void* native_ptr) {
    if (!native_ptr) return;
    uint32_t h = d3d9_ptr_hash(native_ptr);
    uint32_t hole = D3D9_PTR_HT_SIZE;
    for (uint32_t step = 0; step < D3D9_PTR_HT_SIZE; ++step) {
        uint32_t pos = (h + step) & D3D9_PTR_HT_MASK;
        uint16_t cur = s_ptr_ht[pos];
        if (cur == 0u) return;
        if (s_wrappers[cur - 1u].native_obj == native_ptr) {
            hole = pos;
            break;
        }
    }
    if (hole == D3D9_PTR_HT_SIZE) return;
    /* Knuth Algorithm R backward-shift deletion: zero tombstones, always O(1). */
    uint32_t scan = (hole + 1u) & D3D9_PTR_HT_MASK;
    for (uint32_t step = 0; step < D3D9_PTR_HT_SIZE; ++step) {
        uint16_t cur = s_ptr_ht[scan];
        if (cur == 0u) {
            s_ptr_ht[hole] = 0u;
            return;
        }
        uint32_t ideal = d3d9_ptr_hash(s_wrappers[cur - 1u].native_obj);
        uint32_t dist_cur  = (scan - ideal) & D3D9_PTR_HT_MASK;
        uint32_t dist_hole = (hole - ideal) & D3D9_PTR_HT_MASK;
        if (dist_hole < dist_cur) {
            s_ptr_ht[hole] = cur;
            hole = scan;
        }
        scan = (scan + 1u) & D3D9_PTR_HT_MASK;
    }
    s_ptr_ht[hole] = 0u;
}

static void*                     s_hdc_maps[MAX_D3D9_HDC_MAPS];
static void*                     s_last_device_hwnd = NULL;
static SKYRECOM_D3D9_CREATION_PARAMS32 s_creation_params;
static int                       s_creation_params_valid = 0;
static int                       s_in_scene = 0;
static volatile uint32_t         s_backbuf_w = 0u;
static volatile uint32_t         s_backbuf_h = 0u;
static volatile uint64_t         s_ffp_draws = 0ULL;
static volatile uint64_t         s_ffp_last_present = 0ULL;

static skyrecom_graphics_diag_t  s_diag;

static inline int d3d9_trace_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        const char* v = getenv("SKYRECOM_D3D9_TRACE");
        cached = (v && v[0] == '1') ? 1 : 0;
    }
    return cached;
}

/* ============================================================================
 * Calling Convention & Guest Memory Helpers
 * ============================================================================ */

static inline uint32_t d3d9_arg32(int idx) {
    uint32_t va = g_esp + 4u + (uint32_t)(idx * 4);
    const uint32_t* p = (const uint32_t*)guest_to_host(va);
    return p ? *p : 0u;
}

static inline float d3d9_arg_f32(int idx) {
    uint32_t bits = d3d9_arg32(idx);
    float f = 0.0f;
    memcpy(&f, &bits, 4);
    return f;
}

static inline void d3d9_ret_stdcall(uint32_t ret_eax, int arg_dwords) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = ret_eax;
    SKYRECOM_REG_ESP(ctx) += (uint32_t)((arg_dwords + 1) * 4);
}

static inline void d3d9_ret_stdcall_ctx(SKYRECOM_CPU_CONTEXT* ctx, uint32_t ret_eax, int arg_dwords) {
    SKYRECOM_REG_EAX(ctx) = ret_eax;
    SKYRECOM_REG_ESP(ctx) += (uint32_t)((arg_dwords + 1) * 4);
}

static inline const uint32_t* d3d9_args_fast(SKYRECOM_CPU_CONTEXT* ctx) {
    return (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(ctx) + 4u);
}

static inline void d3d9_ret_void_stdcall(int arg_dwords) {
    g_esp += (uint32_t)((arg_dwords + 1) * 4);
}

static inline const void* g_ro(uint32_t va, size_t min_bytes) {
    if (va == 0u) return NULL;
    return guest_to_host_checked(va, min_bytes, 0);
}

static inline void* g_rw(uint32_t va, size_t min_bytes) {
    if (va == 0u) return NULL;
    return guest_to_host_checked(va, min_bytes, 1);
}

/* ============================================================================
 * Native Window <-> Guest HWND Translation
 * ============================================================================ */

static void* resolve_native_hwnd(uint32_t guest_hwnd) {
    if (guest_hwnd == 0u) return s_native_window;
    for (uint32_t i = 0; i < MAX_D3D9_HWND_MAPS; ++i) {
        if (s_hwnd_maps[i].guest_hwnd == guest_hwnd && s_hwnd_maps[i].native_window != NULL) {
            return s_hwnd_maps[i].native_window;
        }
    }
    return s_native_window;
}

static uint32_t resolve_guest_hwnd(void* native_win) {
    if (!native_win) return s_diag.guest_hwnd_mapped;
    for (uint32_t i = 0; i < MAX_D3D9_HWND_MAPS; ++i) {
        if (s_hwnd_maps[i].native_window == native_win) {
            return s_hwnd_maps[i].guest_hwnd;
        }
    }
    return s_diag.guest_hwnd_mapped;
}

static void sync_backend_native_window(void* win) {
    if (s_backend == GRAPHICS_BACKEND_MALVYR_9) {
        if (s_pfn_set_sdl_win && s_sdl_window && s_sdl_synced_ptr != s_sdl_window) {
            if (s_pfn_set_sdl_win(s_sdl_window) == 0)
                s_sdl_synced_ptr = s_sdl_window;
        }
        void* target_native = s_native_window ? s_native_window : win;
        if (s_pfn_set_win && target_native && target_native != s_native_synced_ptr) {
            if (s_pfn_set_win(target_native) == 0)
                s_native_synced_ptr = target_native;
        }
        return;
    }
    if (s_pfn_set_sdl_win) {
        void* target_sdl = s_sdl_window ? s_sdl_window : (win == s_native_window ? NULL : win);
        if (target_sdl && target_sdl != s_sdl_synced_ptr) {
            if (s_pfn_set_sdl_win(target_sdl) == 0)
                s_sdl_synced_ptr = target_sdl;
        }
        return;
    }
    if (s_pfn_set_win && win) {
        s_pfn_set_win(win);
    }
}

/* ============================================================================
 * Guest <-> Native Struct Marshaling
 * ============================================================================ */

static void marshal_pp_32_to_native(const SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp,
                                    D3DPRESENT_PARAMETERS* npp,
                                    void* fallback_win) {
    memset(npp, 0, sizeof(*npp));
    npp->BackBufferWidth            = gpp->BackBufferWidth;
    npp->BackBufferHeight           = gpp->BackBufferHeight;
    npp->BackBufferFormat           = (D3DFORMAT)gpp->BackBufferFormat;
    npp->BackBufferCount            = gpp->BackBufferCount;
    npp->MultiSampleType            = (D3DMULTISAMPLE_TYPE)gpp->MultiSampleType;
    npp->MultiSampleQuality         = gpp->MultiSampleQuality;
    npp->SwapEffect                 = (D3DSWAPEFFECT)gpp->SwapEffect;
    npp->hDeviceWindow              = (HWND)(gpp->hDeviceWindow ? resolve_native_hwnd(gpp->hDeviceWindow) : fallback_win);
    npp->Windowed                   = (WINBOOL)gpp->Windowed;
    npp->EnableAutoDepthStencil     = (WINBOOL)gpp->EnableAutoDepthStencil;
    npp->AutoDepthStencilFormat     = (D3DFORMAT)gpp->AutoDepthStencilFormat;
    npp->Flags                      = gpp->Flags;
    npp->FullScreen_RefreshRateInHz = gpp->FullScreen_RefreshRateInHz;
    npp->PresentationInterval       = gpp->PresentationInterval;
}

static void marshal_pp_native_to_32(const D3DPRESENT_PARAMETERS* npp,
                                    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp,
                                    uint32_t orig_guest_hwnd) {
    gpp->BackBufferWidth            = npp->BackBufferWidth;
    gpp->BackBufferHeight           = npp->BackBufferHeight;
    gpp->BackBufferFormat           = (uint32_t)npp->BackBufferFormat;
    gpp->BackBufferCount            = npp->BackBufferCount;
    gpp->MultiSampleType            = (uint32_t)npp->MultiSampleType;
    gpp->MultiSampleQuality         = npp->MultiSampleQuality;
    gpp->SwapEffect                 = (uint32_t)npp->SwapEffect;
    gpp->hDeviceWindow              = orig_guest_hwnd ? orig_guest_hwnd : resolve_guest_hwnd(npp->hDeviceWindow);
    gpp->Windowed                   = (int32_t)npp->Windowed;
    gpp->EnableAutoDepthStencil     = (int32_t)npp->EnableAutoDepthStencil;
    gpp->AutoDepthStencilFormat     = (uint32_t)npp->AutoDepthStencilFormat;
    gpp->Flags                      = npp->Flags;
    gpp->FullScreen_RefreshRateInHz = npp->FullScreen_RefreshRateInHz;
    gpp->PresentationInterval       = npp->PresentationInterval;
}

static void marshal_adapter_id_native_to_32(const D3DADAPTER_IDENTIFIER9* nid,
                                            SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32* gid) {
    memset(gid, 0, sizeof(*gid));
    memcpy(gid->Driver, nid->Driver, 512);
    memcpy(gid->Description, nid->Description, 512);
    memcpy(gid->DeviceName, nid->DeviceName, 32);
    gid->DriverVersionLowPart  = (uint32_t)nid->DriverVersion.LowPart;
    gid->DriverVersionHighPart = (int32_t)nid->DriverVersion.HighPart;
    gid->VendorId              = nid->VendorId;
    gid->DeviceId              = nid->DeviceId;
    gid->SubSysId              = nid->SubSysId;
    gid->Revision              = nid->Revision;
    memcpy(gid->DeviceIdentifier, &nid->DeviceIdentifier, 16);
    gid->WHQLLevel             = nid->WHQLLevel;
}

/* ============================================================================
 * Arena & Wrapper Management
 * ============================================================================ */

static int ensure_arena_initialized(void) {
    if (s_arena_va != 0u) return 1;
    uint32_t vtbl_bytes = SKYRECOM_D3D9_IFACE_COUNT * MAX_D3D9_VTBL_METHODS * 4u;
    uint32_t objs_bytes = MAX_D3D9_WRAPPERS * (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32);
    uint32_t total = (vtbl_bytes + objs_bytes + 4095u) & ~4095u;
    uint32_t va = skyrecom_virtual_alloc(0u, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (va == 0u) return 0;
    s_arena_va = va;
    for (uint32_t i = 0; i < SKYRECOM_D3D9_IFACE_COUNT; ++i) {
        s_vtbl_va[i] = va + i * (MAX_D3D9_VTBL_METHODS * 4u);
    }
    s_objs_base_va = va + vtbl_bytes;
    return 1;
}

static void release_wrapper_resources(d3d9_wrapper_t* w) {
    void* old_native = w->native_obj;
    uint32_t old_gva = w->guest_va;
    d3d9_ptr_ht_remove_locked(old_native);
    d3d9_sc_invalidate_wrapper(old_native, old_gva);
    if (w->zero_copy_backing && old_native && s_m9_native && s_m9_native->api_version >= 4u &&
        s_m9_native->bind_dynamic_buf_backing) {
        uint32_t is_ib = (w->iface == SKYRECOM_D3D9_IFACE_INDEXBUFFER9) ? 1u : 0u;
        s_m9_native->bind_dynamic_buf_backing(old_native, is_ib, NULL);
    }
    w->zero_copy_backing = 0u;
    w->rt_fmt_valid = 0u;
    w->cached_rt_fmt = 0u;
    for (uint32_t i = 0; i < MAX_D3D9_LOCK_SLOTS; ++i) {
        if (w->locks[i].shadow_va != 0u) {
            if (w->locks[i].pool_slot >= 0 && (uint32_t)w->locks[i].pool_slot < D3D9_LOCK_POOL_SLOTS) {
                if (w->locks[i].active) {
                    s_lock_pool[w->locks[i].pool_slot].in_use = 0;
                }
            } else {
                skyrecom_virtual_free(w->locks[i].shadow_va, 0u, MEM_RELEASE);
            }
        }
        memset(&w->locks[i], 0, sizeof(w->locks[i]));
        w->locks[i].pool_slot = -1;
    }
    if (old_gva != 0u) {
        SKYRECOM_D3D9_GUEST_OBJ32* go = (SKYRECOM_D3D9_GUEST_OBJ32*)guest_to_host(old_gva);
        if (go) memset(go, 0, sizeof(*go));
    }
    w->in_use = 0;
    w->generation++;
    if (w->generation == 0u) w->generation = 1u;
    w->native_obj = NULL;
    w->guest_refcount = 0u;
    w->usage = 0u;
    w->written_mask = 0ULL;
    uint32_t idx = (uint32_t)(w - s_wrappers);
    s_wrapper_native[idx] = NULL;
    if (idx < s_wrapper_free_hint) s_wrapper_free_hint = idx;
    if (s_diag.active_wrappers > 0u) s_diag.active_wrappers--;
}

static inline d3d9_wrapper_t* unwrap_guest(uint32_t guest_va) {
    if (__builtin_expect(guest_va == 0u, 0)) return NULL;
    uint32_t base = s_objs_base_va;
    if (__builtin_expect(base != 0u, 1)) {
        uint32_t off = guest_va - base;
        if (__builtin_expect(off < MAX_D3D9_WRAPPERS * (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32) &&
                             (off % (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32)) == 0u, 1)) {
            uint32_t idx = off / (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32);
            d3d9_wrapper_t* w = &s_wrappers[idx];
            if (__builtin_expect(w->in_use && w->guest_va == guest_va && w->native_obj != NULL, 1)) {
                return w;
            }
            return NULL;
        }
    }
    const SKYRECOM_D3D9_GUEST_OBJ32* go = (const SKYRECOM_D3D9_GUEST_OBJ32*)g_ro(guest_va, sizeof(SKYRECOM_D3D9_GUEST_OBJ32));
    if (!go || go->magic != SKYRECOM_D3D9_GUEST_MAGIC) return NULL;
    if (go->handle_id == 0u || go->handle_id > MAX_D3D9_WRAPPERS) return NULL;
    d3d9_wrapper_t* w = &s_wrappers[go->handle_id - 1u];
    if (!w->in_use || w->guest_va != guest_va || !w->native_obj) return NULL;
    return w;
}

static inline void* unwrap_native(uint32_t guest_va) {
    if (__builtin_expect(guest_va == 0u, 0)) return NULL;
    uint32_t base = s_objs_base_va;
    if (__builtin_expect(base != 0u, 1)) {
        uint32_t off = guest_va - base;
        if (__builtin_expect(off < MAX_D3D9_WRAPPERS * (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32) &&
                             (off & ((uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32) - 1u)) == 0u, 1)) {
            uint32_t idx = off / (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32);
            return s_wrapper_native[idx];
        }
    }
    d3d9_wrapper_t* w = unwrap_guest(guest_va);
    return w ? w->native_obj : NULL;
}

static uint32_t wrap_native_obj(skyrecom_d3d9_iface_t iface, void* native_ptr) {
    if (!native_ptr || (uint32_t)iface >= SKYRECOM_D3D9_IFACE_COUNT) return 0u;
    if (!ensure_arena_initialized()) return 0u;

    bridge_lock();
    /* O(1) hash lookup: reuse existing guest wrapper if this native COM pointer is already wrapped */
    int existing = d3d9_ptr_ht_find_locked(native_ptr);
    if (existing >= 0) {
        s_wrappers[existing].guest_refcount++;
        uint32_t va = s_wrappers[existing].guest_va;
        bridge_unlock();
        return va;
    }

    int free_idx = -1;
    for (uint32_t i = s_wrapper_free_hint; i < MAX_D3D9_WRAPPERS; ++i) {
        if (!s_wrappers[i].in_use) {
            free_idx = (int)i;
            break;
        }
    }
    if (free_idx < 0) {
        for (uint32_t i = 0; i < s_wrapper_free_hint; ++i) {
            if (!s_wrappers[i].in_use) {
                free_idx = (int)i;
                break;
            }
        }
    }
    if (free_idx < 0) {
        bridge_unlock();
        fprintf(stderr, "[SKYRECOM:D3D9] Wrapper pool exhausted (%u)\n", MAX_D3D9_WRAPPERS);
        return 0u;
    }
    s_wrapper_free_hint = (uint32_t)free_idx + 1u;
    if (s_wrapper_free_hint >= MAX_D3D9_WRAPPERS) s_wrapper_free_hint = 0u;

    uint32_t obj_va = s_objs_base_va + (uint32_t)free_idx * (uint32_t)sizeof(SKYRECOM_D3D9_GUEST_OBJ32);
    SKYRECOM_D3D9_GUEST_OBJ32* go = (SKYRECOM_D3D9_GUEST_OBJ32*)guest_to_host(obj_va);
    if (!go) {
        bridge_unlock();
        return 0u;
    }

    go->vtbl_va    = s_vtbl_va[iface];
    go->handle_id  = (uint32_t)free_idx + 1u;
    go->magic      = SKYRECOM_D3D9_GUEST_MAGIC;
    go->iface_kind = (uint32_t)iface;

    d3d9_wrapper_t* w = &s_wrappers[free_idx];
    uint32_t next_gen = w->generation + 1u;
    if (next_gen == 0u) next_gen = 1u;
    memset(w, 0, sizeof(*w));
    for (uint32_t li = 0; li < MAX_D3D9_LOCK_SLOTS; ++li) w->locks[li].pool_slot = -1;
    w->in_use         = 1;
    w->generation     = next_gen;
    w->iface          = iface;
    w->native_obj     = native_ptr;
    w->guest_va       = obj_va;
    w->guest_refcount = 1u;
    s_wrapper_native[free_idx] = native_ptr;
    d3d9_ptr_ht_insert_locked(native_ptr, (uint32_t)free_idx);
    s_diag.active_wrappers++;
    bridge_unlock();
    return obj_va;
}

static HRESULT wrap_out_hr(HRESULT hr, uint32_t guest_pp_va, skyrecom_d3d9_iface_t iface, void* native_obj) {
    uint32_t* out = (uint32_t*)g_rw(guest_pp_va, 4u);
    if (FAILED(hr) || !native_obj) {
        if (out) *out = 0u;
        return hr;
    }
    uint32_t gva = wrap_native_obj(iface, native_obj);
    if (gva == 0u) {
        IUnknown* unk = (IUnknown*)native_obj;
        unk->lpVtbl->Release(unk);
        if (out) *out = 0u;
        return (HRESULT)E_OUTOFMEMORY;
    }
    if (out) *out = gva;
    return hr;
}

/* ============================================================================
 * Shadow Buffer Helpers for Lock / LockRect / LockBox
 * ============================================================================ */

static int d3dfmt_is_block_compressed(D3DFORMAT fmt) {
    uint32_t u = (uint32_t)fmt;
    return u == 0x31545844u || /* DXT1 */
           u == 0x32545844u || /* DXT2 */
           u == 0x33545844u || /* DXT3 */
           u == 0x34545844u || /* DXT4 */
           u == 0x35545844u || /* DXT5 */
           u == 0x31495441u || /* ATI1 */
           u == 0x32495441u || /* ATI2 */
           u == 0x55344342u || u == 0x53344342u || /* BC4 */
           u == 0x55354342u || u == 0x53354342u;   /* BC5 */
}

static uint32_t calc_rect_lock_bytes(D3DFORMAT fmt, int32_t pitch, UINT surf_h, const RECT* rect) {
    uint32_t h = surf_h ? surf_h : 1u;
    if (rect && rect->bottom > rect->top) {
        h = (uint32_t)(rect->bottom - rect->top);
    }
    uint32_t rows = d3dfmt_is_block_compressed(fmt) ? ((h + 3u) / 4u) : h;
    if (rows == 0u) rows = 1u;
    uint32_t abs_pitch = (pitch >= 0) ? (uint32_t)pitch : (uint32_t)(-pitch);
    if (abs_pitch == 0u) abs_pitch = 4u;
    return abs_pitch * rows;
}

static d3d9_lock_slot_t* acquire_lock_slot(d3d9_wrapper_t* w, uint32_t sub_key, uint32_t needed_bytes) {
    d3d9_lock_slot_t* chosen = NULL;
    for (uint32_t i = 0; i < MAX_D3D9_LOCK_SLOTS; ++i) {
        if (w->locks[i].sub_key == sub_key && w->locks[i].shadow_va != 0u && w->locks[i].pool_slot < 0) {
            chosen = &w->locks[i];
            break;
        }
    }
    if (!chosen) {
        for (uint32_t i = 0; i < MAX_D3D9_LOCK_SLOTS; ++i) {
            if (!w->locks[i].active) {
                chosen = &w->locks[i];
                break;
            }
        }
    }
    if (!chosen) return NULL;

    if (needed_bytes == 0u) needed_bytes = 64u;

    /* Non-dynamic textures/buffers borrow from the reusable staging pool so static assets
     * neither trigger VirtualAlloc/mprotect storms nor leak 32-bit guest VA forever. */
    int use_pool = ((w->usage & D3DUSAGE_DYNAMIC) == 0u) && (needed_bytes <= D3D9_LOCK_POOL_MAX_BYTES) && (chosen->shadow_va == 0u);
    if (use_pool) {
        int picked = -1;
        uint32_t best_cap = 0xFFFFFFFFu;
        bridge_lock();
        /* Prefer an already-allocated free pool slot big enough to avoid realloc */
        for (uint32_t k = 0; k < D3D9_LOCK_POOL_SLOTS; ++k) {
            if (!s_lock_pool[k].in_use && s_lock_pool[k].shadow_va != 0u && s_lock_pool[k].shadow_cap >= needed_bytes) {
                if (s_lock_pool[k].shadow_cap < best_cap) {
                    best_cap = s_lock_pool[k].shadow_cap;
                    picked = (int)k;
                }
            }
        }
        if (picked < 0) {
            for (uint32_t k = 0; k < D3D9_LOCK_POOL_SLOTS; ++k) {
                if (!s_lock_pool[k].in_use) {
                    picked = (int)k;
                    break;
                }
            }
        }
        if (picked >= 0) {
            s_lock_pool[picked].in_use = 1;
        }
        bridge_unlock();

        if (picked >= 0) {
            uint32_t p_va = s_lock_pool[picked].shadow_va;
            uint32_t p_cap = s_lock_pool[picked].shadow_cap;
            if (p_va != 0u && p_cap < needed_bytes) {
                skyrecom_virtual_free(p_va, 0u, MEM_RELEASE);
                p_va = 0u;
                p_cap = 0u;
            }
            if (p_va == 0u) {
                /* Round up to at least 64 KiB so pool slots quickly stabilize with zero reallocs */
                uint32_t alloc_sz = (needed_bytes + 65535u) & ~65535u;
                p_va = skyrecom_virtual_alloc(0u, alloc_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                if (p_va == 0u) {
                    bridge_lock();
                    s_lock_pool[picked].shadow_va = 0u;
                    s_lock_pool[picked].shadow_cap = 0u;
                    s_lock_pool[picked].in_use = 0;
                    bridge_unlock();
                    return NULL;
                }
                p_cap = alloc_sz;
            }
            s_lock_pool[picked].shadow_va  = p_va;
            s_lock_pool[picked].shadow_cap = p_cap;
            chosen->pool_slot  = picked;
            chosen->shadow_va  = p_va;
            chosen->shadow_cap = p_cap;
            chosen->sub_key    = sub_key;
            chosen->active     = 1;
            return chosen;
        }
    }

    if (chosen->shadow_va != 0u && chosen->shadow_cap < needed_bytes) {
        skyrecom_virtual_free(chosen->shadow_va, 0u, MEM_RELEASE);
        chosen->shadow_va = 0u;
        chosen->shadow_cap = 0u;
    }
    if (chosen->shadow_va == 0u) {
        uint32_t alloc_sz = (needed_bytes + 4095u) & ~4095u;
        uint32_t sva = skyrecom_virtual_alloc(0u, alloc_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (sva == 0u) return NULL;
        chosen->shadow_va  = sva;
        chosen->shadow_cap = alloc_sz;
    }
    chosen->pool_slot = -1;
    chosen->sub_key   = sub_key;
    chosen->active    = 1;
    return chosen;
}

static d3d9_lock_slot_t* find_active_lock(d3d9_wrapper_t* w, uint32_t sub_key) {
    for (uint32_t i = 0; i < MAX_D3D9_LOCK_SLOTS; ++i) {
        if (w->locks[i].active && w->locks[i].sub_key == sub_key) return &w->locks[i];
    }
    return NULL;
}

static void flush_unlock_slot(d3d9_lock_slot_t* slot) {
    if (!slot || !slot->active) return;
    if (slot->native_ptr && !(slot->flags & D3DLOCK_READONLY) && slot->bytes > 0u) {
        const void* src = guest_to_host(slot->shadow_va + slot->offset);
        if (src) memcpy(slot->native_ptr, src, slot->bytes);
    }
    slot->active = 0;
    slot->native_ptr = NULL;
    if (slot->pool_slot >= 0 && (uint32_t)slot->pool_slot < D3D9_LOCK_POOL_SLOTS) {
        int ps = slot->pool_slot;
        slot->pool_slot  = -1;
        slot->shadow_va  = 0u;
        slot->shadow_cap = 0u;
        uint32_t free_va = 0u;
        bridge_lock();
        /* 4 GB RAM protection: release oversized transient staging buffers (> 1 MiB) immediately
         * instead of pinning up to 64 MiB of dirty guest RAM after loading finishes. */
        if (s_lock_pool[ps].shadow_cap > (1024u * 1024u) && s_lock_pool[ps].shadow_va != 0u) {
            free_va = s_lock_pool[ps].shadow_va;
            s_lock_pool[ps].shadow_va = 0u;
            s_lock_pool[ps].shadow_cap = 0u;
        }
        s_lock_pool[ps].in_use = 0;
        bridge_unlock();
        if (free_va != 0u) skyrecom_virtual_free(free_va, 0u, MEM_RELEASE);
    }
}

/* ============================================================================
 * Common IUnknown / IDirect3DResource9 / IDirect3DBaseTexture9 COM Methods
 * ============================================================================ */

static const GUID SKYRECOM_IID_IDirect3D9             = { 0x81bdcbca, 0x64d4, 0x426d, { 0xae, 0x8d, 0xad, 0x01, 0x47, 0xf4, 0x27, 0x5c } };
static const GUID SKYRECOM_IID_IDirect3DDevice9       = { 0xd0223b96, 0xbf7a, 0x43fd, { 0x92, 0xbd, 0xa4, 0x3b, 0x0d, 0x82, 0xb9, 0xeb } };
static const GUID SKYRECOM_IID_IDirect3DTexture9      = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };
static const GUID SKYRECOM_IID_IDirect3DCubeTexture9  = { 0xfff32f81, 0xd953, 0x473a, { 0x92, 0x23, 0x93, 0xd6, 0x52, 0xab, 0xa9, 0x3f } };
static const GUID SKYRECOM_IID_IDirect3DVolumeTexture9= { 0x2518526c, 0xe789, 0x4111, { 0xa7, 0xb9, 0x47, 0xef, 0x32, 0x8d, 0x13, 0xe6 } };
static const GUID SKYRECOM_IID_IDirect3DSurface9      = { 0x0cfbaf3a, 0x9ff6, 0x429a, { 0x99, 0xb3, 0xa2, 0x79, 0x6a, 0xf8, 0xb8, 0x9b } };
static const GUID SKYRECOM_IID_IDirect3DVolume9       = { 0x24f416e6, 0x1f67, 0x4aa7, { 0xb8, 0x8e, 0xd3, 0x3f, 0x6f, 0x31, 0x28, 0xa1 } };
static const GUID SKYRECOM_IID_IDirect3DSwapChain9    = { 0x794950f2, 0xadfc, 0x458a, { 0x90, 0x5e, 0x10, 0xa1, 0x0b, 0x0b, 0x50, 0x3b } };
static const GUID SKYRECOM_IID_IDirect3DVertexBuffer9 = { 0xb64bb1b5, 0xfd70, 0x4df6, { 0xbf, 0x91, 0x19, 0xd0, 0xa1, 0x24, 0x55, 0xe3 } };
static const GUID SKYRECOM_IID_IDirect3DIndexBuffer9  = { 0x7c9dd65e, 0xd3f7, 0x4529, { 0xac, 0xee, 0x78, 0x58, 0x30, 0xac, 0xde, 0x35 } };

static skyrecom_d3d9_iface_t iface_from_guid(const GUID* iid, skyrecom_d3d9_iface_t fallback) {
    if (!iid) return fallback;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DTexture9, sizeof(GUID)) == 0)       return SKYRECOM_D3D9_IFACE_TEXTURE9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DCubeTexture9, sizeof(GUID)) == 0)   return SKYRECOM_D3D9_IFACE_CUBETEXTURE9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DVolumeTexture9, sizeof(GUID)) == 0) return SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DSurface9, sizeof(GUID)) == 0)       return SKYRECOM_D3D9_IFACE_SURFACE9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DVolume9, sizeof(GUID)) == 0)        return SKYRECOM_D3D9_IFACE_VOLUME9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DDevice9, sizeof(GUID)) == 0)        return SKYRECOM_D3D9_IFACE_DEVICE9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DSwapChain9, sizeof(GUID)) == 0)     return SKYRECOM_D3D9_IFACE_SWAPCHAIN9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DVertexBuffer9, sizeof(GUID)) == 0)  return SKYRECOM_D3D9_IFACE_VERTEXBUFFER9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3DIndexBuffer9, sizeof(GUID)) == 0)   return SKYRECOM_D3D9_IFACE_INDEXBUFFER9;
    if (memcmp(iid, &SKYRECOM_IID_IDirect3D9, sizeof(GUID)) == 0)              return SKYRECOM_D3D9_IFACE_DIRECT3D9;
    return fallback;
}

static void com_QueryInterface(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    const GUID* iid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    uint32_t ppv_va = d3d9_arg32(2);
    if (!w || !iid || !ppv_va) {
        d3d9_ret_stdcall((uint32_t)E_INVALIDARG, 3);
        return;
    }
    void* out_native = NULL;
    IUnknown* unk = (IUnknown*)w->native_obj;
    HRESULT hr = unk->lpVtbl->QueryInterface(unk, iid, &out_native);
    hr = wrap_out_hr(hr, ppv_va, iface_from_guid(iid, w->iface), out_native);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void com_AddRef(void) {
    uint32_t gva = d3d9_arg32(0);
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (!w) {
        bridge_unlock();
        d3d9_ret_stdcall(0u, 1);
        return;
    }
    IUnknown* unk = (IUnknown*)w->native_obj;
    w->guest_refcount++;
    bridge_unlock();
    ULONG rc = unk->lpVtbl->AddRef(unk);
    d3d9_ret_stdcall((uint32_t)rc, 1);
}

static void com_Release(void) {
    uint32_t gva = d3d9_arg32(0);
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (!w) {
        bridge_unlock();
        d3d9_ret_stdcall(0u, 1);
        return;
    }
    IUnknown* unk = (IUnknown*)w->native_obj;
    uint32_t gen = w->generation;
    int last_guest_ref = 0;
    if (w->guest_refcount > 0u) w->guest_refcount--;
    if (w->guest_refcount == 0u) {
        /* Detach from s_ptr_ht & guest arena BEFORE native Release() so a new texture
         * reusing the freed native pointer on another thread cannot collide (ABA race). */
        release_wrapper_resources(w);
        last_guest_ref = 1;
    }
    bridge_unlock();

    if (__builtin_expect(s_sc.m9_pkt_dirty != 0u && s_sc.dev != NULL, 0)) {
        const void* p = (const void*)unk;
        if (p == s_sc.stream_vb[0] || p == s_sc.ib_val || p == s_sc.vd_val ||
            p == s_sc.vs_val || p == s_sc.ps_val) {
            d3d9_sc_flush_pending_binds(s_sc.dev);
        }
    }

    ULONG rc = unk->lpVtbl->Release(unk);
    if (!last_guest_ref && rc == 0u) {
        bridge_lock();
        if (w->in_use && w->generation == gen && w->native_obj == (void*)unk) {
            release_wrapper_resources(w);
        }
        bridge_unlock();
    }
    d3d9_ret_stdcall((uint32_t)rc, 1);
}

/* Resource9 [3..10] */
static void res_GetDevice(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    uint32_t pp_va = d3d9_arg32(1);
    if (!res) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    IDirect3DDevice9* dev = NULL;
    HRESULT hr = res->lpVtbl->GetDevice(res, &dev);
    hr = wrap_out_hr(hr, pp_va, SKYRECOM_D3D9_IFACE_DEVICE9, dev);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void res_SetPrivateData(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    const GUID* guid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    uint32_t sz = d3d9_arg32(3);
    const void* data = g_ro(d3d9_arg32(2), sz ? sz : 1u);
    DWORD flags = d3d9_arg32(4);
    if (!res || !guid) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }
    HRESULT hr = res->lpVtbl->SetPrivateData(res, guid, data, sz, flags);
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void res_GetPrivateData(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    const GUID* guid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    DWORD* pSz = (DWORD*)g_rw(d3d9_arg32(3), 4u);
    void* pData = d3d9_arg32(2) ? g_rw(d3d9_arg32(2), (pSz && *pSz) ? *pSz : 1u) : NULL;
    if (!res || !guid || !pSz) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4); return; }
    HRESULT hr = res->lpVtbl->GetPrivateData(res, guid, pData, pSz);
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void res_FreePrivateData(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    const GUID* guid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    if (!res || !guid) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    HRESULT hr = res->lpVtbl->FreePrivateData(res, guid);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void res_SetPriority(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    DWORD p = res ? res->lpVtbl->SetPriority(res, d3d9_arg32(1)) : 0u;
    d3d9_ret_stdcall((uint32_t)p, 2);
}

static void res_GetPriority(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    DWORD p = res ? res->lpVtbl->GetPriority(res) : 0u;
    d3d9_ret_stdcall((uint32_t)p, 1);
}

static void res_PreLoad(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    if (res) res->lpVtbl->PreLoad(res);
    d3d9_ret_void_stdcall(1);
}

static void res_GetType(void) {
    IDirect3DResource9* res = (IDirect3DResource9*)unwrap_native(d3d9_arg32(0));
    D3DRESOURCETYPE t = res ? res->lpVtbl->GetType(res) : (D3DRESOURCETYPE)0;
    d3d9_ret_stdcall((uint32_t)t, 1);
}

/* BaseTexture9 [11..16] */
static void btex_SetLOD(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    DWORD r = bt ? bt->lpVtbl->SetLOD(bt, d3d9_arg32(1)) : 0u;
    d3d9_ret_stdcall((uint32_t)r, 2);
}
static void btex_GetLOD(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    DWORD r = bt ? bt->lpVtbl->GetLOD(bt) : 0u;
    d3d9_ret_stdcall((uint32_t)r, 1);
}
static void btex_GetLevelCount(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    DWORD r = bt ? bt->lpVtbl->GetLevelCount(bt) : 0u;
    d3d9_ret_stdcall((uint32_t)r, 1);
}
static void btex_SetAutoGenFilterType(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = bt ? bt->lpVtbl->SetAutoGenFilterType(bt, (D3DTEXTUREFILTERTYPE)d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}
static void btex_GetAutoGenFilterType(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    D3DTEXTUREFILTERTYPE t = bt ? bt->lpVtbl->GetAutoGenFilterType(bt) : D3DTEXF_NONE;
    d3d9_ret_stdcall((uint32_t)t, 1);
}
static void btex_GenerateMipSubLevels(void) {
    IDirect3DBaseTexture9* bt = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(0));
    if (bt) bt->lpVtbl->GenerateMipSubLevels(bt);
    d3d9_ret_void_stdcall(1);
}

/* ============================================================================
 * Interface 0: IDirect3D9 [3..16]
 * ============================================================================ */

static void d3d9_RegisterSoftwareDevice(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    (void)d;
    d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2);
}

static void d3d9_GetAdapterCount(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT n = d ? d->lpVtbl->GetAdapterCount(d) : 0u;
    s_diag.adapter_count = n;
    d3d9_ret_stdcall((uint32_t)n, 1);
}

static void d3d9_GetAdapterIdentifier(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT adapter = d3d9_arg32(1);
    DWORD flags  = d3d9_arg32(2);
    SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32* gid = (SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32*)g_rw(
        d3d9_arg32(3), sizeof(SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32));
    if (!d || !gid) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4); return; }
    D3DADAPTER_IDENTIFIER9 nid;
    memset(&nid, 0, sizeof(nid));
    HRESULT hr = d->lpVtbl->GetAdapterIdentifier(d, adapter, flags, &nid);
    if (SUCCEEDED(hr)) {
        marshal_adapter_id_native_to_32(&nid, gid);
        s_diag.vendor_id = nid.VendorId;
        s_diag.device_id = nid.DeviceId;
        strncpy(s_diag.adapter_description, nid.Description, sizeof(s_diag.adapter_description) - 1);
        static volatile int s_gpu_logged = 0;
        if (__atomic_exchange_n(&s_gpu_logged, 1, __ATOMIC_RELAXED) == 0) {
            fprintf(stderr, "[SKYRECOM:GPU] D3D9 Adapter: %s (driver=%s vendor=0x%04X device=0x%08X)\n",
                    nid.Description, nid.Driver, (unsigned)nid.VendorId, (unsigned)nid.DeviceId);
        }
    }
    s_diag.last_hresult = (int32_t)hr;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void d3d9_GetAdapterModeCount(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DFORMAT fmt = (D3DFORMAT)d3d9_arg32(2);
    UINT c = d ? d->lpVtbl->GetAdapterModeCount(d, ad, fmt) : 0u;
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3D9_TRACE] GetAdapterModeCount(ad=%u, fmt=%u) -> %u\n", ad, (unsigned)fmt, c);
    }
    d3d9_ret_stdcall((uint32_t)c, 3);
}

static void d3d9_EnumAdapterModes(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DFORMAT fmt = (D3DFORMAT)d3d9_arg32(2);
    UINT mode_idx = d3d9_arg32(3);
    D3DDISPLAYMODE* mode = (D3DDISPLAYMODE*)g_rw(d3d9_arg32(4), sizeof(D3DDISPLAYMODE));
    if (!d || !mode) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }
    HRESULT hr = d->lpVtbl->EnumAdapterModes(d, ad, fmt, mode_idx, mode);
    if (d3d9_trace_enabled() && mode_idx < 3u) {
        fprintf(stderr, "[D3D9_TRACE] EnumAdapterModes(ad=%u, fmt=%u, idx=%u) -> 0x%08X (%ux%u @%u fmt=%u)\n",
                ad, (unsigned)fmt, mode_idx, (unsigned)hr, mode->Width, mode->Height, mode->RefreshRate, (unsigned)mode->Format);
    }
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void d3d9_GetAdapterDisplayMode(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DDISPLAYMODE* mode = (D3DDISPLAYMODE*)g_rw(d3d9_arg32(2), sizeof(D3DDISPLAYMODE));
    if (!d || !mode) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    HRESULT hr = d->lpVtbl->GetAdapterDisplayMode(d, ad, mode);
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3D9_TRACE] GetAdapterDisplayMode(ad=%u) -> 0x%08X (%ux%u @%u fmt=%u)\n",
                ad, (unsigned)hr, mode->Width, mode->Height, mode->RefreshRate, (unsigned)mode->Format);
    }
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void d3d9_CheckDeviceType(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DDEVTYPE dt = (D3DDEVTYPE)d3d9_arg32(2);
    D3DFORMAT dfmt = (D3DFORMAT)d3d9_arg32(3);
    D3DFORMAT bfmt = (D3DFORMAT)d3d9_arg32(4);
    WINBOOL win = (WINBOOL)d3d9_arg32(5);
    HRESULT hr = d ? d->lpVtbl->CheckDeviceType(d, ad, dt, dfmt, bfmt, win) : (HRESULT)D3DERR_INVALIDCALL;
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3D9_TRACE] CheckDeviceType(ad=%u, dt=%u, disp=%u, back=%u, win=%d) -> 0x%08X\n",
                ad, (unsigned)dt, (unsigned)dfmt, (unsigned)bfmt, (int)win, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 6);
}

static void d3d9_CheckDeviceFormat(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DDEVTYPE dt = (D3DDEVTYPE)d3d9_arg32(2);
    D3DFORMAT afmt = (D3DFORMAT)d3d9_arg32(3);
    DWORD usage = d3d9_arg32(4);
    D3DRESOURCETYPE rtype = (D3DRESOURCETYPE)d3d9_arg32(5);
    D3DFORMAT cfmt = (D3DFORMAT)d3d9_arg32(6);
    HRESULT hr = d ? d->lpVtbl->CheckDeviceFormat(d, ad, dt, afmt, usage, rtype, cfmt)
                   : (HRESULT)D3DERR_INVALIDCALL;
    if (d3d9_trace_enabled() && FAILED(hr)) {
        fprintf(stderr, "[D3D9_TRACE] CheckDeviceFormat(ad=%u, dt=%u, afmt=%u, usage=0x%X, rtype=%u, cfmt=%u) -> 0x%08X\n",
                ad, (unsigned)dt, (unsigned)afmt, (unsigned)usage, (unsigned)rtype, (unsigned)cfmt, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void d3d9_CheckDeviceMultiSampleType(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    DWORD* q = (DWORD*)g_rw(d3d9_arg32(6), 4u);
    HRESULT hr = d ? d->lpVtbl->CheckDeviceMultiSampleType(d, d3d9_arg32(1), (D3DDEVTYPE)d3d9_arg32(2),
                                                           (D3DFORMAT)d3d9_arg32(3), (WINBOOL)d3d9_arg32(4),
                                                           (D3DMULTISAMPLE_TYPE)d3d9_arg32(5), q)
                   : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void d3d9_CheckDepthStencilMatch(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = d ? d->lpVtbl->CheckDepthStencilMatch(d, d3d9_arg32(1), (D3DDEVTYPE)d3d9_arg32(2),
                                                       (D3DFORMAT)d3d9_arg32(3), (D3DFORMAT)d3d9_arg32(4),
                                                       (D3DFORMAT)d3d9_arg32(5))
                   : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 6);
}

static void d3d9_CheckDeviceFormatConversion(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = d ? d->lpVtbl->CheckDeviceFormatConversion(d, d3d9_arg32(1), (D3DDEVTYPE)d3d9_arg32(2),
                                                            (D3DFORMAT)d3d9_arg32(3), (D3DFORMAT)d3d9_arg32(4))
                   : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void d3d9_GetDeviceCaps(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT ad = d3d9_arg32(1);
    D3DDEVTYPE dt = (D3DDEVTYPE)d3d9_arg32(2);
    uint32_t caps_va = d3d9_arg32(3);
    D3DCAPS9* caps = (D3DCAPS9*)g_rw(caps_va, sizeof(D3DCAPS9));
    if (!d || !caps) {
        if (d3d9_trace_enabled()) {
            fprintf(stderr, "[D3D9_TRACE] GetDeviceCaps INVALIDCALL d=%p caps_va=0x%08X caps=%p\n", (void*)d, caps_va, (void*)caps);
        }
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4);
        return;
    }
    HRESULT hr = d->lpVtbl->GetDeviceCaps(d, ad, dt, caps);
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3D9_TRACE] GetDeviceCaps(ad=%u, dt=%u, caps_va=0x%08X) -> 0x%08X\n", ad, (unsigned)dt, caps_va, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void d3d9_GetAdapterMonitor(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT adapter = d3d9_arg32(1);
    HMONITOR hm = d ? d->lpVtbl->GetAdapterMonitor(d, adapter) : NULL;
    d3d9_ret_stdcall(hm ? (0x50010000u + (adapter & 0xFFu)) : 0u, 2);
}

static void d3d9_CreateDevice(void) {
    IDirect3D9* d = (IDirect3D9*)unwrap_native(d3d9_arg32(0));
    UINT adapter = d3d9_arg32(1);
    D3DDEVTYPE dev_type = (D3DDEVTYPE)d3d9_arg32(2);
    uint32_t guest_focus = d3d9_arg32(3);
    DWORD behavior = d3d9_arg32(4);
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)g_rw(
        d3d9_arg32(5), sizeof(SKYRECOM_D3D9_PRESENT_PARAMETERS32));
    uint32_t pp_dev_va = d3d9_arg32(6);
    if (!d || !gpp || !pp_dev_va) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 7);
        return;
    }

    void* native_focus = resolve_native_hwnd(guest_focus);
    D3DPRESENT_PARAMETERS npp;
    marshal_pp_32_to_native(gpp, &npp, native_focus);
    void* active_win = npp.hDeviceWindow ? (void*)npp.hDeviceWindow : native_focus;
    sync_backend_native_window(active_win);
    s_last_device_hwnd = active_win;

    IDirect3DDevice9* native_dev = NULL;
    HRESULT hr = d->lpVtbl->CreateDevice(d, adapter, dev_type, (HWND)native_focus, behavior, &npp, &native_dev);
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3D9_TRACE] CreateDevice(ad=%u, dt=%u, hwnd=%p, beh=0x%X, %ux%u win=%d fmt=%u) -> 0x%08X dev=%p\n",
                adapter, (unsigned)dev_type, (void*)native_focus, (unsigned)behavior,
                npp.BackBufferWidth, npp.BackBufferHeight, (int)npp.Windowed, (unsigned)npp.BackBufferFormat,
                (unsigned)hr, (void*)native_dev);
    }
    s_diag.last_hresult = (int32_t)hr;
    if (SUCCEEDED(hr) && native_dev) {
        s_diag.created_device_count++;
        d3d9_sc_reset(native_dev);
        uint32_t orig_win = gpp->hDeviceWindow ? gpp->hDeviceWindow : guest_focus;
        uint32_t focus_hwnd = guest_focus ? guest_focus
            : (gpp->hDeviceWindow ? gpp->hDeviceWindow : skyrecom_win_get_active_window());
        s_creation_params.AdapterOrdinal = adapter;
        s_creation_params.DeviceType     = (uint32_t)dev_type;
        s_creation_params.hFocusWindow   = focus_hwnd;
        s_creation_params.BehaviorFlags  = behavior;
        s_creation_params_valid          = 1;
        s_in_scene                       = 0;
        if (npp.BackBufferWidth > 0u && npp.BackBufferHeight > 0u) {
            __atomic_store_n(&s_backbuf_w, npp.BackBufferWidth, __ATOMIC_RELEASE);
            __atomic_store_n(&s_backbuf_h, npp.BackBufferHeight, __ATOMIC_RELEASE);
        }
        marshal_pp_native_to_32(&npp, gpp, orig_win);
    } else {
        snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                 "CreateDevice failed hr=0x%08X", (unsigned)hr);
    }
    hr = wrap_out_hr(hr, pp_dev_va, SKYRECOM_D3D9_IFACE_DEVICE9, native_dev);
    if (SUCCEEDED(hr) && native_dev) {
        const uint32_t* out_dev = (const uint32_t*)g_ro(pp_dev_va, 4u);
        if (out_dev) s_sc.dev_va = *out_dev;
    }
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

/* ============================================================================
 * Interface 2: IDirect3DSwapChain9 [3..9]
 * ============================================================================ */

static volatile uint32_t s_stretch_to_screen = 0u; /* 0=Preserve Aspect, 1=Stretch Fullscreen */

static void sc_Present(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    const RECT* src = (const RECT*)g_ro(d3d9_arg32(1), sizeof(RECT));
    const RECT* dst = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    uint32_t g_ovr = d3d9_arg32(3);
    HWND h_ovr = g_ovr ? (HWND)resolve_native_hwnd(g_ovr) : NULL;
    const RGNDATA* rgn = (const RGNDATA*)g_ro(d3d9_arg32(4), sizeof(RGNDATAHEADER));
    DWORD flags = d3d9_arg32(5);
    if (!sc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 6); return; }
#if defined(__ANDROID__)
    static const RECT k_sc_stretch_dst = { 1, 0, 1, 0 };
    if (!dst && __atomic_load_n(&s_stretch_to_screen, __ATOMIC_RELAXED) != 0u) {
        dst = &k_sc_stretch_dst;
    }
#endif
    HRESULT hr = sc->lpVtbl->Present(sc, src, dst, h_ovr, rgn, flags);
    if (SUCCEEDED(hr)) s_diag.present_calls++;
    d3d9_ret_stdcall((uint32_t)hr, 6);
}

static void sc_GetFrontBufferData(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    HRESULT hr = sc ? sc->lpVtbl->GetFrontBufferData(sc, s) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void sc_GetBackBuffer(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    if (!sc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4); return; }
    IDirect3DSurface9* surf = NULL;
    HRESULT hr = sc->lpVtbl->GetBackBuffer(sc, d3d9_arg32(1), (D3DBACKBUFFER_TYPE)d3d9_arg32(2), &surf);
    hr = wrap_out_hr(hr, d3d9_arg32(3), SKYRECOM_D3D9_IFACE_SURFACE9, surf);
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void sc_GetRasterStatus(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    D3DRASTER_STATUS* rs = (D3DRASTER_STATUS*)g_rw(d3d9_arg32(1), sizeof(D3DRASTER_STATUS));
    HRESULT hr = (sc && rs) ? sc->lpVtbl->GetRasterStatus(sc, rs) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void sc_GetDisplayMode(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    D3DDISPLAYMODE* dm = (D3DDISPLAYMODE*)g_rw(d3d9_arg32(1), sizeof(D3DDISPLAYMODE));
    HRESULT hr = (sc && dm) ? sc->lpVtbl->GetDisplayMode(sc, dm) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void sc_GetDevice(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    if (!sc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    IDirect3DDevice9* dev = NULL;
    HRESULT hr = sc->lpVtbl->GetDevice(sc, &dev);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_DEVICE9, dev);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void sc_GetPresentParameters(void) {
    IDirect3DSwapChain9* sc = (IDirect3DSwapChain9*)unwrap_native(d3d9_arg32(0));
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_PRESENT_PARAMETERS32));
    if (!sc || !gpp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    D3DPRESENT_PARAMETERS npp;
    memset(&npp, 0, sizeof(npp));
    HRESULT hr = sc->lpVtbl->GetPresentParameters(sc, &npp);
    if (SUCCEEDED(hr)) marshal_pp_native_to_32(&npp, gpp, 0u);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

/* ============================================================================
 * Interface 3: IDirect3DSurface9 [11..16]
 * ============================================================================ */

static void surf_GetContainer(void) {
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    const GUID* iid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    if (!s || !iid) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    void* cont = NULL;
    HRESULT hr = s->lpVtbl->GetContainer(s, iid, &cont);
    hr = wrap_out_hr(hr, d3d9_arg32(2), iface_from_guid(iid, SKYRECOM_D3D9_IFACE_TEXTURE9), cont);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void surf_GetDesc(void) {
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    D3DSURFACE_DESC* desc = (D3DSURFACE_DESC*)g_rw(d3d9_arg32(1), sizeof(D3DSURFACE_DESC));
    HRESULT hr = (s && desc) ? s->lpVtbl->GetDesc(s, desc) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void surf_LockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    SKYRECOM_D3D9_LOCKED_RECT32* glr = (SKYRECOM_D3D9_LOCKED_RECT32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_LOCKED_RECT32));
    const RECT* rect = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    DWORD flags = d3d9_arg32(3);
    if (!w || !glr) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] surf_LockRect invalid wrapper/glr (gva=0x%08X w=%p glr=%p)\n",
                    d3d9_arg32(0), (void*)w, (void*)glr);
        }
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4);
        return;
    }

    IDirect3DSurface9* s = (IDirect3DSurface9*)w->native_obj;
    D3DSURFACE_DESC desc;
    memset(&desc, 0, sizeof(desc));
    s->lpVtbl->GetDesc(s, &desc);

    D3DLOCKED_RECT nlr = {0, NULL};
    HRESULT hr = s->lpVtbl->LockRect(s, &nlr, rect, flags);
    if (__builtin_expect(FAILED(hr) || !nlr.pBits, 0)) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] surf_LockRect native failed hr=0x%08X (%ux%u fmt=0x%X pool=%u)\n",
                    (unsigned)hr, desc.Width, desc.Height, (unsigned)desc.Format, (unsigned)desc.Pool);
        }
        glr->Pitch = 0;
        glr->pBits = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 4);
        return;
    }

    uint32_t bytes = calc_rect_lock_bytes(desc.Format, nlr.Pitch, desc.Height, rect);
    d3d9_lock_slot_t* slot = acquire_lock_slot(w, 0u, bytes);
    if (__builtin_expect(!slot, 0)) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] surf_LockRect acquire_lock_slot OOM (bytes=%u %ux%u fmt=0x%X)\n",
                    bytes, desc.Width, desc.Height, (unsigned)desc.Format);
        }
        s->lpVtbl->UnlockRect(s);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 4);
        return;
    }
    slot->native_ptr = nlr.pBits;
    slot->offset     = 0u;
    slot->bytes      = bytes;
    slot->flags      = flags;
    if (!(flags & D3DLOCK_DISCARD)) {
        void* sh = guest_to_host(slot->shadow_va);
        if (sh) memcpy(sh, nlr.pBits, bytes);
    }
    glr->Pitch = (int32_t)nlr.Pitch;
    glr->pBits = slot->shadow_va;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void surf_UnlockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 1); return; }
    IDirect3DSurface9* s = (IDirect3DSurface9*)w->native_obj;
    d3d9_lock_slot_t* slot = find_active_lock(w, 0u);
    if (slot) flush_unlock_slot(slot);
    HRESULT hr = s->lpVtbl->UnlockRect(s);
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void surf_GetDC(void) {
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    uint32_t* phdc = (uint32_t*)g_rw(d3d9_arg32(1), 4u);
    if (!s || !phdc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    HDC hdc = NULL;
    HRESULT hr = s->lpVtbl->GetDC(s, &hdc);
    if (SUCCEEDED(hr) && hdc) {
        uint32_t handle = 0u;
        for (uint32_t i = 0; i < MAX_D3D9_HDC_MAPS; ++i) {
            if (!s_hdc_maps[i]) { s_hdc_maps[i] = hdc; handle = 0x50020001u + i; break; }
        }
        if (!handle) { s->lpVtbl->ReleaseDC(s, hdc); *phdc = 0u; d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 2); return; }
        *phdc = handle;
    } else {
        *phdc = 0u;
    }
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void surf_ReleaseDC(void) {
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    uint32_t g_hdc = d3d9_arg32(1);
    if (!s || g_hdc < 0x50020001u || g_hdc >= 0x50020001u + MAX_D3D9_HDC_MAPS) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2);
        return;
    }
    uint32_t idx = g_hdc - 0x50020001u;
    HDC hdc = (HDC)s_hdc_maps[idx];
    s_hdc_maps[idx] = NULL;
    HRESULT hr = hdc ? s->lpVtbl->ReleaseDC(s, hdc) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

/* ============================================================================
 * Interfaces 8 & 9: IDirect3DVertexBuffer9 / IDirect3DIndexBuffer9 [11..13]
 * ============================================================================ */

static void buf_Lock(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT offset = d3d9_arg32(1);
    UINT size   = d3d9_arg32(2);
    uint32_t* ppb = (uint32_t*)g_rw(d3d9_arg32(3), 4u);
    DWORD flags = d3d9_arg32(4);
    if (!w || !ppb) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }

    UINT total_size = w->buf_size;
    if (__builtin_expect(total_size == 0u, 0)) {
        if (w->iface == SKYRECOM_D3D9_IFACE_VERTEXBUFFER9) {
            IDirect3DVertexBuffer9* vb = (IDirect3DVertexBuffer9*)w->native_obj;
            D3DVERTEXBUFFER_DESC desc;
            memset(&desc, 0, sizeof(desc));
            vb->lpVtbl->GetDesc(vb, &desc);
            total_size = desc.Size;
            w->buf_size = total_size;
            w->usage = desc.Usage;
        } else {
            IDirect3DIndexBuffer9* ib = (IDirect3DIndexBuffer9*)w->native_obj;
            D3DINDEXBUFFER_DESC desc;
            memset(&desc, 0, sizeof(desc));
            ib->lpVtbl->GetDesc(ib, &desc);
            total_size = desc.Size;
            w->buf_size = total_size;
            w->usage = desc.Usage;
        }
    }
    uint32_t lock_bytes = size ? size : (total_size > offset ? (total_size - offset) : 64u);
    uint32_t shadow_needed = total_size ? total_size : (offset + lock_bytes);

    /* Zero-Copy Dynamic VB/IB fast path (CPU + 4 GB RAM win):
     * Dynamic VBs/IBs use the guest-arena shadow_va directly as MALVYR 9's sole CPU backing —
     * zero COM Lock/Unlock, zero memcpy readback, zero flush_unlock_slot copy, zero duplicate bytes_! */
    if (__builtin_expect((w->usage & D3DUSAGE_DYNAMIC) != 0u && total_size != 0u &&
                         offset <= total_size && lock_bytes <= total_size - offset &&
                         s_m9_native != NULL && s_m9_native->api_version >= 4u &&
                         s_m9_native->bind_dynamic_buf_backing != NULL, 1)) {
        d3d9_lock_slot_t* slot = acquire_lock_slot(w, 0u, shadow_needed);
        if (__builtin_expect(slot != NULL, 1)) {
            if (__builtin_expect(!w->zero_copy_backing, 0)) {
                void* host_base = guest_to_host(slot->shadow_va);
                if (host_base) {
                    uint32_t is_ib = (w->iface == SKYRECOM_D3D9_IFACE_INDEXBUFFER9) ? 1u : 0u;
                    s_m9_native->bind_dynamic_buf_backing(w->native_obj, is_ib, host_base);
                    w->zero_copy_backing = 1u;
                }
            }
            if (__builtin_expect(w->zero_copy_backing != 0u, 1)) {
                slot->native_ptr = NULL; /* Zero-copy: no flush memcpy on Unlock! */
                slot->offset     = offset;
                slot->bytes      = lock_bytes;
                slot->flags      = flags;
                *ppb = slot->shadow_va + offset;
                d3d9_ret_stdcall((uint32_t)D3D_OK, 5);
                return;
            }
        }
    }

    void* native_ptr = NULL;
    HRESULT hr = (w->iface == SKYRECOM_D3D9_IFACE_VERTEXBUFFER9)
        ? ((IDirect3DVertexBuffer9*)w->native_obj)->lpVtbl->Lock((IDirect3DVertexBuffer9*)w->native_obj, offset, size, &native_ptr, flags)
        : ((IDirect3DIndexBuffer9*)w->native_obj)->lpVtbl->Lock((IDirect3DIndexBuffer9*)w->native_obj, offset, size, &native_ptr, flags);
    if (FAILED(hr) || !native_ptr) {
        *ppb = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 5);
        return;
    }

    d3d9_lock_slot_t* slot = acquire_lock_slot(w, 0u, shadow_needed);
    if (!slot) {
        if (w->iface == SKYRECOM_D3D9_IFACE_VERTEXBUFFER9)
            ((IDirect3DVertexBuffer9*)w->native_obj)->lpVtbl->Unlock((IDirect3DVertexBuffer9*)w->native_obj);
        else
            ((IDirect3DIndexBuffer9*)w->native_obj)->lpVtbl->Unlock((IDirect3DIndexBuffer9*)w->native_obj);
        *ppb = 0u;
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 5);
        return;
    }

    slot->native_ptr = native_ptr;
    slot->offset     = offset;
    slot->bytes      = lock_bytes;
    slot->flags      = flags;
    /* Onda 3 + D3D9 spec: Skip GPU/staging->shadow readback ONLY when D3D9 guarantees full overwrite:
     * 1) DISCARD or NOOVERWRITE flags on a D3DUSAGE_DYNAMIC buffer (D3D9 ignores DISCARD/NOOVERWRITE
     *    on non-dynamic buffers and returns existing contents — e.g. RaceMenu chargen.dll CDXMesh::Pick), OR
     * 2) First-ever full-buffer write to a D3DUSAGE_WRITEONLY VB/IB (offset==0 && full size). */
    int skip_readback = (((w->usage & D3DUSAGE_DYNAMIC) != 0u) &&
                         ((flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) != 0u)) ||
                        (((w->usage & D3DUSAGE_WRITEONLY) != 0u) && w->written_mask == 0ULL &&
                         offset == 0u && total_size != 0u && lock_bytes == total_size);
    if (!skip_readback) {
        void* sh = guest_to_host(slot->shadow_va + offset);
        if (sh) memcpy(sh, native_ptr, lock_bytes);
    }
    *ppb = slot->shadow_va + offset;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void buf_Unlock(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 1); return; }
    if (__builtin_expect(w->zero_copy_backing != 0u, 1)) {
        d3d9_lock_slot_t* slot = find_active_lock(w, 0u);
        if (slot) {
            if ((slot->flags & D3DLOCK_READONLY) == 0u) w->written_mask |= 1ULL;
            slot->active = 0;
        }
        d3d9_ret_stdcall((uint32_t)D3D_OK, 1);
        return;
    }
    d3d9_lock_slot_t* slot = find_active_lock(w, 0u);
    if (slot) {
        if ((slot->flags & D3DLOCK_READONLY) == 0u) w->written_mask |= 1ULL;
        flush_unlock_slot(slot);
    }
    HRESULT hr = (w->iface == SKYRECOM_D3D9_IFACE_VERTEXBUFFER9)
        ? ((IDirect3DVertexBuffer9*)w->native_obj)->lpVtbl->Unlock((IDirect3DVertexBuffer9*)w->native_obj)
        : ((IDirect3DIndexBuffer9*)w->native_obj)->lpVtbl->Unlock((IDirect3DIndexBuffer9*)w->native_obj);
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void vb_GetDesc(void) {
    IDirect3DVertexBuffer9* vb = (IDirect3DVertexBuffer9*)unwrap_native(d3d9_arg32(0));
    D3DVERTEXBUFFER_DESC* d = (D3DVERTEXBUFFER_DESC*)g_rw(d3d9_arg32(1), sizeof(D3DVERTEXBUFFER_DESC));
    HRESULT hr = (vb && d) ? vb->lpVtbl->GetDesc(vb, d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void ib_GetDesc(void) {
    IDirect3DIndexBuffer9* ib = (IDirect3DIndexBuffer9*)unwrap_native(d3d9_arg32(0));
    D3DINDEXBUFFER_DESC* d = (D3DINDEXBUFFER_DESC*)g_rw(d3d9_arg32(1), sizeof(D3DINDEXBUFFER_DESC));
    HRESULT hr = (ib && d) ? ib->lpVtbl->GetDesc(ib, d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

/* ============================================================================
 * Interface 4: IDirect3DTexture9 [17..21]
 * ============================================================================ */

static void tex2d_GetLevelDesc(void) {
    IDirect3DTexture9* t = (IDirect3DTexture9*)unwrap_native(d3d9_arg32(0));
    D3DSURFACE_DESC* d = (D3DSURFACE_DESC*)g_rw(d3d9_arg32(2), sizeof(D3DSURFACE_DESC));
    HRESULT hr = (t && d) ? t->lpVtbl->GetLevelDesc(t, d3d9_arg32(1), d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void tex2d_GetSurfaceLevel(void) {
    d3d9_wrapper_t* wt = unwrap_guest(d3d9_arg32(0));
    IDirect3DTexture9* t = wt ? (IDirect3DTexture9*)wt->native_obj : NULL;
    if (!t) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    UINT level = d3d9_arg32(1);
    IDirect3DSurface9* s = NULL;
    HRESULT hr = t->lpVtbl->GetSurfaceLevel(t, level, &s);
    uint32_t out_va = d3d9_arg32(2);
    hr = wrap_out_hr(hr, out_va, SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void tex2d_LockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT level = d3d9_arg32(1);
    SKYRECOM_D3D9_LOCKED_RECT32* glr = (SKYRECOM_D3D9_LOCKED_RECT32*)g_rw(
        d3d9_arg32(2), sizeof(SKYRECOM_D3D9_LOCKED_RECT32));
    const RECT* rect = (const RECT*)g_ro(d3d9_arg32(3), sizeof(RECT));
    DWORD flags = d3d9_arg32(4);
    if (!w || !glr) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] tex2d_LockRect invalid wrapper/glr (gva=0x%08X lvl=%u w=%p)\n",
                    d3d9_arg32(0), level, (void*)w);
        }
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5);
        return;
    }

    IDirect3DTexture9* t = (IDirect3DTexture9*)w->native_obj;
    D3DSURFACE_DESC desc;
    memset(&desc, 0, sizeof(desc));
    t->lpVtbl->GetLevelDesc(t, level, &desc);

    D3DLOCKED_RECT nlr = {0, NULL};
    HRESULT hr = t->lpVtbl->LockRect(t, level, &nlr, rect, flags);
    if (__builtin_expect(FAILED(hr) || !nlr.pBits, 0)) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] tex2d_LockRect native failed hr=0x%08X (lvl=%u %ux%u fmt=0x%X pool=%u)\n",
                    (unsigned)hr, level, desc.Width, desc.Height, (unsigned)desc.Format, (unsigned)desc.Pool);
        }
        glr->Pitch = 0; glr->pBits = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 5);
        return;
    }

    uint32_t bytes = calc_rect_lock_bytes(desc.Format, nlr.Pitch, desc.Height, rect);
    d3d9_lock_slot_t* slot = acquire_lock_slot(w, level, bytes);
    if (__builtin_expect(!slot, 0)) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] tex2d_LockRect acquire_lock_slot OOM (lvl=%u bytes=%u %ux%u fmt=0x%X)\n",
                    level, bytes, desc.Width, desc.Height, (unsigned)desc.Format);
        }
        t->lpVtbl->UnlockRect(t, level);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 5);
        return;
    }
    slot->native_ptr = nlr.pBits;
    slot->offset     = 0u;
    slot->bytes      = bytes;
    slot->flags      = flags;
    /* Keep exact readback copy unless D3DLOCK_DISCARD is set (prevents stale s_lock_pool bytes
     * from leaking into partial/FaceGen texture writes). */
    if ((flags & D3DLOCK_DISCARD) == 0u) {
        void* sh = guest_to_host(slot->shadow_va);
        if (sh) memcpy(sh, nlr.pBits, bytes);
    }
    glr->Pitch = (int32_t)nlr.Pitch;
    glr->pBits = slot->shadow_va;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void tex2d_UnlockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT level = d3d9_arg32(1);
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_lock_slot_t* slot = find_active_lock(w, level);
    if (slot) {
        if ((slot->flags & D3DLOCK_READONLY) == 0u && level < 64u) w->written_mask |= (1ULL << level);
        flush_unlock_slot(slot);
    }
    IDirect3DTexture9* t = (IDirect3DTexture9*)w->native_obj;
    HRESULT hr = t->lpVtbl->UnlockRect(t, level);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void tex2d_AddDirtyRect(void) {
    IDirect3DTexture9* t = (IDirect3DTexture9*)unwrap_native(d3d9_arg32(0));
    const RECT* r = (const RECT*)g_ro(d3d9_arg32(1), sizeof(RECT));
    HRESULT hr = t ? t->lpVtbl->AddDirtyRect(t, r) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

/* ============================================================================
 * Interface 5: IDirect3DCubeTexture9 [17..21]
 * ============================================================================ */

static void cube_GetLevelDesc(void) {
    IDirect3DCubeTexture9* t = (IDirect3DCubeTexture9*)unwrap_native(d3d9_arg32(0));
    D3DSURFACE_DESC* d = (D3DSURFACE_DESC*)g_rw(d3d9_arg32(2), sizeof(D3DSURFACE_DESC));
    HRESULT hr = (t && d) ? t->lpVtbl->GetLevelDesc(t, d3d9_arg32(1), d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void cube_GetCubeMapSurface(void) {
    IDirect3DCubeTexture9* t = (IDirect3DCubeTexture9*)unwrap_native(d3d9_arg32(0));
    if (!t) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4); return; }
    IDirect3DSurface9* s = NULL;
    HRESULT hr = t->lpVtbl->GetCubeMapSurface(t, (D3DCUBEMAP_FACES)d3d9_arg32(1), d3d9_arg32(2), &s);
    hr = wrap_out_hr(hr, d3d9_arg32(3), SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void cube_LockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    D3DCUBEMAP_FACES face = (D3DCUBEMAP_FACES)d3d9_arg32(1);
    UINT level = d3d9_arg32(2);
    SKYRECOM_D3D9_LOCKED_RECT32* glr = (SKYRECOM_D3D9_LOCKED_RECT32*)g_rw(
        d3d9_arg32(3), sizeof(SKYRECOM_D3D9_LOCKED_RECT32));
    const RECT* rect = (const RECT*)g_ro(d3d9_arg32(4), sizeof(RECT));
    DWORD flags = d3d9_arg32(5);
    if (!w || !glr) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 6); return; }

    IDirect3DCubeTexture9* t = (IDirect3DCubeTexture9*)w->native_obj;
    D3DSURFACE_DESC desc;
    memset(&desc, 0, sizeof(desc));
    t->lpVtbl->GetLevelDesc(t, level, &desc);

    D3DLOCKED_RECT nlr = {0, NULL};
    HRESULT hr = t->lpVtbl->LockRect(t, face, level, &nlr, rect, flags);
    if (FAILED(hr) || !nlr.pBits) {
        glr->Pitch = 0; glr->pBits = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 6);
        return;
    }
    uint32_t sub_key = ((uint32_t)face << 8) | (level & 0xFFu);
    uint32_t bytes = calc_rect_lock_bytes(desc.Format, nlr.Pitch, desc.Height, rect);
    d3d9_lock_slot_t* slot = acquire_lock_slot(w, sub_key, bytes);
    if (!slot) {
        t->lpVtbl->UnlockRect(t, face, level);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 6);
        return;
    }
    slot->native_ptr = nlr.pBits;
    slot->offset     = 0u;
    slot->bytes      = bytes;
    slot->flags      = flags;
    if ((flags & D3DLOCK_DISCARD) == 0u) {
        void* sh = guest_to_host(slot->shadow_va);
        if (sh) memcpy(sh, nlr.pBits, bytes);
    }
    glr->Pitch = (int32_t)nlr.Pitch;
    glr->pBits = slot->shadow_va;
    d3d9_ret_stdcall((uint32_t)hr, 6);
}

static void cube_UnlockRect(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    D3DCUBEMAP_FACES face = (D3DCUBEMAP_FACES)d3d9_arg32(1);
    UINT level = d3d9_arg32(2);
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    uint32_t sub_key = ((uint32_t)face << 8) | (level & 0xFFu);
    d3d9_lock_slot_t* slot = find_active_lock(w, sub_key);
    if (slot) {
        uint32_t cbit = ((uint32_t)face < 6u && level < 10u) ? ((uint32_t)face * 10u + level) : 64u;
        if ((slot->flags & D3DLOCK_READONLY) == 0u && cbit < 64u) w->written_mask |= (1ULL << cbit);
        flush_unlock_slot(slot);
    }
    IDirect3DCubeTexture9* t = (IDirect3DCubeTexture9*)w->native_obj;
    HRESULT hr = t->lpVtbl->UnlockRect(t, face, level);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void cube_AddDirtyRect(void) {
    IDirect3DCubeTexture9* t = (IDirect3DCubeTexture9*)unwrap_native(d3d9_arg32(0));
    const RECT* r = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    HRESULT hr = t ? t->lpVtbl->AddDirtyRect(t, (D3DCUBEMAP_FACES)d3d9_arg32(1), r) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

/* ============================================================================
 * Interfaces 6 & 7: IDirect3DVolumeTexture9 [17..21] & IDirect3DVolume9 [3..10]
 * ============================================================================ */

static void voltex_GetLevelDesc(void) {
    IDirect3DVolumeTexture9* t = (IDirect3DVolumeTexture9*)unwrap_native(d3d9_arg32(0));
    D3DVOLUME_DESC* d = (D3DVOLUME_DESC*)g_rw(d3d9_arg32(2), sizeof(D3DVOLUME_DESC));
    HRESULT hr = (t && d) ? t->lpVtbl->GetLevelDesc(t, d3d9_arg32(1), d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void voltex_GetVolumeLevel(void) {
    IDirect3DVolumeTexture9* t = (IDirect3DVolumeTexture9*)unwrap_native(d3d9_arg32(0));
    if (!t) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DVolume9* v = NULL;
    HRESULT hr = t->lpVtbl->GetVolumeLevel(t, d3d9_arg32(1), &v);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_VOLUME9, v);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void voltex_LockBox(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT level = d3d9_arg32(1);
    SKYRECOM_D3D9_LOCKED_BOX32* glb = (SKYRECOM_D3D9_LOCKED_BOX32*)g_rw(
        d3d9_arg32(2), sizeof(SKYRECOM_D3D9_LOCKED_BOX32));
    const D3DBOX* box = (const D3DBOX*)g_ro(d3d9_arg32(3), sizeof(D3DBOX));
    DWORD flags = d3d9_arg32(4);
    if (!w || !glb) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }

    IDirect3DVolumeTexture9* t = (IDirect3DVolumeTexture9*)w->native_obj;
    D3DVOLUME_DESC desc;
    memset(&desc, 0, sizeof(desc));
    t->lpVtbl->GetLevelDesc(t, level, &desc);

    D3DLOCKED_BOX nlb = {0, 0, NULL};
    HRESULT hr = t->lpVtbl->LockBox(t, level, &nlb, box, flags);
    if (FAILED(hr) || !nlb.pBits) {
        glb->RowPitch = 0; glb->SlicePitch = 0; glb->pBits = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 5);
        return;
    }
    uint32_t depth = desc.Depth ? desc.Depth : 1u;
    if (box && box->Back > box->Front) depth = box->Back - box->Front;
    uint32_t sp = (nlb.SlicePitch > 0) ? (uint32_t)nlb.SlicePitch : (uint32_t)(-nlb.SlicePitch);
    uint32_t bytes = (sp ? sp : 64u) * depth;
    d3d9_lock_slot_t* slot = acquire_lock_slot(w, level, bytes);
    if (!slot) {
        t->lpVtbl->UnlockBox(t, level);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 5);
        return;
    }
    slot->native_ptr = nlb.pBits;
    slot->offset     = 0u;
    slot->bytes      = bytes;
    slot->flags      = flags;
    if (!(flags & D3DLOCK_DISCARD)) {
        void* sh = guest_to_host(slot->shadow_va);
        if (sh) memcpy(sh, nlb.pBits, bytes);
    }
    glb->RowPitch   = (int32_t)nlb.RowPitch;
    glb->SlicePitch = (int32_t)nlb.SlicePitch;
    glb->pBits      = slot->shadow_va;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void voltex_UnlockBox(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT level = d3d9_arg32(1);
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_lock_slot_t* slot = find_active_lock(w, level);
    if (slot) flush_unlock_slot(slot);
    IDirect3DVolumeTexture9* t = (IDirect3DVolumeTexture9*)w->native_obj;
    HRESULT hr = t->lpVtbl->UnlockBox(t, level);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void voltex_AddDirtyBox(void) {
    IDirect3DVolumeTexture9* t = (IDirect3DVolumeTexture9*)unwrap_native(d3d9_arg32(0));
    const D3DBOX* b = (const D3DBOX*)g_ro(d3d9_arg32(1), sizeof(D3DBOX));
    HRESULT hr = t ? t->lpVtbl->AddDirtyBox(t, b) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void vol_GetContainer(void) {
    IDirect3DVolume9* v = (IDirect3DVolume9*)unwrap_native(d3d9_arg32(0));
    const GUID* iid = (const GUID*)g_ro(d3d9_arg32(1), sizeof(GUID));
    if (!v || !iid) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    void* c = NULL;
    HRESULT hr = v->lpVtbl->GetContainer(v, iid, &c);
    hr = wrap_out_hr(hr, d3d9_arg32(2), iface_from_guid(iid, SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9), c);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void vol_GetDesc(void) {
    IDirect3DVolume9* v = (IDirect3DVolume9*)unwrap_native(d3d9_arg32(0));
    D3DVOLUME_DESC* d = (D3DVOLUME_DESC*)g_rw(d3d9_arg32(1), sizeof(D3DVOLUME_DESC));
    HRESULT hr = (v && d) ? v->lpVtbl->GetDesc(v, d) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void vol_LockBox(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    SKYRECOM_D3D9_LOCKED_BOX32* glb = (SKYRECOM_D3D9_LOCKED_BOX32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_LOCKED_BOX32));
    const D3DBOX* box = (const D3DBOX*)g_ro(d3d9_arg32(2), sizeof(D3DBOX));
    DWORD flags = d3d9_arg32(3);
    if (!w || !glb) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4); return; }
    IDirect3DVolume9* v = (IDirect3DVolume9*)w->native_obj;
    D3DVOLUME_DESC desc;
    memset(&desc, 0, sizeof(desc));
    v->lpVtbl->GetDesc(v, &desc);
    D3DLOCKED_BOX nlb = {0, 0, NULL};
    HRESULT hr = v->lpVtbl->LockBox(v, &nlb, box, flags);
    if (FAILED(hr) || !nlb.pBits) {
        glb->RowPitch = 0; glb->SlicePitch = 0; glb->pBits = 0u;
        d3d9_ret_stdcall((uint32_t)hr, 4);
        return;
    }
    uint32_t depth = desc.Depth ? desc.Depth : 1u;
    if (box && box->Back > box->Front) depth = box->Back - box->Front;
    uint32_t sp = (nlb.SlicePitch > 0) ? (uint32_t)nlb.SlicePitch : (uint32_t)(-nlb.SlicePitch);
    uint32_t bytes = (sp ? sp : 64u) * depth;
    d3d9_lock_slot_t* slot = acquire_lock_slot(w, 0u, bytes);
    if (!slot) {
        v->lpVtbl->UnlockBox(v);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 4);
        return;
    }
    slot->native_ptr = nlb.pBits;
    slot->offset     = 0u;
    slot->bytes      = bytes;
    slot->flags      = flags;
    if (!(flags & D3DLOCK_DISCARD)) {
        void* sh = guest_to_host(slot->shadow_va);
        if (sh) memcpy(sh, nlb.pBits, bytes);
    }
    glb->RowPitch   = (int32_t)nlb.RowPitch;
    glb->SlicePitch = (int32_t)nlb.SlicePitch;
    glb->pBits      = slot->shadow_va;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void vol_UnlockBox(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    if (!w) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 1); return; }
    d3d9_lock_slot_t* slot = find_active_lock(w, 0u);
    if (slot) flush_unlock_slot(slot);
    IDirect3DVolume9* v = (IDirect3DVolume9*)w->native_obj;
    HRESULT hr = v->lpVtbl->UnlockBox(v);
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

/* ============================================================================
 * Interfaces 10..14: VertexDecl9, VS9, PS9, StateBlock9, Query9
 * ============================================================================ */

static void vdecl_GetDeclaration(void) {
    IDirect3DVertexDeclaration9* vd = (IDirect3DVertexDeclaration9*)unwrap_native(d3d9_arg32(0));
    UINT* pNum = (UINT*)g_rw(d3d9_arg32(2), 4u);
    D3DVERTEXELEMENT9* els = d3d9_arg32(1) ? (D3DVERTEXELEMENT9*)g_rw(d3d9_arg32(1), sizeof(D3DVERTEXELEMENT9)) : NULL;
    HRESULT hr = (vd && pNum) ? vd->lpVtbl->GetDeclaration(vd, els, pNum) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void shader_GetFunction(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    UINT* pSz = (UINT*)g_rw(d3d9_arg32(2), 4u);
    void* buf = d3d9_arg32(1) ? g_rw(d3d9_arg32(1), (pSz && *pSz) ? *pSz : 4u) : NULL;
    if (!w || !pSz) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    HRESULT hr = (w->iface == SKYRECOM_D3D9_IFACE_VERTEXSHADER9)
        ? ((IDirect3DVertexShader9*)w->native_obj)->lpVtbl->GetFunction((IDirect3DVertexShader9*)w->native_obj, buf, pSz)
        : ((IDirect3DPixelShader9*)w->native_obj)->lpVtbl->GetFunction((IDirect3DPixelShader9*)w->native_obj, buf, pSz);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void sb_Capture(void) {
    IDirect3DStateBlock9* sb = (IDirect3DStateBlock9*)unwrap_native(d3d9_arg32(0));
    if (s_sc.dev) d3d9_sc_flush_dirty_consts(s_sc.dev);
    HRESULT hr = sb ? sb->lpVtbl->Capture(sb) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void sb_Apply(void) {
    IDirect3DStateBlock9* sb = (IDirect3DStateBlock9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = sb ? sb->lpVtbl->Apply(sb) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) {
        if (s_sc.dev) {
            /* Discard any deferred bridge packet/dirty consts queued before Apply()
             * so d3d9_sc_reset() cannot overwrite the freshly restored state block. */
            s_sc.m9_pkt_dirty = 0u;
            s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
            s_sc.vsc_dirty_hi = 0u;
            s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
            s_sc.psc_dirty_hi = 0u;
            s_sc.dev->lpVtbl->GetVertexShaderConstantF(s_sc.dev, 0u, (float*)s_sc.vsc_bits, D3D9_CACHE_MAX_VS_CONST);
            s_sc.dev->lpVtbl->GetPixelShaderConstantF(s_sc.dev, 0u, (float*)s_sc.psc_bits, D3D9_CACHE_MAX_PS_CONST);
        }
        d3d9_sc_reset(s_sc.dev);
    }
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void qry_GetType(void) {
    IDirect3DQuery9* q = (IDirect3DQuery9*)unwrap_native(d3d9_arg32(0));
    D3DQUERYTYPE t = q ? q->lpVtbl->GetType(q) : (D3DQUERYTYPE)0;
    d3d9_ret_stdcall((uint32_t)t, 1);
}

static void qry_GetDataSize(void) {
    IDirect3DQuery9* q = (IDirect3DQuery9*)unwrap_native(d3d9_arg32(0));
    DWORD sz = q ? q->lpVtbl->GetDataSize(q) : 0u;
    d3d9_ret_stdcall((uint32_t)sz, 1);
}

static void qry_Issue(void) {
    IDirect3DQuery9* q = (IDirect3DQuery9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = q ? q->lpVtbl->Issue(q, d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void qry_GetData(void) {
    IDirect3DQuery9* q = (IDirect3DQuery9*)unwrap_native(d3d9_arg32(0));
    DWORD sz = d3d9_arg32(2);
    void* data = d3d9_arg32(1) ? g_rw(d3d9_arg32(1), sz ? sz : 1u) : NULL;
    HRESULT hr = q ? q->lpVtbl->GetData(q, data, sz, d3d9_arg32(3)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

/* ============================================================================
 * Interface 1: IDirect3DDevice9 [3..118]
 * ============================================================================ */

static void dev_TestCooperativeLevel(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->TestCooperativeLevel(dev) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void dev_GetAvailableTextureMem(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT m = dev ? dev->lpVtbl->GetAvailableTextureMem(dev) : 0u;
    d3d9_ret_stdcall((uint32_t)m, 1);
}

static void dev_EvictManagedResources(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->EvictManagedResources(dev) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void dev_GetDirect3D(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    IDirect3D9* d = NULL;
    HRESULT hr = dev->lpVtbl->GetDirect3D(dev, &d);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_DIRECT3D9, d);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetDeviceCaps(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DCAPS9* c = (D3DCAPS9*)g_rw(d3d9_arg32(1), sizeof(D3DCAPS9));
    HRESULT hr = (dev && c) ? dev->lpVtbl->GetDeviceCaps(dev, c) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetDisplayMode(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DDISPLAYMODE* dm = (D3DDISPLAYMODE*)g_rw(d3d9_arg32(2), sizeof(D3DDISPLAYMODE));
    HRESULT hr = (dev && dm) ? dev->lpVtbl->GetDisplayMode(dev, d3d9_arg32(1), dm) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetCreationParameters(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    SKYRECOM_D3D9_CREATION_PARAMS32* gp = (SKYRECOM_D3D9_CREATION_PARAMS32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_CREATION_PARAMS32));
    if (!dev || !gp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    D3DDEVICE_CREATION_PARAMETERS np;
    memset(&np, 0, sizeof(np));
    HRESULT hr = dev->lpVtbl->GetCreationParameters(dev, &np);
    if (SUCCEEDED(hr)) {
        gp->AdapterOrdinal = np.AdapterOrdinal;
        gp->DeviceType     = (uint32_t)np.DeviceType;
        gp->hFocusWindow   = resolve_guest_hwnd(np.hFocusWindow);
        gp->BehaviorFlags  = np.BehaviorFlags;
        if (gp->hFocusWindow == 0u && s_creation_params_valid) {
            gp->hFocusWindow = s_creation_params.hFocusWindow;
        }
    } else if (s_creation_params_valid) {
        *gp = s_creation_params;
        if (gp->hFocusWindow == 0u) {
            gp->hFocusWindow = skyrecom_win_get_active_window();
        }
        hr = D3D_OK;
        static int s_gcp_logged = 0;
        if (!s_gcp_logged) {
            s_gcp_logged = 1;
            fprintf(stderr, "[SKYRECOM:D3D9] GetCreationParameters -> cached fallback (hwnd=0x%08X, adapter=%u, type=%u)\n",
                    gp->hFocusWindow, gp->AdapterOrdinal, gp->DeviceType);
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetCursorProperties(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(3));
    HRESULT hr = dev ? dev->lpVtbl->SetCursorProperties(dev, d3d9_arg32(1), d3d9_arg32(2), s) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetCursorPosition(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) dev->lpVtbl->SetCursorPosition(dev, (int)d3d9_arg32(1), (int)d3d9_arg32(2), d3d9_arg32(3));
    d3d9_ret_void_stdcall(4);
}

static void dev_ShowCursor(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    WINBOOL r = dev ? dev->lpVtbl->ShowCursor(dev, (WINBOOL)d3d9_arg32(1)) : 0;
    d3d9_ret_stdcall((uint32_t)r, 2);
}

static void dev_CreateAdditionalSwapChain(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_PRESENT_PARAMETERS32));
    if (!dev || !gpp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    D3DPRESENT_PARAMETERS npp;
    marshal_pp_32_to_native(gpp, &npp, s_last_device_hwnd ? s_last_device_hwnd : s_native_window);
    IDirect3DSwapChain9* sc = NULL;
    HRESULT hr = dev->lpVtbl->CreateAdditionalSwapChain(dev, &npp, &sc);
    if (SUCCEEDED(hr)) marshal_pp_native_to_32(&npp, gpp, gpp->hDeviceWindow);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_SWAPCHAIN9, sc);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetSwapChain(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DSwapChain9* sc = NULL;
    HRESULT hr = dev->lpVtbl->GetSwapChain(dev, d3d9_arg32(1), &sc);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_SWAPCHAIN9, sc);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetNumberOfSwapChains(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT n = dev ? dev->lpVtbl->GetNumberOfSwapChains(dev) : 0u;
    d3d9_ret_stdcall((uint32_t)n, 1);
}

static void dev_Reset(void) {
    uint32_t dev_va = d3d9_arg32(0);
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(dev_va);
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)g_rw(
        d3d9_arg32(1), sizeof(SKYRECOM_D3D9_PRESENT_PARAMETERS32));
    if (!dev || !gpp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_sc_flush_pending_binds(dev);
    D3DPRESENT_PARAMETERS npp;
    marshal_pp_32_to_native(gpp, &npp, s_last_device_hwnd ? s_last_device_hwnd : s_native_window);
    sync_backend_native_window(npp.hDeviceWindow);
    HRESULT hr = dev->lpVtbl->Reset(dev, &npp);
    if (SUCCEEDED(hr)) {
        d3d9_sc_reset(dev);
        s_sc.dev_va = dev_va;
        s_in_scene = 0;
        if (npp.BackBufferWidth > 0u && npp.BackBufferHeight > 0u) {
            __atomic_store_n(&s_backbuf_w, npp.BackBufferWidth, __ATOMIC_RELEASE);
            __atomic_store_n(&s_backbuf_h, npp.BackBufferHeight, __ATOMIC_RELEASE);
        }
        marshal_pp_native_to_32(&npp, gpp, gpp->hDeviceWindow);
    }
    s_diag.last_hresult = (int32_t)hr;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

/* ============================================================================
 * Stage 02: Precision Absolute-Deadline FPS Limiter (CLOCK_MONOTONIC)
 * Fixes Android timer-slack drift by advancing an absolute deadline (next_deadline += 16,666,667 ns for 60 FPS),
 * sleeping via clock_nanosleep(TIMER_ABSTIME) up to deadline - 1.2 ms, and
 * finishing with a short sched_yield() spin-wait. Zero overhead when below cap.
 * ============================================================================ */
static volatile uint32_t s_target_fps_limit       = 60u;
static uint64_t          s_next_frame_deadline_ns = 0ULL;

static uint32_t s_max_texture_dim = 0u; /* 0 = unlimited (host default), Android sets 1024/2048/0 */

void skyrecom_graphics_set_fps_limit(uint32_t fps) {
    __atomic_store_n(&s_target_fps_limit, fps, __ATOMIC_RELEASE);
    s_next_frame_deadline_ns = 0ULL;
}

void skyrecom_graphics_set_max_texture_dim(uint32_t max_dim) {
    __atomic_store_n(&s_max_texture_dim, max_dim, __ATOMIC_RELEASE);
    skyrecom_vfs_set_dds_max_dim(max_dim);
}

uint32_t skyrecom_graphics_get_max_texture_dim(void) {
    return __atomic_load_n(&s_max_texture_dim, __ATOMIC_ACQUIRE);
}

uint32_t skyrecom_graphics_get_fps_limit(void) {
    return __atomic_load_n(&s_target_fps_limit, __ATOMIC_ACQUIRE);
}

void skyrecom_graphics_set_stretch_to_screen(uint32_t enabled) {
    __atomic_store_n(&s_stretch_to_screen, enabled ? 1u : 0u, __ATOMIC_RELEASE);
}

uint32_t skyrecom_graphics_get_stretch_to_screen(void) {
    return __atomic_load_n(&s_stretch_to_screen, __ATOMIC_ACQUIRE);
}

#if !defined(_WIN32)
static inline uint64_t d3d9_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void d3d9_pace_frame_absolute(void) {
    uint32_t fps = __atomic_load_n(&s_target_fps_limit, __ATOMIC_ACQUIRE);
    if (fps == 0u) {
        if (s_pfn_report_sleep_ns) s_pfn_report_sleep_ns(0);
        return;
    }
    uint64_t period_ns = (fps == 60u) ? 16666667ULL
                       : ((fps == 30u) ? 33333333ULL : (1000000000ULL / (uint64_t)fps));
    uint64_t now = d3d9_monotonic_ns();
    if (s_next_frame_deadline_ns == 0ULL || now >= s_next_frame_deadline_ns + period_ns) {
        /* First frame or heavy scene below target FPS: re-anchor with zero wait */
        s_next_frame_deadline_ns = now + period_ns;
        if (s_pfn_report_sleep_ns) s_pfn_report_sleep_ns(0);
        return;
    }
    int64_t slept_ns = 0;
    if (now < s_next_frame_deadline_ns) {
        /* Thermal fix: pure clock_nanosleep(TIMER_ABSTIME) with ZERO sched_yield() busy-spin.
         * Eliminates 100% of frame-limiter CPU burn so Big cores drop frequency between frames. */
        struct timespec req;
        req.tv_sec  = (time_t)(s_next_frame_deadline_ns / 1000000000ULL);
        req.tv_nsec = (long)(s_next_frame_deadline_ns % 1000000000ULL);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &req, NULL);
    }
    s_next_frame_deadline_ns += period_ns;
    uint64_t after = d3d9_monotonic_ns();
    if (after > now) slept_ns = (int64_t)(after - now);
    if (s_pfn_report_sleep_ns) s_pfn_report_sleep_ns(slept_ns);
    if (after > s_next_frame_deadline_ns + period_ns) {
        s_next_frame_deadline_ns = after + period_ns;
    }
}
#else
static inline uint64_t d3d9_monotonic_ns(void) { return 0ULL; }
static inline void d3d9_pace_frame_absolute(void) {}
#endif

/* ============================================================================
 * RIFTEN-AUDIT-01: On-Demand Zero-Idle-Overhead Frame & Render-Pass Autopsy
 * Activated only when <MALVYR_LOG_PATH>/trigger_frame_autopsy.flag exists.
 * Captures 5 consecutive frames with per-pass draw/vertex/RT/format breakdown,
 * D3D9 API cache-hit vs sent-to-backend counts, and exact phase timings, then
 * writes <MALVYR_LOG_PATH>/riften_frame_autopsy.json and removes the trigger.
 * ============================================================================ */
#define AUTOPSY_MAX_FRAMES 5
#define AUTOPSY_MAX_PASSES 128
#define AUTOPSY_API_COUNT  13

enum {
    AUT_API_SETTEX = 0,
    AUT_API_SETVB  = 1,
    AUT_API_SETIB  = 2,
    AUT_API_SETVS  = 3,
    AUT_API_SETPS  = 4,
    AUT_API_SETRS  = 5,
    AUT_API_SETSS  = 6,
    AUT_API_SETVSC = 7,
    AUT_API_SETPSC = 8,
    AUT_API_DRAWIP = 9,
    AUT_API_DRAWP  = 10,
    AUT_API_SETRT  = 11,
    AUT_API_CLEAR  = 12
};

typedef struct {
    uint32_t rt0_w, rt0_h, rt0_fmt;
    uint32_t ds_w, ds_h, ds_fmt;
    uint32_t clears, clear_flags;
    uint32_t draws_total, draws_opaque, draws_alpha_test, draws_alpha_blend;
    uint32_t draws_colorwrite0, draws_clipplane;
    uint64_t prims_total, prims_opaque, prims_alpha_test, prims_alpha_blend;
    uint64_t verts_total, verts_opaque, verts_alpha_test, verts_alpha_blend;
    uint64_t submit_ns, start_ns, end_ns;
} autopsy_pass_t;

typedef struct {
    uint64_t frame_start_ns, first_d3d9_ns, present_enter_ns, present_exit_ns, limiter_exit_ns;
    uint64_t api_calls[AUTOPSY_API_COUNT];
    uint64_t api_hits[AUTOPSY_API_COUNT];
    uint64_t api_sent[AUTOPSY_API_COUNT];
    uint64_t api_bypass[AUTOPSY_API_COUNT];
    uint64_t api_ns[AUTOPSY_API_COUNT];
    uint32_t pass_count;
    autopsy_pass_t passes[AUTOPSY_MAX_PASSES];
} autopsy_frame_t;

static struct {
    int active;
    int frame_idx;
    char out_dir[512];
    uint32_t cur_rt0_w, cur_rt0_h, cur_rt0_fmt;
    uint32_t cur_ds_w, cur_ds_h, cur_ds_fmt;
    void*    cur_rt0_ptr;
    autopsy_frame_t frames[AUTOPSY_MAX_FRAMES];
} s_aut;

static const char* autopsy_fmt_name(uint32_t f) {
    switch (f) {
        case 20: return "R8G8B8";
        case 21: return "A8R8G8B8";
        case 22: return "X8R8G8B8";
        case 28: return "A8";
        case 31: return "A2B10G10R10";
        case 32: return "A8B8G8R8";
        case 34: return "G16R16";
        case 35: return "A2R10G10B10";
        case 36: return "A16B16G16R16";
        case 50: return "L8";
        case 75: return "D24S8";
        case 77: return "D24X8";
        case 80: return "D16";
        case 111: return "R16F";
        case 112: return "G16R16F";
        case 113: return "A16B16G16R16F";
        case 114: return "R32F";
        case 115: return "G32R32F";
        case 116: return "A32B32G32R32F";
        case 0x5A544E49u: return "INTZ";
        case 0x34324644u: return "DF24";
        case 0x36314644u: return "DF16";
        case 0x4C4C554Eu: return "NULL";
        default: return "OTHER";
    }
}

static inline void autopsy_mark_first_d3d9(uint64_t t_now) {
    autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
    if (f->first_d3d9_ns == 0ULL) f->first_d3d9_ns = t_now;
}

static autopsy_pass_t* autopsy_current_pass(uint64_t t_now) {
    autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
    if (f->pass_count == 0u) {
        f->pass_count = 1u;
        autopsy_pass_t* p = &f->passes[0];
        memset(p, 0, sizeof(*p));
        p->rt0_w = s_aut.cur_rt0_w; p->rt0_h = s_aut.cur_rt0_h; p->rt0_fmt = s_aut.cur_rt0_fmt;
        p->ds_w  = s_aut.cur_ds_w;  p->ds_h  = s_aut.cur_ds_h;  p->ds_fmt  = s_aut.cur_ds_fmt;
        p->start_ns = t_now;
    }
    autopsy_pass_t* p = &f->passes[f->pass_count - 1u];
    p->end_ns = t_now;
    return p;
}

static void autopsy_open_pass(uint64_t t_now) {
    autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
    if (f->pass_count > 0u) {
        autopsy_pass_t* prev = &f->passes[f->pass_count - 1u];
        if (prev->draws_total == 0u && prev->clears == 0u) {
            /* Update empty pass in place (RT + DS paired before first Clear/Draw) */
            prev->rt0_w = s_aut.cur_rt0_w; prev->rt0_h = s_aut.cur_rt0_h; prev->rt0_fmt = s_aut.cur_rt0_fmt;
            prev->ds_w  = s_aut.cur_ds_w;  prev->ds_h  = s_aut.cur_ds_h;  prev->ds_fmt  = s_aut.cur_ds_fmt;
            prev->start_ns = t_now;
            prev->end_ns = t_now;
            return;
        }
        prev->end_ns = t_now;
    }
    if (f->pass_count < AUTOPSY_MAX_PASSES) {
        autopsy_pass_t* p = &f->passes[f->pass_count++];
        memset(p, 0, sizeof(*p));
        p->rt0_w = s_aut.cur_rt0_w; p->rt0_h = s_aut.cur_rt0_h; p->rt0_fmt = s_aut.cur_rt0_fmt;
        p->ds_w  = s_aut.cur_ds_w;  p->ds_h  = s_aut.cur_ds_h;  p->ds_fmt  = s_aut.cur_ds_fmt;
        p->start_ns = t_now;
        p->end_ns = t_now;
    }
}

static void autopsy_record_api(int api, int hit, int bypass, uint64_t dt_ns) {
    autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
    f->api_calls[api]++;
    if (hit) f->api_hits[api]++;
    else {
        f->api_sent[api]++;
        if (bypass) f->api_bypass[api]++;
    }
    f->api_ns[api] += dt_ns;
    if (f->pass_count > 0u) {
        f->passes[f->pass_count - 1u].submit_ns += dt_ns;
    }
}

static void autopsy_record_draw(uint32_t prim_count, uint32_t num_verts, uint64_t t_end, uint64_t dt_ns, int indexed) {
    autopsy_mark_first_d3d9(t_end - dt_ns);
    autopsy_pass_t* p = autopsy_current_pass(t_end);
    int alpha_test  = (s_sc.rs_valid[15] && s_sc.rs_val[15] != 0u) ? 1 : 0;   /* D3DRS_ALPHATESTENABLE */
    int alpha_blend = (s_sc.rs_valid[27] && s_sc.rs_val[27] != 0u) ? 1 : 0;   /* D3DRS_ALPHABLENDENABLE */
    int cwrite0     = (s_sc.rs_valid[168] && s_sc.rs_val[168] == 0u) ? 1 : 0; /* D3DRS_COLORWRITEENABLE */
    int clipplane   = (s_sc.rs_valid[152] && s_sc.rs_val[152] != 0u) ? 1 : 0; /* D3DRS_CLIPPLANEENABLE */
    p->draws_total++;
    p->prims_total += prim_count;
    p->verts_total += num_verts;
    if (cwrite0) p->draws_colorwrite0++;
    if (clipplane) p->draws_clipplane++;
    if (alpha_blend) {
        p->draws_alpha_blend++; p->prims_alpha_blend += prim_count; p->verts_alpha_blend += num_verts;
    } else if (alpha_test) {
        p->draws_alpha_test++; p->prims_alpha_test += prim_count; p->verts_alpha_test += num_verts;
    } else {
        p->draws_opaque++; p->prims_opaque += prim_count; p->verts_opaque += num_verts;
    }
    autopsy_record_api(indexed ? AUT_API_DRAWIP : AUT_API_DRAWP, 0, 0, dt_ns);
}

static void autopsy_flush_json(void) {
    static const char* k_api_names[AUTOPSY_API_COUNT] = {
        "SetTexture", "SetStreamSource", "SetIndices", "SetVertexShader",
        "SetPixelShader", "SetRenderState", "SetSamplerState",
        "SetVertexShaderConstantF", "SetPixelShaderConstantF",
        "DrawIndexedPrimitive", "DrawPrimitive", "SetRenderTarget", "Clear"
    };
    char out_path[640], flag_path[640];
    snprintf(out_path, sizeof(out_path), "%s/riften_frame_autopsy.json", s_aut.out_dir);
    snprintf(flag_path, sizeof(flag_path), "%s/trigger_frame_autopsy.flag", s_aut.out_dir);
    FILE* fp = fopen(out_path, "wb");
    if (fp) {
        fprintf(fp, "{\n  \"frame_count\": %d,\n  \"frames\": [\n", AUTOPSY_MAX_FRAMES);
        for (int fi = 0; fi < AUTOPSY_MAX_FRAMES; ++fi) {
            autopsy_frame_t* f = &s_aut.frames[fi];
            uint64_t total_ns   = (f->limiter_exit_ns > f->frame_start_ns) ? (f->limiter_exit_ns - f->frame_start_ns) : 0ULL;
            uint64_t pre_ns     = (f->first_d3d9_ns > f->frame_start_ns) ? (f->first_d3d9_ns - f->frame_start_ns) : 0ULL;
            uint64_t present_ns = (f->present_exit_ns > f->present_enter_ns) ? (f->present_exit_ns - f->present_enter_ns) : 0ULL;
            uint64_t limiter_ns = (f->limiter_exit_ns > f->present_exit_ns) ? (f->limiter_exit_ns - f->present_exit_ns) : 0ULL;
            uint64_t submit_ns  = 0ULL;
            for (int a = 0; a < AUTOPSY_API_COUNT; ++a) submit_ns += f->api_ns[a];
            uint64_t render_wall_ns = (f->present_enter_ns > f->first_d3d9_ns && f->first_d3d9_ns > 0ULL)
                                    ? (f->present_enter_ns - f->first_d3d9_ns) : 0ULL;
            uint64_t between_draws_ns = (render_wall_ns > submit_ns) ? (render_wall_ns - submit_ns) : 0ULL;

            fprintf(fp, "    {\n");
            fprintf(fp, "      \"index\": %d,\n", fi);
            fprintf(fp, "      \"total_ms\": %.3f, \"pre_d3d9_game_ms\": %.3f, \"render_wall_ms\": %.3f,\n",
                    total_ns / 1e6, pre_ns / 1e6, render_wall_ns / 1e6);
            fprintf(fp, "      \"d3d9_submit_ms\": %.3f, \"between_draws_engine_ms\": %.3f, \"present_sync_ms\": %.3f, \"limiter_wait_ms\": %.3f,\n",
                    submit_ns / 1e6, between_draws_ns / 1e6, present_ns / 1e6, limiter_ns / 1e6);
            fprintf(fp, "      \"apis\": {\n");
            for (int a = 0; a < AUTOPSY_API_COUNT; ++a) {
                fprintf(fp, "        \"%s\": {\"calls\": %llu, \"hits\": %llu, \"sent\": %llu, \"bypass\": %llu, \"ms\": %.3f}%s\n",
                        k_api_names[a],
                        (unsigned long long)f->api_calls[a],
                        (unsigned long long)f->api_hits[a],
                        (unsigned long long)f->api_sent[a],
                        (unsigned long long)f->api_bypass[a],
                        f->api_ns[a] / 1e6,
                        (a + 1 < AUTOPSY_API_COUNT) ? "," : "");
            }
            fprintf(fp, "      },\n      \"pass_count\": %u,\n      \"passes\": [\n", f->pass_count);
            for (uint32_t pi = 0; pi < f->pass_count; ++pi) {
                autopsy_pass_t* p = &f->passes[pi];
                uint64_t wall_ns = (p->end_ns > p->start_ns) ? (p->end_ns - p->start_ns) : 0ULL;
                fprintf(fp,
                        "        {\"id\": %u, \"rt\": \"%ux%u %s(0x%X)\", \"ds\": \"%ux%u %s(0x%X)\", "
                        "\"clears\": %u, \"clear_flags\": %u, "
                        "\"draws\": %u, \"opaque\": %u, \"alpha_test\": %u, \"alpha_blend\": %u, "
                        "\"cw0\": %u, \"clip\": %u, "
                        "\"prims\": %llu, \"verts\": %llu, \"verts_opaque\": %llu, \"verts_at\": %llu, \"verts_ab\": %llu, "
                        "\"submit_ms\": %.3f, \"wall_ms\": %.3f}%s\n",
                        pi, p->rt0_w, p->rt0_h, autopsy_fmt_name(p->rt0_fmt), p->rt0_fmt,
                        p->ds_w, p->ds_h, autopsy_fmt_name(p->ds_fmt), p->ds_fmt,
                        p->clears, p->clear_flags,
                        p->draws_total, p->draws_opaque, p->draws_alpha_test, p->draws_alpha_blend,
                        p->draws_colorwrite0, p->draws_clipplane,
                        (unsigned long long)p->prims_total, (unsigned long long)p->verts_total,
                        (unsigned long long)p->verts_opaque, (unsigned long long)p->verts_alpha_test,
                        (unsigned long long)p->verts_alpha_blend,
                        p->submit_ns / 1e6, wall_ns / 1e6,
                        (pi + 1u < f->pass_count) ? "," : "");
            }
            fprintf(fp, "      ]\n    }%s\n", (fi + 1 < AUTOPSY_MAX_FRAMES) ? "," : "");
        }
        fprintf(fp, "  ]\n}\n");
        fclose(fp);
        D3D9_TRACE_LOG("[RIFTEN:AUTOPSY] Saved 5-frame autopsy -> %s\n", out_path);
    }
#if !defined(_WIN32)
    unlink(flag_path);
#endif
}

static void autopsy_on_present(IDirect3DDevice9* dev, uint64_t t_enter, uint64_t t_exit, uint64_t t_lim_exit) {
    if (__builtin_expect(s_aut.active, 0)) {
        autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
        f->present_enter_ns = t_enter;
        f->present_exit_ns  = t_exit;
        f->limiter_exit_ns  = t_lim_exit;
        s_aut.frame_idx++;
        if (s_aut.frame_idx >= AUTOPSY_MAX_FRAMES) {
            s_aut.active = 0;
            autopsy_flush_json();
        } else {
            memset(&s_aut.frames[s_aut.frame_idx], 0, sizeof(autopsy_frame_t));
            s_aut.frames[s_aut.frame_idx].frame_start_ns = t_lim_exit;
        }
        return;
    }
#if !defined(_WIN32)
    static int s_autopsy_optin = -1;
    if (__builtin_expect(s_autopsy_optin < 0, 0)) {
        const char* av = getenv("SKYRECOM_ENABLE_AUTOPSY");
        s_autopsy_optin = (av && av[0] == '1') ? 1 : 0;
    }
    if (__builtin_expect(s_autopsy_optin && (s_diag.present_calls % 30u) == 0u, 0)) {
        const char* ldir = getenv("SKYRECOM_DIAG_DIR");
        char flag_path[640];
        if (ldir && *ldir && (snprintf(flag_path, sizeof(flag_path), "%s/trigger_frame_autopsy.flag", ldir) > 0) &&
            access(flag_path, F_OK) == 0) {
            memset(&s_aut, 0, sizeof(s_aut));
            snprintf(s_aut.out_dir, sizeof(s_aut.out_dir), "%s", ldir);
            /* Query initial RT0 & DS descriptions */
            IDirect3DSurface9* rt = NULL;
            if (dev && SUCCEEDED(dev->lpVtbl->GetRenderTarget(dev, 0, &rt)) && rt) {
                D3DSURFACE_DESC d;
                if (SUCCEEDED(rt->lpVtbl->GetDesc(rt, &d))) {
                    s_aut.cur_rt0_w = d.Width; s_aut.cur_rt0_h = d.Height; s_aut.cur_rt0_fmt = (uint32_t)d.Format;
                }
                s_aut.cur_rt0_ptr = (void*)rt;
                rt->lpVtbl->Release(rt);
            }
            IDirect3DSurface9* ds = NULL;
            if (dev && SUCCEEDED(dev->lpVtbl->GetDepthStencilSurface(dev, &ds)) && ds) {
                D3DSURFACE_DESC d;
                if (SUCCEEDED(ds->lpVtbl->GetDesc(ds, &d))) {
                    s_aut.cur_ds_w = d.Width; s_aut.cur_ds_h = d.Height; s_aut.cur_ds_fmt = (uint32_t)d.Format;
                }
                ds->lpVtbl->Release(ds);
            }
            s_aut.frames[0].frame_start_ns = t_lim_exit;
            s_aut.frame_idx = 0;
            s_aut.active = 1;
        }
    }
#else
    (void)dev; (void)t_enter; (void)t_exit; (void)t_lim_exit;
#endif
}

static void dev_Present(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    const RECT* src = (const RECT*)g_ro(d3d9_arg32(1), sizeof(RECT));
    const RECT* dst = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    uint32_t g_ovr  = d3d9_arg32(3);
    HWND h_ovr      = g_ovr ? (HWND)resolve_native_hwnd(g_ovr) : NULL;
    const RGNDATA* rgn = (const RGNDATA*)g_ro(d3d9_arg32(4), sizeof(RGNDATAHEADER));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }
#if defined(__ANDROID__)
    /* Stretch-to-screen: non-zero offset with zero extent signals MALVYR 9 swapchain blitter
     * to bypass aspect-fit pillarbox/letterbox and snap dstRect to exact {0, 0, swapW, swapH}. */
    static const RECT k_dev_stretch_dst = { 1, 0, 1, 0 };
    if (!dst && __atomic_load_n(&s_stretch_to_screen, __ATOMIC_RELAXED) != 0u) {
        dst = &k_dev_stretch_dst;
    }
#endif
    uint64_t t_enter = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    HRESULT hr = dev->lpVtbl->Present(dev, src, dst, h_ovr, rgn);
#if defined(__ANDROID__)
    if (__builtin_expect(__atomic_load_n(&s_native_window, __ATOMIC_ACQUIRE) == NULL && s_backend == GRAPHICS_BACKEND_MALVYR_9, 0)) {
        /* App minimized / Android Surface destroyed: pause main loop cleanly at ~0% CPU/GPU/heat
         * until Surface returns on resume or shutdown is requested (0.00ms cost during gameplay). */
        struct timespec bg_ts = { 0, 25000000L };
        while (__atomic_load_n(&s_native_window, __ATOMIC_ACQUIRE) == NULL && !skyrecom_sync_is_shutting_down()) {
            nanosleep(&bg_ts, NULL);
        }
    }
#endif
    if (SUCCEEDED(hr)) {
        uint64_t t_exit = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
        d3d9_pace_frame_absolute();
        s_diag.present_calls++;
        if (__builtin_expect((s_diag.present_calls % 120u) == 0u, 0)) {
            skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_MAIN);
        }
        if (__builtin_expect(s_aut.active || ((s_diag.present_calls % 30u) == 0u), 0)) {
            uint64_t t_lim = d3d9_monotonic_ns();
            autopsy_on_present(dev, t_enter, t_exit, t_lim);
        }
        if (__builtin_expect(d3d9_trace_enabled() && (s_diag.present_calls % 600u) == 0u && s_sc.calls_total > 0u, 0)) {
            D3D9_TRACE_LOG("[SKYRECOM:D3D9_CACHE] present=#%llu calls=%llu hits=%llu (%.1f%%) rs=%llu ss=%llu tex=%llu vsc=%llu psc=%llu other=%llu\n",
                           (unsigned long long)s_diag.present_calls,
                           (unsigned long long)s_sc.calls_total,
                           (unsigned long long)s_sc.hits_total,
                           100.0 * (double)s_sc.hits_total / (double)s_sc.calls_total,
                           (unsigned long long)s_sc.hits_rs, (unsigned long long)s_sc.hits_ss,
                           (unsigned long long)s_sc.hits_tex, (unsigned long long)s_sc.hits_vsc,
                           (unsigned long long)s_sc.hits_psc, (unsigned long long)s_sc.hits_other);
        }
    }
    if (d3d9_trace_enabled() && (FAILED(hr) || s_diag.present_calls <= 3u)) {
        D3D9_TRACE_LOG("[D3D9_TRACE] Present(#%llu) -> 0x%08X\n",
                       (unsigned long long)s_diag.present_calls, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void dev_GetBackBuffer(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }
    IDirect3DSurface9* s = NULL;
    HRESULT hr = dev->lpVtbl->GetBackBuffer(dev, d3d9_arg32(1), d3d9_arg32(2), (D3DBACKBUFFER_TYPE)d3d9_arg32(3), &s);
    hr = wrap_out_hr(hr, d3d9_arg32(4), SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void dev_GetRasterStatus(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DRASTER_STATUS* rs = (D3DRASTER_STATUS*)g_rw(d3d9_arg32(2), sizeof(D3DRASTER_STATUS));
    HRESULT hr = (dev && rs) ? dev->lpVtbl->GetRasterStatus(dev, d3d9_arg32(1), rs) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_SetDialogBoxMode(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->SetDialogBoxMode(dev, (WINBOOL)d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetGammaRamp(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DGAMMARAMP* r = (const D3DGAMMARAMP*)g_ro(d3d9_arg32(3), sizeof(D3DGAMMARAMP));
    if (dev && r) dev->lpVtbl->SetGammaRamp(dev, d3d9_arg32(1), d3d9_arg32(2), r);
    d3d9_ret_void_stdcall(4);
}

static void dev_GetGammaRamp(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DGAMMARAMP* r = (D3DGAMMARAMP*)g_rw(d3d9_arg32(2), sizeof(D3DGAMMARAMP));
    if (dev && r) dev->lpVtbl->GetGammaRamp(dev, d3d9_arg32(1), r);
    d3d9_ret_void_stdcall(3);
}

static void dev_CreateTexture(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 9); return; }
    UINT tw = d3d9_arg32(1), th = d3d9_arg32(2), tlv = d3d9_arg32(3), tusage = d3d9_arg32(4);
    D3DFORMAT tfmt = (D3DFORMAT)d3d9_arg32(5);
    D3DPOOL tpool = (D3DPOOL)d3d9_arg32(6);
    uint32_t out_va = d3d9_arg32(7);
    IDirect3DTexture9* tex = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateTexture(dev, tw, th, tlv, tusage, tfmt, tpool, &tex, d3d9_arg32(8) ? &sh : NULL);
    hr = wrap_out_hr(hr, out_va, SKYRECOM_D3D9_IFACE_TEXTURE9, tex);
    if (__builtin_expect(FAILED(hr), 0) && d3d9_tex_err_should_log()) {
        fprintf(stderr, "[SKYRECOM:D3D9:ERR] CreateTexture(%ux%u mips=%u usage=0x%X fmt=0x%X pool=%u) -> hr=0x%08X (wrappers=%u)\n",
                tw, th, tlv, tusage, (unsigned)tfmt, (unsigned)tpool, (unsigned)hr, s_diag.active_wrappers);
    }
    if (SUCCEEDED(hr) && out_va) {
        const uint32_t* pg = (const uint32_t*)g_ro(out_va, 4u);
        d3d9_wrapper_t* w = pg ? unwrap_guest(*pg) : NULL;
        if (w) w->usage = tusage;
    }
    d3d9_ret_stdcall((uint32_t)hr, 9);
}

static void dev_CreateVolumeTexture(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 10); return; }
    IDirect3DVolumeTexture9* vt = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateVolumeTexture(
        dev, d3d9_arg32(1), d3d9_arg32(2), d3d9_arg32(3), d3d9_arg32(4),
        d3d9_arg32(5), (D3DFORMAT)d3d9_arg32(6), (D3DPOOL)d3d9_arg32(7), &vt, d3d9_arg32(9) ? &sh : NULL);
    hr = wrap_out_hr(hr, d3d9_arg32(8), SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9, vt);
    d3d9_ret_stdcall((uint32_t)hr, 10);
}

static void dev_CreateCubeTexture(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 8); return; }
    UINT cusage = d3d9_arg32(3);
    uint32_t out_va = d3d9_arg32(6);
    IDirect3DCubeTexture9* ct = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateCubeTexture(
        dev, d3d9_arg32(1), d3d9_arg32(2), cusage, (D3DFORMAT)d3d9_arg32(4),
        (D3DPOOL)d3d9_arg32(5), &ct, d3d9_arg32(7) ? &sh : NULL);
    hr = wrap_out_hr(hr, out_va, SKYRECOM_D3D9_IFACE_CUBETEXTURE9, ct);
    if (SUCCEEDED(hr) && out_va) {
        const uint32_t* pg = (const uint32_t*)g_ro(out_va, 4u);
        d3d9_wrapper_t* w = pg ? unwrap_guest(*pg) : NULL;
        if (w) w->usage = cusage;
    }
    d3d9_ret_stdcall((uint32_t)hr, 8);
}

static void dev_CreateVertexBuffer(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 7); return; }
    UINT vlen   = d3d9_arg32(1);
    UINT vusage = d3d9_arg32(2);
    uint32_t out_va = d3d9_arg32(5);
    IDirect3DVertexBuffer9* vb = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateVertexBuffer(
        dev, vlen, vusage, d3d9_arg32(3), (D3DPOOL)d3d9_arg32(4), &vb, d3d9_arg32(6) ? &sh : NULL);
    hr = wrap_out_hr(hr, out_va, SKYRECOM_D3D9_IFACE_VERTEXBUFFER9, vb);
    if (SUCCEEDED(hr) && out_va) {
        const uint32_t* pg = (const uint32_t*)g_ro(out_va, 4u);
        d3d9_wrapper_t* w = pg ? unwrap_guest(*pg) : NULL;
        if (w) { w->usage = vusage; w->buf_size = vlen; }
    }
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void dev_CreateIndexBuffer(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 7); return; }
    UINT ilen   = d3d9_arg32(1);
    UINT iusage = d3d9_arg32(2);
    uint32_t out_va = d3d9_arg32(5);
    IDirect3DIndexBuffer9* ib = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateIndexBuffer(
        dev, ilen, iusage, (D3DFORMAT)d3d9_arg32(3), (D3DPOOL)d3d9_arg32(4), &ib, d3d9_arg32(6) ? &sh : NULL);
    hr = wrap_out_hr(hr, out_va, SKYRECOM_D3D9_IFACE_INDEXBUFFER9, ib);
    if (SUCCEEDED(hr) && out_va) {
        const uint32_t* pg = (const uint32_t*)g_ro(out_va, 4u);
        d3d9_wrapper_t* w = pg ? unwrap_guest(*pg) : NULL;
        if (w) { w->usage = iusage; w->buf_size = ilen; w->fmt = d3d9_arg32(3); }
    }
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void dev_CreateRenderTarget(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 9); return; }
    IDirect3DSurface9* s = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateRenderTarget(
        dev, d3d9_arg32(1), d3d9_arg32(2), (D3DFORMAT)d3d9_arg32(3), (D3DMULTISAMPLE_TYPE)d3d9_arg32(4),
        d3d9_arg32(5), (WINBOOL)d3d9_arg32(6), &s, d3d9_arg32(8) ? &sh : NULL);
    hr = wrap_out_hr(hr, d3d9_arg32(7), SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 9);
}

static void dev_CreateDepthStencilSurface(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 9); return; }
    IDirect3DSurface9* s = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateDepthStencilSurface(
        dev, d3d9_arg32(1), d3d9_arg32(2), (D3DFORMAT)d3d9_arg32(3), (D3DMULTISAMPLE_TYPE)d3d9_arg32(4),
        d3d9_arg32(5), (WINBOOL)d3d9_arg32(6), &s, d3d9_arg32(8) ? &sh : NULL);
    hr = wrap_out_hr(hr, d3d9_arg32(7), SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 9);
}

static void dev_UpdateSurface(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* src = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    const RECT* sr = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(3));
    const POINT* dp = (const POINT*)g_ro(d3d9_arg32(4), sizeof(POINT));
    HRESULT hr = dev ? dev->lpVtbl->UpdateSurface(dev, src, sr, dst, dp) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void dev_UpdateTexture(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DBaseTexture9* src = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(1));
    IDirect3DBaseTexture9* dst = (IDirect3DBaseTexture9*)unwrap_native(d3d9_arg32(2));
    HRESULT hr = dev ? dev->lpVtbl->UpdateTexture(dev, src, dst) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetRenderTargetData(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* src = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(2));
    HRESULT hr = dev ? dev->lpVtbl->GetRenderTargetData(dev, src, dst) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetFrontBufferData(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(2));
    HRESULT hr = dev ? dev->lpVtbl->GetFrontBufferData(dev, d3d9_arg32(1), dst) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_StretchRect(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* src = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    const RECT* sr = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(3));
    const RECT* dr = (const RECT*)g_ro(d3d9_arg32(4), sizeof(RECT));
    HRESULT hr = dev ? dev->lpVtbl->StretchRect(dev, src, sr, dst, dr, (D3DTEXTUREFILTERTYPE)d3d9_arg32(5)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 6);
}

static void dev_ColorFill(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DSurface9* s = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    const RECT* r = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    HRESULT hr = dev ? dev->lpVtbl->ColorFill(dev, s, r, (D3DCOLOR)d3d9_arg32(3)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_CreateOffscreenPlainSurface(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 7); return; }
    IDirect3DSurface9* s = NULL;
    HANDLE sh = NULL;
    HRESULT hr = dev->lpVtbl->CreateOffscreenPlainSurface(
        dev, d3d9_arg32(1), d3d9_arg32(2), (D3DFORMAT)d3d9_arg32(3), (D3DPOOL)d3d9_arg32(4), &s, d3d9_arg32(6) ? &sh : NULL);
    hr = wrap_out_hr(hr, d3d9_arg32(5), SKYRECOM_D3D9_IFACE_SURFACE9, s);
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void dev_SetRenderTarget(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    uint32_t rt_idx = d3d9_arg32(1);
    uint32_t rt_va = d3d9_arg32(2);
    d3d9_wrapper_t* w_rt = rt_va ? unwrap_guest(rt_va) : NULL;
    IDirect3DSurface9* rt = w_rt ? (IDirect3DSurface9*)w_rt->native_obj : NULL;
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    HRESULT hr = dev ? dev->lpVtbl->SetRenderTarget(dev, rt_idx, rt) : (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(SUCCEEDED(hr) && rt_idx == 0u && s_m9_native && s_m9_native->begin_pass_hint, 1)) {
        if (!rt) {
            s_m9_native->begin_pass_hint(dev, MALVYR_PASS_SHADOW_MAP, 0u);
        } else {
            uint32_t fmt = 0u;
            if (__builtin_expect(w_rt->rt_fmt_valid != 0u, 1)) {
                fmt = w_rt->cached_rt_fmt;
            } else {
                D3DSURFACE_DESC d;
                if (SUCCEEDED(rt->lpVtbl->GetDesc(rt, &d))) {
                    fmt = (uint32_t)d.Format;
                    w_rt->cached_rt_fmt = fmt;
                    w_rt->rt_fmt_valid = 1u;
                }
            }
            if (fmt == 0x4C4C554Eu /* NULL */) {
                s_m9_native->begin_pass_hint(dev, MALVYR_PASS_SHADOW_MAP, 0u);
            } else if (fmt == (uint32_t)D3DFMT_A16B16G16R16F) {
                s_m9_native->begin_pass_hint(dev, MALVYR_PASS_MAIN_OPAQUE, 0u);
            } else if (fmt == (uint32_t)D3DFMT_A8R8G8B8 || fmt == (uint32_t)D3DFMT_X8R8G8B8) {
                s_m9_native->begin_pass_hint(dev, MALVYR_PASS_POSTFX, 0u);
            }
        }
    }
    if (__builtin_expect(s_aut.active && SUCCEEDED(hr), 0)) {
        uint64_t t1 = d3d9_monotonic_ns();
        autopsy_mark_first_d3d9(t0);
        if (rt_idx == 0u) {
            if (rt) {
                D3DSURFACE_DESC d;
                if (SUCCEEDED(rt->lpVtbl->GetDesc(rt, &d))) {
                    s_aut.cur_rt0_w = d.Width; s_aut.cur_rt0_h = d.Height; s_aut.cur_rt0_fmt = (uint32_t)d.Format;
                }
            } else {
                s_aut.cur_rt0_w = 0; s_aut.cur_rt0_h = 0; s_aut.cur_rt0_fmt = 0x4C4C554Eu;
            }
            if ((void*)rt != s_aut.cur_rt0_ptr) {
                s_aut.cur_rt0_ptr = (void*)rt;
                autopsy_open_pass(t1);
            }
        }
        autopsy_record_api(AUT_API_SETRT, 0, 0, t1 - t0);
    }
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetRenderTarget(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DSurface9* rt = NULL;
    HRESULT hr = dev->lpVtbl->GetRenderTarget(dev, d3d9_arg32(1), &rt);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_SURFACE9, rt);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_SetDepthStencilSurface(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    IDirect3DSurface9* ds = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(1));
    HRESULT hr = dev ? dev->lpVtbl->SetDepthStencilSurface(dev, ds) : (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(s_aut.active && SUCCEEDED(hr), 0)) {
        if (ds) {
            D3DSURFACE_DESC d;
            if (SUCCEEDED(ds->lpVtbl->GetDesc(ds, &d))) {
                s_aut.cur_ds_w = d.Width; s_aut.cur_ds_h = d.Height; s_aut.cur_ds_fmt = (uint32_t)d.Format;
            }
        } else {
            s_aut.cur_ds_w = 0; s_aut.cur_ds_h = 0; s_aut.cur_ds_fmt = 0;
        }
        autopsy_frame_t* f = &s_aut.frames[s_aut.frame_idx];
        if (f->pass_count > 0u && f->passes[f->pass_count - 1u].draws_total == 0u) {
            f->passes[f->pass_count - 1u].ds_w = s_aut.cur_ds_w;
            f->passes[f->pass_count - 1u].ds_h = s_aut.cur_ds_h;
            f->passes[f->pass_count - 1u].ds_fmt = s_aut.cur_ds_fmt;
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetDepthStencilSurface(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    IDirect3DSurface9* ds = NULL;
    HRESULT hr = dev->lpVtbl->GetDepthStencilSurface(dev, &ds);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_SURFACE9, ds);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_BeginScene(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->BeginScene(dev) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) s_in_scene = 1;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void dev_EndScene(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    HRESULT hr = dev ? dev->lpVtbl->EndScene(dev) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) s_in_scene = 0;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void dev_Clear(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    DWORD count = d3d9_arg32(1);
    const D3DRECT* rects = d3d9_arg32(2) ? (const D3DRECT*)g_ro(d3d9_arg32(2), (size_t)(count ? count : 1u) * sizeof(D3DRECT)) : NULL;
    DWORD flags = d3d9_arg32(3);
    D3DCOLOR color = (D3DCOLOR)d3d9_arg32(4);
    float z = d3d9_arg_f32(5);
    DWORD stencil = d3d9_arg32(6);
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    HRESULT hr = dev ? dev->lpVtbl->Clear(dev, count, rects, flags, color, z, stencil)
                     : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) {
        s_diag.clear_calls++;
        if (__builtin_expect(s_aut.active, 0)) {
            uint64_t t1 = d3d9_monotonic_ns();
            autopsy_mark_first_d3d9(t0);
            autopsy_pass_t* p = autopsy_current_pass(t1);
            p->clears++;
            p->clear_flags |= (uint32_t)flags;
            autopsy_record_api(AUT_API_CLEAR, 0, 0, t1 - t0);
        }
    }
    if (d3d9_trace_enabled() && (FAILED(hr) || s_diag.clear_calls <= 2u)) {
        D3D9_TRACE_LOG("[D3D9_TRACE] Clear(#%llu) -> 0x%08X\n",
                       (unsigned long long)s_diag.clear_calls, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void dev_SetTransform(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    uint32_t st = d3d9_arg32(1);
    const D3DMATRIX* m = (const D3DMATRIX*)g_ro(d3d9_arg32(2), sizeof(D3DMATRIX));
    HRESULT hr = (dev && m) ? dev->lpVtbl->SetTransform(dev, (D3DTRANSFORMSTATETYPE)st, m) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr) && (st == 256u || st == 2u || st == 3u)) {
        /* Force subsequent SetFVF to re-mark MALVYR-9 DirtyShaders so FFP World*View*Proj uploads fresh constants. */
        s_sc.fvf_valid = 0u;
    }
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetTransform(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DMATRIX* m = (D3DMATRIX*)g_rw(d3d9_arg32(2), sizeof(D3DMATRIX));
    HRESULT hr = (dev && m) ? dev->lpVtbl->GetTransform(dev, (D3DTRANSFORMSTATETYPE)d3d9_arg32(1), m) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_MultiplyTransform(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DMATRIX* m = (const D3DMATRIX*)g_ro(d3d9_arg32(2), sizeof(D3DMATRIX));
    HRESULT hr = (dev && m) ? dev->lpVtbl->MultiplyTransform(dev, (D3DTRANSFORMSTATETYPE)d3d9_arg32(1), m) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_SetViewport(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    const D3DVIEWPORT9* vp = (const D3DVIEWPORT9*)g_ro(d3d9_arg32(1), sizeof(D3DVIEWPORT9));
    if (!dev || !vp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    HRESULT hr = dev->lpVtbl->SetViewport(dev, vp);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetViewport(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DVIEWPORT9* vp = (D3DVIEWPORT9*)g_rw(d3d9_arg32(1), sizeof(D3DVIEWPORT9));
    HRESULT hr = (dev && vp) ? dev->lpVtbl->GetViewport(dev, vp) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetMaterial(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DMATERIAL9* m = (const D3DMATERIAL9*)g_ro(d3d9_arg32(1), sizeof(D3DMATERIAL9));
    HRESULT hr = (dev && m) ? dev->lpVtbl->SetMaterial(dev, m) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetMaterial(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DMATERIAL9* m = (D3DMATERIAL9*)g_rw(d3d9_arg32(1), sizeof(D3DMATERIAL9));
    HRESULT hr = (dev && m) ? dev->lpVtbl->GetMaterial(dev, m) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetLight(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DLIGHT9* l = (const D3DLIGHT9*)g_ro(d3d9_arg32(2), sizeof(D3DLIGHT9));
    HRESULT hr = (dev && l) ? dev->lpVtbl->SetLight(dev, d3d9_arg32(1), l) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetLight(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DLIGHT9* l = (D3DLIGHT9*)g_rw(d3d9_arg32(2), sizeof(D3DLIGHT9));
    HRESULT hr = (dev && l) ? dev->lpVtbl->GetLight(dev, d3d9_arg32(1), l) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_LightEnable(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->LightEnable(dev, d3d9_arg32(1), (WINBOOL)d3d9_arg32(2)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetLightEnable(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    WINBOOL* pe = (WINBOOL*)g_rw(d3d9_arg32(2), 4u);
    HRESULT hr = (dev && pe) ? dev->lpVtbl->GetLightEnable(dev, d3d9_arg32(1), pe) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_SetClipPlane(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const float* p = (const float*)g_ro(d3d9_arg32(2), 16u);
    HRESULT hr = (dev && p) ? dev->lpVtbl->SetClipPlane(dev, d3d9_arg32(1), p) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetClipPlane(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    float* p = (float*)g_rw(d3d9_arg32(2), 16u);
    HRESULT hr = (dev && p) ? dev->lpVtbl->GetClipPlane(dev, d3d9_arg32(1), p) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetRenderState(uint32_t dev_va, uint32_t state, uint32_t val) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    /* Wave 1: Direct dev_va L1 hit path (80.2% of SetRenderState calls) */
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va && state < D3D9_CACHE_MAX_RS, 1)) {
        s_sc.calls_total++;
        if (s_sc.rs_valid[state] && s_sc.rs_val[state] == val) {
            s_sc.hits_total++;
            s_sc.hits_rs++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETRS, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = s_m9_native
            ? (HRESULT)s_m9_native->set_render_state(s_sc.dev, state, val)
            : s_sc.dev->lpVtbl->SetRenderState(s_sc.dev, (D3DRENDERSTATETYPE)state, val);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.rs_valid[state] = 1u;
            s_sc.rs_val[state] = val;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETRS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(d3d9_sc_can_use(dev) && state < D3D9_CACHE_MAX_RS, 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.rs_valid[state] && s_sc.rs_val[state] == val) {
            s_sc.hits_total++;
            s_sc.hits_rs++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETRS, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = dev->lpVtbl->SetRenderState(dev, (D3DRENDERSTATETYPE)state, val);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.rs_valid[state] = 1u;
            s_sc.rs_val[state] = val;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETRS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetRenderState(dev, (D3DRENDERSTATETYPE)state, val);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETRS, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetRenderState(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 3); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetRenderState(a[0], a[1], a[2]), 3);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetRenderState(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetRenderState(a[0], a[1], a[2]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 16u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetRenderState(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    DWORD* pv = (DWORD*)g_rw(d3d9_arg32(2), 4u);
    HRESULT hr = (dev && pv) ? dev->lpVtbl->GetRenderState(dev, (D3DRENDERSTATETYPE)d3d9_arg32(1), pv)
                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_CreateStateBlock(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DStateBlock9* sb = NULL;
    HRESULT hr = dev->lpVtbl->CreateStateBlock(dev, (D3DSTATEBLOCKTYPE)d3d9_arg32(1), &sb);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_STATEBLOCK9, sb);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_BeginStateBlock(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    if (dev) {
        d3d9_sc_flush_dirty_consts(dev);
        if (s_m9_native && s_m9_native->api_version >= 4u && s_m9_native->bind_const_banks) {
            s_m9_native->bind_const_banks(dev, NULL, NULL);
        }
    }
    HRESULT hr = dev ? dev->lpVtbl->BeginStateBlock(dev) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) s_sc.in_state_block = 1;
    d3d9_ret_stdcall((uint32_t)hr, 1);
}

static void dev_EndStateBlock(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    IDirect3DStateBlock9* sb = NULL;
    HRESULT hr = dev->lpVtbl->EndStateBlock(dev, &sb);
    s_sc.in_state_block = 0;
    d3d9_sc_reset(dev);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_STATEBLOCK9, sb);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetClipStatus(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DCLIPSTATUS9* cs = (const D3DCLIPSTATUS9*)g_ro(d3d9_arg32(1), sizeof(D3DCLIPSTATUS9));
    HRESULT hr = (dev && cs) ? dev->lpVtbl->SetClipStatus(dev, cs) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetClipStatus(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    D3DCLIPSTATUS9* cs = (D3DCLIPSTATUS9*)g_rw(d3d9_arg32(1), sizeof(D3DCLIPSTATUS9));
    HRESULT hr = (dev && cs) ? dev->lpVtbl->GetClipStatus(dev, cs) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetTexture(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DBaseTexture9* t = NULL;
    HRESULT hr = dev->lpVtbl->GetTexture(dev, d3d9_arg32(1), &t);
    skyrecom_d3d9_iface_t kind = SKYRECOM_D3D9_IFACE_TEXTURE9;
    if (t) {
        D3DRESOURCETYPE rt = t->lpVtbl->GetType(t);
        if (rt == D3DRTYPE_CUBETEXTURE) kind = SKYRECOM_D3D9_IFACE_CUBETEXTURE9;
        else if (rt == D3DRTYPE_VOLUMETEXTURE) kind = SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9;
    }
    hr = wrap_out_hr(hr, d3d9_arg32(2), kind, t);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetTexture(uint32_t dev_va, uint32_t stage, uint32_t tex_va) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    int slot = d3d9_sc_sampler_slot(stage);
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va && slot >= 0, 1)) {
        s_sc.calls_total++;
        if (s_sc.tex_valid[slot] && s_sc.tex_va[slot] == tex_va) {
            s_sc.hits_total++;
            s_sc.hits_tex++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        d3d9_wrapper_t* wt = tex_va ? unwrap_guest(tex_va) : NULL;
        IDirect3DBaseTexture9* t = wt ? (IDirect3DBaseTexture9*)wt->native_obj : NULL;
        if (s_sc.tex_valid[slot] && s_sc.tex_val[slot] == (void*)t) {
            s_sc.tex_va[slot] = tex_va;
            s_sc.hits_total++;
            s_sc.hits_tex++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr;
        if (__builtin_expect(s_m9_native && s_m9_native->api_version >= 4u && s_m9_native->set_texture_fast, 1)) {
            uint32_t tkind = 0u;
            if (wt) {
                if (wt->iface == SKYRECOM_D3D9_IFACE_CUBETEXTURE9) tkind = 1u;
                else if (wt->iface == SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9) tkind = 2u;
            }
            hr = (HRESULT)s_m9_native->set_texture_fast(s_sc.dev, stage, t, tkind);
        } else {
            hr = s_m9_native
                ? (HRESULT)s_m9_native->set_texture(s_sc.dev, stage, t)
                : s_sc.dev->lpVtbl->SetTexture(s_sc.dev, stage, t);
        }
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.tex_valid[slot] = 1u;
            s_sc.tex_val[slot] = (void*)t;
            s_sc.tex_va[slot] = tex_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DBaseTexture9* t = (IDirect3DBaseTexture9*)unwrap_native(tex_va);
    if (__builtin_expect(d3d9_sc_can_use(dev) && slot >= 0, 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.tex_valid[slot] && s_sc.tex_val[slot] == (void*)t) {
            s_sc.tex_va[slot] = tex_va;
            s_sc.hits_total++;
            s_sc.hits_tex++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = dev->lpVtbl->SetTexture(dev, stage, t);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.tex_valid[slot] = 1u;
            s_sc.tex_val[slot] = (void*)t;
            s_sc.tex_va[slot] = tex_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetTexture(dev, stage, t);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETTEX, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetTexture(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 3); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetTexture(a[0], a[1], a[2]), 3);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetTexture(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetTexture(a[0], a[1], a[2]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 16u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetTextureStageState(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    DWORD* pv = (DWORD*)g_rw(d3d9_arg32(3), 4u);
    HRESULT hr = (dev && pv) ? dev->lpVtbl->GetTextureStageState(dev, d3d9_arg32(1), (D3DTEXTURESTAGESTATETYPE)d3d9_arg32(2), pv)
                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetTextureStageState(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    IDirect3DDevice9* dev = a ? (IDirect3DDevice9*)unwrap_native(a[0]) : NULL;
    if (__builtin_expect(!dev, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 4); return; }
    uint32_t stage = a[1], type = a[2], val = a[3];
    if (__builtin_expect(d3d9_sc_can_use(dev) && stage < D3D9_CACHE_MAX_TSS_STG && type < D3D9_CACHE_MAX_TSS_TYP, 1)) {
        s_sc.calls_total++;
        if (s_sc.tss_valid[stage][type] && s_sc.tss_val[stage][type] == val) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3D_OK, 4);
            return;
        }
        HRESULT hr = dev->lpVtbl->SetTextureStageState(dev, stage, (D3DTEXTURESTAGESTATETYPE)type, val);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.tss_valid[stage][type] = 1u;
            s_sc.tss_val[stage][type] = val;
        }
        d3d9_ret_stdcall_ctx(ctx, (uint32_t)hr, 4);
        return;
    }
    HRESULT hr = dev->lpVtbl->SetTextureStageState(dev, stage, (D3DTEXTURESTAGESTATETYPE)type, val);
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)hr, 4);
}

static void dev_GetSamplerState(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    DWORD* pv = (DWORD*)g_rw(d3d9_arg32(3), 4u);
    HRESULT hr = (dev && pv) ? dev->lpVtbl->GetSamplerState(dev, d3d9_arg32(1), (D3DSAMPLERSTATETYPE)d3d9_arg32(2), pv)
                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static inline HRESULT d3d9_core_SetSamplerState(uint32_t dev_va, uint32_t sampler, uint32_t type, uint32_t val) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    /* Wave 1: Direct dev_va L1 hit path (93.2% of 8,293 SetSamplerState calls/frame!) */
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va &&
                         sampler < 16u && type < D3D9_CACHE_MAX_SSTATES, 1)) {
        s_sc.calls_total++;
        if (__builtin_expect(s_sc.ss_valid[sampler][type] && s_sc.ss_val[sampler][type] == val, 1)) {
            s_sc.hits_total++;
            s_sc.hits_ss++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETSS, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = s_m9_native
            ? (HRESULT)s_m9_native->set_sampler_state(s_sc.dev, sampler, type, val)
            : s_sc.dev->lpVtbl->SetSamplerState(s_sc.dev, sampler, (D3DSAMPLERSTATETYPE)type, val);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ss_valid[sampler][type] = 1u;
            s_sc.ss_val[sampler][type] = val;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETSS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    int slot = d3d9_sc_sampler_slot(sampler);
    if (__builtin_expect(d3d9_sc_can_use(dev) && slot >= 0 && type < D3D9_CACHE_MAX_SSTATES, 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.ss_valid[slot][type] && s_sc.ss_val[slot][type] == val) {
            s_sc.hits_total++;
            s_sc.hits_ss++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETSS, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = dev->lpVtbl->SetSamplerState(dev, sampler, (D3DSAMPLERSTATETYPE)type, val);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ss_valid[slot][type] = 1u;
            s_sc.ss_val[slot][type] = val;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETSS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetSamplerState(dev, sampler, (D3DSAMPLERSTATETYPE)type, val);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETSS, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetSamplerState(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 4); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetSamplerState(a[0], a[1], a[2], a[3]), 4);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetSamplerState(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetSamplerState(a[0], a[1], a[2], a[3]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 20u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_ValidateDevice(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    DWORD* np = (DWORD*)g_rw(d3d9_arg32(1), 4u);
    HRESULT hr = dev ? dev->lpVtbl->ValidateDevice(dev, np) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetPaletteEntries(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const PALETTEENTRY* pe = (const PALETTEENTRY*)g_ro(d3d9_arg32(2), 256u * sizeof(PALETTEENTRY));
    HRESULT hr = (dev && pe) ? dev->lpVtbl->SetPaletteEntries(dev, d3d9_arg32(1), pe) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetPaletteEntries(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    PALETTEENTRY* pe = (PALETTEENTRY*)g_rw(d3d9_arg32(2), 256u * sizeof(PALETTEENTRY));
    HRESULT hr = (dev && pe) ? dev->lpVtbl->GetPaletteEntries(dev, d3d9_arg32(1), pe) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_SetCurrentTexturePalette(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->SetCurrentTexturePalette(dev, d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetCurrentTexturePalette(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT* pn = (UINT*)g_rw(d3d9_arg32(1), 4u);
    HRESULT hr = (dev && pn) ? dev->lpVtbl->GetCurrentTexturePalette(dev, pn) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetScissorRect(void) {
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(d3d9_arg32(0));
    const RECT* r = (const RECT*)g_ro(d3d9_arg32(1), sizeof(RECT));
    if (!dev || !r) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    HRESULT hr = dev->lpVtbl->SetScissorRect(dev, r);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetScissorRect(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    RECT* r = (RECT*)g_rw(d3d9_arg32(1), sizeof(RECT));
    HRESULT hr = (dev && r) ? dev->lpVtbl->GetScissorRect(dev, r) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetSoftwareVertexProcessing(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->SetSoftwareVertexProcessing(dev, (WINBOOL)d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetSoftwareVertexProcessing(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    WINBOOL r = dev ? dev->lpVtbl->GetSoftwareVertexProcessing(dev) : 0;
    d3d9_ret_stdcall((uint32_t)r, 1);
}

static void dev_SetNPatchMode(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->SetNPatchMode(dev, d3d9_arg_f32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_GetNPatchMode(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    float val = dev ? dev->lpVtbl->GetNPatchMode(dev) : 0.0f;
    skyrecom_fp_push_ctx(skyrecom_cpu_ctx(), (double)val);
    d3d9_ret_void_stdcall(1);
}

static void dev_DrawPrimitive(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    IDirect3DDevice9* dev = NULL;
    if (__builtin_expect(a != NULL, 1)) {
        dev = (__builtin_expect(s_sc.dev != NULL && s_sc.dev_va == a[0], 1))
            ? s_sc.dev : d3d9_unwrap_dev_fast(a[0]);
    }
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(dev != NULL, 1)) {
        if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 5u && s_m9_native->draw_prim_packet != NULL, 1)) {
            malvyr_draw_packet_t pkt;
            pkt.dirty_mask = (s_sc.dev == dev) ? s_sc.m9_pkt_dirty : 0u;
            if (pkt.dirty_mask) {
                s_sc.m9_pkt_dirty  = 0u;
                pkt.stream0_offset = s_sc.stream_off[0];
                pkt.stream0_stride = s_sc.stream_stride[0];
                pkt.stream0_vb     = s_sc.stream_vb[0];
                pkt.indices_ib     = s_sc.ib_val;
                pkt.vertex_decl    = s_sc.vd_val;
                pkt.vertex_shader  = s_sc.vs_val;
                pkt.pixel_shader   = s_sc.ps_val;
            }
            pkt.vs_start = 0u; pkt.vs_count = 0u; pkt.vs_data = NULL;
            pkt.ps_start = 0u; pkt.ps_count = 0u; pkt.ps_data = NULL;
            if (s_sc.dev == dev) {
                if (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi) {
                    pkt.vs_start = s_sc.vsc_dirty_lo;
                    pkt.vs_count = (uint32_t)(s_sc.vsc_dirty_hi - s_sc.vsc_dirty_lo) + 1u;
                    pkt.vs_data  = (const float*)s_sc.vsc_bits[pkt.vs_start];
                    s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
                    s_sc.vsc_dirty_hi = 0u;
                }
                if (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi) {
                    pkt.ps_start = s_sc.psc_dirty_lo;
                    pkt.ps_count = (uint32_t)(s_sc.psc_dirty_hi - s_sc.psc_dirty_lo) + 1u;
                    pkt.ps_data  = (const float*)s_sc.psc_bits[pkt.ps_start];
                    s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
                    s_sc.psc_dirty_hi = 0u;
                }
            }
            pkt.ptype      = a[1];
            pkt.start_idx  = a[2];
            pkt.prim_count = a[3];
            hr = (HRESULT)s_m9_native->draw_prim_packet(dev, &pkt);
        } else if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u && s_m9_native->draw_prim_batched != NULL, 1)) {
            uint32_t vs_s = 0u, vs_c = 0u, ps_s = 0u, ps_c = 0u;
            const float* vs_p = NULL;
            const float* ps_p = NULL;
            if (s_sc.dev == dev) {
                if (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi) {
                    vs_s = s_sc.vsc_dirty_lo;
                    vs_c = (uint32_t)(s_sc.vsc_dirty_hi - s_sc.vsc_dirty_lo) + 1u;
                    vs_p = (const float*)s_sc.vsc_bits[vs_s];
                    s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
                    s_sc.vsc_dirty_hi = 0u;
                }
                if (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi) {
                    ps_s = s_sc.psc_dirty_lo;
                    ps_c = (uint32_t)(s_sc.psc_dirty_hi - s_sc.psc_dirty_lo) + 1u;
                    ps_p = (const float*)s_sc.psc_bits[ps_s];
                    s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
                    s_sc.psc_dirty_hi = 0u;
                }
            }
            hr = (HRESULT)s_m9_native->draw_prim_batched(dev, vs_s, vs_c, vs_p, ps_s, ps_c, ps_p, a[1], a[2], a[3]);
        } else {
            d3d9_sc_flush_dirty_consts(dev);
            hr = s_m9_native
                ? (HRESULT)s_m9_native->draw_primitive(dev, a[1], a[2], a[3])
                : dev->lpVtbl->DrawPrimitive(dev, (D3DPRIMITIVETYPE)a[1], a[2], a[3]);
        }
    }
    if (__builtin_expect(SUCCEEDED(hr), 1)) {
        if (__builtin_expect(s_aut.active, 0)) {
            uint64_t t1 = d3d9_monotonic_ns();
            uint32_t pc = a ? a[3] : 0u;
            autopsy_record_draw(pc, pc * 3u, t1, t1 - t0, 0);
        }
        if (__builtin_expect(++s_diag.draw_calls <= 3u && d3d9_trace_enabled(), 0)) {
            D3D9_TRACE_LOG("[D3D9_TRACE] DrawPrimitive(#%llu prim=%u) -> 0x%08X\n",
                           (unsigned long long)s_diag.draw_calls, a ? a[1] : 0u, (unsigned)hr);
        }
    } else if (__builtin_expect(d3d9_trace_enabled(), 0)) {
        D3D9_TRACE_LOG("[D3D9_TRACE] DrawPrimitive(#%llu prim=%u) -> 0x%08X\n",
                       (unsigned long long)s_diag.draw_calls, a ? a[1] : 0u, (unsigned)hr);
    }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)hr, 4);
}

static inline HRESULT d3d9_core_DrawIndexedPrimitive(const uint32_t* a) {
    IDirect3DDevice9* dev = NULL;
    if (__builtin_expect(a != NULL, 1)) {
        dev = (__builtin_expect(s_sc.dev != NULL && s_sc.dev_va == a[0], 1))
            ? s_sc.dev : d3d9_unwrap_dev_fast(a[0]);
    }
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(dev != NULL, 1)) {
        if (__builtin_expect(s_sc.dev == dev &&
                             ((s_sc.vs_valid && s_sc.vs_val == NULL) ||
                              (s_sc.ps_valid && s_sc.ps_val == NULL)), 0)) {
            d3d9_sc_flush_pending_binds(dev);
            int temp_scene = 0;
            if (!s_in_scene) {
                if (SUCCEEDED(dev->lpVtbl->BeginScene(dev))) temp_scene = 1;
            }
            hr = dev->lpVtbl->DrawIndexedPrimitive(dev, (D3DPRIMITIVETYPE)a[1],
                                                   (INT)a[2], a[3], a[4], a[5], a[6]);
            if (temp_scene) {
                dev->lpVtbl->EndScene(dev);
            }
            if (SUCCEEDED(hr) && s_sc.vs_valid && s_sc.vs_val == NULL && s_sc.ps_valid && s_sc.ps_val == NULL) {
                __atomic_fetch_add(&s_ffp_draws, 1ULL, __ATOMIC_RELAXED);
                __atomic_store_n(&s_ffp_last_present, s_diag.present_calls, __ATOMIC_RELEASE);
            }
            static int s_ffp_logged = 0;
            if (!s_ffp_logged) {
                s_ffp_logged = 1;
                fprintf(stderr, "[SKYRECOM:D3D9] Native GPU FFP DrawIndexedPrimitive #1 (fvf=0x%X prim=%u temp_scene=%d) -> hr=0x%08X\n",
                        s_sc.fvf_val, a[6], temp_scene, (unsigned)hr);
            }
            return hr;
        }
        if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet != NULL, 1)) {
            malvyr_draw_packet_t pkt;
            pkt.dirty_mask = (s_sc.dev == dev) ? s_sc.m9_pkt_dirty : 0u;
            if (pkt.dirty_mask) {
                s_sc.m9_pkt_dirty  = 0u;
                pkt.stream0_offset = s_sc.stream_off[0];
                pkt.stream0_stride = s_sc.stream_stride[0];
                pkt.stream0_vb     = s_sc.stream_vb[0];
                pkt.indices_ib     = s_sc.ib_val;
                pkt.vertex_decl    = s_sc.vd_val;
                pkt.vertex_shader  = s_sc.vs_val;
                pkt.pixel_shader   = s_sc.ps_val;
            }
            pkt.vs_start = 0u; pkt.vs_count = 0u; pkt.vs_data = NULL;
            pkt.ps_start = 0u; pkt.ps_count = 0u; pkt.ps_data = NULL;
            if (s_sc.dev == dev) {
                if (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi) {
                    pkt.vs_start = s_sc.vsc_dirty_lo;
                    pkt.vs_count = (uint32_t)(s_sc.vsc_dirty_hi - s_sc.vsc_dirty_lo) + 1u;
                    pkt.vs_data  = (const float*)s_sc.vsc_bits[pkt.vs_start];
                    s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
                    s_sc.vsc_dirty_hi = 0u;
                }
                if (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi) {
                    pkt.ps_start = s_sc.psc_dirty_lo;
                    pkt.ps_count = (uint32_t)(s_sc.psc_dirty_hi - s_sc.psc_dirty_lo) + 1u;
                    pkt.ps_data  = (const float*)s_sc.psc_bits[pkt.ps_start];
                    s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
                    s_sc.psc_dirty_hi = 0u;
                }
            }
            pkt.ptype      = a[1];
            pkt.base_vtx   = (int32_t)a[2];
            pkt.min_idx    = a[3];
            pkt.num_verts  = a[4];
            pkt.start_idx  = a[5];
            pkt.prim_count = a[6];
            hr = (HRESULT)s_m9_native->draw_indexed_packet(dev, &pkt);
        } else if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u && s_m9_native->draw_indexed_batched != NULL, 1)) {
            uint32_t vs_s = 0u, vs_c = 0u, ps_s = 0u, ps_c = 0u;
            const float* vs_p = NULL;
            const float* ps_p = NULL;
            if (s_sc.dev == dev) {
                if (s_sc.vsc_dirty_lo <= s_sc.vsc_dirty_hi) {
                    vs_s = s_sc.vsc_dirty_lo;
                    vs_c = (uint32_t)(s_sc.vsc_dirty_hi - s_sc.vsc_dirty_lo) + 1u;
                    vs_p = (const float*)s_sc.vsc_bits[vs_s];
                    s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
                    s_sc.vsc_dirty_hi = 0u;
                }
                if (s_sc.psc_dirty_lo <= s_sc.psc_dirty_hi) {
                    ps_s = s_sc.psc_dirty_lo;
                    ps_c = (uint32_t)(s_sc.psc_dirty_hi - s_sc.psc_dirty_lo) + 1u;
                    ps_p = (const float*)s_sc.psc_bits[ps_s];
                    s_sc.psc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_PS_CONST;
                    s_sc.psc_dirty_hi = 0u;
                }
            }
            hr = (HRESULT)s_m9_native->draw_indexed_batched(dev, vs_s, vs_c, vs_p, ps_s, ps_c, ps_p,
                                                            a[1], (int32_t)a[2], a[3], a[4], a[5], a[6]);
        } else {
            d3d9_sc_flush_dirty_consts(dev);
            hr = s_m9_native
                ? (HRESULT)s_m9_native->draw_indexed_primitive(dev, a[1], (int32_t)a[2], a[3], a[4], a[5], a[6])
                : dev->lpVtbl->DrawIndexedPrimitive(dev, (D3DPRIMITIVETYPE)a[1], (INT)a[2], a[3], a[4], a[5], a[6]);
        }
    }
    if (__builtin_expect(SUCCEEDED(hr), 1)) {
        if (__builtin_expect(s_aut.active, 0)) {
            uint64_t t1 = d3d9_monotonic_ns();
            autopsy_record_draw(a ? a[6] : 0u, a ? a[4] : 0u, t1, t1 - t0, 1);
        }
        if (__builtin_expect(++s_diag.draw_calls <= 3u && d3d9_trace_enabled(), 0)) {
            D3D9_TRACE_LOG("[D3D9_TRACE] DrawIndexedPrimitive(#%llu prim=%u count=%u) -> 0x%08X\n",
                           (unsigned long long)s_diag.draw_calls, a ? a[1] : 0u, a ? a[6] : 0u, (unsigned)hr);
        }
    } else if (__builtin_expect(d3d9_trace_enabled(), 0)) {
        D3D9_TRACE_LOG("[D3D9_TRACE] DrawIndexedPrimitive(#%llu prim=%u count=%u) -> 0x%08X\n",
                       (unsigned long long)s_diag.draw_calls, a ? a[1] : 0u, a ? a[6] : 0u, (unsigned)hr);
    }
    return hr;
}

static void dev_DrawIndexedPrimitive(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_DrawIndexedPrimitive(a), 7);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_DrawIndexedPrimitive(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_DrawIndexedPrimitive(a);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 32u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_DrawPrimitiveUP(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    UINT prim_count = d3d9_arg32(2);
    UINT stride = d3d9_arg32(4);
    const void* data = g_ro(d3d9_arg32(3), (size_t)(prim_count ? prim_count : 1u) * (size_t)(stride ? stride : 4u));
    HRESULT hr = (dev && data) ? dev->lpVtbl->DrawPrimitiveUP(
        dev, (D3DPRIMITIVETYPE)d3d9_arg32(1), prim_count, data, stride) : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) s_diag.draw_calls++;
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void dev_DrawIndexedPrimitiveUP(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    const void* idx_data = g_ro(d3d9_arg32(5), 4u);
    const void* vtx_data = g_ro(d3d9_arg32(7), 4u);
    HRESULT hr = (dev && idx_data && vtx_data) ? dev->lpVtbl->DrawIndexedPrimitiveUP(
        dev, (D3DPRIMITIVETYPE)d3d9_arg32(1), d3d9_arg32(2), d3d9_arg32(3),
        d3d9_arg32(4), idx_data, (D3DFORMAT)d3d9_arg32(6), vtx_data, d3d9_arg32(8))
        : (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr)) s_diag.draw_calls++;
    d3d9_ret_stdcall((uint32_t)hr, 9);
}

static void dev_ProcessVertices(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    IDirect3DVertexBuffer9* vb = (IDirect3DVertexBuffer9*)unwrap_native(d3d9_arg32(4));
    IDirect3DVertexDeclaration9* vd = (IDirect3DVertexDeclaration9*)unwrap_native(d3d9_arg32(5));
    HRESULT hr = dev ? dev->lpVtbl->ProcessVertices(dev, d3d9_arg32(1), d3d9_arg32(2), d3d9_arg32(3), vb, vd, d3d9_arg32(6))
                     : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 7);
}

static void dev_CreateVertexDeclaration(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const D3DVERTEXELEMENT9* els = (const D3DVERTEXELEMENT9*)g_ro(d3d9_arg32(1), sizeof(D3DVERTEXELEMENT9));
    if (!dev || !els) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DVertexDeclaration9* decl = NULL;
    HRESULT hr = dev->lpVtbl->CreateVertexDeclaration(dev, els, &decl);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_VERTEXDECLARATION9, decl);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetVertexDeclaration(uint32_t dev_va, uint32_t vd_va) {
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        s_sc.calls_total++;
        if (s_sc.vd_valid && s_sc.vd_va == vd_va) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            return D3D_OK;
        }
        IDirect3DVertexDeclaration9* vd = (IDirect3DVertexDeclaration9*)unwrap_native(vd_va);
        if (s_sc.vd_valid && s_sc.vd_val == (void*)vd) {
            s_sc.vd_va = vd_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            return D3D_OK;
        }
        if (__builtin_expect(s_m9_native && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet, 1)) {
            s_sc.vd_valid = 1u;
            s_sc.vd_val = (void*)vd;
            s_sc.vd_va = vd_va;
            s_sc.fvf_valid = 0u;
            s_sc.m9_pkt_dirty |= MALVYR_PKT_DECL;
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_vertex_decl)
            ? (HRESULT)s_m9_native->set_vertex_decl(s_sc.dev, vd)
            : s_sc.dev->lpVtbl->SetVertexDeclaration(s_sc.dev, vd);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.vd_valid = 1u;
            s_sc.vd_val = (void*)vd;
            s_sc.vd_va = vd_va;
            s_sc.fvf_valid = 0u;
        }
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DVertexDeclaration9* vd = (IDirect3DVertexDeclaration9*)unwrap_native(vd_va);
    if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.vd_valid && s_sc.vd_val == (void*)vd) {
            s_sc.vd_va = vd_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_vertex_decl)
            ? (HRESULT)s_m9_native->set_vertex_decl(dev, vd)
            : dev->lpVtbl->SetVertexDeclaration(dev, vd);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.vd_valid = 1u;
            s_sc.vd_val = (void*)vd;
            s_sc.vd_va = vd_va;
            s_sc.fvf_valid = 0u;
        }
        return hr;
    }
    return dev->lpVtbl->SetVertexDeclaration(dev, vd);
}

static void dev_SetVertexDeclaration(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetVertexDeclaration(a[0], a[1]), 2);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetVertexDeclaration(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetVertexDeclaration(a[0], a[1]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetVertexDeclaration(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_sc_flush_pending_binds(dev);
    IDirect3DVertexDeclaration9* vd = NULL;
    HRESULT hr = dev->lpVtbl->GetVertexDeclaration(dev, &vd);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_VERTEXDECLARATION9, vd);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_SetFVF(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    IDirect3DDevice9* dev = a ? d3d9_unwrap_dev_fast(a[0]) : NULL;
    if (__builtin_expect(!dev, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 2); return; }
    uint32_t fvf = a[1];
    if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
        s_sc.calls_total++;
        if (s_sc.fvf_valid && s_sc.fvf_val == fvf) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3D_OK, 2);
            return;
        }
        d3d9_sc_flush_pending_binds(dev);
        HRESULT hr = dev->lpVtbl->SetFVF(dev, fvf);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.fvf_valid = 1u;
            s_sc.fvf_val = fvf;
            s_sc.vd_valid = 0u; /* SetFVF aliases VertexDeclaration in D3D9 */
        }
        d3d9_ret_stdcall_ctx(ctx, (uint32_t)hr, 2);
        return;
    }
    HRESULT hr = dev->lpVtbl->SetFVF(dev, fvf);
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)hr, 2);
}

static void dev_GetFVF(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    DWORD* fvf = (DWORD*)g_rw(d3d9_arg32(1), 4u);
    HRESULT hr = (dev && fvf) ? dev->lpVtbl->GetFVF(dev, fvf) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_CreateVertexShader(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const DWORD* bc = (const DWORD*)g_ro(d3d9_arg32(1), 8u);
    if (!dev || !bc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DVertexShader9* vs = NULL;
    HRESULT hr = dev->lpVtbl->CreateVertexShader(dev, bc, &vs);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_VERTEXSHADER9, vs);
    if (d3d9_trace_enabled()) {
        static uint32_t s_vs_logged = 0u;
        if (FAILED(hr) || s_vs_logged < 3u) {
            s_vs_logged++;
            D3D9_TRACE_LOG("[D3D9_TRACE] CreateVertexShader(#%u ver=0x%08X) -> 0x%08X\n",
                           s_vs_logged, (unsigned)bc[0], (unsigned)hr);
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetVertexShader(uint32_t dev_va, uint32_t vs_va) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        s_sc.calls_total++;
        if (s_sc.vs_valid && s_sc.vs_va == vs_va) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        IDirect3DVertexShader9* vs = (IDirect3DVertexShader9*)unwrap_native(vs_va);
        if (s_sc.vs_valid && s_sc.vs_val == (void*)vs) {
            s_sc.vs_va = vs_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        if (__builtin_expect(s_m9_native && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet, 1)) {
            s_sc.vs_valid = 1u;
            s_sc.vs_val = (void*)vs;
            s_sc.vs_va = vs_va;
            s_sc.m9_pkt_dirty |= MALVYR_PKT_VS;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 0, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_vertex_shader)
            ? (HRESULT)s_m9_native->set_vertex_shader(s_sc.dev, vs)
            : s_sc.dev->lpVtbl->SetVertexShader(s_sc.dev, vs);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.vs_valid = 1u;
            s_sc.vs_val = (void*)vs;
            s_sc.vs_va = vs_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DVertexShader9* vs = (IDirect3DVertexShader9*)unwrap_native(vs_va);
    if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.vs_valid && s_sc.vs_val == (void*)vs) {
            s_sc.vs_va = vs_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_vertex_shader)
            ? (HRESULT)s_m9_native->set_vertex_shader(dev, vs)
            : dev->lpVtbl->SetVertexShader(dev, vs);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.vs_valid = 1u;
            s_sc.vs_val = (void*)vs;
            s_sc.vs_va = vs_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetVertexShader(dev, vs);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVS, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetVertexShader(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetVertexShader(a[0], a[1]), 2);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetVertexShader(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetVertexShader(a[0], a[1]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetVertexShader(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_sc_flush_pending_binds(dev);
    IDirect3DVertexShader9* vs = NULL;
    HRESULT hr = dev->lpVtbl->GetVertexShader(dev, &vs);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_VERTEXSHADER9, vs);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static inline HRESULT d3d9_core_SetVertexShaderConstantF(uintptr_t base, uint32_t dev_va, UINT start, uint32_t data_va, UINT cnt) {
    if (__builtin_expect(cnt == 0u, 0)) return (HRESULT)D3D_OK;
    if (__builtin_expect(data_va < SKYRECOM_MIN_VALID_VA, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    const float* data = (const float*)(base + (uintptr_t)data_va);
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;

    /* Onda 3: Direct L1 dev_va + 64-bit bitmask + ARM64 NEON 128-bit compare fast path */
    IDirect3DDevice9* dev = NULL;
    int sc_ok = 0;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        dev = s_sc.dev;
        sc_ok = 1;
    } else {
        dev = d3d9_unwrap_dev_fast(dev_va);
        if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
        if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
            s_sc.dev_va = dev_va;
            sc_ok = 1;
        }
    }

    if (__builtin_expect(sc_ok && start < D3D9_CACHE_MAX_VS_CONST && cnt <= (D3D9_CACHE_MAX_VS_CONST - start), 1)) {
        s_sc.calls_total++;
        if (cnt == 1u) {
            uint64_t bit = 1ULL << (start & 63u);
            UINT word = start >> 6;
            if ((s_sc.vsc_valid_mask[word] & bit) && !d3d9_vec4_neq(s_sc.vsc_bits[start], data)) {
                s_sc.hits_total++;
                s_sc.hits_vsc++;
                if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 1, 0, d3d9_monotonic_ns() - t0);
                return (HRESULT)D3D_OK;
            }
            if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u, 1)) {
                memcpy(s_sc.vsc_bits[start], data, 16u);
                s_sc.vsc_valid_mask[word] |= bit;
                d3d9_sc_stage_vsc(dev, start, start);
                if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 0, 0, d3d9_monotonic_ns() - t0);
                return (HRESULT)D3D_OK;
            }
            HRESULT hr = s_m9_native
                ? (HRESULT)s_m9_native->set_vs_const_f(dev, start, data, 1u)
                : dev->lpVtbl->SetVertexShaderConstantF(dev, start, data, 1u);
            if (__builtin_expect(SUCCEEDED(hr), 1)) {
                memcpy(s_sc.vsc_bits[start], data, 16u);
                s_sc.vsc_valid_mask[word] |= bit;
            }
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 0, 0, d3d9_monotonic_ns() - t0);
            return hr;
        }
        /* Onda 5: Fast single-word valid mask check eliminates per-register bit tests in 99% of calls */
        UINT first_dirty = cnt, last_dirty = 0u;
        const uint8_t* src8 = (const uint8_t*)data;
        UINT end_reg = start + cnt - 1u;
        if (__builtin_expect((start >> 6) == (end_reg >> 6), 1)) {
            uint64_t range_mask = (cnt == 64u) ? ~0ULL : (((1ULL << cnt) - 1ULL) << (start & 63u));
            uint64_t cur_valid = s_sc.vsc_valid_mask[start >> 6];
            if (__builtin_expect((cur_valid & range_mask) == range_mask, 1)) {
                for (UINT i = 0; i < cnt; ++i) {
                    if (d3d9_vec4_neq(s_sc.vsc_bits[start + i], src8 + (size_t)i * 16u)) {
                        if (first_dirty == cnt) first_dirty = i;
                        last_dirty = i;
                    }
                }
            } else {
                for (UINT i = 0; i < cnt; ++i) {
                    UINT reg = start + i;
                    if (((cur_valid & (1ULL << (reg & 63u))) == 0ULL) ||
                        d3d9_vec4_neq(s_sc.vsc_bits[reg], src8 + (size_t)i * 16u)) {
                        if (first_dirty == cnt) first_dirty = i;
                        last_dirty = i;
                    }
                }
            }
        } else {
            for (UINT i = 0; i < cnt; ++i) {
                UINT reg = start + i;
                if (((s_sc.vsc_valid_mask[reg >> 6] & (1ULL << (reg & 63u))) == 0ULL) ||
                    d3d9_vec4_neq(s_sc.vsc_bits[reg], src8 + (size_t)i * 16u)) {
                    if (first_dirty == cnt) first_dirty = i;
                    last_dirty = i;
                }
            }
        }
        if (first_dirty == cnt) {
            s_sc.hits_total++;
            s_sc.hits_vsc++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        UINT dirty_cnt = last_dirty - first_dirty + 1u;
        if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u, 1)) {
            memcpy(s_sc.vsc_bits[start + first_dirty], data + first_dirty * 4u, (size_t)dirty_cnt * 16u);
            d3d9_const_mark_valid(s_sc.vsc_valid_mask, start + first_dirty, dirty_cnt);
            d3d9_sc_stage_vsc(dev, start + first_dirty, start + last_dirty);
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 0, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = s_m9_native
            ? (HRESULT)s_m9_native->set_vs_const_f(dev, start + first_dirty, data + first_dirty * 4u, dirty_cnt)
            : dev->lpVtbl->SetVertexShaderConstantF(dev, start + first_dirty, data + first_dirty * 4u, dirty_cnt);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            memcpy(s_sc.vsc_bits[start + first_dirty], data + first_dirty * 4u, (size_t)dirty_cnt * 16u);
            d3d9_const_mark_valid(s_sc.vsc_valid_mask, start + first_dirty, dirty_cnt);
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetVertexShaderConstantF(dev, start, data, cnt);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVSC, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetVertexShaderConstantF(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 4); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetVertexShaderConstantF((uintptr_t)g_mem_base, a[0], a[1], a[2], a[3]), 4);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetVertexShaderConstantF(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetVertexShaderConstantF(base, a[0], a[1], a[2], a[3]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 20u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetVertexShaderConstantF(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    UINT cnt = d3d9_arg32(3);
    float* data = (float*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetVertexShaderConstantF(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetVertexShaderConstantI(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    const int* data = (const int*)g_ro(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->SetVertexShaderConstantI(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_GetVertexShaderConstantI(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    int* data = (int*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetVertexShaderConstantI(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetVertexShaderConstantB(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    const WINBOOL* data = (const WINBOOL*)g_ro(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 4u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->SetVertexShaderConstantB(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_GetVertexShaderConstantB(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    WINBOOL* data = (WINBOOL*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 4u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetVertexShaderConstantB(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static inline HRESULT d3d9_core_SetStreamSource(uint32_t dev_va, uint32_t stream, uint32_t vb_va, uint32_t off, uint32_t stride) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va && stream < D3D9_CACHE_MAX_STREAMS, 1)) {
        s_sc.calls_total++;
        if (s_sc.stream_valid[stream] && s_sc.stream_vb_va[stream] == vb_va &&
            s_sc.stream_off[stream] == off && s_sc.stream_stride[stream] == stride) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        IDirect3DVertexBuffer9* vb = (IDirect3DVertexBuffer9*)unwrap_native(vb_va);
        if (s_sc.stream_valid[stream] && s_sc.stream_vb[stream] == (void*)vb &&
            s_sc.stream_off[stream] == off && s_sc.stream_stride[stream] == stride) {
            s_sc.stream_vb_va[stream] = vb_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        if (__builtin_expect(stream == 0u && (!vb || stride != 0u) &&
                             s_m9_native && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet, 1)) {
            s_sc.stream_valid[0]  = 1u;
            s_sc.stream_vb[0]     = (void*)vb;
            s_sc.stream_vb_va[0]  = vb_va;
            s_sc.stream_off[0]    = vb ? off : 0u;
            s_sc.stream_stride[0] = vb ? stride : 0u;
            s_sc.m9_pkt_dirty |= MALVYR_PKT_STREAM0;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 0, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_stream_source)
            ? (HRESULT)s_m9_native->set_stream_source(s_sc.dev, stream, vb, off, stride)
            : s_sc.dev->lpVtbl->SetStreamSource(s_sc.dev, stream, vb, off, stride);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.stream_valid[stream] = 1u;
            s_sc.stream_vb[stream] = (void*)vb;
            s_sc.stream_vb_va[stream] = vb_va;
            s_sc.stream_off[stream] = off;
            s_sc.stream_stride[stream] = stride;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DVertexBuffer9* vb = (IDirect3DVertexBuffer9*)unwrap_native(vb_va);
    if (__builtin_expect(d3d9_sc_can_use(dev) && stream < D3D9_CACHE_MAX_STREAMS, 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.stream_valid[stream] && s_sc.stream_vb[stream] == (void*)vb &&
            s_sc.stream_off[stream] == off && s_sc.stream_stride[stream] == stride) {
            s_sc.stream_vb_va[stream] = vb_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = dev->lpVtbl->SetStreamSource(dev, stream, vb, off, stride);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.stream_valid[stream] = 1u;
            s_sc.stream_vb[stream] = (void*)vb;
            s_sc.stream_vb_va[stream] = vb_va;
            s_sc.stream_off[stream] = off;
            s_sc.stream_stride[stream] = stride;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetStreamSource(dev, stream, vb, off, stride);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETVB, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetStreamSource(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 5); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetStreamSource(a[0], a[1], a[2], a[3], a[4]), 5);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetStreamSource(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetStreamSource(a[0], a[1], a[2], a[3], a[4]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 24u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetStreamSource(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT* off = (UINT*)g_rw(d3d9_arg32(3), 4u);
    UINT* str = (UINT*)g_rw(d3d9_arg32(4), 4u);
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 5); return; }
    d3d9_sc_flush_pending_binds(dev);
    IDirect3DVertexBuffer9* vb = NULL;
    HRESULT hr = dev->lpVtbl->GetStreamSource(dev, d3d9_arg32(1), &vb, off, str);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_VERTEXBUFFER9, vb);
    d3d9_ret_stdcall((uint32_t)hr, 5);
}

static void dev_SetStreamSourceFreq(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->SetStreamSourceFreq(dev, d3d9_arg32(1), d3d9_arg32(2)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static void dev_GetStreamSourceFreq(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT* div = (UINT*)g_rw(d3d9_arg32(2), 4u);
    HRESULT hr = (dev && div) ? dev->lpVtbl->GetStreamSourceFreq(dev, d3d9_arg32(1), div) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetIndices(uint32_t dev_va, uint32_t ib_va) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        s_sc.calls_total++;
        if (s_sc.ib_valid && s_sc.ib_va == ib_va) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        IDirect3DIndexBuffer9* ib = (IDirect3DIndexBuffer9*)unwrap_native(ib_va);
        if (s_sc.ib_valid && s_sc.ib_val == (void*)ib) {
            s_sc.ib_va = ib_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        if (__builtin_expect(s_m9_native && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet, 1)) {
            s_sc.ib_valid = 1u;
            s_sc.ib_val   = (void*)ib;
            s_sc.ib_va    = ib_va;
            s_sc.m9_pkt_dirty |= MALVYR_PKT_INDICES;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 0, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_indices)
            ? (HRESULT)s_m9_native->set_indices(s_sc.dev, ib)
            : s_sc.dev->lpVtbl->SetIndices(s_sc.dev, ib);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ib_valid = 1u;
            s_sc.ib_val = (void*)ib;
            s_sc.ib_va = ib_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DIndexBuffer9* ib = (IDirect3DIndexBuffer9*)unwrap_native(ib_va);
    if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.ib_valid && s_sc.ib_val == (void*)ib) {
            s_sc.ib_va = ib_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = dev->lpVtbl->SetIndices(dev, ib);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ib_valid = 1u;
            s_sc.ib_val = (void*)ib;
            s_sc.ib_va = ib_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetIndices(dev, ib);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETIB, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetIndices(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetIndices(a[0], a[1]), 2);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetIndices(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetIndices(a[0], a[1]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetIndices(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_sc_flush_pending_binds(dev);
    IDirect3DIndexBuffer9* ib = NULL;
    HRESULT hr = dev->lpVtbl->GetIndices(dev, &ib);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_INDEXBUFFER9, ib);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_CreatePixelShader(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const DWORD* bc = (const DWORD*)g_ro(d3d9_arg32(1), 8u);
    if (!dev || !bc) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DPixelShader9* ps = NULL;
    HRESULT hr = dev->lpVtbl->CreatePixelShader(dev, bc, &ps);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_PIXELSHADER9, ps);
    if (d3d9_trace_enabled()) {
        static uint32_t s_ps_logged = 0u;
        if (FAILED(hr) || s_ps_logged < 3u) {
            s_ps_logged++;
            D3D9_TRACE_LOG("[D3D9_TRACE] CreatePixelShader(#%u ver=0x%08X) -> 0x%08X\n",
                           s_ps_logged, (unsigned)bc[0], (unsigned)hr);
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

static inline HRESULT d3d9_core_SetPixelShader(uint32_t dev_va, uint32_t ps_va) {
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        s_sc.calls_total++;
        if (s_sc.ps_valid && s_sc.ps_va == ps_va) {
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        IDirect3DPixelShader9* ps = (IDirect3DPixelShader9*)unwrap_native(ps_va);
        if (s_sc.ps_valid && s_sc.ps_val == (void*)ps) {
            s_sc.ps_va = ps_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        if (__builtin_expect(s_m9_native && s_m9_native->api_version >= 5u && s_m9_native->draw_indexed_packet, 1)) {
            s_sc.ps_valid = 1u;
            s_sc.ps_val   = (void*)ps;
            s_sc.ps_va    = ps_va;
            s_sc.m9_pkt_dirty |= MALVYR_PKT_PS;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 0, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_pixel_shader)
            ? (HRESULT)s_m9_native->set_pixel_shader(s_sc.dev, ps)
            : s_sc.dev->lpVtbl->SetPixelShader(s_sc.dev, ps);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ps_valid = 1u;
            s_sc.ps_val = (void*)ps;
            s_sc.ps_va = ps_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    IDirect3DDevice9* dev = d3d9_unwrap_dev_fast(dev_va);
    if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    IDirect3DPixelShader9* ps = (IDirect3DPixelShader9*)unwrap_native(ps_va);
    if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
        s_sc.dev_va = dev_va;
        s_sc.calls_total++;
        if (s_sc.ps_valid && s_sc.ps_val == (void*)ps) {
            s_sc.ps_va = ps_va;
            s_sc.hits_total++;
            s_sc.hits_other++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 1, 0, d3d9_monotonic_ns() - t0);
            return D3D_OK;
        }
        HRESULT hr = (s_m9_native && s_m9_native->api_version >= 3u && s_m9_native->set_pixel_shader)
            ? (HRESULT)s_m9_native->set_pixel_shader(dev, ps)
            : dev->lpVtbl->SetPixelShader(dev, ps);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            s_sc.ps_valid = 1u;
            s_sc.ps_val = (void*)ps;
            s_sc.ps_va = ps_va;
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetPixelShader(dev, ps);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPS, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetPixelShader(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetPixelShader(a[0], a[1]), 2);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetPixelShader(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetPixelShader(a[0], a[1]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetPixelShader(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    d3d9_sc_flush_pending_binds(dev);
    IDirect3DPixelShader9* ps = NULL;
    HRESULT hr = dev->lpVtbl->GetPixelShader(dev, &ps);
    hr = wrap_out_hr(hr, d3d9_arg32(1), SKYRECOM_D3D9_IFACE_PIXELSHADER9, ps);
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static inline HRESULT d3d9_core_SetPixelShaderConstantF(uintptr_t base, uint32_t dev_va, UINT start, uint32_t data_va, UINT cnt) {
    if (__builtin_expect(cnt == 0u, 0)) return (HRESULT)D3D_OK;
    if (__builtin_expect(data_va < SKYRECOM_MIN_VALID_VA, 0)) return (HRESULT)D3DERR_INVALIDCALL;
    const float* data = (const float*)(base + (uintptr_t)data_va);
    uint64_t t0 = __builtin_expect(s_aut.active, 0) ? d3d9_monotonic_ns() : 0ULL;

    /* Onda 3: Direct L1 dev_va + 64-bit bitmask + ARM64 NEON 128-bit compare fast path */
    IDirect3DDevice9* dev = NULL;
    int sc_ok = 0;
    if (__builtin_expect(s_sc.dev != NULL && !s_sc.in_state_block && s_sc.dev_va == dev_va, 1)) {
        dev = s_sc.dev;
        sc_ok = 1;
    } else {
        dev = d3d9_unwrap_dev_fast(dev_va);
        if (__builtin_expect(!dev, 0)) return (HRESULT)D3DERR_INVALIDCALL;
        if (__builtin_expect(d3d9_sc_can_use(dev), 1)) {
            s_sc.dev_va = dev_va;
            sc_ok = 1;
        }
    }

    if (__builtin_expect(sc_ok && start < D3D9_CACHE_MAX_PS_CONST && cnt <= (D3D9_CACHE_MAX_PS_CONST - start), 1)) {
        s_sc.calls_total++;
        if (cnt == 1u) {
            uint64_t bit = 1ULL << (start & 63u);
            UINT word = start >> 6;
            if ((s_sc.psc_valid_mask[word] & bit) && !d3d9_vec4_neq(s_sc.psc_bits[start], data)) {
                s_sc.hits_total++;
                s_sc.hits_psc++;
                if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 1, 0, d3d9_monotonic_ns() - t0);
                return (HRESULT)D3D_OK;
            }
            if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u, 1)) {
                memcpy(s_sc.psc_bits[start], data, 16u);
                s_sc.psc_valid_mask[word] |= bit;
                d3d9_sc_stage_psc(dev, start, start);
                if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 0, 0, d3d9_monotonic_ns() - t0);
                return (HRESULT)D3D_OK;
            }
            HRESULT hr = s_m9_native
                ? (HRESULT)s_m9_native->set_ps_const_f(dev, start, data, 1u)
                : dev->lpVtbl->SetPixelShaderConstantF(dev, start, data, 1u);
            if (__builtin_expect(SUCCEEDED(hr), 1)) {
                memcpy(s_sc.psc_bits[start], data, 16u);
                s_sc.psc_valid_mask[word] |= bit;
            }
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 0, 0, d3d9_monotonic_ns() - t0);
            return hr;
        }
        /* Onda 5: Fast single-word valid mask check eliminates per-register bit tests in 99% of calls */
        UINT first_dirty = cnt, last_dirty = 0u;
        const uint8_t* src8 = (const uint8_t*)data;
        UINT end_reg = start + cnt - 1u;
        if (__builtin_expect((start >> 6) == (end_reg >> 6), 1)) {
            uint64_t range_mask = (cnt == 64u) ? ~0ULL : (((1ULL << cnt) - 1ULL) << (start & 63u));
            uint64_t cur_valid = s_sc.psc_valid_mask[start >> 6];
            if (__builtin_expect((cur_valid & range_mask) == range_mask, 1)) {
                for (UINT i = 0; i < cnt; ++i) {
                    if (d3d9_vec4_neq(s_sc.psc_bits[start + i], src8 + (size_t)i * 16u)) {
                        if (first_dirty == cnt) first_dirty = i;
                        last_dirty = i;
                    }
                }
            } else {
                for (UINT i = 0; i < cnt; ++i) {
                    UINT reg = start + i;
                    if (((cur_valid & (1ULL << (reg & 63u))) == 0ULL) ||
                        d3d9_vec4_neq(s_sc.psc_bits[reg], src8 + (size_t)i * 16u)) {
                        if (first_dirty == cnt) first_dirty = i;
                        last_dirty = i;
                    }
                }
            }
        } else {
            for (UINT i = 0; i < cnt; ++i) {
                UINT reg = start + i;
                if (((s_sc.psc_valid_mask[reg >> 6] & (1ULL << (reg & 63u))) == 0ULL) ||
                    d3d9_vec4_neq(s_sc.psc_bits[reg], src8 + (size_t)i * 16u)) {
                    if (first_dirty == cnt) first_dirty = i;
                    last_dirty = i;
                }
            }
        }
        if (first_dirty == cnt) {
            s_sc.hits_total++;
            s_sc.hits_psc++;
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 1, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        UINT dirty_cnt = last_dirty - first_dirty + 1u;
        if (__builtin_expect(s_m9_native != NULL && s_m9_native->api_version >= 2u, 1)) {
            memcpy(s_sc.psc_bits[start + first_dirty], data + first_dirty * 4u, (size_t)dirty_cnt * 16u);
            d3d9_const_mark_valid(s_sc.psc_valid_mask, start + first_dirty, dirty_cnt);
            d3d9_sc_stage_psc(dev, start + first_dirty, start + last_dirty);
            if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 0, 0, d3d9_monotonic_ns() - t0);
            return (HRESULT)D3D_OK;
        }
        HRESULT hr = s_m9_native
            ? (HRESULT)s_m9_native->set_ps_const_f(dev, start + first_dirty, data + first_dirty * 4u, dirty_cnt)
            : dev->lpVtbl->SetPixelShaderConstantF(dev, start + first_dirty, data + first_dirty * 4u, dirty_cnt);
        if (__builtin_expect(SUCCEEDED(hr), 1)) {
            memcpy(s_sc.psc_bits[start + first_dirty], data + first_dirty * 4u, (size_t)dirty_cnt * 16u);
            d3d9_const_mark_valid(s_sc.psc_valid_mask, start + first_dirty, dirty_cnt);
        }
        if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 0, 0, d3d9_monotonic_ns() - t0);
        return hr;
    }
    HRESULT hr = dev->lpVtbl->SetPixelShaderConstantF(dev, start, data, cnt);
    if (__builtin_expect(s_aut.active, 0)) autopsy_record_api(AUT_API_SETPSC, 0, 1, d3d9_monotonic_ns() - t0);
    return hr;
}

static void dev_SetPixelShaderConstantF(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* a = d3d9_args_fast(ctx);
    if (__builtin_expect(!a, 0)) { d3d9_ret_stdcall_ctx(ctx, (uint32_t)D3DERR_INVALIDCALL, 4); return; }
    d3d9_ret_stdcall_ctx(ctx, (uint32_t)d3d9_core_SetPixelShaderConstantF((uintptr_t)g_mem_base, a[0], a[1], a[2], a[3]), 4);
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_dev_SetPixelShaderConstantF(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (__builtin_expect(sp_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        const uint32_t* a = (const uint32_t*)(base + (uintptr_t)sp_va);
        hr = d3d9_core_SetPixelShaderConstantF(base, a[0], a[1], a[2], a[3]);
    }
    return (skyrecom_gpr8_t){ (uint32_t)hr, l_ecx, l_edx, l_ebx, l_esp + 20u, l_ebp, l_esi, l_edi };
}
#endif

static void dev_GetPixelShaderConstantF(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (dev) d3d9_sc_flush_dirty_consts(dev);
    UINT cnt = d3d9_arg32(3);
    float* data = (float*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetPixelShaderConstantF(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetPixelShaderConstantI(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    const int* data = (const int*)g_ro(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->SetPixelShaderConstantI(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_GetPixelShaderConstantI(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    int* data = (int*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 16u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetPixelShaderConstantI(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_SetPixelShaderConstantB(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    const WINBOOL* data = (const WINBOOL*)g_ro(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 4u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->SetPixelShaderConstantB(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_GetPixelShaderConstantB(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT cnt = d3d9_arg32(3);
    WINBOOL* data = (WINBOOL*)g_rw(d3d9_arg32(2), (size_t)(cnt ? cnt : 1u) * 4u);
    HRESULT hr = (dev && (cnt == 0u || data)) ? dev->lpVtbl->GetPixelShaderConstantB(dev, d3d9_arg32(1), data, cnt)
                                             : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_DrawRectPatch(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const float* seg = (const float*)g_ro(d3d9_arg32(2), 16u);
    const D3DRECTPATCH_INFO* info = (const D3DRECTPATCH_INFO*)g_ro(d3d9_arg32(3), sizeof(D3DRECTPATCH_INFO));
    HRESULT hr = dev ? dev->lpVtbl->DrawRectPatch(dev, d3d9_arg32(1), seg, info) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_DrawTriPatch(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const float* seg = (const float*)g_ro(d3d9_arg32(2), 12u);
    const D3DTRIPATCH_INFO* info = (const D3DTRIPATCH_INFO*)g_ro(d3d9_arg32(3), sizeof(D3DTRIPATCH_INFO));
    HRESULT hr = dev ? dev->lpVtbl->DrawTriPatch(dev, d3d9_arg32(1), seg, info) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

static void dev_DeletePatch(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    HRESULT hr = dev ? dev->lpVtbl->DeletePatch(dev, d3d9_arg32(1)) : (HRESULT)D3DERR_INVALIDCALL;
    d3d9_ret_stdcall((uint32_t)hr, 2);
}

static void dev_CreateQuery(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    if (!dev) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3); return; }
    IDirect3DQuery9* q = NULL;
    HRESULT hr = dev->lpVtbl->CreateQuery(dev, (D3DQUERYTYPE)d3d9_arg32(1), &q);
    hr = wrap_out_hr(hr, d3d9_arg32(2), SKYRECOM_D3D9_IFACE_QUERY9, q);
    d3d9_ret_stdcall((uint32_t)hr, 3);
}

/* ============================================================================
 * Table-Driven Guest COM Vtable & O(1) Dispatcher Thunk Registration
 * ============================================================================ */

static const recomp_func_t s_vtbl_d3d9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    d3d9_RegisterSoftwareDevice, d3d9_GetAdapterCount, d3d9_GetAdapterIdentifier,
    d3d9_GetAdapterModeCount, d3d9_EnumAdapterModes, d3d9_GetAdapterDisplayMode,
    d3d9_CheckDeviceType, d3d9_CheckDeviceFormat, d3d9_CheckDeviceMultiSampleType,
    d3d9_CheckDepthStencilMatch, d3d9_CheckDeviceFormatConversion, d3d9_GetDeviceCaps,
    d3d9_GetAdapterMonitor, d3d9_CreateDevice
};

static const recomp_func_t s_vtbl_volume9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    vol_GetContainer, vol_GetDesc, vol_LockBox, vol_UnlockBox
};

static const recomp_func_t s_vtbl_swapchain9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    sc_Present, sc_GetFrontBufferData, sc_GetBackBuffer,
    sc_GetRasterStatus, sc_GetDisplayMode, sc_GetDevice, sc_GetPresentParameters
};

static const recomp_func_t s_vtbl_surface9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    surf_GetContainer, surf_GetDesc, surf_LockRect, surf_UnlockRect, surf_GetDC, surf_ReleaseDC
};

static const recomp_func_t s_vtbl_vb9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    buf_Lock, buf_Unlock, vb_GetDesc
};

static const recomp_func_t s_vtbl_ib9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    buf_Lock, buf_Unlock, ib_GetDesc
};

static const recomp_func_t s_vtbl_tex2d9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    btex_SetLOD, btex_GetLOD, btex_GetLevelCount, btex_SetAutoGenFilterType, btex_GetAutoGenFilterType, btex_GenerateMipSubLevels,
    tex2d_GetLevelDesc, tex2d_GetSurfaceLevel, tex2d_LockRect, tex2d_UnlockRect, tex2d_AddDirtyRect
};

static const recomp_func_t s_vtbl_cube9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    btex_SetLOD, btex_GetLOD, btex_GetLevelCount, btex_SetAutoGenFilterType, btex_GetAutoGenFilterType, btex_GenerateMipSubLevels,
    cube_GetLevelDesc, cube_GetCubeMapSurface, cube_LockRect, cube_UnlockRect, cube_AddDirtyRect
};

static const recomp_func_t s_vtbl_voltex9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    res_GetDevice, res_SetPrivateData, res_GetPrivateData, res_FreePrivateData,
    res_SetPriority, res_GetPriority, res_PreLoad, res_GetType,
    btex_SetLOD, btex_GetLOD, btex_GetLevelCount, btex_SetAutoGenFilterType, btex_GetAutoGenFilterType, btex_GenerateMipSubLevels,
    voltex_GetLevelDesc, voltex_GetVolumeLevel, voltex_LockBox, voltex_UnlockBox, voltex_AddDirtyBox
};

static const recomp_func_t s_vtbl_vdecl9[] = {
    com_QueryInterface, com_AddRef, com_Release, res_GetDevice, vdecl_GetDeclaration
};

static const recomp_func_t s_vtbl_vs9[] = {
    com_QueryInterface, com_AddRef, com_Release, res_GetDevice, shader_GetFunction
};

static const recomp_func_t s_vtbl_ps9[] = {
    com_QueryInterface, com_AddRef, com_Release, res_GetDevice, shader_GetFunction
};

static const recomp_func_t s_vtbl_sb9[] = {
    com_QueryInterface, com_AddRef, com_Release, res_GetDevice, sb_Capture, sb_Apply
};

static const recomp_func_t s_vtbl_query9[] = {
    com_QueryInterface, com_AddRef, com_Release, res_GetDevice,
    qry_GetType, qry_GetDataSize, qry_Issue, qry_GetData
};

static const recomp_func_t s_vtbl_device9[] = {
    com_QueryInterface, com_AddRef, com_Release,
    dev_TestCooperativeLevel, dev_GetAvailableTextureMem, dev_EvictManagedResources,
    dev_GetDirect3D, dev_GetDeviceCaps, dev_GetDisplayMode, dev_GetCreationParameters,
    dev_SetCursorProperties, dev_SetCursorPosition, dev_ShowCursor,
    dev_CreateAdditionalSwapChain, dev_GetSwapChain, dev_GetNumberOfSwapChains,
    dev_Reset, dev_Present, dev_GetBackBuffer, dev_GetRasterStatus,
    dev_SetDialogBoxMode, dev_SetGammaRamp, dev_GetGammaRamp,
    dev_CreateTexture, dev_CreateVolumeTexture, dev_CreateCubeTexture,
    dev_CreateVertexBuffer, dev_CreateIndexBuffer,
    dev_CreateRenderTarget, dev_CreateDepthStencilSurface,
    dev_UpdateSurface, dev_UpdateTexture, dev_GetRenderTargetData, dev_GetFrontBufferData,
    dev_StretchRect, dev_ColorFill, dev_CreateOffscreenPlainSurface,
    dev_SetRenderTarget, dev_GetRenderTarget, dev_SetDepthStencilSurface, dev_GetDepthStencilSurface,
    dev_BeginScene, dev_EndScene, dev_Clear,
    dev_SetTransform, dev_GetTransform, dev_MultiplyTransform,
    dev_SetViewport, dev_GetViewport, dev_SetMaterial, dev_GetMaterial,
    dev_SetLight, dev_GetLight, dev_LightEnable, dev_GetLightEnable,
    dev_SetClipPlane, dev_GetClipPlane,
    dev_SetRenderState, dev_GetRenderState,
    dev_CreateStateBlock, dev_BeginStateBlock, dev_EndStateBlock,
    dev_SetClipStatus, dev_GetClipStatus,
    dev_GetTexture, dev_SetTexture,
    dev_GetTextureStageState, dev_SetTextureStageState,
    dev_GetSamplerState, dev_SetSamplerState,
    dev_ValidateDevice,
    dev_SetPaletteEntries, dev_GetPaletteEntries,
    dev_SetCurrentTexturePalette, dev_GetCurrentTexturePalette,
    dev_SetScissorRect, dev_GetScissorRect,
    dev_SetSoftwareVertexProcessing, dev_GetSoftwareVertexProcessing,
    dev_SetNPatchMode, dev_GetNPatchMode,
    dev_DrawPrimitive, dev_DrawIndexedPrimitive, dev_DrawPrimitiveUP, dev_DrawIndexedPrimitiveUP,
    dev_ProcessVertices, dev_CreateVertexDeclaration, dev_SetVertexDeclaration, dev_GetVertexDeclaration,
    dev_SetFVF, dev_GetFVF,
    dev_CreateVertexShader, dev_SetVertexShader, dev_GetVertexShader,
    dev_SetVertexShaderConstantF, dev_GetVertexShaderConstantF,
    dev_SetVertexShaderConstantI, dev_GetVertexShaderConstantI,
    dev_SetVertexShaderConstantB, dev_GetVertexShaderConstantB,
    dev_SetStreamSource, dev_GetStreamSource,
    dev_SetStreamSourceFreq, dev_GetStreamSourceFreq,
    dev_SetIndices, dev_GetIndices,
    dev_CreatePixelShader, dev_SetPixelShader, dev_GetPixelShader,
    dev_SetPixelShaderConstantF, dev_GetPixelShaderConstantF,
    dev_SetPixelShaderConstantI, dev_GetPixelShaderConstantI,
    dev_SetPixelShaderConstantB, dev_GetPixelShaderConstantB,
    dev_DrawRectPatch, dev_DrawTriPatch, dev_DeletePatch,
    dev_CreateQuery
};

static void d3dxbuf_QueryInterface(void) {
    uint32_t self_va = d3d9_arg32(0);
    uint32_t pp_va   = d3d9_arg32(2);
    d3d9_wrapper_t* w = unwrap_guest(self_va);
    uint32_t* pp = (uint32_t*)g_rw(pp_va, 4u);
    if (!w || w->iface != SKYRECOM_D3D9_IFACE_D3DXBUFFER || !pp) {
        if (pp) *pp = 0u;
        d3d9_ret_stdcall((uint32_t)E_NOINTERFACE, 3);
        return;
    }
    w->guest_refcount++;
    *pp = self_va;
    d3d9_ret_stdcall(0u, 3);
}

typedef struct {
    uint32_t guest_va;
    uint32_t byte_size;
} d3dx_guest_buf_t;

static void d3dxbuf_AddRef(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    uint32_t rc = 0u;
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXBUFFER) {
        bridge_lock();
        rc = ++w->guest_refcount;
        bridge_unlock();
    }
    d3d9_ret_stdcall(rc, 1);
}

static void d3dxbuf_Release(void) {
    uint32_t gva = d3d9_arg32(0);
    uint32_t rc = 0u;
    d3dx_guest_buf_t* free_b = NULL;
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXBUFFER) {
        if (w->guest_refcount > 0u) w->guest_refcount--;
        rc = w->guest_refcount;
        if (rc == 0u) {
            free_b = (d3dx_guest_buf_t*)w->native_obj;
            release_wrapper_resources(w);
        }
    }
    bridge_unlock();
    if (free_b) {
        if (free_b->guest_va != 0u) skyrecom_virtual_free(free_b->guest_va, 0u, MEM_RELEASE);
        free(free_b);
    }
    d3d9_ret_stdcall(rc, 1);
}

static void d3dxbuf_GetBufferPointer(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    uint32_t ptr = 0u;
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXBUFFER && w->native_obj) {
        ptr = ((const d3dx_guest_buf_t*)w->native_obj)->guest_va;
    }
    d3d9_ret_stdcall(ptr, 1);
}

static void d3dxbuf_GetBufferSize(void) {
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    uint32_t sz = 0u;
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXBUFFER && w->native_obj) {
        sz = ((const d3dx_guest_buf_t*)w->native_obj)->byte_size;
    }
    d3d9_ret_stdcall(sz, 1);
}

static uint32_t create_d3dx_guest_buffer(const void* data, size_t byte_size) {
    if (!data || byte_size == 0u) return 0u;
    uint32_t alloc_sz = (uint32_t)((byte_size + 4095u) & ~4095u);
    uint32_t gva = skyrecom_virtual_alloc(0u, alloc_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (gva == 0u) return 0u;
    void* dst = guest_to_host(gva);
    if (!dst) {
        skyrecom_virtual_free(gva, 0u, MEM_RELEASE);
        return 0u;
    }
    memcpy(dst, data, byte_size);
    d3dx_guest_buf_t* b = (d3dx_guest_buf_t*)malloc(sizeof(d3dx_guest_buf_t));
    if (!b) {
        skyrecom_virtual_free(gva, 0u, MEM_RELEASE);
        return 0u;
    }
    b->guest_va = gva;
    b->byte_size = (uint32_t)byte_size;
    uint32_t obj_va = wrap_native_obj(SKYRECOM_D3D9_IFACE_D3DXBUFFER, b);
    if (obj_va == 0u) {
        skyrecom_virtual_free(gva, 0u, MEM_RELEASE);
        free(b);
        return 0u;
    }
    return obj_va;
}

static const recomp_func_t s_vtbl_d3dxbuf[5] = {
    d3dxbuf_QueryInterface, d3dxbuf_AddRef, d3dxbuf_Release,
    d3dxbuf_GetBufferPointer, d3dxbuf_GetBufferSize
};

/* ============================================================================
 * ID3DXEffect COM Bridge (RaceMenu Sculpt / SKSE D3D9 .fx Support)
 * Zero gameplay overhead: lazy-initialized only when a mod calls D3DXCreateEffect.
 * ============================================================================ */
enum {
    FX_PARAM_NONE = 0,
    FX_PARAM_AMBIENT = 1,
    FX_PARAM_DIFFUSE = 2,
    FX_PARAM_SPECULAR = 3,
    FX_PARAM_OPACITY = 4,
    FX_PARAM_ALPHATHRESHOLD = 5,
    FX_PARAM_SPECULARPOWER = 6,
    FX_PARAM_LIGHTCOLOR = 7,
    FX_PARAM_LIGHTPOSITION = 8,
    FX_PARAM_CAMERAPOSITION = 9,
    FX_PARAM_WIREFRAMECOLOR = 10,
    FX_PARAM_TEXTURE = 11,
    FX_PARAM_TIME = 12,
    FX_PARAM_WORLD = 13,
    FX_PARAM_WVP = 14,
    FX_PARAM_TRANSFORM = 15,
    FX_TECH_BASE = 0x100,
    FX_TECH_SPECULAR = 0x101,
    FX_TECH_WIREFRAME = 0x102,
    FX_TECH_NOSPECULAR = 0x103,
    FX_TECH_TEX_SPECULAR = 0x104,
    FX_TECH_TEX_NOSPECULAR = 0x105
};

typedef struct {
    IDirect3DDevice9*       dev;
    IDirect3DVertexShader9* vs_basic;
    IDirect3DVertexShader9* vs_proj_nospec;
    IDirect3DVertexShader9* vs_proj_spec;
    IDirect3DPixelShader9*  ps_notex;
    IDirect3DPixelShader9*  ps_tex;
    IDirect3DBaseTexture9*  mesh_tex;
    /* c0..c3=Transform, c4..c7=World, c8..c11=WVP,
     * c12=(Ambient.rgb, Alpha), c13=(Diffuse.rgb, AlphaThresh), c14=(Specular.rgb, Shininess),
     * c15=(LightColor.rgb, Time), c16=(LightPos.rgb, 0), c17=(CamPos.rgb, 0), c18=(Wireframe.rgb, fLine) */
    float                   consts[19 * 4];
    uint32_t                active_tech;
    uint32_t                active_pass;
    int                     in_begin;
    int                     dirty_consts;
} d3dx_effect_t;

static inline uint32_t fx_f32_bits(float f) { uint32_t u = 0u; memcpy(&u, &f, 4u); return u; }
static inline uint32_t fx_reg_bits(uint32_t t) { return ((t & 7u) << 28) | (((t >> 3) & 3u) << 11); }
static inline uint32_t fx_dst(uint32_t t, uint32_t n, uint32_t mask) {
    return 0x80000000u | fx_reg_bits(t) | (n & 0x7FFu) | ((mask & 0xFu) << 16);
}
static inline uint32_t fx_src(uint32_t t, uint32_t n, uint32_t swiz, int neg) {
    return 0x80000000u | fx_reg_bits(t) | (n & 0x7FFu) | ((swiz & 0xFFu) << 16) | (neg ? 0x01000000u : 0u);
}
#define FX_SWIZ(x,y,z,w) (((uint32_t)(x)) | ((uint32_t)(y) << 2) | ((uint32_t)(z) << 4) | ((uint32_t)(w) << 6))
#define FX_XYZW          FX_SWIZ(0,1,2,3)
#define FX_XXXX          FX_SWIZ(0,0,0,0)
#define FX_YYYY          FX_SWIZ(1,1,1,1)
#define FX_ZZZZ          FX_SWIZ(2,2,2,2)
#define FX_WWWW          FX_SWIZ(3,3,3,3)
#define FX_EMIT(b,n,v)   do { (b)[(n)++] = (uint32_t)(v); } while (0)
#define FX_DCL_U(b,n,u,i,rt,rn) do { FX_EMIT(b,n, 31u | (2u << 24)); FX_EMIT(b,n, 0x80000000u | (u) | ((i) << 16)); FX_EMIT(b,n, fx_dst(rt,rn,0xFu)); } while (0)
#define FX_DCL_P(b,n,rt,rn,m)   do { FX_EMIT(b,n, 31u | (2u << 24)); FX_EMIT(b,n, 0x80000000u); FX_EMIT(b,n, fx_dst(rt,rn,m)); } while (0)
#define FX_DCL_S2D(b,n,sn)      do { FX_EMIT(b,n, 31u | (2u << 24)); FX_EMIT(b,n, 0x80000000u | (2u << 27)); FX_EMIT(b,n, fx_dst(10u,sn,0xFu)); } while (0)
#define FX_DEF(b,n,cn,x,y,z,w)  do { FX_EMIT(b,n, 81u | (5u << 24)); FX_EMIT(b,n, fx_dst(2u,cn,0xFu)); FX_EMIT(b,n, fx_f32_bits(x)); FX_EMIT(b,n, fx_f32_bits(y)); FX_EMIT(b,n, fx_f32_bits(z)); FX_EMIT(b,n, fx_f32_bits(w)); } while (0)
#define FX_OP1(b,n,op,d,s0)        do { FX_EMIT(b,n, (op) | (2u << 24)); FX_EMIT(b,n, d); FX_EMIT(b,n, s0); } while (0)
#define FX_OP2(b,n,op,d,s0,s1)     do { FX_EMIT(b,n, (op) | (3u << 24)); FX_EMIT(b,n, d); FX_EMIT(b,n, s0); FX_EMIT(b,n, s1); } while (0)
#define FX_OP3(b,n,op,d,s0,s1,s2)  do { FX_EMIT(b,n, (op) | (4u << 24)); FX_EMIT(b,n, d); FX_EMIT(b,n, s0); FX_EMIT(b,n, s1); FX_EMIT(b,n, s2); } while (0)

__attribute__((cold, noinline))
static int fx_build_shaders(d3dx_effect_t* fx) {
    uint32_t bc[256];
    uint32_t n = 0u;
    /* 1. vs_2_0 Basic(fLine = c18.w): wireframe overlay shader */
    FX_EMIT(bc, n, 0xFFFE0200u);
    FX_DCL_U(bc, n, 0u, 0u, 1u, 0u);  /* v0 = POSITION0 */
    FX_DCL_U(bc, n, 5u, 0u, 1u, 2u);  /* v2 = TEXCOORD0 */
    FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 1u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 0u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 2u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 1u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 4u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 2u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 8u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 3u, FX_XYZW, 0));
    FX_OP2(bc, n, 5u, fx_dst(0u, 0u, 7u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 18u, FX_WWWW, 0));
    FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 1u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 8u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 2u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 9u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 4u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 10u, FX_XYZW, 0));
    FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 8u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 11u, FX_XYZW, 0));
    FX_OP1(bc, n, 1u, fx_dst(6u, 0u, 3u), fx_src(1u, 2u, FX_XYZW, 0));
    FX_OP1(bc, n, 1u, fx_dst(5u, 0u, 7u), fx_src(2u, 18u, FX_XYZW, 0));
    FX_OP1(bc, n, 1u, fx_dst(5u, 0u, 8u), fx_src(2u, 12u, FX_WWWW, 0));
    FX_EMIT(bc, n, 0x0000FFFFu);
    if (FAILED(fx->dev->lpVtbl->CreateVertexShader(fx->dev, (const DWORD*)bc, &fx->vs_basic))) return -1;

    /* 2 & 3. vs_2_0 Projection(bSpecular = 0 / 1) */
    for (int spec = 0; spec < 2; ++spec) {
        n = 0u;
        FX_EMIT(bc, n, 0xFFFE0200u);
        FX_DEF(bc, n, 20u, 0.0f, 1.0f, 0.0001f, 2.0f);
        FX_DCL_U(bc, n, 0u, 0u, 1u, 0u);  /* v0 = POSITION0 */
        FX_DCL_U(bc, n, 3u, 0u, 1u, 1u);  /* v1 = NORMAL0 */
        FX_DCL_U(bc, n, 5u, 0u, 1u, 2u);  /* v2 = TEXCOORD0 */
        FX_DCL_U(bc, n, 10u, 0u, 1u, 3u); /* v3 = COLOR0 */
        /* r0 = mul(v0, g_mTransform) */
        FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 1u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 0u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 2u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 1u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 4u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 2u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(0u, 0u, 8u), fx_src(1u, 0u, FX_XYZW, 0), fx_src(2u, 3u, FX_XYZW, 0));
        /* oPos = mul(r0, g_mWorldViewProjection) */
        FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 1u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 8u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 2u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 9u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 4u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 10u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(4u, 0u, 8u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 11u, FX_XYZW, 0));
        /* r1.xyz = vPosWorld = mul(r0, g_mWorld) */
        FX_OP2(bc, n, 9u, fx_dst(0u, 1u, 1u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 4u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(0u, 1u, 2u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 5u, FX_XYZW, 0));
        FX_OP2(bc, n, 9u, fx_dst(0u, 1u, 4u), fx_src(0u, 0u, FX_XYZW, 0), fx_src(2u, 6u, FX_XYZW, 0));
        /* r2.xyz = normalize(mul(vNormal, (float3x3)g_mWorld)) */
        FX_OP2(bc, n, 8u, fx_dst(0u, 2u, 1u), fx_src(1u, 1u, FX_XYZW, 0), fx_src(2u, 4u, FX_XYZW, 0));
        FX_OP2(bc, n, 8u, fx_dst(0u, 2u, 2u), fx_src(1u, 1u, FX_XYZW, 0), fx_src(2u, 5u, FX_XYZW, 0));
        FX_OP2(bc, n, 8u, fx_dst(0u, 2u, 4u), fx_src(1u, 1u, FX_XYZW, 0), fx_src(2u, 6u, FX_XYZW, 0));
        FX_OP2(bc, n, 8u, fx_dst(0u, 3u, 1u), fx_src(0u, 2u, FX_XYZW, 0), fx_src(0u, 2u, FX_XYZW, 0));
        FX_OP2(bc, n, 2u, fx_dst(0u, 3u, 1u), fx_src(0u, 3u, FX_XXXX, 0), fx_src(2u, 20u, FX_ZZZZ, 0));
        FX_OP1(bc, n, 7u, fx_dst(0u, 3u, 1u), fx_src(0u, 3u, FX_XXXX, 0));
        FX_OP2(bc, n, 5u, fx_dst(0u, 2u, 7u), fx_src(0u, 2u, FX_XYZW, 0), fx_src(0u, 3u, FX_XXXX, 0));
        /* r3.xyz = vLight = normalize(g_vLightPosition - r1.xyz) */
        FX_OP2(bc, n, 2u, fx_dst(0u, 3u, 7u), fx_src(2u, 16u, FX_XYZW, 0), fx_src(0u, 1u, FX_XYZW, 1));
        FX_OP2(bc, n, 8u, fx_dst(0u, 4u, 1u), fx_src(0u, 3u, FX_XYZW, 0), fx_src(0u, 3u, FX_XYZW, 0));
        FX_OP2(bc, n, 2u, fx_dst(0u, 4u, 1u), fx_src(0u, 4u, FX_XXXX, 0), fx_src(2u, 20u, FX_ZZZZ, 0));
        FX_OP1(bc, n, 7u, fx_dst(0u, 4u, 1u), fx_src(0u, 4u, FX_XXXX, 0));
        FX_OP2(bc, n, 5u, fx_dst(0u, 3u, 7u), fx_src(0u, 3u, FX_XYZW, 0), fx_src(0u, 4u, FX_XXXX, 0));
        /* r4.x = dot(r3, r2); save unclamped in r4.z; clamp r4.x to [0, 1] */
        FX_OP2(bc, n, 8u, fx_dst(0u, 4u, 5u), fx_src(0u, 3u, FX_XYZW, 0), fx_src(0u, 2u, FX_XYZW, 0));
        FX_OP2(bc, n, 11u, fx_dst(0u, 4u, 1u), fx_src(0u, 4u, FX_XXXX, 0), fx_src(2u, 20u, FX_XXXX, 0));
        FX_OP2(bc, n, 10u, fx_dst(0u, 4u, 1u), fx_src(0u, 4u, FX_XXXX, 0), fx_src(2u, 20u, FX_YYYY, 0));
        /* r5.xyz = LightColor * Ambient + LightColor * Diffuse * r4.x */
        FX_OP2(bc, n, 5u, fx_dst(0u, 5u, 7u), fx_src(2u, 15u, FX_XYZW, 0), fx_src(2u, 12u, FX_XYZW, 0));
        FX_OP2(bc, n, 5u, fx_dst(0u, 6u, 7u), fx_src(2u, 15u, FX_XYZW, 0), fx_src(2u, 13u, FX_XYZW, 0));
        FX_OP3(bc, n, 4u, fx_dst(0u, 5u, 7u), fx_src(0u, 6u, FX_XYZW, 0), fx_src(0u, 4u, FX_XXXX, 0), fx_src(0u, 5u, FX_XYZW, 0));
        if (spec) {
            /* r6.xyz = vCamera = normalize(r1 - g_vCameraPosition) */
            FX_OP2(bc, n, 2u, fx_dst(0u, 6u, 7u), fx_src(0u, 1u, FX_XYZW, 0), fx_src(2u, 17u, FX_XYZW, 1));
            FX_OP2(bc, n, 8u, fx_dst(0u, 4u, 2u), fx_src(0u, 6u, FX_XYZW, 0), fx_src(0u, 6u, FX_XYZW, 0));
            FX_OP2(bc, n, 2u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0), fx_src(2u, 20u, FX_ZZZZ, 0));
            FX_OP1(bc, n, 7u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0));
            FX_OP2(bc, n, 5u, fx_dst(0u, 6u, 7u), fx_src(0u, 6u, FX_XYZW, 0), fx_src(0u, 4u, FX_YYYY, 0));
            /* r7.xyz = reflect(r3, r2) = r3 - (2 * r4.z) * r2 */
            FX_OP2(bc, n, 5u, fx_dst(0u, 4u, 8u), fx_src(0u, 4u, FX_ZZZZ, 0), fx_src(2u, 20u, FX_WWWW, 0));
            FX_OP3(bc, n, 4u, fx_dst(0u, 7u, 7u), fx_src(0u, 2u, FX_XYZW, 1), fx_src(0u, 4u, FX_WWWW, 0), fx_src(0u, 3u, FX_XYZW, 0));
            /* r4.y = pow(saturate(dot(r7, r6)), Shininess) */
            FX_OP2(bc, n, 8u, fx_dst(0u, 4u, 2u), fx_src(0u, 7u, FX_XYZW, 0), fx_src(0u, 6u, FX_XYZW, 0));
            FX_OP2(bc, n, 11u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0), fx_src(2u, 20u, FX_ZZZZ, 0));
            FX_OP2(bc, n, 10u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0), fx_src(2u, 20u, FX_YYYY, 0));
            FX_OP1(bc, n, 15u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0));
            FX_OP2(bc, n, 5u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0), fx_src(2u, 14u, FX_WWWW, 0));
            FX_OP1(bc, n, 14u, fx_dst(0u, 4u, 2u), fx_src(0u, 4u, FX_YYYY, 0));
            FX_OP3(bc, n, 4u, fx_dst(0u, 5u, 7u), fx_src(2u, 14u, FX_XYZW, 0), fx_src(0u, 4u, FX_YYYY, 0), fx_src(0u, 5u, FX_XYZW, 0));
        }
        FX_OP1(bc, n, 1u, fx_dst(0u, 5u, 8u), fx_src(2u, 12u, FX_WWWW, 0));
        FX_OP2(bc, n, 5u, fx_dst(5u, 0u, 0xFu), fx_src(0u, 5u, FX_XYZW, 0), fx_src(1u, 3u, FX_XYZW, 0));
        FX_OP1(bc, n, 1u, fx_dst(6u, 0u, 3u), fx_src(1u, 2u, FX_XYZW, 0));
        FX_EMIT(bc, n, 0x0000FFFFu);
        IDirect3DVertexShader9** dst_vs = spec ? &fx->vs_proj_spec : &fx->vs_proj_nospec;
        if (FAILED(fx->dev->lpVtbl->CreateVertexShader(fx->dev, (const DWORD*)bc, dst_vs))) return -1;
    }

    /* 4. ps_2_0 Lighting(false): mov oC0, v0 */
    n = 0u;
    FX_EMIT(bc, n, 0xFFFF0200u);
    FX_DCL_P(bc, n, 1u, 0u, 0xFu);
    FX_OP1(bc, n, 1u, fx_dst(8u, 0u, 0xFu), fx_src(1u, 0u, FX_XYZW, 0));
    FX_EMIT(bc, n, 0x0000FFFFu);
    if (FAILED(fx->dev->lpVtbl->CreatePixelShader(fx->dev, (const DWORD*)bc, &fx->ps_notex))) return -1;

    /* 5. ps_2_0 Lighting(true): texld r0, t0, s0; mul r0, v0, r0; mov oC0, r0 */
    n = 0u;
    FX_EMIT(bc, n, 0xFFFF0200u);
    FX_DCL_P(bc, n, 1u, 0u, 0xFu);
    FX_DCL_P(bc, n, 3u, 0u, 3u);
    FX_DCL_S2D(bc, n, 0u);
    FX_OP2(bc, n, 66u, fx_dst(0u, 0u, 0xFu), fx_src(3u, 0u, FX_XYZW, 0), fx_src(10u, 0u, FX_XYZW, 0));
    FX_OP2(bc, n, 5u, fx_dst(0u, 0u, 0xFu), fx_src(1u, 0u, FX_XYZW, 0), fx_src(0u, 0u, FX_XYZW, 0));
    FX_OP1(bc, n, 1u, fx_dst(8u, 0u, 0xFu), fx_src(0u, 0u, FX_XYZW, 0));
    FX_EMIT(bc, n, 0x0000FFFFu);
    if (FAILED(fx->dev->lpVtbl->CreatePixelShader(fx->dev, (const DWORD*)bc, &fx->ps_tex))) return -1;
    return 0;
}

static int fx_ascii_ieq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static uint32_t fx_lookup_param_name(const char* name) {
    if (!name || !*name) return FX_PARAM_NONE;
    if (fx_ascii_ieq(name, "Ambient") || fx_ascii_ieq(name, "g_vMaterialAmbient")) return FX_PARAM_AMBIENT;
    if (fx_ascii_ieq(name, "Diffuse") || fx_ascii_ieq(name, "g_vMaterialDiffuse")) return FX_PARAM_DIFFUSE;
    if (fx_ascii_ieq(name, "Specular") || fx_ascii_ieq(name, "g_vMaterialSpecular")) return FX_PARAM_SPECULAR;
    if (fx_ascii_ieq(name, "Opacity") || fx_ascii_ieq(name, "g_fMaterialAlpha")) return FX_PARAM_OPACITY;
    if (fx_ascii_ieq(name, "AlphaThreshold") || fx_ascii_ieq(name, "g_fMaterialAlphaThreshold")) return FX_PARAM_ALPHATHRESHOLD;
    if (fx_ascii_ieq(name, "SpecularPower") || fx_ascii_ieq(name, "g_nMaterialShininess")) return FX_PARAM_SPECULARPOWER;
    if (fx_ascii_ieq(name, "LightColor") || fx_ascii_ieq(name, "g_vLightColor")) return FX_PARAM_LIGHTCOLOR;
    if (fx_ascii_ieq(name, "LightPosition") || fx_ascii_ieq(name, "g_vLightPosition")) return FX_PARAM_LIGHTPOSITION;
    if (fx_ascii_ieq(name, "CameraPosition") || fx_ascii_ieq(name, "g_vCameraPosition")) return FX_PARAM_CAMERAPOSITION;
    if (fx_ascii_ieq(name, "WireframeColor") || fx_ascii_ieq(name, "g_vWireframe")) return FX_PARAM_WIREFRAMECOLOR;
    if (fx_ascii_ieq(name, "Texture") || fx_ascii_ieq(name, "g_MeshTexture")) return FX_PARAM_TEXTURE;
    if (fx_ascii_ieq(name, "Time") || fx_ascii_ieq(name, "g_fTime")) return FX_PARAM_TIME;
    if (fx_ascii_ieq(name, "World") || fx_ascii_ieq(name, "g_mWorld")) return FX_PARAM_WORLD;
    if (fx_ascii_ieq(name, "WorldViewProjection") || fx_ascii_ieq(name, "g_mWorldViewProjection")) return FX_PARAM_WVP;
    if (fx_ascii_ieq(name, "Transform") || fx_ascii_ieq(name, "g_mTransform")) return FX_PARAM_TRANSFORM;
    return FX_PARAM_NONE;
}

static uint32_t fx_lookup_tech_name(const char* name) {
    if (!name || !*name) return FX_TECH_SPECULAR;
    if (fx_ascii_ieq(name, "Wireframe")) return FX_TECH_WIREFRAME;
    if (fx_ascii_ieq(name, "Specular")) return FX_TECH_SPECULAR;
    if (fx_ascii_ieq(name, "NoSpecular")) return FX_TECH_NOSPECULAR;
    if (fx_ascii_ieq(name, "TexturedSpecular")) return FX_TECH_TEX_SPECULAR;
    if (fx_ascii_ieq(name, "TexturedNoSpecular")) return FX_TECH_TEX_NOSPECULAR;
    return 0u;
}

static uint32_t fx_resolve_handle(uint32_t h) {
    if (h >= 1u && h <= 15u) return h;
    if (h >= 0x101u && h <= 0x105u) return h;
    if (h >= 0x00400000u) {
        const char* s = (const char*)g_ro(h, 2u);
        if (s) {
            uint32_t p = fx_lookup_param_name(s);
            if (p) return p;
            return fx_lookup_tech_name(s);
        }
    }
    return 0u;
}

static void fx_set_matrix_slot(d3dx_effect_t* fx, uint32_t base_reg, const float* m, int transpose) {
    float* dst = &fx->consts[base_reg * 4u];
    if (transpose) {
        /* Transpose row-major D3DXMATRIX into 4 column vectors for dp4 mul(v, M) */
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                dst[c * 4 + r] = m[r * 4 + c];
            }
        }
    } else {
        memcpy(dst, m, 64u);
    }
    fx->dirty_consts = 1;
}

static void fx_upload_consts(d3dx_effect_t* fx) {
    if (!fx || !fx->dev) return;
    fx->dev->lpVtbl->SetVertexShaderConstantF(fx->dev, 0u, fx->consts, 19u);
    if (s_sc.dev == fx->dev) {
        memcpy(s_sc.vsc_bits, fx->consts, 19u * 4u * sizeof(float));
        s_sc.vsc_valid_mask[0] |= 0x7FFFFULL;
        s_sc.vsc_dirty_lo = (uint16_t)D3D9_CACHE_MAX_VS_CONST;
        s_sc.vsc_dirty_hi = 0u;
    }
    fx->dirty_consts = 0;
}

static void fx_bind_pass(d3dx_effect_t* fx, uint32_t pass) {
    if (!fx || !fx->dev) return;
    if (s_sc.dev == fx->dev) d3d9_sc_flush_dirty_consts(fx->dev);
    fx->active_pass = pass;
    float fLine = 1.0f;
    IDirect3DVertexShader9* vs = fx->vs_proj_spec;
    IDirect3DPixelShader9*  ps = fx->ps_notex;
    int bind_tex = 0;
    switch (fx->active_tech) {
    case FX_TECH_WIREFRAME:
        vs = fx->vs_basic;
        ps = fx->ps_notex;
        fLine = (pass == 0u) ? 1.000f : (pass == 1u ? 1.002f : 1.004f);
        break;
    case FX_TECH_NOSPECULAR:
        vs = fx->vs_proj_nospec;
        ps = fx->ps_notex;
        break;
    case FX_TECH_TEX_SPECULAR:
        vs = fx->vs_proj_spec;
        ps = fx->ps_tex;
        bind_tex = 1;
        break;
    case FX_TECH_TEX_NOSPECULAR:
        vs = fx->vs_proj_nospec;
        ps = fx->ps_tex;
        bind_tex = 1;
        break;
    case FX_TECH_SPECULAR:
    default:
        vs = fx->vs_proj_spec;
        ps = fx->ps_notex;
        break;
    }
    if (fx->consts[18 * 4 + 3] != fLine) {
        fx->consts[18 * 4 + 3] = fLine;
        fx->dirty_consts = 1;
    }
    fx->dev->lpVtbl->SetVertexShader(fx->dev, vs);
    fx->dev->lpVtbl->SetPixelShader(fx->dev, ps);
    if (bind_tex) {
        fx->dev->lpVtbl->SetTexture(fx->dev, 0u, fx->mesh_tex);
        fx->dev->lpVtbl->SetSamplerState(fx->dev, 0u, D3DSAMP_MAGFILTER, 2u /* LINEAR */);
        fx->dev->lpVtbl->SetSamplerState(fx->dev, 0u, D3DSAMP_MINFILTER, 2u /* LINEAR */);
        fx->dev->lpVtbl->SetSamplerState(fx->dev, 0u, D3DSAMP_MIPFILTER, 2u /* LINEAR */);
        fx->dev->lpVtbl->SetSamplerState(fx->dev, 0u, D3DSAMP_ADDRESSU, 1u /* WRAP */);
        fx->dev->lpVtbl->SetSamplerState(fx->dev, 0u, D3DSAMP_ADDRESSV, 1u /* WRAP */);
    }
    fx_upload_consts(fx);
    if (s_sc.dev == fx->dev) {
        s_sc.vs_valid = 0; s_sc.ps_valid = 0;
        if (bind_tex) { s_sc.tex_valid[0] = 0; memset(s_sc.ss_valid[0], 0, sizeof(s_sc.ss_valid[0])); }
    }
}

static d3dx_effect_t* unwrap_d3dx_effect(uint32_t gva) {
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (!w || w->iface != SKYRECOM_D3D9_IFACE_D3DXEFFECT) return NULL;
    return (d3dx_effect_t*)w->native_obj;
}

static void fx_QueryInterface(void) {
    uint32_t gva = d3d9_arg32(0);
    uint32_t* ppv = (uint32_t*)g_rw(d3d9_arg32(2), 4u);
    if (!ppv) { d3d9_ret_stdcall(0x80004003u /* E_POINTER */, 3); return; }
    if (!unwrap_d3dx_effect(gva)) { *ppv = 0u; d3d9_ret_stdcall((uint32_t)E_NOINTERFACE, 3); return; }
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (w) w->guest_refcount++;
    bridge_unlock();
    *ppv = gva;
    d3d9_ret_stdcall(0u, 3);
}
static void fx_AddRef(void) {
    uint32_t rc = 0u;
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(d3d9_arg32(0));
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXEFFECT) rc = ++w->guest_refcount;
    bridge_unlock();
    d3d9_ret_stdcall(rc, 1);
}
static void fx_Release(void) {
    uint32_t gva = d3d9_arg32(0);
    uint32_t rc = 0u;
    d3dx_effect_t* dead = NULL;
    bridge_lock();
    d3d9_wrapper_t* w = unwrap_guest(gva);
    if (w && w->iface == SKYRECOM_D3D9_IFACE_D3DXEFFECT) {
        if (w->guest_refcount > 0u) w->guest_refcount--;
        rc = w->guest_refcount;
        if (rc == 0u) {
            dead = (d3dx_effect_t*)w->native_obj;
            release_wrapper_resources(w);
        }
    }
    bridge_unlock();
    if (dead) {
        if (dead->vs_basic)       dead->vs_basic->lpVtbl->Release(dead->vs_basic);
        if (dead->vs_proj_nospec) dead->vs_proj_nospec->lpVtbl->Release(dead->vs_proj_nospec);
        if (dead->vs_proj_spec)   dead->vs_proj_spec->lpVtbl->Release(dead->vs_proj_spec);
        if (dead->ps_notex)       dead->ps_notex->lpVtbl->Release(dead->ps_notex);
        if (dead->ps_tex)         dead->ps_tex->lpVtbl->Release(dead->ps_tex);
        if (dead->mesh_tex)       dead->mesh_tex->lpVtbl->Release(dead->mesh_tex);
        if (dead->dev)            dead->dev->lpVtbl->Release(dead->dev);
        free(dead);
    }
    d3d9_ret_stdcall(rc, 1);
}
static void fx_GetDesc(void) {
    uint32_t* d = (uint32_t*)g_rw(d3d9_arg32(1), 16u);
    if (d) { d[0] = 0u; d[1] = 15u; d[2] = 5u; d[3] = 0u; }
    d3d9_ret_stdcall(d ? 0u : (uint32_t)D3DERR_INVALIDCALL, 2);
}
static void fx_GetParamByName(void) {
    const char* name = (const char*)g_ro(d3d9_arg32(2), 1u);
    d3d9_ret_stdcall(fx_lookup_param_name(name), 3);
}
static void fx_GetParamBySemantic(void) {
    const char* sem = (const char*)g_ro(d3d9_arg32(2), 1u);
    d3d9_ret_stdcall(fx_lookup_param_name(sem), 3);
}
static void fx_GetTechniqueByName(void) {
    const char* name = (const char*)g_ro(d3d9_arg32(1), 1u);
    d3d9_ret_stdcall(fx_lookup_tech_name(name), 2);
}
static void fx_GetTechnique(void) {
    uint32_t idx = d3d9_arg32(1);
    d3d9_ret_stdcall(idx < 5u ? (FX_TECH_SPECULAR + idx) : 0u, 2);
}
static void fx_SetFloat_impl(d3dx_effect_t* fx, uint32_t p, float v) {
    switch (p) {
    case FX_PARAM_OPACITY:        fx->consts[12 * 4 + 3] = v; fx->dirty_consts = 1; break;
    case FX_PARAM_ALPHATHRESHOLD: fx->consts[13 * 4 + 3] = v; fx->dirty_consts = 1; break;
    case FX_PARAM_SPECULARPOWER:  fx->consts[14 * 4 + 3] = v; fx->dirty_consts = 1; break;
    case FX_PARAM_TIME:           fx->consts[15 * 4 + 3] = v; fx->dirty_consts = 1; break;
    default: break;
    }
}
static void fx_SetVec_impl(d3dx_effect_t* fx, uint32_t p, const float* v, uint32_t n) {
    uint32_t reg = 0u;
    switch (p) {
    case FX_PARAM_AMBIENT:        reg = 12u; break;
    case FX_PARAM_DIFFUSE:        reg = 13u; break;
    case FX_PARAM_SPECULAR:       reg = 14u; break;
    case FX_PARAM_LIGHTCOLOR:     reg = 15u; break;
    case FX_PARAM_LIGHTPOSITION:  reg = 16u; break;
    case FX_PARAM_CAMERAPOSITION: reg = 17u; break;
    case FX_PARAM_WIREFRAMECOLOR: reg = 18u; break;
    default: return;
    }
    uint32_t cnt = (n > 3u) ? 3u : n;
    for (uint32_t i = 0u; i < cnt; ++i) fx->consts[reg * 4u + i] = v[i];
    fx->dirty_consts = 1;
}
static void fx_SetValue(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    uint32_t bytes = d3d9_arg32(3);
    const void* src = bytes ? g_ro(d3d9_arg32(2), bytes) : NULL;
    if (fx && p && src) {
        if (bytes == 64u && (p == FX_PARAM_WORLD || p == FX_PARAM_WVP || p == FX_PARAM_TRANSFORM)) {
            uint32_t reg = (p == FX_PARAM_TRANSFORM) ? 0u : (p == FX_PARAM_WORLD ? 4u : 8u);
            fx_set_matrix_slot(fx, reg, (const float*)src, 1);
        } else if (bytes == 4u && p == FX_PARAM_SPECULARPOWER) {
            int32_t iv = 32; memcpy(&iv, src, 4u);
            fx_SetFloat_impl(fx, p, (float)iv);
        } else if (bytes == 4u) {
            float fv = 0.0f; memcpy(&fv, src, 4u);
            fx_SetFloat_impl(fx, p, fv);
        } else if (bytes >= 12u) {
            fx_SetVec_impl(fx, p, (const float*)src, bytes / 4u);
        }
    }
    d3d9_ret_stdcall(0u, 4);
}
static void fx_SetInt(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    int32_t iv = (int32_t)d3d9_arg32(2);
    if (fx && p) fx_SetFloat_impl(fx, p, (float)iv);
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetFloat(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    uint32_t bits = d3d9_arg32(2);
    float fv = 0.0f; memcpy(&fv, &bits, 4u);
    if (fx && p) fx_SetFloat_impl(fx, p, fv);
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetFloatArray(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    uint32_t cnt = d3d9_arg32(3);
    const float* arr = cnt ? (const float*)g_ro(d3d9_arg32(2), cnt * 4u) : NULL;
    if (fx && p && arr) {
        if (cnt == 1u) fx_SetFloat_impl(fx, p, arr[0]);
        else fx_SetVec_impl(fx, p, arr, cnt);
    }
    d3d9_ret_stdcall(0u, 4);
}
static void fx_SetVector(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    const float* v = (const float*)g_ro(d3d9_arg32(2), 16u);
    if (fx && p && v) fx_SetVec_impl(fx, p, v, 4u);
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetMatrix(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    const float* m = (const float*)g_ro(d3d9_arg32(2), 64u);
    if (fx && m) {
        if (p == FX_PARAM_TRANSFORM)      fx_set_matrix_slot(fx, 0u, m, 1);
        else if (p == FX_PARAM_WORLD)     fx_set_matrix_slot(fx, 4u, m, 1);
        else if (p == FX_PARAM_WVP)       fx_set_matrix_slot(fx, 8u, m, 1);
    }
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetMatrixTranspose(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t p = fx_resolve_handle(d3d9_arg32(1));
    const float* m = (const float*)g_ro(d3d9_arg32(2), 64u);
    if (fx && m) {
        if (p == FX_PARAM_TRANSFORM)      fx_set_matrix_slot(fx, 0u, m, 0);
        else if (p == FX_PARAM_WORLD)     fx_set_matrix_slot(fx, 4u, m, 0);
        else if (p == FX_PARAM_WVP)       fx_set_matrix_slot(fx, 8u, m, 0);
    }
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetTexture(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t tex_gva = d3d9_arg32(2);
    if (fx) {
        IDirect3DBaseTexture9* next = tex_gva ? (IDirect3DBaseTexture9*)unwrap_native(tex_gva) : NULL;
        if (next != fx->mesh_tex) {
            if (next) next->lpVtbl->AddRef(next);
            if (fx->mesh_tex) fx->mesh_tex->lpVtbl->Release(fx->mesh_tex);
            fx->mesh_tex = next;
        }
    }
    d3d9_ret_stdcall(0u, 3);
}
static void fx_SetTechnique(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t th = fx_resolve_handle(d3d9_arg32(1));
    if (fx && th >= FX_TECH_SPECULAR && th <= FX_TECH_TEX_NOSPECULAR) {
        fx->active_tech = th;
    }
    d3d9_ret_stdcall(0u, 2);
}
static void fx_GetCurrentTechnique(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    d3d9_ret_stdcall(fx ? fx->active_tech : 0u, 1);
}
static void fx_Begin(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t* pPasses = (uint32_t*)g_rw(d3d9_arg32(1), 4u);
    if (fx) {
        fx->in_begin = 1;
        if (pPasses) *pPasses = (fx->active_tech == FX_TECH_WIREFRAME) ? 3u : 1u;
    } else if (pPasses) {
        *pPasses = 0u;
    }
    d3d9_ret_stdcall(fx ? 0u : (uint32_t)D3DERR_INVALIDCALL, 3);
}
static void fx_BeginPass(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t pass = d3d9_arg32(1);
    if (fx) fx_bind_pass(fx, pass);
    d3d9_ret_stdcall(fx ? 0u : (uint32_t)D3DERR_INVALIDCALL, 2);
}
static void fx_CommitChanges(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    if (fx && fx->dirty_consts) fx_upload_consts(fx);
    d3d9_ret_stdcall(0u, 1);
}
static void fx_EndPass(void) { d3d9_ret_stdcall(0u, 1); }
static void fx_End(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    if (fx) fx->in_begin = 0;
    d3d9_ret_stdcall(0u, 1);
}
static void fx_GetDevice(void) {
    d3dx_effect_t* fx = unwrap_d3dx_effect(d3d9_arg32(0));
    uint32_t* pp = (uint32_t*)g_rw(d3d9_arg32(1), 4u);
    if (!fx || !fx->dev || !pp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2); return; }
    fx->dev->lpVtbl->AddRef(fx->dev);
    *pp = wrap_native_obj(SKYRECOM_D3D9_IFACE_DEVICE9, fx->dev);
    d3d9_ret_stdcall(*pp ? 0u : (uint32_t)E_OUTOFMEMORY, 2);
}
static void fx_noop_1(void) { d3d9_ret_stdcall(0u, 1); }
static void fx_noop_2(void) { d3d9_ret_stdcall(0u, 2); }
static void fx_noop_3(void) { d3d9_ret_stdcall(0u, 3); }
static void fx_noop_4(void) { d3d9_ret_stdcall(0u, 4); }
static void fx_noop_5(void) { d3d9_ret_stdcall(0u, 5); }
static void fx_IsParameterUsed(void) { d3d9_ret_stdcall(1u, 3); }

/* Official 79-slot DirectX 9 ID3DXEffect (IUnknown[3] + ID3DXBaseEffect[54] + ID3DXEffect[22]) */
static const recomp_func_t s_vtbl_d3dxeffect[79] = {
    /*  0..2  IUnknown */
    fx_QueryInterface, fx_AddRef, fx_Release,
    /*  3..7  GetDesc / Get*Desc */
    fx_GetDesc, fx_noop_3, fx_noop_3, fx_noop_3, fx_noop_3,
    /*  8..19 Handle lookups */
    fx_noop_3, fx_GetParamByName, fx_GetParamBySemantic, fx_noop_3,
    fx_GetTechnique, fx_GetTechniqueByName, fx_noop_3, fx_noop_3,
    fx_noop_2, fx_noop_2, fx_noop_3, fx_noop_3,
    /* 20..25 Value / Bool */
    fx_SetValue, fx_noop_4, fx_noop_3, fx_noop_3, fx_noop_4, fx_noop_4,
    /* 26..29 Int */
    fx_SetInt, fx_noop_3, fx_noop_4, fx_noop_4,
    /* 30..33 Float */
    fx_SetFloat, fx_noop_3, fx_SetFloatArray, fx_noop_4,
    /* 34..37 Vector */
    fx_SetVector, fx_noop_3, fx_noop_4, fx_noop_4,
    /* 38..49 Matrix / MatrixTranspose */
    fx_SetMatrix, fx_noop_3, fx_noop_4, fx_noop_4, fx_noop_4, fx_noop_4,
    fx_SetMatrixTranspose, fx_noop_3, fx_noop_4, fx_noop_4, fx_noop_4, fx_noop_4,
    /* 50..56 String / Texture / Shaders / ArrayRange */
    fx_noop_3, fx_noop_3, fx_SetTexture, fx_noop_3, fx_noop_3, fx_noop_3, fx_noop_4,
    /* 57..62 ID3DXEffect: Pool / Technique / Validate */
    fx_noop_2, fx_SetTechnique, fx_GetCurrentTechnique, fx_noop_2, fx_noop_3, fx_IsParameterUsed,
    /* 63..78 ID3DXEffect: Begin / Pass / Commit / Device / Lost / Reset / ParamBlock / Clone / RawValue */
    fx_Begin, fx_BeginPass, fx_CommitChanges, fx_EndPass, fx_End,
    fx_GetDevice, fx_noop_1, fx_noop_1, fx_noop_2, fx_noop_2,
    fx_noop_1, fx_noop_1, fx_noop_2, fx_noop_2, fx_noop_3, fx_noop_5
};
_Static_assert(sizeof(s_vtbl_d3dxeffect) / sizeof(recomp_func_t) == 79u, "ID3DXEffect must have 79 methods");

_Static_assert(sizeof(s_vtbl_d3d9)      / sizeof(recomp_func_t) == 17u,  "IDirect3D9 must have 17 methods");
_Static_assert(sizeof(s_vtbl_d3dxbuf)   / sizeof(recomp_func_t) == 5u,   "ID3DXBuffer must have 5 methods");
_Static_assert(sizeof(s_vtbl_volume9)    / sizeof(recomp_func_t) == 11u,  "IDirect3DVolume9 must have 11 methods");
_Static_assert(sizeof(s_vtbl_swapchain9) / sizeof(recomp_func_t) == 10u,  "IDirect3DSwapChain9 must have 10 methods");
_Static_assert(sizeof(s_vtbl_surface9)   / sizeof(recomp_func_t) == 17u,  "IDirect3DSurface9 must have 17 methods");
_Static_assert(sizeof(s_vtbl_vb9)        / sizeof(recomp_func_t) == 14u,  "IDirect3DVertexBuffer9 must have 14 methods");
_Static_assert(sizeof(s_vtbl_ib9)        / sizeof(recomp_func_t) == 14u,  "IDirect3DIndexBuffer9 must have 14 methods");
_Static_assert(sizeof(s_vtbl_tex2d9)     / sizeof(recomp_func_t) == 22u,  "IDirect3DTexture9 must have 22 methods");
_Static_assert(sizeof(s_vtbl_cube9)      / sizeof(recomp_func_t) == 22u,  "IDirect3DCubeTexture9 must have 22 methods");
_Static_assert(sizeof(s_vtbl_voltex9)    / sizeof(recomp_func_t) == 22u,  "IDirect3DVolumeTexture9 must have 22 methods");
_Static_assert(sizeof(s_vtbl_vdecl9)     / sizeof(recomp_func_t) == 5u,   "IDirect3DVertexDeclaration9 must have 5 methods");
_Static_assert(sizeof(s_vtbl_vs9)        / sizeof(recomp_func_t) == 5u,   "IDirect3DVertexShader9 must have 5 methods");
_Static_assert(sizeof(s_vtbl_ps9)        / sizeof(recomp_func_t) == 5u,   "IDirect3DPixelShader9 must have 5 methods");
_Static_assert(sizeof(s_vtbl_sb9)        / sizeof(recomp_func_t) == 6u,   "IDirect3DStateBlock9 must have 6 methods");
_Static_assert(sizeof(s_vtbl_query9)     / sizeof(recomp_func_t) == 8u,   "IDirect3DQuery9 must have 8 methods");
_Static_assert(sizeof(s_vtbl_device9)    / sizeof(recomp_func_t) == 119u, "IDirect3DDevice9 must have 119 methods");

static int register_vtbl(skyrecom_d3d9_iface_t iface, const recomp_func_t* fns, size_t count) {
    uint32_t* dst = (uint32_t*)guest_to_host(s_vtbl_va[iface]);
    if (!dst) return -1;
    for (size_t i = 0; i < count; ++i) {
        uint32_t thunk_va = SKYRECOM_D3D9_VTBL_THUNK_BASE + s_next_thunk_idx * 4u;
        if (thunk_va >= SKYRECOM_D3D9_THUNK_LIMIT) return -1;
        s_next_thunk_idx++;
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
        recomp_aot_func_t hot_swift = NULL;
        if (fns[i] == dev_SetVertexShaderConstantF)      hot_swift = swift_dev_SetVertexShaderConstantF;
        else if (fns[i] == dev_SetPixelShaderConstantF)  hot_swift = swift_dev_SetPixelShaderConstantF;
        else if (fns[i] == dev_SetSamplerState)          hot_swift = swift_dev_SetSamplerState;
        else if (fns[i] == dev_SetRenderState)           hot_swift = swift_dev_SetRenderState;
        else if (fns[i] == dev_DrawIndexedPrimitive)     hot_swift = swift_dev_DrawIndexedPrimitive;
        else if (fns[i] == dev_SetTexture)               hot_swift = swift_dev_SetTexture;
        else if (fns[i] == dev_SetStreamSource)          hot_swift = swift_dev_SetStreamSource;
        else if (fns[i] == dev_SetIndices)               hot_swift = swift_dev_SetIndices;
        else if (fns[i] == dev_SetVertexShader)          hot_swift = swift_dev_SetVertexShader;
        else if (fns[i] == dev_SetPixelShader)           hot_swift = swift_dev_SetPixelShader;
        else if (fns[i] == dev_SetVertexDeclaration)     hot_swift = swift_dev_SetVertexDeclaration;
        if (hot_swift) {
            if (skyrecom_dispatcher_register_import_swift(thunk_va, hot_swift, fns[i]) != 0) return -1;
        } else {
            if (skyrecom_dispatcher_register_import(thunk_va, fns[i]) != 0) return -1;
        }
#else
        if (skyrecom_dispatcher_register_import(thunk_va, fns[i]) != 0) return -1;
#endif
        dst[i] = thunk_va;
    }
    return 0;
}

int skyrecom_graphics_bridge_init_thunks(void) {
    if (!ensure_arena_initialized()) return -1;
    if (s_thunks_registered) return 0;

    if (skyrecom_dispatcher_register_import(SKYRECOM_PROC_DIRECT3DCREATE9,
                                            skyrecom_d3d9_bridge_Direct3DCreate9_stdcall) != 0) return -1;
    if (skyrecom_dispatcher_register_import(SKYRECOM_PROC_D3DPERF_SETOPTIONS,
                                            skyrecom_d3d9_bridge_D3DPERF_SetOptions_stdcall) != 0) return -1;

    s_next_thunk_idx = 0u;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_DIRECT3D9,         s_vtbl_d3d9,      17u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_DEVICE9,           s_vtbl_device9,   119u) != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_SWAPCHAIN9,        s_vtbl_swapchain9,10u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_SURFACE9,          s_vtbl_surface9,  17u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_TEXTURE9,          s_vtbl_tex2d9,    22u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_CUBETEXTURE9,      s_vtbl_cube9,     22u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9,    s_vtbl_voltex9,   22u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_VOLUME9,           s_vtbl_volume9,   11u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_VERTEXBUFFER9,     s_vtbl_vb9,       14u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_INDEXBUFFER9,      s_vtbl_ib9,       14u)  != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_VERTEXDECLARATION9,s_vtbl_vdecl9,    5u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_VERTEXSHADER9,     s_vtbl_vs9,       5u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_PIXELSHADER9,      s_vtbl_ps9,       5u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_STATEBLOCK9,       s_vtbl_sb9,       6u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_QUERY9,            s_vtbl_query9,    8u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_D3DXBUFFER,        s_vtbl_d3dxbuf,   5u)   != 0) return -1;
    if (register_vtbl(SKYRECOM_D3D9_IFACE_D3DXEFFECT,        s_vtbl_d3dxeffect,79u)  != 0) return -1;

    s_thunks_registered = 1;
    return 0;
}

/* ============================================================================
 * Public Lifecycle, Window Binding & Entrypoint Thunks
 * ============================================================================ */

int skyrecom_graphics_set_native_window(void* native_window) {
    __atomic_store_n(&s_native_window, native_window, __ATOMIC_RELEASE);
    s_native_synced_ptr = native_window;
    s_diag.native_window_bound = (native_window != NULL || s_sdl_window != NULL) ? 1 : 0;
    if (s_pfn_set_win && (s_backend == GRAPHICS_BACKEND_MALVYR_9 || (!s_pfn_set_sdl_win && native_window != NULL))) {
        return s_pfn_set_win(native_window);
    }
    return 0;
}

int skyrecom_graphics_set_sdl_window(void* sdl_window) {
    s_sdl_window = sdl_window;
    if (s_backend != GRAPHICS_BACKEND_MALVYR_9) {
        if (sdl_window) {
            s_native_window = sdl_window;
        } else if (s_native_window == sdl_window || !s_pfn_set_win) {
            s_native_window = NULL;
        }
    }
    s_diag.native_window_bound = (s_sdl_window != NULL || s_native_window != NULL) ? 1 : 0;
    if (s_pfn_set_sdl_win) {
        int32_t rc = s_pfn_set_sdl_win(sdl_window);
        if (rc == 0)
            s_sdl_synced_ptr = sdl_window;
        return rc;
    }
    s_sdl_synced_ptr = NULL;
    return 0;
}

void* skyrecom_graphics_get_native_window(void) {
    if (s_backend == GRAPHICS_BACKEND_MALVYR_9 && s_native_window) {
        return s_native_window;
    }
    return s_sdl_window ? s_sdl_window : s_native_window;
}

void skyrecom_graphics_register_hwnd_mapping(uint32_t guest_hwnd, void* native_window) {
    if (guest_hwnd == 0u || native_window == NULL) return;
    s_diag.guest_hwnd_mapped = guest_hwnd;
    if (!s_native_window) {
        s_native_window = native_window;
        s_diag.native_window_bound = 1;
    }
    for (uint32_t i = 0; i < MAX_D3D9_HWND_MAPS; ++i) {
        if (s_hwnd_maps[i].guest_hwnd == guest_hwnd || s_hwnd_maps[i].guest_hwnd == 0u) {
            s_hwnd_maps[i].guest_hwnd    = guest_hwnd;
            s_hwnd_maps[i].native_window = native_window;
            return;
        }
    }
}

void skyrecom_graphics_set_cache_paths(const char* state_cache_dir, const char* bcn_cache_dir) {
    if (state_cache_dir && *state_cache_dir) {
        strncpy(s_state_cache_dir, state_cache_dir, sizeof(s_state_cache_dir) - 1);
        s_state_cache_dir[sizeof(s_state_cache_dir) - 1] = '\0';
#if !defined(_WIN32)
        setenv("MALVYR_STATE_CACHE_PATH", s_state_cache_dir, 1);
#endif
    }
    if (bcn_cache_dir && *bcn_cache_dir) {
        strncpy(s_bcn_cache_dir, bcn_cache_dir, sizeof(s_bcn_cache_dir) - 1);
        s_bcn_cache_dir[sizeof(s_bcn_cache_dir) - 1] = '\0';
#if !defined(_WIN32)
        setenv("MALVYR_BCN_CACHE_PATH", s_bcn_cache_dir, 1);
#endif
    }
}

int skyrecom_graphics_bind_provider(pfn_Direct3DCreate9 create_fn,
                                    pfn_SkyRecomD3D9SetNativeWindow set_window_fn,
                                    pfn_D3DPERF_SetOptions perf_options_fn) {
    s_pfn_create9       = create_fn;
    s_pfn_set_win       = set_window_fn;
    s_pfn_perf          = perf_options_fn;
    s_provider_explicit = (create_fn != NULL) ? 1 : 0;
    s_diag.provider_bound = (create_fn != NULL) ? 1 : 0;
    if (create_fn && s_pfn_set_win && s_native_window) {
        s_pfn_set_win(s_native_window);
    }
    return create_fn ? 0 : -1;
}

graphics_backend_type_t skyrecom_graphics_get_backend(void) {
    return s_backend;
}

const char* skyrecom_graphics_backend_name(graphics_backend_type_t backend) {
    switch (backend) {
        case GRAPHICS_BACKEND_DEFAULT:    return "MALVYR-9";
        case GRAPHICS_BACKEND_MALVYR_9:   return "MALVYR-9";
        case GRAPHICS_BACKEND_NULL_STUB:  return "NULL-Stub";
        default:                          return "Unknown";
    }
}

void skyrecom_graphics_set_vulkan_library(void* dl_handle) {
    s_vk_lib_handle = dl_handle;
    if (s_pfn_set_vk_lib) {
        s_pfn_set_vk_lib(dl_handle);
    }
}

void* skyrecom_graphics_get_vulkan_library(void) {
    if (s_pfn_get_vk_lib) {
        return s_pfn_get_vk_lib();
    }
    return s_vk_lib_handle;
}

void skyrecom_graphics_get_shader_cache_progress(uint32_t* compiled, uint32_t* queued,
                                                 uint32_t* total, uint32_t* busy) {
    if (s_pfn_shader_prog) {
        s_pfn_shader_prog(compiled, queued, total, busy);
        return;
    }
    if (compiled) *compiled = 0u;
    if (queued)   *queued   = 0u;
    if (total)    *total    = 0u;
    if (busy)     *busy     = 0u;
}

void skyrecom_graphics_set_post_fx(int32_t sharpen_pct, int32_t color_profile) {
    if (s_pfn_post_fx) {
        s_pfn_post_fx(sharpen_pct, color_profile);
    }
}

void skyrecom_graphics_set_hud_mode(int32_t mode) {
    if (s_pfn_set_hud) {
        s_pfn_set_hud(mode);
    }
}

int skyrecom_graphics_get_perf_stats(float* fps, float* one_pct_low, float* frame_ms,
                                     float* gpu_ms, float* gpu_load_pct, float* cs_ms) {
    if (s_pfn_perf_stats) {
        return s_pfn_perf_stats(fps, one_pct_low, frame_ms, gpu_ms, gpu_load_pct, cs_ms) ? 1 : 0;
    }
    return 0;
}

int skyrecom_graphics_init(graphics_backend_type_t backend) {
    s_backend = backend;
    s_diag.backend_type = (int)backend;

    if (backend == GRAPHICS_BACKEND_NULL_STUB) {
        /* Explicit headless mode: ready only if a real provider was explicitly bound */
        s_initialized = 1;
        s_diag.initialized = 1;
        return 0;
    }
    if (backend != GRAPHICS_BACKEND_DEFAULT && backend != GRAPHICS_BACKEND_MALVYR_9) {
        snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                 "Unsupported graphics backend %d (expected MALVYR-9=0/1)", (int)backend);
        s_initialized = 0;
        s_diag.initialized = 0;
        return -1;
    }

#if !defined(_WIN32)
    if (!s_pfn_create9) {
        const char* lib_name = "libmalvyr9_d3d9.so";
        s_backend_dl = dlopen(lib_name, RTLD_NOW | RTLD_LOCAL);
        if (!s_backend_dl) {
            const char* err = dlerror();
            snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                     "dlopen(%s) failed: %s", lib_name, err ? err : "unknown");
            fprintf(stderr, "[SKYRECOM:D3D9] %s\n", s_diag.last_error_detail);
            s_initialized = 0;
            s_diag.initialized = 0;
            return -1;
        }
        s_diag.backend_dlopen_loaded = 1;
        s_pfn_create9     = (pfn_Direct3DCreate9)dlsym(s_backend_dl, "Direct3DCreate9");
        s_pfn_set_sdl_win = (pfn_SkyRecomD3D9SetSDLWindow)dlsym(s_backend_dl, "SkyRecomD3D9SetSDLWindow");
        s_pfn_set_win     = (pfn_SkyRecomD3D9SetNativeWindow)dlsym(s_backend_dl, "SkyRecomD3D9SetNativeWindow");
        s_pfn_perf        = (pfn_D3DPERF_SetOptions)dlsym(s_backend_dl, "D3DPERF_SetOptions");
        s_pfn_set_vk_lib  = (pfn_SkyRecomD3D9SetVulkanLibrary)dlsym(s_backend_dl, "SkyRecomD3D9SetVulkanLibrary");
        s_pfn_get_vk_lib  = (pfn_SkyRecomD3D9GetVulkanLibrary)dlsym(s_backend_dl, "SkyRecomD3D9GetVulkanLibrary");
        s_pfn_shader_prog = (pfn_SkyRecomD3D9GetShaderCacheProgress)dlsym(s_backend_dl, "SkyRecomD3D9GetShaderCacheProgress");
        s_pfn_post_fx     = (pfn_SkyRecomD3D9SetPostFx)dlsym(s_backend_dl, "SkyRecomD3D9SetPostFx");
        s_pfn_set_hud     = (pfn_SkyRecomD3D9SetHudMode)dlsym(s_backend_dl, "SkyRecomD3D9SetHudMode");
        s_pfn_report_sleep_ns = (pfn_SkyRecomD3D9ReportFrameSleepNs)dlsym(s_backend_dl, "SkyRecomD3D9ReportFrameSleepNs");
        s_pfn_perf_stats  = (pfn_SkyRecomD3D9GetPerfStats)dlsym(s_backend_dl, "SkyRecomD3D9GetPerfStats");
        s_m9_native       = NULL;
        {
            const char* nb_env = getenv("MALVYR_NATIVE_BRIDGE");
            int nb_enabled = (!nb_env || nb_env[0] != '0') ? 1 : 0;
            if (nb_enabled) {
                pfn_MalvyrGetNativeBridgeV1 get_nb =
                    (pfn_MalvyrGetNativeBridgeV1)dlsym(s_backend_dl, "MalvyrGetNativeBridgeV1");
                if (get_nb) {
                    const malvyr_native_v1_t* nb = get_nb();
                    if (nb && nb->api_version == MALVYR_NATIVE_BRIDGE_VERSION &&
                        nb->struct_size >= sizeof(malvyr_native_v1_t)) {
                        s_m9_native = nb;
                    }
                }
            }
        }

        int missing_req = (!s_pfn_create9 || (!s_pfn_set_sdl_win && !s_pfn_set_win));
        if (backend == GRAPHICS_BACKEND_MALVYR_9) {
            /* MALVYR 9 Phase M1 contract requires all 4 core symbols */
            missing_req = (!s_pfn_create9 || !s_pfn_set_win || !s_pfn_set_sdl_win || !s_pfn_perf);
        }
        if (missing_req) {
            snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                     "Required symbols missing in %s (create=%d setWin=%d setSdl=%d perf=%d)",
                     lib_name, s_pfn_create9 != NULL, s_pfn_set_win != NULL,
                     s_pfn_set_sdl_win != NULL, s_pfn_perf != NULL);
            fprintf(stderr, "[SKYRECOM:D3D9] %s\n", s_diag.last_error_detail);
            dlclose(s_backend_dl);
            s_backend_dl = NULL;
            s_pfn_create9 = NULL;
            s_pfn_set_sdl_win = NULL;
            s_pfn_set_win = NULL;
            s_pfn_perf = NULL;
            s_pfn_set_vk_lib = NULL;
            s_pfn_get_vk_lib = NULL;
            s_pfn_shader_prog = NULL;
            s_pfn_post_fx = NULL;
            s_pfn_set_hud = NULL;
            s_pfn_perf_stats = NULL;
            s_initialized = 0;
            s_diag.initialized = 0;
            return -1;
        }
        if (s_pfn_set_vk_lib && s_vk_lib_handle) {
            s_pfn_set_vk_lib(s_vk_lib_handle);
        }
        fprintf(stderr,
                "[SKYRECOM:D3D9] Backend=%s (%s) loaded | req[create=%d setWin=%d setSdl=%d perf=%d] "
                "rec[setVk=%d getVk=%d shaderProg=%d postFx=%d] nativeBridge=%d\n",
                skyrecom_graphics_backend_name(backend), lib_name,
                s_pfn_create9 != NULL, s_pfn_set_win != NULL,
                s_pfn_set_sdl_win != NULL, s_pfn_perf != NULL,
                s_pfn_set_vk_lib != NULL, s_pfn_get_vk_lib != NULL,
                s_pfn_shader_prog != NULL, s_pfn_post_fx != NULL,
                s_m9_native != NULL);
    }
#endif

    if (!s_pfn_create9) {
        snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                 "No D3D9 native provider bound on host");
        s_diag.provider_bound = 0;
        s_initialized = 0;
        s_diag.initialized = 0;
        return -1;
    }

    s_diag.provider_bound = 1;
    if (backend == GRAPHICS_BACKEND_MALVYR_9) {
        if (s_pfn_set_sdl_win && s_sdl_window && s_sdl_synced_ptr != s_sdl_window) {
            if (s_pfn_set_sdl_win(s_sdl_window) == 0)
                s_sdl_synced_ptr = s_sdl_window;
        }
        if (s_pfn_set_win && s_native_window) {
            s_pfn_set_win(s_native_window);
        }
    } else if (s_pfn_set_sdl_win && s_sdl_window && s_sdl_synced_ptr != s_sdl_window) {
        if (s_pfn_set_sdl_win(s_sdl_window) == 0)
            s_sdl_synced_ptr = s_sdl_window;
    } else if (s_pfn_set_win && s_native_window && !s_pfn_set_sdl_win) {
        s_pfn_set_win(s_native_window);
    }
    if (skyrecom_graphics_bridge_init_thunks() != 0) {
        snprintf(s_diag.last_error_detail, sizeof(s_diag.last_error_detail),
                 "Failed to register D3D9 COM thunks in dispatcher");
        s_initialized = 0;
        s_diag.initialized = 0;
        return -1;
    }

    s_initialized = 1;
    s_diag.initialized = 1;
    return 0;
}

void skyrecom_graphics_shutdown(void) {
    /* Detach surface FIRST while device & ANativeWindow are still alive so MalvyrCS drains cleanly */
    __atomic_store_n(&s_native_window, NULL, __ATOMIC_RELEASE);
    if (s_backend == GRAPHICS_BACKEND_MALVYR_9 && s_pfn_set_win) {
        s_pfn_set_win(NULL);
    }
    if (s_pfn_set_sdl_win) {
        s_pfn_set_sdl_win(NULL);
    }
    bridge_lock();
    /* Pass 0: Free synthetic D3DXBuffer host allocations (NOT COM IUnknown*) */
    for (uint32_t i = 0; i < MAX_D3D9_WRAPPERS; ++i) {
        if (s_wrappers[i].in_use && s_wrappers[i].iface == SKYRECOM_D3D9_IFACE_D3DXBUFFER) {
            d3dx_guest_buf_t* b = (d3dx_guest_buf_t*)s_wrappers[i].native_obj;
            release_wrapper_resources(&s_wrappers[i]);
            if (b) {
                if (b->guest_va != 0u) skyrecom_virtual_free(b->guest_va, 0u, MEM_RELEASE);
                free(b);
            }
        }
    }
    /* Strict 3-pass COM teardown: Pass 1 = child resources, Pass 2 = Device9, Pass 3 = Direct3D9.
     * Prevents destroying IDirect3DDevice9/IDirect3D9 before textures/buffers/shaders! */
    for (int pass = 0; pass < 3; ++pass) {
        for (uint32_t i = 0; i < MAX_D3D9_WRAPPERS; ++i) {
            if (!s_wrappers[i].in_use || !s_wrappers[i].native_obj) continue;
            skyrecom_d3d9_iface_t iface = s_wrappers[i].iface;
            int match = 0;
            if (pass == 0) {
                match = (iface != SKYRECOM_D3D9_IFACE_DEVICE9 &&
                         iface != SKYRECOM_D3D9_IFACE_DIRECT3D9);
            } else if (pass == 1) {
                match = (iface == SKYRECOM_D3D9_IFACE_DEVICE9);
            } else {
                match = (iface == SKYRECOM_D3D9_IFACE_DIRECT3D9);
            }
            if (!match) continue;
            IUnknown* unk = (IUnknown*)s_wrappers[i].native_obj;
            uint32_t refs = s_wrappers[i].guest_refcount;
            if (refs == 0u) refs = 1u;
            release_wrapper_resources(&s_wrappers[i]);
            for (uint32_t r = 0u; r < refs; ++r) {
                if (unk->lpVtbl->Release(unk) == 0u) break;
            }
        }
    }
    memset(s_ptr_ht, 0, sizeof(s_ptr_ht));
    memset(s_wrapper_native, 0, sizeof(s_wrapper_native));
    s_wrapper_free_hint = 0u;
    for (uint32_t k = 0; k < D3D9_LOCK_POOL_SLOTS; ++k) {
        if (s_lock_pool[k].shadow_va != 0u) {
            skyrecom_virtual_free(s_lock_pool[k].shadow_va, 0u, MEM_RELEASE);
        }
        s_lock_pool[k].shadow_va = 0u;
        s_lock_pool[k].shadow_cap = 0u;
        s_lock_pool[k].in_use = 0;
    }
    memset(&s_sc, 0, sizeof(s_sc));
    bridge_unlock();

    if (s_arena_va != 0u) {
        skyrecom_virtual_free(s_arena_va, 0u, MEM_RELEASE);
        s_arena_va = 0u;
        s_objs_base_va = 0u;
        memset(s_vtbl_va, 0, sizeof(s_vtbl_va));
    }
    if (s_m9_native && s_m9_native->get_native_stats) {
        malvyr_native_stats_t ns;
        memset(&ns, 0, sizeof(ns));
        s_m9_native->get_native_stats(&ns);
        fprintf(stderr,
                "[MALVYR9:NATIVE_BRIDGE] shutdown stats: direct_bcn=%llu (%llu mips, %llu MB) "
                "batched_draws=%llu coalesced_flushes=%llu direct_uma_ubo=%llu (%llu MB) "
                "vs_const=%llu ps_const=%llu draws=%llu pass_hints=%llu\n",
                (unsigned long long)ns.direct_bcn_textures,
                (unsigned long long)ns.direct_bcn_mips,
                (unsigned long long)(ns.direct_bcn_bytes >> 20),
                (unsigned long long)ns.batched_draw_calls,
                (unsigned long long)ns.coalesced_const_flushes,
                (unsigned long long)ns.direct_uma_const_uploads,
                (unsigned long long)(ns.direct_uma_const_bytes >> 20),
                (unsigned long long)ns.direct_vs_const_calls,
                (unsigned long long)ns.direct_ps_const_calls,
                (unsigned long long)ns.direct_draw_calls,
                (unsigned long long)ns.pass_hints);
    }
    s_sdl_synced_ptr = NULL;
    s_native_synced_ptr = NULL;
    s_m9_native = NULL;
    s_thunks_registered = 0;
    s_next_thunk_idx = 0u;
    s_initialized = 0;
    s_pfn_create9 = NULL;
    s_pfn_set_sdl_win = NULL;
    s_pfn_set_win = NULL;
    s_pfn_perf = NULL;
    s_pfn_set_vk_lib = NULL;
    s_pfn_get_vk_lib = NULL;
    s_pfn_shader_prog = NULL;
    s_pfn_post_fx = NULL;
    s_pfn_set_hud = NULL;
    s_pfn_perf_stats = NULL;
    s_provider_explicit = 0;
    s_last_device_hwnd = NULL;
    memset(&s_creation_params, 0, sizeof(s_creation_params));
    s_creation_params_valid = 0;
    s_in_scene = 0;
    __atomic_store_n(&s_backbuf_w, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&s_backbuf_h, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&s_ffp_draws, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&s_ffp_last_present, 0ULL, __ATOMIC_RELEASE);
    memset(&s_diag, 0, sizeof(s_diag));
#if !defined(_WIN32) && !defined(__ANDROID__)
    if (s_backend_dl) {
        dlclose(s_backend_dl);
        s_backend_dl = NULL;
    }
#endif
}

int skyrecom_graphics_is_ready(void) {
    return (s_initialized && s_pfn_create9 != NULL) ? 1 : 0;
}

void skyrecom_graphics_query_capabilities(mali_vulkan_capabilities_t* caps) {
    if (!caps) return;
    memset(caps, 0, sizeof(*caps));
    caps->api_version = 0x00401000u; /* VK_API_VERSION_1_1 */
#if defined(__ANDROID__)
    caps->is_mali_valhall = TRUE;
    caps->max_image_dimension_2d = 8192u;
    caps->max_uniform_buffer_range = 65536u;
#endif
}

void* skyrecom_Direct3DCreate9(uint32_t SDKVersion) {
    if (!s_pfn_create9) return NULL;
    if (s_backend == GRAPHICS_BACKEND_MALVYR_9) {
        if (s_pfn_set_sdl_win && s_sdl_window && s_sdl_synced_ptr != s_sdl_window) {
            if (s_pfn_set_sdl_win(s_sdl_window) == 0)
                s_sdl_synced_ptr = s_sdl_window;
        }
        if (s_pfn_set_win && s_native_window) {
            s_pfn_set_win(s_native_window);
        }
    } else if (s_pfn_set_sdl_win && s_sdl_window && s_sdl_synced_ptr != s_sdl_window) {
        if (s_pfn_set_sdl_win(s_sdl_window) == 0)
            s_sdl_synced_ptr = s_sdl_window;
    } else if (s_pfn_set_win && s_native_window && !s_pfn_set_sdl_win) {
        s_pfn_set_win(s_native_window);
    }
    return s_pfn_create9(SDKVersion);
}

void skyrecom_d3d9_bridge_Direct3DCreate9_stdcall(void) {
    uint32_t sdk_ver = d3d9_arg32(0);
    if (!skyrecom_graphics_is_ready()) {
        d3d9_ret_stdcall(0u, 1);
        return;
    }
    if (skyrecom_graphics_bridge_init_thunks() != 0) {
        d3d9_ret_stdcall(0u, 1);
        return;
    }
    void* native_d3d9 = skyrecom_Direct3DCreate9(sdk_ver);
    uint32_t guest_d3d9 = 0u;
    if (native_d3d9) {
        guest_d3d9 = wrap_native_obj(SKYRECOM_D3D9_IFACE_DIRECT3D9, native_d3d9);
        if (guest_d3d9 == 0u) {
            IUnknown* unk = (IUnknown*)native_d3d9;
            unk->lpVtbl->Release(unk);
        } else {
            s_diag.created_d3d9_count++;
        }
    }
    d3d9_ret_stdcall(guest_d3d9, 1);
}

void skyrecom_d3d9_bridge_D3DPERF_SetOptions_stdcall(void) {
    DWORD opts = d3d9_arg32(0);
    if (s_pfn_perf) {
        s_pfn_perf(opts);
    }
    d3d9_ret_void_stdcall(1);
}

void skyrecom_graphics_get_diag(skyrecom_graphics_diag_t* out_diag) {
    if (out_diag) *out_diag = s_diag;
}

void skyrecom_graphics_get_backbuffer_info(uint32_t* out_w, uint32_t* out_h, int* out_stretch) {
    if (out_w) *out_w = __atomic_load_n(&s_backbuf_w, __ATOMIC_ACQUIRE);
    if (out_h) *out_h = __atomic_load_n(&s_backbuf_h, __ATOMIC_ACQUIRE);
    if (out_stretch) *out_stretch = (__atomic_load_n(&s_stretch_to_screen, __ATOMIC_RELAXED) != 0u) ? 1 : 0;
}

int skyrecom_graphics_is_ffp_overlay_recent(void) {
    if (__atomic_load_n(&s_ffp_draws, __ATOMIC_ACQUIRE) == 0ULL) return 0;
    uint64_t last = __atomic_load_n(&s_ffp_last_present, __ATOMIC_ACQUIRE);
    uint64_t cur  = s_diag.present_calls;
    return (cur >= last && (cur - last) <= 12ULL) ? 1 : 0;
}

/* ============================================================================
 * D3DX9_42 Image Info, Surface Copy & Texture Upload Bridges
 * ============================================================================ */

#define SKYRECOM_D3DXERR_INVALIDDATA 0x88760B59u

typedef struct {
    uint32_t Width;
    uint32_t Height;
    uint32_t Depth;
    uint32_t MipLevels;
    uint32_t Format;
    uint32_t ResourceType;
    uint32_t ImageFileFormat;
} SKYRECOM_D3DXIMAGE_INFO32;

_Static_assert(sizeof(SKYRECOM_D3DXIMAGE_INFO32) == 28u, "x86 D3DXIMAGE_INFO must be 28 bytes");

static inline uint32_t rd_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint16_t rd_le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t rd_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static inline uint16_t rd_be16(const uint8_t* p) {
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static uint32_t d3d9_fmt_bytes_per_pixel(D3DFORMAT fmt) {
    switch ((uint32_t)fmt) {
        case 21: /* A8R8G8B8 */
        case 22: /* X8R8G8B8 */
        case 32: /* A8B8G8R8 */
        case 33: /* X8B8G8R8 */
        case 31: /* A2R10G10B10 */
        case 35: /* A2B10G10R10 */
        case 36: /* G16R16 */
        case 112: /* G16R16F */
        case 114: /* R32F */
            return 4u;
        case 20: /* R8G8B8 */
            return 3u;
        case 23: /* R5G6B5 */
        case 24: /* X1R5G5B5 */
        case 25: /* A1R5G5B5 */
        case 26: /* A4R4G4B4 */
        case 51: /* A8L8 */
        case 111: /* R16F */
            return 2u;
        case 28: /* A8 */
        case 50: /* L8 */
            return 1u;
        case 113: /* A16B16G16R16F */
        case 115: /* G32R32F */
            return 8u;
        case 116: /* A32B32G32R32F */
            return 16u;
        default:
            return 0u;
    }
}

static uint32_t d3d9_fmt_block_bytes(D3DFORMAT fmt) {
    switch ((uint32_t)fmt) {
        case 0x31545844u: /* DXT1 */
        case 0x31495441u: /* ATI1 */
            return 8u;
        case 0x32545844u: /* DXT2 */
        case 0x33545844u: /* DXT3 */
        case 0x34545844u: /* DXT4 */
        case 0x35545844u: /* DXT5 */
        case 0x32495441u: /* ATI2 */
            return 16u;
        default:
            return 0u;
    }
}

static void d3d9_surface_mip_geom(D3DFORMAT fmt, uint32_t w, uint32_t h,
                                  uint32_t* out_row_bytes, uint32_t* out_rows) {
    if (w == 0u) w = 1u;
    if (h == 0u) h = 1u;
    uint32_t blk = d3d9_fmt_block_bytes(fmt);
    if (blk) {
        *out_row_bytes = ((w + 3u) / 4u) * blk;
        *out_rows      = (h + 3u) / 4u;
    } else {
        uint32_t bpp = d3d9_fmt_bytes_per_pixel(fmt);
        if (bpp == 0u) bpp = 4u;
        *out_row_bytes = w * bpp;
        *out_rows      = h;
    }
}

static int parse_dds_header(const uint8_t* data, uint32_t size, SKYRECOM_D3DXIMAGE_INFO32* info, uint32_t* out_payload_off) {
    if (!data || size < 128u || rd_le32(data) != 0x20534444u /* 'DDS ' */) return 0;
    const uint8_t* hdr = data + 4u;
    uint32_t dwSize   = rd_le32(hdr + 0u);
    uint32_t dwFlags  = rd_le32(hdr + 4u);
    uint32_t dwHeight = rd_le32(hdr + 8u);
    uint32_t dwWidth  = rd_le32(hdr + 12u);
    uint32_t dwDepth  = rd_le32(hdr + 20u);
    uint32_t dwMips   = (dwFlags & 0x20000u) ? rd_le32(hdr + 24u) : 1u;
    if (dwSize != 124u || dwWidth == 0u || dwHeight == 0u) return 0;
    if (dwMips == 0u) dwMips = 1u;

    const uint8_t* pf = hdr + 72u; /* DDPIXELFORMAT */
    uint32_t pfFlags  = rd_le32(pf + 4u);
    uint32_t fourCC   = rd_le32(pf + 8u);
    uint32_t rgbBits  = rd_le32(pf + 12u);
    uint32_t rMask    = rd_le32(pf + 16u);
    uint32_t gMask    = rd_le32(pf + 20u);
    uint32_t bMask    = rd_le32(pf + 24u);
    uint32_t aMask    = rd_le32(pf + 28u);
    uint32_t dwCaps2  = rd_le32(hdr + 108u);

    uint32_t fmt = 21u; /* A8R8G8B8 fallback */
    uint32_t payload_off = 128u;
    if (pfFlags & 0x4u /* DDPF_FOURCC */) {
        if (fourCC == 0x30315844u /* DX10 */) {
            if (size < 148u) return 0;
            uint32_t dxgi = rd_le32(data + 128u);
            payload_off = 148u;
            switch (dxgi) {
                case 71: case 72: fmt = 0x31545844u; break; /* DXT1 */
                case 74: case 75: fmt = 0x33545844u; break; /* DXT3 */
                case 77: case 78: fmt = 0x35545844u; break; /* DXT5 */
                case 28: case 29: fmt = 32u; break;         /* A8B8G8R8 */
                case 87: case 91: fmt = 21u; break;         /* A8R8G8B8 */
                default: fmt = 21u; break;
            }
        } else {
            fmt = fourCC;
        }
    } else if (pfFlags & 0x40u /* DDPF_RGB */) {
        if (rgbBits == 32u) {
            if (rMask == 0x000000FFu) fmt = (pfFlags & 0x1u) ? 32u : 33u; /* A8B8G8R8 / X8B8G8R8 */
            else fmt = (pfFlags & 0x1u) ? 21u : 22u; /* A8R8G8B8 / X8R8G8B8 */
        } else if (rgbBits == 24u) {
            fmt = 20u; /* R8G8B8 */
        } else if (rgbBits == 16u) {
            if (aMask == 0xF000u) fmt = 26u;
            else if (aMask == 0x8000u) fmt = 25u;
            else if (gMask == 0x07E0u && bMask == 0x001Fu) fmt = 23u;
            else fmt = 24u;
        }
    } else if (pfFlags & 0x20000u /* DDPF_LUMINANCE */) {
        fmt = (rgbBits == 16u && (pfFlags & 0x1u)) ? 51u : 50u;
    } else if (pfFlags & 0x2u /* DDPF_ALPHA */) {
        fmt = 28u;
    }

    info->Width           = dwWidth;
    info->Height          = dwHeight;
    info->Depth           = (dwFlags & 0x800000u) && dwDepth > 1u ? dwDepth : 1u;
    info->MipLevels       = dwMips;
    info->Format          = fmt;
    info->ResourceType    = (dwCaps2 & 0x200u) ? 5u /* CUBETEXTURE */
                          : ((dwFlags & 0x800000u) && info->Depth > 1u) ? 4u /* VOLUMETEXTURE */
                          : 3u /* TEXTURE */;
    info->ImageFileFormat = 4u; /* D3DXIFF_DDS */
    if (out_payload_off) *out_payload_off = payload_off;
    return 1;
}

static int parse_image_info_mem(const uint8_t* data, uint32_t size, SKYRECOM_D3DXIMAGE_INFO32* info, uint32_t* out_payload_off) {
    if (!data || !info || size < 12u) return 0;
    memset(info, 0, sizeof(*info));
    if (parse_dds_header(data, size, info, out_payload_off)) return 1;

    /* PNG: 89 50 4E 47 0D 0A 1A 0A + IHDR (at +16 W, +20 H) */
    if (size >= 24u && data[0] == 0x89u && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
        uint32_t w = rd_be32(data + 16u);
        uint32_t h = rd_be32(data + 20u);
        if (w && h) {
            info->Width = w; info->Height = h; info->Depth = 1u; info->MipLevels = 1u;
            info->Format = 21u; info->ResourceType = 3u; info->ImageFileFormat = 3u; /* PNG */
            if (out_payload_off) *out_payload_off = 0u;
            return 1;
        }
    }
    /* BMP: 'B','M' + BITMAPINFOHEADER */
    if (size >= 30u && data[0] == 'B' && data[1] == 'M') {
        int32_t w = (int32_t)rd_le32(data + 18u);
        int32_t h = (int32_t)rd_le32(data + 22u);
        uint16_t bpp = rd_le16(data + 28u);
        if (w > 0 && h != 0) {
            info->Width = (uint32_t)w;
            info->Height = (uint32_t)(h < 0 ? -h : h);
            info->Depth = 1u; info->MipLevels = 1u;
            info->Format = (bpp == 32u) ? 21u : 22u;
            info->ResourceType = 3u; info->ImageFileFormat = 0u; /* BMP */
            if (out_payload_off) *out_payload_off = rd_le32(data + 10u);
            return 1;
        }
    }
    /* JPEG: FF D8 ... SOF0/1/2 */
    if (size >= 16u && data[0] == 0xFFu && data[1] == 0xD8u) {
        uint32_t pos = 2u;
        while (pos + 9u < size) {
            if (data[pos] != 0xFFu) { pos++; continue; }
            uint8_t marker = data[pos + 1u];
            if (marker == 0xD9u || marker == 0xDAu) break;
            if (marker >= 0xD0u && marker <= 0xD8u) { pos += 2u; continue; }
            uint16_t seg = rd_be16(data + pos + 2u);
            if (seg < 2u || pos + 2u + seg > size) break;
            if ((marker == 0xC0u || marker == 0xC1u || marker == 0xC2u) && seg >= 7u) {
                uint16_t h = rd_be16(data + pos + 5u);
                uint16_t w = rd_be16(data + pos + 7u);
                if (w && h) {
                    info->Width = w; info->Height = h; info->Depth = 1u; info->MipLevels = 1u;
                    info->Format = 22u; info->ResourceType = 3u; info->ImageFileFormat = 1u; /* JPG */
                    if (out_payload_off) *out_payload_off = 0u;
                    return 1;
                }
            }
            pos += 2u + seg;
        }
    }
    /* TGA (uncompressed/RLE truecolor or grayscale header) */
    if (size >= 18u) {
        uint8_t img_type = data[2u];
        uint16_t w = rd_le16(data + 12u);
        uint16_t h = rd_le16(data + 14u);
        uint8_t bpp = data[16u];
        if ((img_type == 2u || img_type == 3u || img_type == 10u || img_type == 11u)
            && w > 0u && w <= 16384u && h > 0u && h <= 16384u
            && (bpp == 8u || bpp == 16u || bpp == 24u || bpp == 32u)) {
            info->Width = w; info->Height = h; info->Depth = 1u; info->MipLevels = 1u;
            info->Format = (bpp == 32u) ? 21u : (bpp == 8u ? 50u : 22u);
            info->ResourceType = 3u; info->ImageFileFormat = 2u; /* TGA */
            if (out_payload_off) *out_payload_off = 18u + data[0u];
            return 1;
        }
    }
    return 0;
}

static uint8_t* read_vfs_file_all(const char* path, uint32_t* out_size) {
    if (!path || !*path || !out_size) return NULL;
    HANDLE hf = skyrecom_create_file_a(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE || hf == NULL) return NULL;
    DWORD hi = 0u;
    DWORD sz = skyrecom_get_file_size(hf, &hi);
    if (sz == INVALID_FILE_SIZE || hi != 0u || sz == 0u || sz > (64u * 1024u * 1024u)) {
        skyrecom_close_handle(hf);
        return NULL;
    }
    uint8_t* buf = (uint8_t*)malloc(sz);
    if (!buf) {
        skyrecom_close_handle(hf);
        return NULL;
    }
    DWORD got = 0u;
    BOOL ok = skyrecom_read_file(hf, buf, sz, &got, NULL);
    skyrecom_close_handle(hf);
    if (!ok || got == 0u) {
        free(buf);
        return NULL;
    }
    *out_size = (uint32_t)got;
    return buf;
}

static int decode_bmp_to_bgra(const uint8_t* data, uint32_t size, uint32_t w, uint32_t h, uint8_t* out_bgra) {
    if (size < 54u || data[0] != 'B' || data[1] != 'M') return 0;
    uint32_t pix_off = rd_le32(data + 10u);
    int32_t raw_h    = (int32_t)rd_le32(data + 22u);
    uint16_t bpp     = rd_le16(data + 28u);
    uint32_t comp    = rd_le32(data + 30u);
    if ((bpp != 24u && bpp != 32u) || (comp != 0u && comp != 3u) || pix_off >= size) return 0;
    int top_down = (raw_h < 0);
    uint32_t src_stride = ((w * bpp + 31u) / 32u) * 4u;
    for (uint32_t y = 0u; y < h; ++y) {
        uint32_t sy = top_down ? y : (h - 1u - y);
        uint32_t row_off = pix_off + sy * src_stride;
        if (row_off + w * (bpp / 8u) > size) break;
        const uint8_t* sr = data + row_off;
        uint8_t* dr = out_bgra + y * w * 4u;
        if (bpp == 32u) {
            memcpy(dr, sr, w * 4u);
        } else {
            for (uint32_t x = 0u; x < w; ++x) {
                dr[x * 4u + 0u] = sr[x * 3u + 0u];
                dr[x * 4u + 1u] = sr[x * 3u + 1u];
                dr[x * 4u + 2u] = sr[x * 3u + 2u];
                dr[x * 4u + 3u] = 0xFFu;
            }
        }
    }
    return 1;
}

static int decode_tga_to_bgra(const uint8_t* data, uint32_t size, uint32_t w, uint32_t h, uint8_t* out_bgra) {
    if (size < 18u) return 0;
    uint8_t id_len   = data[0u];
    uint8_t img_type = data[2u];
    uint8_t bpp      = data[16u];
    uint8_t desc     = data[17u];
    int top_down     = (desc & 0x20u) != 0;
    uint32_t bytes_pp = bpp / 8u;
    if (bytes_pp < 1u || bytes_pp > 4u) return 0;
    uint32_t pos = 18u + id_len;
    if (pos >= size) return 0;
    uint32_t total_px = w * h;
    uint32_t written = 0u;
    int is_rle = (img_type == 10u || img_type == 11u);
    while (written < total_px && pos < size) {
        uint32_t run = 1u;
        int rle_pkt = 0;
        if (is_rle) {
            uint8_t hdr = data[pos++];
            rle_pkt = (hdr & 0x80u) != 0;
            run = (uint32_t)(hdr & 0x7Fu) + 1u;
        }
        uint8_t px[4] = {0, 0, 0, 255};
        for (uint32_t k = 0u; k < run && written < total_px; ++k) {
            if (!rle_pkt || k == 0u) {
                if (pos + bytes_pp > size) { written = total_px; break; }
                if (bytes_pp == 1u) {
                    px[0] = px[1] = px[2] = data[pos]; px[3] = 255u;
                } else if (bytes_pp == 3u) {
                    px[0] = data[pos]; px[1] = data[pos + 1u]; px[2] = data[pos + 2u]; px[3] = 255u;
                } else if (bytes_pp == 4u) {
                    px[0] = data[pos]; px[1] = data[pos + 1u]; px[2] = data[pos + 2u]; px[3] = data[pos + 3u];
                } else {
                    uint16_t v = rd_le16(data + pos);
                    px[0] = (uint8_t)((v & 0x1Fu) << 3);
                    px[1] = (uint8_t)(((v >> 5) & 0x1Fu) << 3);
                    px[2] = (uint8_t)(((v >> 10) & 0x1Fu) << 3);
                    px[3] = (v & 0x8000u) ? 255u : 0u;
                }
                pos += bytes_pp;
            }
            uint32_t x = written % w;
            uint32_t y = written / w;
            uint32_t dy = top_down ? y : (h - 1u - y);
            memcpy(out_bgra + (dy * w + x) * 4u, px, 4u);
            written++;
        }
    }
    return 1;
}

static uint32_t d3d9_calc_full_mip_count(uint32_t w, uint32_t h) {
    uint32_t m = 1u;
    while (w > 1u || h > 1u) {
        if (w > 1u) w >>= 1;
        if (h > 1u) h >>= 1;
        m++;
    }
    return m;
}

static void d3d9_box_downsample_u8(const uint8_t* src, uint32_t sw, uint32_t sh,
                                   uint8_t* dst, uint32_t dw, uint32_t dh, uint32_t bpp) {
    for (uint32_t y = 0u; y < dh; ++y) {
        uint32_t y0 = y * 2u;
        uint32_t y1 = (y0 + 1u < sh) ? (y0 + 1u) : y0;
        const uint8_t* r0 = src + (size_t)y0 * sw * bpp;
        const uint8_t* r1 = src + (size_t)y1 * sw * bpp;
        uint8_t* d = dst + (size_t)y * dw * bpp;
        uint32_t x = 0u;
#if defined(__aarch64__)
        if (bpp == 4u && sw >= 8u && dw >= 4u) {
            uint32_t vec_end = (sw / 2u < dw) ? (sw / 2u) : dw;
            vec_end &= ~3u;
            for (; x < vec_end; x += 4u) {
                uint32x4x2_t v0 = vld2q_u32((const uint32_t*)(r0 + (size_t)x * 8u));
                uint32x4x2_t v1 = vld2q_u32((const uint32_t*)(r1 + (size_t)x * 8u));
                uint8x16_t a0 = vreinterpretq_u8_u32(v0.val[0]);
                uint8x16_t b0 = vreinterpretq_u8_u32(v0.val[1]);
                uint8x16_t a1 = vreinterpretq_u8_u32(v1.val[0]);
                uint8x16_t b1 = vreinterpretq_u8_u32(v1.val[1]);
                uint16x8_t lo = vaddq_u16(vaddl_u8(vget_low_u8(a0), vget_low_u8(b0)),
                                          vaddl_u8(vget_low_u8(a1), vget_low_u8(b1)));
                uint16x8_t hi = vaddq_u16(vaddl_u8(vget_high_u8(a0), vget_high_u8(b0)),
                                          vaddl_u8(vget_high_u8(a1), vget_high_u8(b1)));
                vst1q_u8(d + (size_t)x * 4u, vcombine_u8(vrshrn_n_u16(lo, 2), vrshrn_n_u16(hi, 2)));
            }
        } else if (bpp == 2u && sw >= 16u && dw >= 8u) {
            uint32_t vec_end = (sw / 2u < dw) ? (sw / 2u) : dw;
            vec_end &= ~7u;
            for (; x < vec_end; x += 8u) {
                uint16x8x2_t v0 = vld2q_u16((const uint16_t*)(r0 + (size_t)x * 4u));
                uint16x8x2_t v1 = vld2q_u16((const uint16_t*)(r1 + (size_t)x * 4u));
                uint8x16_t a0 = vreinterpretq_u8_u16(v0.val[0]);
                uint8x16_t b0 = vreinterpretq_u8_u16(v0.val[1]);
                uint8x16_t a1 = vreinterpretq_u8_u16(v1.val[0]);
                uint8x16_t b1 = vreinterpretq_u8_u16(v1.val[1]);
                uint16x8_t lo = vaddq_u16(vaddl_u8(vget_low_u8(a0), vget_low_u8(b0)),
                                          vaddl_u8(vget_low_u8(a1), vget_low_u8(b1)));
                uint16x8_t hi = vaddq_u16(vaddl_u8(vget_high_u8(a0), vget_high_u8(b0)),
                                          vaddl_u8(vget_high_u8(a1), vget_high_u8(b1)));
                vst1q_u8(d + (size_t)x * 2u, vcombine_u8(vrshrn_n_u16(lo, 2), vrshrn_n_u16(hi, 2)));
            }
        } else if (bpp == 1u && sw >= 32u && dw >= 16u) {
            uint32_t vec_end = (sw / 2u < dw) ? (sw / 2u) : dw;
            vec_end &= ~15u;
            for (; x < vec_end; x += 16u) {
                uint8x16x2_t v0 = vld2q_u8(r0 + (size_t)x * 2u);
                uint8x16x2_t v1 = vld2q_u8(r1 + (size_t)x * 2u);
                uint16x8_t lo = vaddq_u16(vaddl_u8(vget_low_u8(v0.val[0]), vget_low_u8(v0.val[1])),
                                          vaddl_u8(vget_low_u8(v1.val[0]), vget_low_u8(v1.val[1])));
                uint16x8_t hi = vaddq_u16(vaddl_u8(vget_high_u8(v0.val[0]), vget_high_u8(v0.val[1])),
                                          vaddl_u8(vget_high_u8(v1.val[0]), vget_high_u8(v1.val[1])));
                vst1q_u8(d + x, vcombine_u8(vrshrn_n_u16(lo, 2), vrshrn_n_u16(hi, 2)));
            }
        }
#endif
        for (; x < dw; ++x) {
            uint32_t x0 = x * 2u;
            uint32_t x1 = (x0 + 1u < sw) ? (x0 + 1u) : x0;
            const uint8_t* p00 = r0 + (size_t)x0 * bpp;
            const uint8_t* p10 = r0 + (size_t)x1 * bpp;
            const uint8_t* p01 = r1 + (size_t)x0 * bpp;
            const uint8_t* p11 = r1 + (size_t)x1 * bpp;
            uint8_t* dp = d + (size_t)x * bpp;
            for (uint32_t c = 0u; c < bpp; ++c) {
                uint32_t sum = (uint32_t)p00[c] + (uint32_t)p10[c] + (uint32_t)p01[c] + (uint32_t)p11[c];
                dp[c] = (uint8_t)((sum + 2u) >> 2);
            }
        }
    }
}

static int d3d9_decode_dxt_to_bgra(uint32_t fourcc, const uint8_t* src, uint32_t src_rem,
                                   uint32_t w, uint32_t h, uint8_t* dst_bgra) {
    uint32_t blk_sz = (fourcc == 0x31545844u) ? 8u : 16u;
    if (fourcc != 0x31545844u && fourcc != 0x33545844u && fourcc != 0x35545844u) return 0;
    uint32_t bw = (w + 3u) / 4u;
    uint32_t bh = (h + 3u) / 4u;
    for (uint32_t by = 0u; by < bh; ++by) {
        for (uint32_t bx = 0u; bx < bw; ++bx) {
            size_t off = ((size_t)by * bw + bx) * blk_sz;
            if (off + blk_sz > (size_t)src_rem) break;
            const uint8_t* blk = src + off;
            const uint8_t* cblk = (fourcc == 0x31545844u) ? blk : (blk + 8u);
            uint16_t c0 = rd_le16(cblk + 0u);
            uint16_t c1 = rd_le16(cblk + 2u);
            uint32_t lut = rd_le32(cblk + 4u);
            uint8_t pal[4][4];
            pal[0][2] = (uint8_t)(((c0 >> 11) & 31u) * 255u / 31u);
            pal[0][1] = (uint8_t)(((c0 >> 5) & 63u) * 255u / 63u);
            pal[0][0] = (uint8_t)((c0 & 31u) * 255u / 31u);
            pal[0][3] = 255u;
            pal[1][2] = (uint8_t)(((c1 >> 11) & 31u) * 255u / 31u);
            pal[1][1] = (uint8_t)(((c1 >> 5) & 63u) * 255u / 63u);
            pal[1][0] = (uint8_t)((c1 & 31u) * 255u / 31u);
            pal[1][3] = 255u;
            if (fourcc != 0x31545844u || c0 > c1) {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (uint8_t)((2u * pal[0][k] + pal[1][k] + 1u) / 3u);
                    pal[3][k] = (uint8_t)((pal[0][k] + 2u * pal[1][k] + 1u) / 3u);
                }
                pal[2][3] = 255u;
                pal[3][3] = 255u;
            } else {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) >> 1);
                    pal[3][k] = 0u;
                }
                pal[2][3] = 255u;
                pal[3][3] = 0u;
            }
            uint8_t a_pal[8];
            uint64_t a_bits = 0ULL;
            if (fourcc == 0x35545844u) {
                a_pal[0] = blk[0];
                a_pal[1] = blk[1];
                if (a_pal[0] > a_pal[1]) {
                    for (int k = 1; k <= 6; ++k) {
                        a_pal[k + 1] = (uint8_t)(((7 - k) * a_pal[0] + k * a_pal[1] + 3) / 7);
                    }
                } else {
                    for (int k = 1; k <= 4; ++k) {
                        a_pal[k + 1] = (uint8_t)(((5 - k) * a_pal[0] + k * a_pal[1] + 2) / 5);
                    }
                    a_pal[6] = 0u;
                    a_pal[7] = 255u;
                }
                for (int k = 0; k < 6; ++k) {
                    a_bits |= ((uint64_t)blk[2 + k]) << (k * 8);
                }
            }
            for (uint32_t py = 0u; py < 4u; ++py) {
                uint32_t y = by * 4u + py;
                if (y >= h) continue;
                for (uint32_t px = 0u; px < 4u; ++px) {
                    uint32_t x = bx * 4u + px;
                    if (x >= w) continue;
                    uint32_t idx = py * 4u + px;
                    uint32_t ci = (lut >> (idx * 2u)) & 3u;
                    uint8_t* dp = dst_bgra + ((size_t)y * w + x) * 4u;
                    dp[0] = pal[ci][0];
                    dp[1] = pal[ci][1];
                    dp[2] = pal[ci][2];
                    if (fourcc == 0x33545844u) {
                        uint8_t ab = blk[idx >> 1];
                        uint8_t a4 = (idx & 1u) ? (ab >> 4) : (ab & 0x0Fu);
                        dp[3] = (uint8_t)(a4 * 17u);
                    } else if (fourcc == 0x35545844u) {
                        uint32_t ai = (uint32_t)((a_bits >> (idx * 3u)) & 7ULL);
                        dp[3] = a_pal[ai];
                    } else {
                        dp[3] = pal[ci][3];
                    }
                }
            }
        }
    }
    return 1;
}

/* Decode a 1-mip DXT1/DXT3/DXT5 image directly into a 2x-downsampled BGRA buffer
 * (averaging each 2x2 quad in L1 cache while decoding each 4x4 BC block).
 * Avoids allocating a full-res 32-bit BGRA buffer for 2048x512 nebula/map textures. */
static int d3d9_decode_dxt_half_to_bgra(uint32_t fourcc, const uint8_t* src, uint32_t src_rem,
                                        uint32_t w, uint32_t h, uint8_t* dst_bgra,
                                        uint32_t dw, uint32_t dh) {
    uint32_t blk_sz = (fourcc == 0x31545844u) ? 8u : 16u;
    if (fourcc != 0x31545844u && fourcc != 0x33545844u && fourcc != 0x35545844u) return 0;
    uint32_t bw = (w + 3u) / 4u;
    uint32_t bh = (h + 3u) / 4u;
    for (uint32_t by = 0u; by < bh; ++by) {
        for (uint32_t bx = 0u; bx < bw; ++bx) {
            size_t off = ((size_t)by * bw + bx) * blk_sz;
            if (off + blk_sz > (size_t)src_rem) break;
            const uint8_t* blk = src + off;
            const uint8_t* cblk = (fourcc == 0x31545844u) ? blk : (blk + 8u);
            uint16_t c0 = rd_le16(cblk + 0u);
            uint16_t c1 = rd_le16(cblk + 2u);
            uint32_t lut = rd_le32(cblk + 4u);
            uint8_t pal[4][4];
            pal[0][2] = (uint8_t)(((c0 >> 11) & 31u) * 255u / 31u);
            pal[0][1] = (uint8_t)(((c0 >> 5) & 63u) * 255u / 63u);
            pal[0][0] = (uint8_t)((c0 & 31u) * 255u / 31u);
            pal[0][3] = 255u;
            pal[1][2] = (uint8_t)(((c1 >> 11) & 31u) * 255u / 31u);
            pal[1][1] = (uint8_t)(((c1 >> 5) & 63u) * 255u / 63u);
            pal[1][0] = (uint8_t)((c1 & 31u) * 255u / 31u);
            pal[1][3] = 255u;
            if (fourcc != 0x31545844u || c0 > c1) {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (uint8_t)((2u * pal[0][k] + pal[1][k] + 1u) / 3u);
                    pal[3][k] = (uint8_t)((pal[0][k] + 2u * pal[1][k] + 1u) / 3u);
                }
                pal[2][3] = 255u;
                pal[3][3] = 255u;
            } else {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) >> 1);
                    pal[3][k] = 0u;
                }
                pal[2][3] = 255u;
                pal[3][3] = 0u;
            }
            uint8_t a_pal[8];
            uint64_t a_bits = 0ULL;
            if (fourcc == 0x35545844u) {
                a_pal[0] = blk[0];
                a_pal[1] = blk[1];
                if (a_pal[0] > a_pal[1]) {
                    for (int k = 1; k <= 6; ++k) {
                        a_pal[k + 1] = (uint8_t)(((7 - k) * a_pal[0] + k * a_pal[1] + 3) / 7);
                    }
                } else {
                    for (int k = 1; k <= 4; ++k) {
                        a_pal[k + 1] = (uint8_t)(((5 - k) * a_pal[0] + k * a_pal[1] + 2) / 5);
                    }
                    a_pal[6] = 0u;
                    a_pal[7] = 255u;
                }
                for (int k = 0; k < 6; ++k) {
                    a_bits |= ((uint64_t)blk[2 + k]) << (k * 8);
                }
            }
            uint8_t px[16][4];
            for (uint32_t i = 0u; i < 16u; ++i) {
                uint32_t ci = (lut >> (i * 2u)) & 3u;
                px[i][0] = pal[ci][0];
                px[i][1] = pal[ci][1];
                px[i][2] = pal[ci][2];
                if (fourcc == 0x33545844u) {
                    uint8_t ab = blk[i >> 1];
                    uint8_t a4 = (i & 1u) ? (ab >> 4) : (ab & 0x0Fu);
                    px[i][3] = (uint8_t)(a4 * 17u);
                } else if (fourcc == 0x35545844u) {
                    px[i][3] = a_pal[(uint32_t)((a_bits >> (i * 3u)) & 7ULL)];
                } else {
                    px[i][3] = pal[ci][3];
                }
            }
            for (uint32_t qy = 0u; qy < 2u; ++qy) {
                uint32_t dy = by * 2u + qy;
                if (dy >= dh) continue;
                uint32_t sy0 = qy * 2u;
                uint32_t sy1 = ((by * 4u + sy0 + 1u) < h) ? (sy0 + 1u) : sy0;
                for (uint32_t qx = 0u; qx < 2u; ++qx) {
                    uint32_t dx = bx * 2u + qx;
                    if (dx >= dw) continue;
                    uint32_t sx0 = qx * 2u;
                    uint32_t sx1 = ((bx * 4u + sx0 + 1u) < w) ? (sx0 + 1u) : sx0;
                    const uint8_t* p00 = px[sy0 * 4u + sx0];
                    const uint8_t* p10 = px[sy0 * 4u + sx1];
                    const uint8_t* p01 = px[sy1 * 4u + sx0];
                    const uint8_t* p11 = px[sy1 * 4u + sx1];
                    uint8_t* dp = dst_bgra + ((size_t)dy * dw + dx) * 4u;
                    for (int c = 0; c < 4; ++c) {
                        dp[c] = (uint8_t)(((uint32_t)p00[c] + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                    }
                }
            }
        }
    }
    return 1;
}

static inline uint16_t d3d9_pack_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)((((uint32_t)r >> 3) << 11) | (((uint32_t)g >> 2) << 5) | ((uint32_t)b >> 3));
}

/* Fast real-time BGRA8 -> DXT1/DXT3/DXT5 encoder for auto-generated mip levels.
 * Preserves compressed BCn format end-to-end so MALVYR 9 MTE transcodes all mips
 * to ASTC 4x4 (8 bpp = 4x less VRAM & Mali LPDDR bandwidth than A8R8G8B8!). */
static void d3d9_encode_bgra_to_dxt(uint32_t fourcc, const uint8_t* src_bgra,
                                    uint32_t w, uint32_t h,
                                    uint8_t* dst_dxt, uint32_t dst_pitch) {
    uint32_t blk_sz = (fourcc == 0x31545844u) ? 8u : 16u;
    uint32_t bw = (w + 3u) / 4u;
    uint32_t bh = (h + 3u) / 4u;
    if (dst_pitch < bw * blk_sz) dst_pitch = bw * blk_sz;

    for (uint32_t by = 0u; by < bh; ++by) {
        uint8_t* row_out = dst_dxt + (size_t)by * dst_pitch;
        for (uint32_t bx = 0u; bx < bw; ++bx) {
            uint8_t px[16][4];
            uint8_t min_r = 255u, min_g = 255u, min_b = 255u, min_a = 255u;
            uint8_t max_r = 0u, max_g = 0u, max_b = 0u, max_a = 0u;
            int has_dxt1_trans = 0;

            for (uint32_t py = 0u; py < 4u; ++py) {
                uint32_t sy = by * 4u + py;
                if (sy >= h) sy = h - 1u;
                const uint8_t* sr = src_bgra + (size_t)sy * w * 4u;
                for (uint32_t px_x = 0u; px_x < 4u; ++px_x) {
                    uint32_t sx = bx * 4u + px_x;
                    if (sx >= w) sx = w - 1u;
                    const uint8_t* sp = sr + (size_t)sx * 4u;
                    uint32_t idx = py * 4u + px_x;
                    uint8_t b = sp[0], g = sp[1], r = sp[2], a = sp[3];
                    px[idx][0] = b; px[idx][1] = g; px[idx][2] = r; px[idx][3] = a;
                    if (a < min_a) min_a = a;
                    if (a > max_a) max_a = a;
                    if (fourcc == 0x31545844u && a < 128u) {
                        has_dxt1_trans = 1;
                    } else {
                        if (r < min_r) min_r = r;
                        if (g < min_g) min_g = g;
                        if (b < min_b) min_b = b;
                        if (r > max_r) max_r = r;
                        if (g > max_g) max_g = g;
                        if (b > max_b) max_b = b;
                    }
                }
            }
            if (min_r > max_r) { min_r = max_r = 0u; min_g = max_g = 0u; min_b = max_b = 0u; }

            uint8_t* blk = row_out + (size_t)bx * blk_sz;
            if (fourcc == 0x33545844u) {
                for (uint32_t i = 0u; i < 8u; ++i) {
                    uint8_t a0 = (uint8_t)((px[i * 2u][3] + 8u) * 15u / 255u);
                    uint8_t a1 = (uint8_t)((px[i * 2u + 1u][3] + 8u) * 15u / 255u);
                    if (a0 > 15u) a0 = 15u;
                    if (a1 > 15u) a1 = 15u;
                    blk[i] = (uint8_t)(a0 | (a1 << 4));
                }
            } else if (fourcc == 0x35545844u) {
                blk[0] = max_a;
                blk[1] = min_a;
                if (max_a == min_a) {
                    memset(blk + 2u, 0, 6u);
                } else {
                    int apal[8];
                    apal[0] = (int)max_a;
                    apal[1] = (int)min_a;
                    for (int k = 1; k <= 6; ++k) {
                        apal[k + 1] = ((7 - k) * (int)max_a + k * (int)min_a + 3) / 7;
                    }
                    uint64_t abits = 0ULL;
                    for (uint32_t i = 0u; i < 16u; ++i) {
                        int a = (int)px[i][3];
                        uint32_t best_k = 0u;
                        int best_d = 10000;
                        for (uint32_t k = 0u; k < 8u; ++k) {
                            int d = a - apal[k];
                            if (d < 0) d = -d;
                            if (d < best_d) { best_d = d; best_k = k; if (d == 0) break; }
                        }
                        abits |= ((uint64_t)best_k) << (i * 3u);
                    }
                    for (int k = 0; k < 6; ++k) blk[2 + k] = (uint8_t)((abits >> (k * 8)) & 0xFFu);
                }
            }

            uint8_t* cblk = (fourcc == 0x31545844u) ? blk : (blk + 8u);
            uint8_t ir = (uint8_t)((max_r - min_r) >> 4);
            uint8_t ig = (uint8_t)((max_g - min_g) >> 4);
            uint8_t ib = (uint8_t)((max_b - min_b) >> 4);
            uint8_t e0r = (uint8_t)(max_r - ir), e0g = (uint8_t)(max_g - ig), e0b = (uint8_t)(max_b - ib);
            uint8_t e1r = (uint8_t)(min_r + ir), e1g = (uint8_t)(min_g + ig), e1b = (uint8_t)(min_b + ib);
            uint16_t c0 = d3d9_pack_rgb565(e0r, e0g, e0b);
            uint16_t c1 = d3d9_pack_rgb565(e1r, e1g, e1b);
            uint32_t lut = 0u;

            if (fourcc == 0x31545844u && has_dxt1_trans) {
                if (c0 > c1) { uint16_t t = c0; c0 = c1; c1 = t; }
                int pal[3][3];
                pal[0][2] = (int)(((c0 >> 11) & 31u) * 255u / 31u);
                pal[0][1] = (int)(((c0 >> 5) & 63u) * 255u / 63u);
                pal[0][0] = (int)((c0 & 31u) * 255u / 31u);
                pal[1][2] = (int)(((c1 >> 11) & 31u) * 255u / 31u);
                pal[1][1] = (int)(((c1 >> 5) & 63u) * 255u / 63u);
                pal[1][0] = (int)((c1 & 31u) * 255u / 31u);
                for (int k = 0; k < 3; ++k) pal[2][k] = (pal[0][k] + pal[1][k]) >> 1;
                for (uint32_t i = 0u; i < 16u; ++i) {
                    if (px[i][3] < 128u) {
                        lut |= (3u << (i * 2u));
                    } else {
                        uint32_t best = 0u;
                        int best_d = 1000000;
                        for (uint32_t k = 0u; k < 3u; ++k) {
                            int db = (int)px[i][0] - pal[k][0]; if (db < 0) db = -db;
                            int dg = (int)px[i][1] - pal[k][1]; if (dg < 0) dg = -dg;
                            int dr = (int)px[i][2] - pal[k][2]; if (dr < 0) dr = -dr;
                            int d = dr * 2 + dg * 3 + db;
                            if (d < best_d) { best_d = d; best = k; }
                        }
                        lut |= (best << (i * 2u));
                    }
                }
            } else {
                if (c0 < c1) { uint16_t t = c0; c0 = c1; c1 = t; }
                if (c0 == c1) {
                    lut = 0u;
                } else {
                    int pal[4][3];
                    pal[0][2] = (int)(((c0 >> 11) & 31u) * 255u / 31u);
                    pal[0][1] = (int)(((c0 >> 5) & 63u) * 255u / 63u);
                    pal[0][0] = (int)((c0 & 31u) * 255u / 31u);
                    pal[1][2] = (int)(((c1 >> 11) & 31u) * 255u / 31u);
                    pal[1][1] = (int)(((c1 >> 5) & 63u) * 255u / 63u);
                    pal[1][0] = (int)((c1 & 31u) * 255u / 31u);
                    for (int k = 0; k < 3; ++k) {
                        pal[2][k] = (2 * pal[0][k] + pal[1][k] + 1) / 3;
                        pal[3][k] = (pal[0][k] + 2 * pal[1][k] + 1) / 3;
                    }
                    for (uint32_t i = 0u; i < 16u; ++i) {
                        uint32_t best = 0u;
                        int best_d = 1000000;
                        for (uint32_t k = 0u; k < 4u; ++k) {
                            int db = (int)px[i][0] - pal[k][0]; if (db < 0) db = -db;
                            int dg = (int)px[i][1] - pal[k][1]; if (dg < 0) dg = -dg;
                            int dr = (int)px[i][2] - pal[k][2]; if (dr < 0) dr = -dr;
                            int d = dr * 2 + dg * 3 + db;
                            if (d < best_d) { best_d = d; best = k; }
                        }
                        lut |= (best << (i * 2u));
                    }
                }
            }
            cblk[0] = (uint8_t)(c0 & 0xFFu);
            cblk[1] = (uint8_t)(c0 >> 8);
            cblk[2] = (uint8_t)(c1 & 0xFFu);
            cblk[3] = (uint8_t)(c1 >> 8);
            cblk[4] = (uint8_t)(lut & 0xFFu);
            cblk[5] = (uint8_t)((lut >> 8) & 0xFFu);
            cblk[6] = (uint8_t)((lut >> 16) & 0xFFu);
            cblk[7] = (uint8_t)((lut >> 24) & 0xFFu);
        }
    }
}

/* Upload a 1-mip DXT1/DXT3/DXT5 source DDS as a full compressed BCn mipchain.
 * When within MaxTex, mip 0 is copied verbatim (zero CPU decode/re-encode, bit-exact art)
 * and mip 1..N are generated from half-res BGRA and compressed back to BCn.
 * When larger than MaxTex (e.g. 2048x512 nebula -> 1024x256), mip 0 is decoded directly
 * to half-res BGRA (4x less RAM) and all mips are compressed as BCn for MTE/ASTC 4x4. */
static HRESULT upload_dxt_mipchain(IDirect3DDevice9* dev,
                                   uint32_t fourcc, const uint8_t* src_dxt, uint32_t src_rem,
                                   uint32_t eff_w, uint32_t eff_h, uint32_t target_mips,
                                   DWORD usage, D3DPOOL pool,
                                   IDirect3DTexture9** out_tex,
                                   uint32_t* out_up_w, uint32_t* out_up_h, uint32_t* out_up_mips) {
    uint32_t cap_dim = __atomic_load_n(&s_max_texture_dim, __ATOMIC_ACQUIRE);
    uint32_t up_w = eff_w, up_h = eff_h;
    uint32_t clamp_steps = 0u;
    while (cap_dim > 0u && (up_w > cap_dim || up_h > cap_dim) && (up_w > 4u || up_h > 4u)) {
        up_w = (up_w > 1u) ? (up_w >> 1) : 1u;
        up_h = (up_h > 1u) ? (up_h >> 1) : 1u;
        clamp_steps++;
    }
    uint32_t max_m = d3d9_calc_full_mip_count(up_w, up_h);
    uint32_t up_mips = (target_mips == 0u || target_mips > max_m) ? max_m : target_mips;
    if (up_mips < 2u && max_m >= 2u) up_mips = max_m;

    IDirect3DTexture9* tex = NULL;
    D3DPOOL use_pool = (pool == D3DPOOL_DEFAULT) ? D3DPOOL_MANAGED : pool;
    HRESULT hr = dev->lpVtbl->CreateTexture(dev, up_w, up_h, up_mips,
                                            usage, (D3DFORMAT)fourcc, D3DPOOL_MANAGED, &tex, NULL);
    if (FAILED(hr) && use_pool != D3DPOOL_DEFAULT) {
        hr = dev->lpVtbl->CreateTexture(dev, up_w, up_h, up_mips,
                                        usage, (D3DFORMAT)fourcc, pool, &tex, NULL);
    }
    if (FAILED(hr) || !tex) return hr;

    uint32_t half_w = (eff_w > 1u) ? (eff_w >> 1) : 1u;
    uint32_t half_h = (eff_h > 1u) ? (eff_h >> 1) : 1u;
    uint8_t* cur_bgra = (uint8_t*)malloc((size_t)half_w * half_h * 4u);
    if (!cur_bgra) {
        tex->lpVtbl->Release(tex);
        return (HRESULT)E_OUTOFMEMORY;
    }
    if (!d3d9_decode_dxt_half_to_bgra(fourcc, src_dxt, src_rem, eff_w, eff_h, cur_bgra, half_w, half_h)) {
        free(cur_bgra);
        tex->lpVtbl->Release(tex);
        return (HRESULT)E_FAIL;
    }

    uint32_t bw = half_w, bh = half_h;
    uint32_t start_lvl = 0u;
    if (clamp_steps == 0u) {
        /* Copy original compressed DXT mip 0 verbatim: zero decode/encode loss! */
        uint32_t src_row_bytes = 0u, rows = 0u;
        d3d9_surface_mip_geom((D3DFORMAT)fourcc, eff_w, eff_h, &src_row_bytes, &rows);
        uint32_t need = src_row_bytes * rows;
        if (need > src_rem) need = src_rem;
        D3DLOCKED_RECT lr = {0};
        if (SUCCEEDED(tex->lpVtbl->LockRect(tex, 0u, &lr, NULL, 0u)) && lr.pBits) {
            uint8_t* dst = (uint8_t*)lr.pBits;
            if ((uint32_t)lr.Pitch == src_row_bytes) {
                memcpy(dst, src_dxt, need);
            } else {
                uint32_t copy_w = src_row_bytes < (uint32_t)lr.Pitch ? src_row_bytes : (uint32_t)lr.Pitch;
                for (uint32_t r = 0u; r < rows && (r * src_row_bytes) < need; ++r) {
                    uint32_t avail = need - r * src_row_bytes;
                    if (avail > copy_w) avail = copy_w;
                    memcpy(dst + (size_t)r * (uint32_t)lr.Pitch, src_dxt + (size_t)r * src_row_bytes, avail);
                }
            }
            tex->lpVtbl->UnlockRect(tex, 0u);
        }
        start_lvl = 1u;
    } else {
        /* We already did 1 halving step into half_w x half_h; apply remaining clamp steps if any. */
        while ((bw > up_w || bh > up_h) && (bw > 1u || bh > 1u)) {
            uint32_t nw = (bw > 1u) ? (bw >> 1) : 1u;
            uint32_t nh = (bh > 1u) ? (bh >> 1) : 1u;
            uint8_t* nxt = (uint8_t*)malloc((size_t)nw * nh * 4u);
            if (!nxt) break;
            d3d9_box_downsample_u8(cur_bgra, bw, bh, nxt, nw, nh, 4u);
            free(cur_bgra);
            cur_bgra = nxt;
            bw = nw; bh = nh;
        }
        start_lvl = 0u;
    }

    uint32_t next_w = (bw > 1u) ? (bw >> 1) : 1u;
    uint32_t next_h = (bh > 1u) ? (bh >> 1) : 1u;
    uint8_t* tmp_bgra = (start_lvl + 1u < up_mips) ? (uint8_t*)malloc((size_t)next_w * next_h * 4u) : NULL;

    for (UINT lvl = start_lvl; lvl < up_mips; ++lvl) {
        D3DLOCKED_RECT lr = {0};
        if (SUCCEEDED(tex->lpVtbl->LockRect(tex, lvl, &lr, NULL, 0u)) && lr.pBits) {
            d3d9_encode_bgra_to_dxt(fourcc, cur_bgra, bw, bh, (uint8_t*)lr.pBits, (uint32_t)lr.Pitch);
            tex->lpVtbl->UnlockRect(tex, lvl);
        }
        if (lvl + 1u < up_mips) {
            uint32_t nw = (bw > 1u) ? (bw >> 1) : 1u;
            uint32_t nh = (bh > 1u) ? (bh >> 1) : 1u;
            if (!tmp_bgra) break;
            d3d9_box_downsample_u8(cur_bgra, bw, bh, tmp_bgra, nw, nh, 4u);
            { uint8_t* swp = cur_bgra; cur_bgra = tmp_bgra; tmp_bgra = swp; }
            bw = nw; bh = nh;
        }
    }

    free(tmp_bgra);
    free(cur_bgra);
    *out_tex = tex;
    if (out_up_w) *out_up_w = up_w;
    if (out_up_h) *out_up_h = up_h;
    if (out_up_mips) *out_up_mips = up_mips;
    return D3D_OK;
}

static HRESULT upload_cpu_mipchain(IDirect3DDevice9* dev,
                                   uint8_t* lvl0_buf, uint32_t w, uint32_t h,
                                   uint32_t bpp, uint32_t target_mips,
                                   DWORD usage, D3DFORMAT create_fmt, D3DPOOL pool,
                                   IDirect3DTexture9** out_tex) {
    uint32_t max_dim = __atomic_load_n(&s_max_texture_dim, __ATOMIC_ACQUIRE);
    uint8_t* cur_buf = lvl0_buf;
    uint8_t* tmp_buf = NULL;
    int cur_owned = 0;

    if (max_dim > 0u && target_mips > 1u && (w > max_dim || h > max_dim)) {
        uint32_t orig_w = w, orig_h = h;
        while ((w > max_dim || h > max_dim) && (w > 4u || h > 4u)) {
            uint32_t nw = (w > 1u) ? (w >> 1) : 1u;
            uint32_t nh = (h > 1u) ? (h >> 1) : 1u;
            uint8_t* next = (uint8_t*)malloc((size_t)nw * nh * bpp);
            if (!next) break;
            d3d9_box_downsample_u8(cur_buf, w, h, next, nw, nh, bpp);
            if (cur_owned) free(cur_buf);
            cur_buf = next;
            cur_owned = 1;
            w = nw; h = nh;
        }
        if (w != orig_w || h != orig_h) {
            uint32_t max_m = d3d9_calc_full_mip_count(w, h);
            if (target_mips > max_m) target_mips = max_m;
        }
    }

    uint32_t max_m = d3d9_calc_full_mip_count(w, h);
    if (target_mips == 0u || target_mips > max_m) target_mips = max_m;

    IDirect3DTexture9* tex = NULL;
    D3DPOOL use_pool = (pool == D3DPOOL_DEFAULT) ? D3DPOOL_MANAGED : pool;
    HRESULT hr = dev->lpVtbl->CreateTexture(dev, w, h, target_mips,
                                            usage, create_fmt, D3DPOOL_MANAGED, &tex, NULL);
    if (FAILED(hr) && use_pool != D3DPOOL_DEFAULT) {
        hr = dev->lpVtbl->CreateTexture(dev, w, h, target_mips,
                                        usage, create_fmt, pool, &tex, NULL);
    }
    if (FAILED(hr) || !tex) {
        if (cur_owned) free(cur_buf);
        return hr;
    }

    if (target_mips > 1u) {
        uint32_t nw = (w > 1u) ? (w >> 1) : 1u;
        uint32_t nh = (h > 1u) ? (h >> 1) : 1u;
        tmp_buf = (uint8_t*)malloc((size_t)nw * nh * bpp);
    }

    uint32_t cw = w, ch = h;
    for (UINT lvl = 0u; lvl < target_mips; ++lvl) {
        D3DLOCKED_RECT lr = {0};
        if (SUCCEEDED(tex->lpVtbl->LockRect(tex, lvl, &lr, NULL, 0u)) && lr.pBits) {
            uint8_t* dst = (uint8_t*)lr.pBits;
            uint32_t row_bytes = cw * bpp;
            if ((uint32_t)lr.Pitch == row_bytes) {
                memcpy(dst, cur_buf, (size_t)row_bytes * ch);
            } else {
                uint32_t copy_w = row_bytes < (uint32_t)lr.Pitch ? row_bytes : (uint32_t)lr.Pitch;
                for (uint32_t y = 0u; y < ch; ++y) {
                    memcpy(dst + (size_t)y * (uint32_t)lr.Pitch, cur_buf + (size_t)y * row_bytes, copy_w);
                }
            }
            tex->lpVtbl->UnlockRect(tex, lvl);
        }
        if (lvl + 1u < target_mips) {
            uint32_t nw = (cw > 1u) ? (cw >> 1) : 1u;
            uint32_t nh = (ch > 1u) ? (ch >> 1) : 1u;
            if (!tmp_buf) break;
            d3d9_box_downsample_u8(cur_buf, cw, ch, tmp_buf, nw, nh, bpp);
            if (!cur_owned) {
                cur_buf = (uint8_t*)malloc((size_t)nw * nh * bpp);
                if (!cur_buf) break;
                cur_owned = 1;
            }
            memcpy(cur_buf, tmp_buf, (size_t)nw * nh * bpp);
            cw = nw; ch = nh;
        }
    }

    if (tmp_buf) free(tmp_buf);
    if (cur_owned) free(cur_buf);
    *out_tex = tex;
    return D3D_OK;
}

static HRESULT create_texture_from_memory_internal(IDirect3DDevice9* dev,
                                                   const uint8_t* src_data,
                                                   uint32_t src_size,
                                                   UINT req_mips,
                                                   D3DFORMAT req_fmt,
                                                   DWORD usage,
                                                   D3DPOOL pool,
                                                   IDirect3DTexture9** out_tex) {
    if (!dev || !src_data || src_size < 18u || !out_tex) return (HRESULT)D3DERR_INVALIDCALL;
    *out_tex = NULL;

    SKYRECOM_D3DXIMAGE_INFO32 info;
    uint32_t payload_off = 0u;
    if (!parse_image_info_mem(src_data, src_size, &info, &payload_off)) {
        return (HRESULT)SKYRECOM_D3DXERR_INVALIDDATA;
    }

    int want_default_mips = (req_mips == 0u || req_mips == 0xFFFFFFFFu);

    D3DFORMAT create_fmt = (req_fmt != 0u && (uint32_t)req_fmt != 0xFFFFFFFFu)
        ? req_fmt : (D3DFORMAT)info.Format;
    /* Vulkan/MALVYR 9 does not natively render 24-bit R8G8B8; expand uncompressed 24-bit to X8R8G8B8 */
    int expand_bgr24 = ((uint32_t)info.Format == 20u && (uint32_t)create_fmt == 20u);
    if (expand_bgr24) create_fmt = D3DFMT_X8R8G8B8;

    /* Handle BMP (iff=0) and TGA (iff=2) via independent CPU decoder -> A8R8G8B8 texture */
    if (info.ImageFileFormat == 0u || info.ImageFileFormat == 2u) {
        if (info.Width == 0u || info.Height == 0u || info.Width > 8192u || info.Height > 8192u) {
            return (HRESULT)SKYRECOM_D3DXERR_INVALIDDATA;
        }
        uint8_t* bgra = (uint8_t*)calloc((size_t)info.Width * (size_t)info.Height, 4u);
        if (!bgra) return (HRESULT)E_OUTOFMEMORY;
        int dec_ok = (info.ImageFileFormat == 0u)
            ? decode_bmp_to_bgra(src_data, src_size, info.Width, info.Height, bgra)
            : decode_tga_to_bgra(src_data, src_size, info.Width, info.Height, bgra);
        if (!dec_ok) {
            free(bgra);
            return (HRESULT)SKYRECOM_D3DXERR_INVALIDDATA;
        }
        uint32_t target_mips = want_default_mips
            ? d3d9_calc_full_mip_count(info.Width, info.Height)
            : ((req_mips == 0xFFFFFFFEu) ? 1u : req_mips);
        HRESULT hr = upload_cpu_mipchain(dev, bgra, info.Width, info.Height, 4u,
                                         target_mips, usage, D3DFMT_A8R8G8B8, pool, out_tex);
        free(bgra);
        return hr;
    }

    if (info.ImageFileFormat != 4u /* not DDS */) {
        if (d3d9_trace_enabled()) {
            fprintf(stderr, "[D3DX9] CreateTextureFromMemory unsupported iff=%u (%ux%u fmt=%u) -> INVALIDDATA\n",
                    info.ImageFileFormat, info.Width, info.Height, (unsigned)create_fmt);
        }
        return (HRESULT)SKYRECOM_D3DXERR_INVALIDDATA;
    }

    const uint8_t* cur = src_data + payload_off;
    uint32_t rem = (payload_off <= src_size) ? (src_size - payload_off) : 0u;
    uint32_t eff_w = info.Width;
    uint32_t eff_h = info.Height;
    uint32_t eff_mips = info.MipLevels;

    /* D3DX9 spec compliance: D3DXCreateTextureFromFileInMemory (MipLevels = D3DX_DEFAULT)
     * automatically generates a full mip chain when the source DDS has <= 1 mip level.
     * TESV.exe (BSTextureManager::LoadTexture @ 0x00C7365A) rejects any world/actor
     * texture whose GetMipMapLevels() <= 1 and replaces it with 16x16 pDefaultNormalMap. */
    uint32_t full_mips = d3d9_calc_full_mip_count(eff_w, eff_h);
    uint32_t target_mips = eff_mips;
    if (want_default_mips) {
        if (eff_mips <= 1u && full_mips > 1u) target_mips = full_mips;
    } else if (req_mips != 0xFFFFFFFEu /* D3DX_FROM_FILE */ && req_mips > eff_mips) {
        target_mips = (req_mips > full_mips) ? full_mips : req_mips;
    }

    if (target_mips > eff_mips && eff_w <= 8192u && eff_h <= 8192u) {
        uint32_t src_fmt = info.Format;
        int is_dxt = (src_fmt == 0x31545844u || src_fmt == 0x33545844u || src_fmt == 0x35545844u);
        if (is_dxt) {
            /* Keep BCn (DXT1/DXT3/DXT5) compressed end-to-end instead of inflating to A8R8G8B8!
             * Allows MALVYR 9 MTE to transcode all mip levels to ASTC 4x4 (4x less VRAM & Mali bandwidth),
             * and eliminates full-res CPU DXT5 decoding when opening StatsMenu / MapMenu. */
            uint32_t up_w = eff_w, up_h = eff_h, up_mips = target_mips;
            HRESULT hr = upload_dxt_mipchain(dev, src_fmt, cur, rem, eff_w, eff_h, target_mips,
                                             usage, pool, out_tex, &up_w, &up_h, &up_mips);
            if (SUCCEEDED(hr) && *out_tex) {
                static uint32_t s_autogen_bcn_logged = 0u;
                if (__atomic_fetch_add(&s_autogen_bcn_logged, 1u, __ATOMIC_RELAXED) < 16u) {
                    fprintf(stderr, "[D3DX9:AUTOGEN_MIP] generated %u BCn mips for %ux%u (src=%ux%u fmt=0x%X -> dst=0x%X)\n",
                            up_mips, up_w, up_h, eff_w, eff_h, src_fmt, src_fmt);
                }
                return D3D_OK;
            }
        }
        uint32_t dst_bpp = 0u;
        D3DFORMAT dst_fmt = create_fmt;
        if (expand_bgr24 || src_fmt == 21u || src_fmt == 22u || src_fmt == 32u || src_fmt == 33u) {
            dst_bpp = 4u;
        } else if (src_fmt == 28u || src_fmt == 50u) {
            dst_bpp = 1u;
        } else if (src_fmt == 51u) {
            dst_bpp = 2u;
        } else if (is_dxt) {
            dst_bpp = 4u;
            dst_fmt = D3DFMT_A8R8G8B8;
        }
        if (dst_bpp > 0u) {
            uint8_t* lvl0 = (uint8_t*)calloc((size_t)eff_w * eff_h, dst_bpp);
            if (lvl0) {
                int prep_ok = 0;
                if (expand_bgr24) {
                    uint32_t row_bytes = eff_w * 3u;
                    for (uint32_t y = 0u; y < eff_h && (size_t)y * row_bytes + 2u < (size_t)rem; ++y) {
                        const uint8_t* sr = cur + (size_t)y * row_bytes;
                        uint8_t* dr = lvl0 + (size_t)y * eff_w * 4u;
                        uint32_t avail_px = (rem - y * row_bytes) / 3u;
                        if (avail_px > eff_w) avail_px = eff_w;
                        for (uint32_t x = 0u; x < avail_px; ++x) {
                            dr[x * 4u + 0u] = sr[x * 3u + 0u];
                            dr[x * 4u + 1u] = sr[x * 3u + 1u];
                            dr[x * 4u + 2u] = sr[x * 3u + 2u];
                            dr[x * 4u + 3u] = 0xFFu;
                        }
                    }
                    prep_ok = 1;
                } else if (is_dxt) {
                    prep_ok = d3d9_decode_dxt_to_bgra(src_fmt, cur, rem, eff_w, eff_h, lvl0);
                } else {
                    size_t need = (size_t)eff_w * eff_h * dst_bpp;
                    if (need > rem) need = rem;
                    memcpy(lvl0, cur, need);
                    prep_ok = 1;
                }
                if (prep_ok) {
                    /* Universal low-overhead MaxTex cap BEFORE mipchain generation:
                     * Prevents 2048x512 DXT5 menu/map textures from stalling the main thread
                     * and blowing VRAM on Helio G99 / Mali-G72 / mobile SoCs! */
                    uint32_t cap_dim = __atomic_load_n(&s_max_texture_dim, __ATOMIC_ACQUIRE);
                    uint32_t up_w = eff_w, up_h = eff_h;
                    uint8_t* up_buf = lvl0;
                    while (cap_dim > 0u && (up_w > cap_dim || up_h > cap_dim) && (up_w > 1u || up_h > 1u)) {
                        uint32_t nw = (up_w > 1u) ? (up_w >> 1) : 1u;
                        uint32_t nh = (up_h > 1u) ? (up_h >> 1) : 1u;
                        uint8_t* nxt = (uint8_t*)malloc((size_t)nw * nh * dst_bpp);
                        if (!nxt) break;
                        d3d9_box_downsample_u8(up_buf, up_w, up_h, nxt, nw, nh, dst_bpp);
                        if (up_buf != lvl0) free(up_buf);
                        up_buf = nxt;
                        up_w = nw;
                        up_h = nh;
                    }
                    uint32_t up_mips = d3d9_calc_full_mip_count(up_w, up_h);
                    if (up_mips > target_mips) up_mips = target_mips;
                    HRESULT hr = upload_cpu_mipchain(dev, up_buf, up_w, up_h, dst_bpp,
                                                     up_mips, usage, dst_fmt, pool, out_tex);
                    if (up_buf != lvl0) free(up_buf);
                    free(lvl0);
                    if (SUCCEEDED(hr) && *out_tex) {
                        static uint32_t s_autogen_logged = 0u;
                        if (__atomic_fetch_add(&s_autogen_logged, 1u, __ATOMIC_RELAXED) < 16u) {
                            fprintf(stderr, "[D3DX9:AUTOGEN_MIP] generated %u mips for %ux%u (src=%ux%u fmt=0x%X -> dst=0x%X)\n",
                                    up_mips, up_w, up_h, eff_w, eff_h, src_fmt, (unsigned)dst_fmt);
                        }
                        return D3D_OK;
                    }
                    return hr;
                }
                free(lvl0);
            }
        }
    }

    /* Zero-CPU Mip Cap: skip top mip levels of oversized 2K/4K DDS textures
     * so mobile UMA devices stay well within physical RAM / GL mtrack budget
     * while preserving 100% of custom texture mod art and ASTC disk caching. */
    uint32_t max_dim = __atomic_load_n(&s_max_texture_dim, __ATOMIC_ACQUIRE);
    if (max_dim > 0u && eff_mips > 1u && (eff_w > max_dim || eff_h > max_dim)) {
        uint32_t orig_w = eff_w, orig_h = eff_h;
        while ((eff_w > max_dim || eff_h > max_dim) && eff_mips > 1u && eff_w > 4u && eff_h > 4u) {
            uint32_t skip_row_bytes = 0u, skip_rows = 0u;
            d3d9_surface_mip_geom((D3DFORMAT)info.Format, eff_w, eff_h, &skip_row_bytes, &skip_rows);
            uint32_t skip_bytes = skip_row_bytes * skip_rows;
            if (skip_bytes >= rem) break;
            cur += skip_bytes;
            rem -= skip_bytes;
            eff_w = (eff_w > 1u) ? (eff_w >> 1) : 1u;
            eff_h = (eff_h > 1u) ? (eff_h >> 1) : 1u;
            eff_mips--;
        }
        static uint32_t s_mipcap_logged = 0u;
        if (eff_w != orig_w || eff_h != orig_h) {
            uint32_t n = __atomic_fetch_add(&s_mipcap_logged, 1u, __ATOMIC_RELAXED);
            if (n < 8u) {
                fprintf(stderr, "[D3DX9:MIPCAP] clamped %ux%u -> %ux%u (mips=%u, cap=%u)\n",
                        orig_w, orig_h, eff_w, eff_h, eff_mips, max_dim);
            }
        }
    }

    IDirect3DTexture9* tex = NULL;
    D3DPOOL use_pool = (pool == D3DPOOL_DEFAULT) ? D3DPOOL_MANAGED : pool;
    /* Onda 1 Native Engine Fast-Path (Bloco 4): Direct 1-copy BCn upload straight into MALVYR 9 MTE
     * (skips CreateTexture CPU backing allocation + N x LockRect/UnlockRect shadow copies!). */
    if (s_m9_native && s_m9_native->create_and_upload_bcn_direct && !expand_bgr24 &&
        eff_mips > 0u && eff_mips <= 16u &&
        (info.Format == 0x31545844u || info.Format == 0x33545844u || info.Format == 0x35545844u)) {
        const void* mip_ptrs[16];
        uint32_t mip_rows[16];
        uint32_t mip_sizes[16];
        const uint8_t* mcur = cur;
        uint32_t mrem = rem;
        uint32_t mw = eff_w, mh = eff_h;
        for (UINT lvl = 0u; lvl < eff_mips; ++lvl) {
            uint32_t src_row_bytes = 0u, rows = 0u;
            d3d9_surface_mip_geom((D3DFORMAT)info.Format, mw, mh, &src_row_bytes, &rows);
            uint32_t need = src_row_bytes * rows;
            uint32_t avail = (need <= mrem) ? need : mrem;
            mip_ptrs[lvl]  = (avail > 0u) ? (const void*)mcur : NULL;
            mip_rows[lvl]  = src_row_bytes;
            mip_sizes[lvl] = avail;
            mcur += avail;
            mrem -= avail;
            mw = (mw > 1u) ? (mw >> 1) : 1u;
            mh = (mh > 1u) ? (mh >> 1) : 1u;
        }
        void* raw_tex = NULL;
        HRESULT dhr = (HRESULT)s_m9_native->create_and_upload_bcn_direct(
            dev, eff_w, eff_h, eff_mips, usage, (uint32_t)create_fmt, (uint32_t)use_pool,
            mip_ptrs, mip_rows, mip_sizes, &raw_tex);
        if (SUCCEEDED(dhr) && raw_tex) {
            *out_tex = (IDirect3DTexture9*)raw_tex;
            return D3D_OK;
        }
    }
    HRESULT hr = dev->lpVtbl->CreateTexture(dev, eff_w, eff_h, eff_mips,
                                            usage, create_fmt, D3DPOOL_MANAGED, &tex, NULL);
    if (FAILED(hr) && use_pool != D3DPOOL_DEFAULT) {
        hr = dev->lpVtbl->CreateTexture(dev, eff_w, eff_h, eff_mips,
                                        usage, create_fmt, pool, &tex, NULL);
    }
    if (FAILED(hr) || !tex) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] D3DX9 CreateTexture(%ux%u mips=%u fmt=0x%X pool=%u) -> hr=0x%08X\n",
                    eff_w, eff_h, eff_mips, (unsigned)create_fmt, (unsigned)pool, (unsigned)hr);
        }
        return hr;
    }

    uint32_t w = eff_w, h = eff_h;

    for (UINT lvl = 0u; lvl < eff_mips && rem > 0u; ++lvl) {
        uint32_t src_row_bytes = 0u, rows = 0u;
        d3d9_surface_mip_geom((D3DFORMAT)info.Format, w, h, &src_row_bytes, &rows);
        uint32_t need = src_row_bytes * rows;
        if (need > rem) need = rem;

        D3DLOCKED_RECT lr = {0};
        if (SUCCEEDED(tex->lpVtbl->LockRect(tex, lvl, &lr, NULL, 0u)) && lr.pBits) {
            uint8_t* dst = (uint8_t*)lr.pBits;
            if (expand_bgr24 && w > 0u) {
                for (uint32_t y = 0u; y < h && y * w * 3u + 2u < need; ++y) {
                    const uint8_t* sr = cur + y * w * 3u;
                    uint8_t* dr = dst + y * (uint32_t)lr.Pitch;
                    for (uint32_t x = 0u; x < w; ++x) {
                        dr[x * 4u + 0u] = sr[x * 3u + 0u];
                        dr[x * 4u + 1u] = sr[x * 3u + 1u];
                        dr[x * 4u + 2u] = sr[x * 3u + 2u];
                        dr[x * 4u + 3u] = 0xFFu;
                    }
                }
            } else if ((uint32_t)lr.Pitch == src_row_bytes) {
                memcpy(dst, cur, need);
            } else {
                uint32_t copy_w = src_row_bytes < (uint32_t)lr.Pitch ? src_row_bytes : (uint32_t)lr.Pitch;
                for (uint32_t r = 0u; r < rows && (r * src_row_bytes) < need; ++r) {
                    uint32_t avail = need - r * src_row_bytes;
                    if (avail > copy_w) avail = copy_w;
                    memcpy(dst + r * (uint32_t)lr.Pitch, cur + r * src_row_bytes, avail);
                }
            }
            tex->lpVtbl->UnlockRect(tex, lvl);
        }
        cur += src_row_bytes * rows;
        rem = (src_row_bytes * rows <= rem) ? (rem - src_row_bytes * rows) : 0u;
        w = (w > 1u) ? (w >> 1) : 1u;
        h = (h > 1u) ? (h >> 1) : 1u;
    }

    *out_tex = tex;
    return D3D_OK;
}

/* Bethesda TESV.exe (sub_00CE7300) shrinks DDS buffers when iTexMipMapSkip >= 1
 * (e.g. 512x512 349KB -> 256x256 87KB) into a smaller heap allocation, but still passes
 * the original unshrunk file size to D3DXCreateTextureFromFileInMemory!
 * Checking skyrecom_memory_is_readable(src_va, orig_size) rejects valid textures whenever
 * the shrunk buffer sits near the end of a committed guest heap region, causing random
 * purple (#8080FF) missing diffuse textures. Clamp to the contiguous readable prefix. */
static const uint8_t* d3dx9_map_mem_image_ro(uint32_t src_va, uint32_t req_size,
                                             uint32_t min_hdr_bytes, uint32_t* out_eff_size) {
    if (out_eff_size) *out_eff_size = 0u;
    if (src_va < SKYRECOM_MIN_VALID_VA || req_size < min_hdr_bytes) return NULL;

    const uint8_t* p = (const uint8_t*)g_ro(src_va, req_size);
    if (__builtin_expect(p != NULL, 1)) {
        if (out_eff_size) *out_eff_size = req_size;
        return p;
    }

    uint32_t hdr_probe = (req_size < 148u) ? req_size : 148u;
    if (hdr_probe < min_hdr_bytes) hdr_probe = min_hdr_bytes;
    p = (const uint8_t*)g_ro(src_va, hdr_probe);
    if (!p) {
        if (hdr_probe > min_hdr_bytes) p = (const uint8_t*)g_ro(src_va, min_hdr_bytes);
        if (!p) return NULL;
        hdr_probe = min_hdr_bytes;
    }

    uint32_t readable = hdr_probe;
    uint32_t page_end = ((src_va + readable) + 4095u) & ~4095u;
    if (page_end > src_va) {
        uint32_t to_page = page_end - src_va;
        if (to_page > req_size) to_page = req_size;
        if (to_page > readable && skyrecom_memory_is_readable(src_va + readable, to_page - readable)) {
            readable = to_page;
        }
    }
    while (readable < req_size) {
        uint32_t step = req_size - readable;
        if (step > 4096u) step = 4096u;
        if (!skyrecom_memory_is_readable(src_va + readable, step)) break;
        readable += step;
    }
    static uint32_t s_clamp_logs = 0u;
    if (__atomic_fetch_add(&s_clamp_logs, 1u, __ATOMIC_RELAXED) < 8u) {
        fprintf(stderr, "[SKYRECOM:D3DX9] Rescued shrunk DDS near page end (va=0x%08X req=%u -> readable=%u)\n",
                src_va, req_size, readable);
    }
    if (out_eff_size) *out_eff_size = readable;
    return p;
}

void skyrecom_d3dx9_bridge_GetImageInfoFromFileInMemory_stdcall(void) {
    uint32_t src_va  = d3d9_arg32(0);
    uint32_t size    = d3d9_arg32(1);
    uint32_t info_va = d3d9_arg32(2);
    uint32_t eff_size = 0u;
    const uint8_t* src = d3dx9_map_mem_image_ro(src_va, size, 12u, &eff_size);
    SKYRECOM_D3DXIMAGE_INFO32* out = (SKYRECOM_D3DXIMAGE_INFO32*)g_rw(info_va, sizeof(SKYRECOM_D3DXIMAGE_INFO32));
    if (!src || !out || eff_size < 12u) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] GetImageInfoFromFileInMemory invalid (va=0x%08X size=%u eff=%u out=%p)\n",
                    src_va, size, eff_size, (void*)out);
        }
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 3);
        return;
    }
    uint32_t dummy_off = 0u;
    int ok = parse_image_info_mem(src, eff_size, out, &dummy_off);
    if (d3d9_trace_enabled()) {
        static uint32_t s_gii_log = 0u;
        if (__atomic_fetch_add(&s_gii_log, 1u, __ATOMIC_RELAXED) < 20u) {
            fprintf(stderr, "[D3DX9] GetImageInfoFromFileInMemory(size=%u) -> %s (%ux%u fmt=%u iff=%u)\n",
                    eff_size, ok ? "D3D_OK" : "INVALIDDATA", out->Width, out->Height, out->Format, out->ImageFileFormat);
        }
    }
    d3d9_ret_stdcall(ok ? 0u : (uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 3);
}

void skyrecom_d3dx9_bridge_CreateTextureFromFileInMemory_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    uint32_t src_va   = d3d9_arg32(1);
    uint32_t size     = d3d9_arg32(2);
    uint32_t pptex_va = d3d9_arg32(3);
    uint32_t eff_size = 0u;
    const uint8_t* src = d3dx9_map_mem_image_ro(src_va, size, 18u, &eff_size);
    if (!dev || !src || !pptex_va) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] CreateTextureFromFileInMemory invalid (dev=%p va=0x%08X size=%u eff=%u)\n",
                    (void*)dev, src_va, size, eff_size);
        }
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4);
        return;
    }
    IDirect3DTexture9* tex = NULL;
    HRESULT hr = create_texture_from_memory_internal(dev, src, eff_size, 0u, D3DFMT_UNKNOWN, 0u, D3DPOOL_MANAGED, &tex);
    hr = wrap_out_hr(hr, pptex_va, SKYRECOM_D3D9_IFACE_TEXTURE9, tex);
    if (__builtin_expect(FAILED(hr), 0) && d3d9_tex_err_should_log()) {
        fprintf(stderr, "[SKYRECOM:D3D9:ERR] CreateTextureFromFileInMemory(va=0x%08X req=%u eff=%u) -> hr=0x%08X\n",
                src_va, size, eff_size, (unsigned)hr);
    }
    if (d3d9_trace_enabled()) {
        static uint32_t s_ctfim_log = 0u;
        if (__atomic_fetch_add(&s_ctfim_log, 1u, __ATOMIC_RELAXED) < 20u) {
            fprintf(stderr, "[D3DX9] CreateTextureFromFileInMemory(size=%u) -> 0x%08X\n", eff_size, (unsigned)hr);
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

void skyrecom_d3dx9_bridge_CreateCubeTextureFromFileInMemory_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    uint32_t src_va   = d3d9_arg32(1);
    uint32_t size     = d3d9_arg32(2);
    uint32_t pp_va    = d3d9_arg32(3);
    uint32_t eff_size = 0u;
    const uint8_t* src = d3dx9_map_mem_image_ro(src_va, size, 128u, &eff_size);
    if (!dev || !src || !pp_va) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] CreateCubeTextureFromFileInMemory invalid (dev=%p va=0x%08X size=%u eff=%u)\n",
                    (void*)dev, src_va, size, eff_size);
        }
        uint32_t* pp = (uint32_t*)g_rw(pp_va, 4u);
        if (pp) *pp = 0u;
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4);
        return;
    }
    SKYRECOM_D3DXIMAGE_INFO32 info;
    uint32_t payload_off = 0u;
    if (!parse_dds_header(src, eff_size, &info, &payload_off) || info.Width == 0u) {
        uint32_t* pp = (uint32_t*)g_rw(pp_va, 4u);
        if (pp) *pp = 0u;
        d3d9_ret_stdcall((uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 4);
        return;
    }
    size = eff_size;
    D3DFORMAT create_fmt = (D3DFORMAT)info.Format;
    int expand_bgr24 = ((uint32_t)info.Format == 20u);
    if (expand_bgr24) create_fmt = D3DFMT_X8R8G8B8;

    IDirect3DCubeTexture9* cube = NULL;
    HRESULT hr = dev->lpVtbl->CreateCubeTexture(dev, info.Width, info.MipLevels, 0u,
                                                create_fmt, D3DPOOL_MANAGED, &cube, NULL);
    if (SUCCEEDED(hr) && cube) {
        const uint8_t* cur = src + payload_off;
        uint32_t rem = (payload_off <= size) ? (size - payload_off) : 0u;
        for (UINT face = 0u; face < 6u && rem > 0u; ++face) {
            uint32_t w = info.Width;
            for (UINT lvl = 0u; lvl < info.MipLevels && rem > 0u; ++lvl) {
                uint32_t src_row_bytes = 0u, rows = 0u;
                d3d9_surface_mip_geom((D3DFORMAT)info.Format, w, w, &src_row_bytes, &rows);
                uint32_t need = src_row_bytes * rows;
                if (need > rem) need = rem;
                D3DLOCKED_RECT lr = {0};
                if (SUCCEEDED(cube->lpVtbl->LockRect(cube, (D3DCUBEMAP_FACES)face, lvl, &lr, NULL, 0u)) && lr.pBits) {
                    uint8_t* dst = (uint8_t*)lr.pBits;
                    if (expand_bgr24) {
                        for (uint32_t y = 0u; y < w && y * w * 3u + 2u < need; ++y) {
                            const uint8_t* sr = cur + y * w * 3u;
                            uint8_t* dr = dst + y * (uint32_t)lr.Pitch;
                            for (uint32_t x = 0u; x < w; ++x) {
                                dr[x * 4u + 0u] = sr[x * 3u + 0u];
                                dr[x * 4u + 1u] = sr[x * 3u + 1u];
                                dr[x * 4u + 2u] = sr[x * 3u + 2u];
                                dr[x * 4u + 3u] = 0xFFu;
                            }
                        }
                    } else if ((uint32_t)lr.Pitch == src_row_bytes) {
                        memcpy(dst, cur, need);
                    } else {
                        uint32_t copy_w = src_row_bytes < (uint32_t)lr.Pitch ? src_row_bytes : (uint32_t)lr.Pitch;
                        for (uint32_t r = 0u; r < rows && (r * src_row_bytes) < need; ++r) {
                            uint32_t avail = need - r * src_row_bytes;
                            if (avail > copy_w) avail = copy_w;
                            memcpy(dst + r * (uint32_t)lr.Pitch, cur + r * src_row_bytes, avail);
                        }
                    }
                    cube->lpVtbl->UnlockRect(cube, (D3DCUBEMAP_FACES)face, lvl);
                }
                cur += src_row_bytes * rows;
                rem = (src_row_bytes * rows <= rem) ? (rem - src_row_bytes * rows) : 0u;
                w = (w > 1u) ? (w >> 1) : 1u;
            }
        }
    }
    hr = wrap_out_hr(hr, pp_va, SKYRECOM_D3D9_IFACE_CUBETEXTURE9, cube);
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3DX9] CreateCubeTextureFromFileInMemory(%ux%u mips=%u fmt=%u size=%u) -> 0x%08X\n",
                info.Width, info.Height, info.MipLevels, info.Format, size, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

void skyrecom_d3dx9_bridge_CreateVolumeTextureFromFileInMemory_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    uint32_t src_va   = d3d9_arg32(1);
    uint32_t size     = d3d9_arg32(2);
    uint32_t pp_va    = d3d9_arg32(3);
    uint32_t eff_size = 0u;
    const uint8_t* src = d3dx9_map_mem_image_ro(src_va, size, 128u, &eff_size);
    if (!dev || !src || !pp_va) {
        if (d3d9_tex_err_should_log()) {
            fprintf(stderr, "[SKYRECOM:D3D9:ERR] CreateVolumeTextureFromFileInMemory invalid (dev=%p va=0x%08X size=%u eff=%u)\n",
                    (void*)dev, src_va, size, eff_size);
        }
        uint32_t* pp = (uint32_t*)g_rw(pp_va, 4u);
        if (pp) *pp = 0u;
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 4);
        return;
    }
    SKYRECOM_D3DXIMAGE_INFO32 info;
    uint32_t payload_off = 0u;
    if (!parse_dds_header(src, eff_size, &info, &payload_off) || info.Width == 0u || info.Height == 0u) {
        uint32_t* pp = (uint32_t*)g_rw(pp_va, 4u);
        if (pp) *pp = 0u;
        d3d9_ret_stdcall((uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 4);
        return;
    }
    size = eff_size;
    uint32_t depth0 = info.Depth ? info.Depth : 1u;
    D3DFORMAT create_fmt = (D3DFORMAT)info.Format;
    if ((uint32_t)create_fmt == 20u) create_fmt = D3DFMT_X8R8G8B8;

    IDirect3DVolumeTexture9* vtex = NULL;
    HRESULT hr = dev->lpVtbl->CreateVolumeTexture(dev, info.Width, info.Height, depth0, info.MipLevels,
                                                  0u, create_fmt, D3DPOOL_MANAGED, &vtex, NULL);
    if (SUCCEEDED(hr) && vtex) {
        const uint8_t* cur = src + payload_off;
        uint32_t rem = (payload_off <= size) ? (size - payload_off) : 0u;
        uint32_t w = info.Width, h = info.Height, d = depth0;
        for (UINT lvl = 0u; lvl < info.MipLevels && rem > 0u; ++lvl) {
            uint32_t src_row_bytes = 0u, rows = 0u;
            d3d9_surface_mip_geom((D3DFORMAT)info.Format, w, h, &src_row_bytes, &rows);
            uint32_t slice_bytes = src_row_bytes * rows;
            uint32_t vol_bytes = slice_bytes * d;
            D3DLOCKED_BOX lb = {0};
            if (SUCCEEDED(vtex->lpVtbl->LockBox(vtex, lvl, &lb, NULL, 0u)) && lb.pBits) {
                uint8_t* dst = (uint8_t*)lb.pBits;
                uint32_t copy_w = src_row_bytes < (uint32_t)lb.RowPitch ? src_row_bytes : (uint32_t)lb.RowPitch;
                for (uint32_t z = 0u; z < d; ++z) {
                    for (uint32_t r = 0u; r < rows; ++r) {
                        uint32_t soff = z * slice_bytes + r * src_row_bytes;
                        if (soff >= rem) break;
                        uint32_t avail = rem - soff;
                        if (avail > copy_w) avail = copy_w;
                        memcpy(dst + z * (uint32_t)lb.SlicePitch + r * (uint32_t)lb.RowPitch, cur + soff, avail);
                    }
                }
                vtex->lpVtbl->UnlockBox(vtex, lvl);
            }
            cur += vol_bytes;
            rem = (vol_bytes <= rem) ? (rem - vol_bytes) : 0u;
            w = (w > 1u) ? (w >> 1) : 1u;
            h = (h > 1u) ? (h >> 1) : 1u;
            d = (d > 1u) ? (d >> 1) : 1u;
        }
    }
    hr = wrap_out_hr(hr, pp_va, SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9, vtex);
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3DX9] CreateVolumeTextureFromFileInMemory(%ux%ux%u mips=%u fmt=%u) -> 0x%08X\n",
                info.Width, info.Height, depth0, info.MipLevels, info.Format, (unsigned)hr);
    }
    d3d9_ret_stdcall((uint32_t)hr, 4);
}

void skyrecom_d3dx9_bridge_CompileShader_stdcall(void) {
    uint32_t src_va  = d3d9_arg32(0);
    uint32_t src_len = d3d9_arg32(1);
    uint32_t fn_va   = d3d9_arg32(4);
    uint32_t prof_va = d3d9_arg32(5);
    uint32_t sh_va   = d3d9_arg32(7);
    uint32_t err_va  = d3d9_arg32(8);
    uint32_t ct_va   = d3d9_arg32(9);

    uint32_t* sh  = (uint32_t*)g_rw(sh_va, 4u);
    uint32_t* err = (uint32_t*)g_rw(err_va, 4u);
    uint32_t* ct  = (uint32_t*)g_rw(ct_va, 4u);
    if (sh) *sh = 0u;
    if (err) *err = 0u;
    if (ct) *ct = 0u;

    const char* src  = (const char*)g_ro(src_va, src_len ? src_len : 1u);
    const char* fn   = fn_va   ? (const char*)g_ro(fn_va, 2u)   : "main";
    const char* prof = prof_va ? (const char*)g_ro(prof_va, 4u) : NULL;
    if (!src || !prof || src_len == 0u) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 10);
        return;
    }
    if (!ensure_arena_initialized() || skyrecom_graphics_bridge_init_thunks() != 0) {
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 10);
        return;
    }

    uint32_t* bytecode = NULL;
    size_t bc_bytes = 0u;
    char err_msg[256] = {0};
    int rc = skyrecom_d3dx9_compile_hlsl(src, src_len, fn ? fn : "main", prof,
                                         &bytecode, &bc_bytes, err_msg, sizeof(err_msg));
    if (rc != 0 || !bytecode || bc_bytes == 0u) {
        if (err && err_msg[0]) {
            *err = create_d3dx_guest_buffer(err_msg, strlen(err_msg) + 1u);
        }
        if (d3d9_trace_enabled()) {
            fprintf(stderr, "[D3DX9] D3DXCompileShader(entry='%s', profile='%s', len=%u) -> FAIL (%s)\n",
                    fn ? fn : "main", prof, src_len, err_msg);
        }
        free(bytecode);
        d3d9_ret_stdcall((uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 10);
        return;
    }

    uint32_t buf_va = create_d3dx_guest_buffer(bytecode, bc_bytes);
    free(bytecode);
    if (buf_va == 0u) {
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 10);
        return;
    }
    if (sh) *sh = buf_va;
    if (d3d9_trace_enabled()) {
        fprintf(stderr, "[D3DX9] D3DXCompileShader(entry='%s', profile='%s', len=%u) -> D3D_OK (bc=%zu B buf=0x%08X)\n",
                fn ? fn : "main", prof, src_len, bc_bytes, buf_va);
    }
    d3d9_ret_stdcall(0u /* D3D_OK */, 10);
}

void skyrecom_d3dx9_bridge_GetImageInfoFromFileA_stdcall(void) {
    const char* path = (const char*)g_ro(d3d9_arg32(0), 2u);
    SKYRECOM_D3DXIMAGE_INFO32* out = (SKYRECOM_D3DXIMAGE_INFO32*)g_rw(d3d9_arg32(1), sizeof(SKYRECOM_D3DXIMAGE_INFO32));
    if (!path || !out) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 2);
        return;
    }
    uint32_t sz = 0u;
    uint8_t* buf = read_vfs_file_all(path, &sz);
    if (!buf) {
        d3d9_ret_stdcall((uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 2);
        return;
    }
    uint32_t off = 0u;
    int ok = parse_image_info_mem(buf, sz, out, &off);
    free(buf);
    d3d9_ret_stdcall(ok ? 0u : (uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 2);
}

void skyrecom_d3dx9_bridge_CreateTextureFromFileExA_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    const char* path      = (const char*)g_ro(d3d9_arg32(1), 2u);
    UINT req_mips         = d3d9_arg32(4);
    DWORD usage           = d3d9_arg32(5);
    D3DFORMAT fmt         = (D3DFORMAT)d3d9_arg32(6);
    D3DPOOL pool          = (D3DPOOL)d3d9_arg32(7);
    uint32_t info_va      = d3d9_arg32(11);
    uint32_t pptex_va     = d3d9_arg32(13);
    if (!dev || !path || !pptex_va) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 14);
        return;
    }
    uint32_t sz = 0u;
    uint8_t* buf = read_vfs_file_all(path, &sz);
    if (!buf) {
        d3d9_ret_stdcall((uint32_t)SKYRECOM_D3DXERR_INVALIDDATA, 14);
        return;
    }
    if (info_va) {
        SKYRECOM_D3DXIMAGE_INFO32* out_info = (SKYRECOM_D3DXIMAGE_INFO32*)g_rw(info_va, sizeof(SKYRECOM_D3DXIMAGE_INFO32));
        uint32_t off = 0u;
        if (out_info) parse_image_info_mem(buf, sz, out_info, &off);
    }
    IDirect3DTexture9* tex = NULL;
    HRESULT hr = create_texture_from_memory_internal(dev, buf, sz, req_mips, fmt, usage, pool, &tex);
    free(buf);
    hr = wrap_out_hr(hr, pptex_va, SKYRECOM_D3D9_IFACE_TEXTURE9, tex);
    d3d9_ret_stdcall((uint32_t)hr, 14);
}

static void blit_convert_rows(uint8_t* dst, uint32_t dst_pitch, D3DFORMAT dst_fmt,
                              const uint8_t* src, uint32_t src_pitch, D3DFORMAT src_fmt,
                              uint32_t w, uint32_t h) {
    if (dst_fmt == src_fmt) {
        uint32_t row_bytes = 0u, rows = 0u;
        d3d9_surface_mip_geom(src_fmt, w, h, &row_bytes, &rows);
        uint32_t copy_w = row_bytes < dst_pitch ? row_bytes : dst_pitch;
        for (uint32_t r = 0u; r < rows; ++r) {
            memcpy(dst + r * dst_pitch, src + r * src_pitch, copy_w);
        }
        return;
    }
    uint32_t df = (uint32_t)dst_fmt, sf = (uint32_t)src_fmt;
    /* Common uncompressed conversions: R8G8B8(20), A8R8G8B8(21), X8R8G8B8(22), A8(28), A8B8G8R8(32), L8(50) */
    for (uint32_t y = 0u; y < h; ++y) {
        const uint8_t* sr = src + y * src_pitch;
        uint8_t* dr = dst + y * dst_pitch;
        for (uint32_t x = 0u; x < w; ++x) {
            uint8_t b = 0, g = 0, r = 0, a = 255;
            if (sf == 21u || sf == 22u) { b = sr[x*4+0]; g = sr[x*4+1]; r = sr[x*4+2]; a = (sf == 21u) ? sr[x*4+3] : 255u; }
            else if (sf == 32u || sf == 33u) { r = sr[x*4+0]; g = sr[x*4+1]; b = sr[x*4+2]; a = (sf == 32u) ? sr[x*4+3] : 255u; }
            else if (sf == 20u) { b = sr[x*3+0]; g = sr[x*3+1]; r = sr[x*3+2]; a = 255u; }
            else if (sf == 50u) { b = g = r = sr[x]; a = 255u; }
            else if (sf == 28u) { b = g = r = 255u; a = sr[x]; }
            if (df == 21u || df == 22u) { dr[x*4+0] = b; dr[x*4+1] = g; dr[x*4+2] = r; dr[x*4+3] = (df == 21u) ? a : 255u; }
            else if (df == 32u || df == 33u) { dr[x*4+0] = r; dr[x*4+1] = g; dr[x*4+2] = b; dr[x*4+3] = (df == 32u) ? a : 255u; }
            else if (df == 20u) { dr[x*3+0] = b; dr[x*3+1] = g; dr[x*3+2] = r; }
            else if (df == 50u) { dr[x] = r; }
            else if (df == 28u) { dr[x] = a; }
        }
    }
}

void skyrecom_d3dx9_bridge_LoadSurfaceFromSurface_stdcall(void) {
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    const RECT* dst_r      = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    IDirect3DSurface9* src = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(3));
    const RECT* src_r      = (const RECT*)g_ro(d3d9_arg32(5), sizeof(RECT));
    if (!dst || !src) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 8);
        return;
    }
    IDirect3DDevice9* dev = NULL;
    HRESULT hr = (HRESULT)D3DERR_INVALIDCALL;
    if (SUCCEEDED(dst->lpVtbl->GetDevice(dst, &dev)) && dev) {
        hr = dev->lpVtbl->StretchRect(dev, src, src_r, dst, dst_r, D3DTEXF_LINEAR);
        dev->lpVtbl->Release(dev);
        if (SUCCEEDED(hr)) {
            d3d9_ret_stdcall((uint32_t)hr, 8);
            return;
        }
    }
    /* Fallback CPU blit via LockRect/UnlockRect for SYSTEMMEM/MANAGED surfaces */
    D3DSURFACE_DESC sdesc, ddesc;
    if (SUCCEEDED(src->lpVtbl->GetDesc(src, &sdesc)) && SUCCEEDED(dst->lpVtbl->GetDesc(dst, &ddesc))) {
        D3DLOCKED_RECT slr = {0}, dlr = {0};
        if (SUCCEEDED(src->lpVtbl->LockRect(src, &slr, src_r, D3DLOCK_READONLY)) && slr.pBits) {
            if (SUCCEEDED(dst->lpVtbl->LockRect(dst, &dlr, dst_r, 0u)) && dlr.pBits) {
                uint32_t sw = (src_r && src_r->right > src_r->left) ? (uint32_t)(src_r->right - src_r->left) : sdesc.Width;
                uint32_t sh = (src_r && src_r->bottom > src_r->top) ? (uint32_t)(src_r->bottom - src_r->top) : sdesc.Height;
                uint32_t dw = (dst_r && dst_r->right > dst_r->left) ? (uint32_t)(dst_r->right - dst_r->left) : ddesc.Width;
                uint32_t dh = (dst_r && dst_r->bottom > dst_r->top) ? (uint32_t)(dst_r->bottom - dst_r->top) : ddesc.Height;
                uint32_t w = sw < dw ? sw : dw;
                uint32_t h = sh < dh ? sh : dh;
                blit_convert_rows((uint8_t*)dlr.pBits, (uint32_t)dlr.Pitch, ddesc.Format,
                                  (const uint8_t*)slr.pBits, (uint32_t)slr.Pitch, sdesc.Format, w, h);
                dst->lpVtbl->UnlockRect(dst);
                hr = D3D_OK;
            }
            src->lpVtbl->UnlockRect(src);
        }
    }
    d3d9_ret_stdcall((uint32_t)hr, 8);
}

void skyrecom_d3dx9_bridge_LoadSurfaceFromMemory_stdcall(void) {
    IDirect3DSurface9* dst = (IDirect3DSurface9*)unwrap_native(d3d9_arg32(0));
    const RECT* dst_r      = (const RECT*)g_ro(d3d9_arg32(2), sizeof(RECT));
    uint32_t src_va        = d3d9_arg32(3);
    D3DFORMAT src_fmt      = (D3DFORMAT)d3d9_arg32(4);
    UINT src_pitch         = d3d9_arg32(5);
    const RECT* src_r      = (const RECT*)g_ro(d3d9_arg32(7), sizeof(RECT));
    if (!dst || !src_va) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 10);
        return;
    }
    D3DSURFACE_DESC desc;
    if (FAILED(dst->lpVtbl->GetDesc(dst, &desc))) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 10);
        return;
    }
    uint32_t w = (src_r && src_r->right > src_r->left) ? (uint32_t)(src_r->right - src_r->left) : desc.Width;
    uint32_t h = (src_r && src_r->bottom > src_r->top) ? (uint32_t)(src_r->bottom - src_r->top) : desc.Height;
    uint32_t row_bytes = 0u, rows = 0u;
    d3d9_surface_mip_geom(src_fmt, w, h, &row_bytes, &rows);
    uint32_t use_pitch = src_pitch ? src_pitch : row_bytes;
    uint32_t sx_off = 0u, sy_off = 0u;
    if (src_r && src_r->top > 0) sy_off = (uint32_t)src_r->top * use_pitch;
    if (src_r && src_r->left > 0 && w > 0u) sx_off = (uint32_t)src_r->left * (row_bytes / w);
    const uint8_t* src = (const uint8_t*)g_ro(src_va + sy_off + sx_off, use_pitch * rows);
    if (!src) {
        d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 10);
        return;
    }
    D3DLOCKED_RECT lr = {0};
    HRESULT hr = dst->lpVtbl->LockRect(dst, &lr, dst_r, 0u);
    if (SUCCEEDED(hr) && lr.pBits) {
        blit_convert_rows((uint8_t*)lr.pBits, (uint32_t)lr.Pitch, desc.Format,
                          src, use_pitch, src_fmt, w, h);
        dst->lpVtbl->UnlockRect(dst);
    }
    d3d9_ret_stdcall((uint32_t)hr, 10);
}

void skyrecom_d3dx9_bridge_CreateTexture_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    UINT width  = d3d9_arg32(1);
    UINT height = d3d9_arg32(2);
    UINT mips   = d3d9_arg32(3);
    DWORD usage = d3d9_arg32(4);
    D3DFORMAT fmt = (D3DFORMAT)d3d9_arg32(5);
    D3DPOOL pool  = (D3DPOOL)d3d9_arg32(6);
    uint32_t pp_va = d3d9_arg32(7);
    if (!dev || !pp_va) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 8); return; }
    if (width == 0u || width == 0xFFFFFFFFu) width = 1u;
    if (height == 0u || height == 0xFFFFFFFFu) height = 1u;
    if (mips == 0xFFFFFFFFu) mips = 0u;
    if ((uint32_t)fmt == 0u || (uint32_t)fmt == 0xFFFFFFFFu) fmt = D3DFMT_A8R8G8B8;
    IDirect3DTexture9* tex = NULL;
    HRESULT hr = dev->lpVtbl->CreateTexture(dev, width, height, mips, usage, fmt, pool, &tex, NULL);
    hr = wrap_out_hr(hr, pp_va, SKYRECOM_D3D9_IFACE_TEXTURE9, tex);
    d3d9_ret_stdcall((uint32_t)hr, 8);
}

void skyrecom_d3dx9_bridge_CreateEffect_stdcall(void) {
    IDirect3DDevice9* dev = (IDirect3DDevice9*)unwrap_native(d3d9_arg32(0));
    uint32_t pp_va  = d3d9_arg32(7);
    uint32_t err_va = d3d9_arg32(8);
    uint32_t* pp  = (uint32_t*)g_rw(pp_va, 4u);
    uint32_t* err = err_va ? (uint32_t*)g_rw(err_va, 4u) : NULL;
    if (pp) *pp = 0u;
    if (err) *err = 0u;
    if (!dev || !pp) { d3d9_ret_stdcall((uint32_t)D3DERR_INVALIDCALL, 9); return; }
    if (!ensure_arena_initialized() || skyrecom_graphics_bridge_init_thunks() != 0) {
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 9);
        return;
    }
    d3dx_effect_t* fx = (d3dx_effect_t*)calloc(1u, sizeof(d3dx_effect_t));
    if (!fx) { d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 9); return; }
    fx->dev = dev;
    dev->lpVtbl->AddRef(dev);
    /* Initialize identity matrices + RaceMenu Sculpt FX defaults */
    static const float k_id[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    fx_set_matrix_slot(fx, 0u, k_id, 0);
    fx_set_matrix_slot(fx, 4u, k_id, 0);
    fx_set_matrix_slot(fx, 8u, k_id, 0);
    fx->consts[12 * 4 + 0] = 0.2f; fx->consts[12 * 4 + 1] = 0.2f; fx->consts[12 * 4 + 2] = 0.2f; fx->consts[12 * 4 + 3] = 1.0f;
    fx->consts[13 * 4 + 0] = 1.0f; fx->consts[13 * 4 + 1] = 1.0f; fx->consts[13 * 4 + 2] = 1.0f; fx->consts[13 * 4 + 3] = 0.0f;
    fx->consts[14 * 4 + 0] = 1.0f; fx->consts[14 * 4 + 1] = 1.0f; fx->consts[14 * 4 + 2] = 1.0f; fx->consts[14 * 4 + 3] = 32.0f;
    fx->consts[15 * 4 + 0] = 1.0f; fx->consts[15 * 4 + 1] = 1.0f; fx->consts[15 * 4 + 2] = 1.0f; fx->consts[15 * 4 + 3] = 0.0f;
    fx->consts[16 * 4 + 1] = -100.0f;
    fx->consts[18 * 4 + 0] = 1.0f; fx->consts[18 * 4 + 1] = 1.0f; fx->consts[18 * 4 + 2] = 1.0f; fx->consts[18 * 4 + 3] = 1.0f;
    fx->active_tech = FX_TECH_SPECULAR;
    fx->dirty_consts = 1;

    if (fx_build_shaders(fx) != 0) {
        if (fx->vs_basic)       fx->vs_basic->lpVtbl->Release(fx->vs_basic);
        if (fx->vs_proj_nospec) fx->vs_proj_nospec->lpVtbl->Release(fx->vs_proj_nospec);
        if (fx->vs_proj_spec)   fx->vs_proj_spec->lpVtbl->Release(fx->vs_proj_spec);
        if (fx->ps_notex)       fx->ps_notex->lpVtbl->Release(fx->ps_notex);
        if (fx->ps_tex)         fx->ps_tex->lpVtbl->Release(fx->ps_tex);
        dev->lpVtbl->Release(dev);
        free(fx);
        d3d9_ret_stdcall((uint32_t)E_FAIL, 9);
        return;
    }
    uint32_t gva = wrap_native_obj(SKYRECOM_D3D9_IFACE_D3DXEFFECT, fx);
    if (gva == 0u) {
        if (fx->vs_basic)       fx->vs_basic->lpVtbl->Release(fx->vs_basic);
        if (fx->vs_proj_nospec) fx->vs_proj_nospec->lpVtbl->Release(fx->vs_proj_nospec);
        if (fx->vs_proj_spec)   fx->vs_proj_spec->lpVtbl->Release(fx->vs_proj_spec);
        if (fx->ps_notex)       fx->ps_notex->lpVtbl->Release(fx->ps_notex);
        if (fx->ps_tex)         fx->ps_tex->lpVtbl->Release(fx->ps_tex);
        dev->lpVtbl->Release(dev);
        free(fx);
        d3d9_ret_stdcall((uint32_t)E_OUTOFMEMORY, 9);
        return;
    }
    *pp = gva;
    fprintf(stderr, "[SKYRECOM:D3DX9] D3DXCreateEffect -> OK (guest_effect=0x%08X, 5 techniques ready)\n", gva);
    d3d9_ret_stdcall(0u, 9);
}
