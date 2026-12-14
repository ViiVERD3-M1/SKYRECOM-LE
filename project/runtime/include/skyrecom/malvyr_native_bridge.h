#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MALVYR_NATIVE_BRIDGE_VERSION 5u

#define MALVYR_PKT_STREAM0  (1u << 0)
#define MALVYR_PKT_INDICES  (1u << 1)
#define MALVYR_PKT_DECL     (1u << 2)
#define MALVYR_PKT_VS       (1u << 3)
#define MALVYR_PKT_PS       (1u << 4)

typedef struct malvyr_draw_packet_t {
    uint32_t dirty_mask;
    uint32_t stream0_offset;
    uint32_t stream0_stride;
    uint32_t ptype;
    void*    stream0_vb;
    void*    indices_ib;
    void*    vertex_decl;
    void*    vertex_shader;
    void*    pixel_shader;
    uint32_t vs_start;
    uint32_t vs_count;
    uint32_t ps_start;
    uint32_t ps_count;
    const float* vs_data;
    const float* ps_data;
    int32_t  base_vtx;
    uint32_t min_idx;
    uint32_t num_verts;
    uint32_t start_idx;
    uint32_t prim_count;
} malvyr_draw_packet_t;

typedef enum malvyr_pass_kind_t {
    MALVYR_PASS_UNKNOWN      = 0u,
    MALVYR_PASS_SHADOW_MAP   = 1u,
    MALVYR_PASS_MAIN_OPAQUE  = 2u,
    MALVYR_PASS_MAIN_ALPHA   = 3u,
    MALVYR_PASS_POSTFX       = 4u,
    MALVYR_PASS_SCALEFORM_UI = 5u
} malvyr_pass_kind_t;

typedef struct malvyr_native_stats_t {
    uint64_t direct_bcn_textures;
    uint64_t direct_bcn_mips;
    uint64_t direct_bcn_bytes;
    uint64_t direct_vs_const_calls;
    uint64_t direct_ps_const_calls;
    uint64_t direct_draw_calls;
    uint64_t pass_hints;
    uint64_t batched_draw_calls;
    uint64_t coalesced_const_flushes;
    uint64_t direct_uma_const_uploads;
    uint64_t direct_uma_const_bytes;
} malvyr_native_stats_t;

typedef struct malvyr_native_v1_t {
    uint32_t struct_size;
    uint32_t api_version;

    /* Direct 1-copy BCn texture creation + MTE GPU ASTC upload
     * (bypasses LockRect shadow buffers and Texture2D::bytes CPU backing). */
    int32_t (*create_and_upload_bcn_direct)(
        void* d3d9_device,
        uint32_t width,
        uint32_t height,
        uint32_t mip_levels,
        uint32_t usage,
        uint32_t d3d_format,
        uint32_t pool,
        const void* const* mip_ptrs,
        const uint32_t* mip_row_bytes,
        const uint32_t* mip_byte_sizes,
        void** out_d3d9_texture);

    /* Direct flat C hot-calls bypassing COM vtables on unified MALVYR 9 Device state */
    int32_t (*set_vs_const_f)(void* d3d9_device, uint32_t start_reg, const float* data, uint32_t vec4_count);
    int32_t (*set_ps_const_f)(void* d3d9_device, uint32_t start_reg, const float* data, uint32_t vec4_count);
    int32_t (*set_texture)(void* d3d9_device, uint32_t stage, void* d3d9_base_tex);
    int32_t (*set_render_state)(void* d3d9_device, uint32_t state, uint32_t value);
    int32_t (*set_sampler_state)(void* d3d9_device, uint32_t sampler, uint32_t type, uint32_t value);
    int32_t (*draw_indexed_primitive)(void* d3d9_device, uint32_t ptype, int32_t base_vtx,
                                      uint32_t min_idx, uint32_t num_verts,
                                      uint32_t start_idx, uint32_t prim_count);
    int32_t (*draw_primitive)(void* d3d9_device, uint32_t ptype, uint32_t start_vtx, uint32_t prim_count);

    /* Semantic TBDR pass hint (Onda 3 subpasses & transient RTs) */
    void (*begin_pass_hint)(void* d3d9_device, uint32_t pass_kind, uint32_t flags);

    /* Native bridge diagnostics & telemetry */
    void (*get_native_stats)(malvyr_native_stats_t* out_stats);

    /* Onda 2 (api_version >= 2): Coalesced dirty VS/PS constant flush + Draw in 1 cross-DSO call */
    int32_t (*flush_consts_raw)(void* d3d9_device,
                                uint32_t vs_start, uint32_t vs_count, const float* vs_data,
                                uint32_t ps_start, uint32_t ps_count, const float* ps_data);
    int32_t (*draw_indexed_batched)(void* d3d9_device,
                                    uint32_t vs_start, uint32_t vs_count, const float* vs_data,
                                    uint32_t ps_start, uint32_t ps_count, const float* ps_data,
                                    uint32_t ptype, int32_t base_vtx,
                                    uint32_t min_idx, uint32_t num_verts,
                                    uint32_t start_idx, uint32_t prim_count);
    int32_t (*draw_prim_batched)(void* d3d9_device,
                                 uint32_t vs_start, uint32_t vs_count, const float* vs_data,
                                 uint32_t ps_start, uint32_t ps_count, const float* ps_data,
                                 uint32_t ptype, uint32_t start_vtx, uint32_t prim_count);

    /* Fase A1 (api_version >= 3): Direct flat C hot-calls bypassing COM vtables for streams/shaders/decl */
    int32_t (*set_stream_source)(void* d3d9_device, uint32_t stream, void* vb,
                                 uint32_t offset_bytes, uint32_t stride);
    int32_t (*set_indices)(void* d3d9_device, void* ib);
    int32_t (*set_vertex_decl)(void* d3d9_device, void* decl);
    int32_t (*set_vertex_shader)(void* d3d9_device, void* vs);
    int32_t (*set_pixel_shader)(void* d3d9_device, void* ps);

    /* Native Bridge Fase C (api_version >= 4):
     * - Zero-virtual SetTexture (tex_kind: 0=2D, 1=Cube, 2=Volume)
     * - Direct shared VS/PS constant banks (eliminates 2nd memcpy per draw)
     * - Zero-copy guest-arena backing for dynamic VBs/IBs (CPU + 4 GB RAM win) */
    int32_t (*set_texture_fast)(void* d3d9_device, uint32_t stage, void* d3d9_base_tex, uint32_t tex_kind);
    void (*bind_const_banks)(void* d3d9_device, const float* vs_bank_256x4, const float* ps_bank_224x4);
    int32_t (*bind_dynamic_buf_backing)(void* d3d9_buf, uint32_t is_index_buf, void* host_ptr);

    /* Bridge v5 (api_version >= 5): Coalesced DrawPacket (Stream0 + IB + Decl + VS + PS + Consts + Draw in 1 call) */
    int32_t (*draw_indexed_packet)(void* d3d9_device, const malvyr_draw_packet_t* pkt);
    int32_t (*draw_prim_packet)(void* d3d9_device, const malvyr_draw_packet_t* pkt);
    void (*sync_bound_packet)(void* d3d9_device, const malvyr_draw_packet_t* pkt);
} malvyr_native_v1_t;

typedef const malvyr_native_v1_t* (*pfn_MalvyrGetNativeBridgeV1)(void);

#ifdef __cplusplus
}
#endif
