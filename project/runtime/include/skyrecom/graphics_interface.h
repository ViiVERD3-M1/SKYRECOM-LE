#ifndef SKYRECOM_GRAPHICS_INTERFACE_H
#define SKYRECOM_GRAPHICS_INTERFACE_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Graphics Backend Type */
typedef enum {
    GRAPHICS_BACKEND_DEFAULT    = 0, /* Default MALVYR 9 Native Vulkan 1.1 */
    GRAPHICS_BACKEND_MALVYR_9   = 1, /* MALVYR 9 Specialized Mali/Valhall backend */
    GRAPHICS_BACKEND_NULL_STUB  = 2  /* Headless / Testing Stub */
} graphics_backend_type_t;

/* Vulkan 1.1 Baseline Requirements for Mali GPU Architecture */
typedef struct {
    uint32_t api_version;             /* VK_API_VERSION_1_1 (0x00401000) */
    BOOL     supports_timeline_semaphores;
    BOOL     supports_host_query_reset;
    BOOL     supports_custom_border_color;
    BOOL     supports_depth_bounds;
    BOOL     is_mali_bifrost;         /* e.g. Mali-G52 */
    BOOL     is_mali_valhall;         /* e.g. Mali-G615 */
    uint32_t max_image_dimension_2d;
    uint32_t max_uniform_buffer_range;
    uint32_t optimal_buffer_copy_pitch_alignment;
} mali_vulkan_capabilities_t;

/* Direct3D 9 Native Entrypoints (LP64 / host ABI) */
typedef void* (*pfn_Direct3DCreate9)(uint32_t SDKVersion);
typedef int32_t (*pfn_SkyRecomD3D9SetNativeWindow)(void* native_window);
typedef int32_t (*pfn_SkyRecomD3D9SetSDLWindow)(void* sdl_window);
typedef void (*pfn_D3DPERF_SetOptions)(uint32_t dwOptions);
typedef void (*pfn_SkyRecomD3D9SetVulkanLibrary)(void* dl_handle);
typedef void* (*pfn_SkyRecomD3D9GetVulkanLibrary)(void);
typedef void (*pfn_SkyRecomD3D9GetShaderCacheProgress)(uint32_t* compiled, uint32_t* queued, uint32_t* total, uint32_t* busy);
typedef void (*pfn_SkyRecomD3D9SetPostFx)(int32_t sharpen_pct, int32_t color_profile);
typedef void (*pfn_SkyRecomD3D9SetHudMode)(int32_t mode);
typedef int32_t (*pfn_SkyRecomD3D9GetPerfStats)(float* fps, float* one_pct_low, float* frame_ms,
                                                float* gpu_ms, float* gpu_load_pct, float* cs_ms);

/* Diagnostics Snapshot for Integration Verification */
typedef struct {
    int      initialized;
    int      backend_type;
    int      backend_dlopen_loaded;
    int      provider_bound;
    int      native_window_bound;
    uint32_t guest_hwnd_mapped;
    uint32_t adapter_count;
    uint32_t vendor_id;
    uint32_t device_id;
    int32_t  last_hresult;
    uint64_t created_d3d9_count;
    uint64_t created_device_count;
    uint64_t clear_calls;
    uint64_t draw_calls;
    uint64_t present_calls;
    uint32_t active_wrappers;
    char     adapter_description[512];
    char     last_error_detail[256];
} skyrecom_graphics_diag_t;

/* Initialize / Shutdown Graphics Subsystem Interface */
int  skyrecom_graphics_init(graphics_backend_type_t backend);
void skyrecom_graphics_shutdown(void);
void skyrecom_graphics_query_capabilities(mali_vulkan_capabilities_t* caps);
int  skyrecom_graphics_is_ready(void);
graphics_backend_type_t skyrecom_graphics_get_backend(void);
const char* skyrecom_graphics_backend_name(graphics_backend_type_t backend);

/* Optional / Recommended D3D9 Backend Hooks (Vulkan handle, Shader progress, PostFX) */
void  skyrecom_graphics_set_vulkan_library(void* dl_handle);
void* skyrecom_graphics_get_vulkan_library(void);
void  skyrecom_graphics_get_shader_cache_progress(uint32_t* compiled, uint32_t* queued, uint32_t* total, uint32_t* busy);
void  skyrecom_graphics_set_post_fx(int32_t sharpen_pct, int32_t color_profile);
void  skyrecom_graphics_set_hud_mode(int32_t mode);
int   skyrecom_graphics_get_perf_stats(float* fps, float* one_pct_low, float* frame_ms,
                                       float* gpu_ms, float* gpu_load_pct, float* cs_ms);

/* Native Window (ANativeWindow* / SDL_Window* on Android, host HWND on _WIN32) & Cache Configuration */
int  skyrecom_graphics_set_native_window(void* native_window);
int  skyrecom_graphics_set_sdl_window(void* sdl_window);
void* skyrecom_graphics_get_native_window(void);
void skyrecom_graphics_register_hwnd_mapping(uint32_t guest_hwnd, void* native_window);
void skyrecom_graphics_set_cache_paths(const char* state_cache_dir, const char* bcn_cache_dir);

/* Bind explicit native D3D9 provider (used by Android dlopen loader or host ABI test harness) */
int  skyrecom_graphics_bind_provider(pfn_Direct3DCreate9 create_fn,
                                     pfn_SkyRecomD3D9SetNativeWindow set_window_fn,
                                     pfn_D3DPERF_SetOptions perf_options_fn);

/* Direct Bridge Entry & Guest Win32 __stdcall Thunks */
void* skyrecom_Direct3DCreate9(uint32_t SDKVersion);
int   skyrecom_graphics_bridge_init_thunks(void);
void  skyrecom_d3d9_bridge_Direct3DCreate9_stdcall(void);
void  skyrecom_d3d9_bridge_D3DPERF_SetOptions_stdcall(void);
void  skyrecom_d3dx9_bridge_GetImageInfoFromFileInMemory_stdcall(void);
void  skyrecom_d3dx9_bridge_CreateTextureFromFileInMemory_stdcall(void);
void  skyrecom_d3dx9_bridge_CreateCubeTextureFromFileInMemory_stdcall(void);
void  skyrecom_d3dx9_bridge_CreateVolumeTextureFromFileInMemory_stdcall(void);
void  skyrecom_d3dx9_bridge_CompileShader_stdcall(void);
void  skyrecom_d3dx9_bridge_GetImageInfoFromFileA_stdcall(void);
void  skyrecom_d3dx9_bridge_CreateTextureFromFileExA_stdcall(void);
void  skyrecom_d3dx9_bridge_LoadSurfaceFromSurface_stdcall(void);
void  skyrecom_d3dx9_bridge_LoadSurfaceFromMemory_stdcall(void);
void  skyrecom_graphics_get_diag(skyrecom_graphics_diag_t* out_diag);
void  skyrecom_graphics_set_fps_limit(uint32_t fps);
uint32_t skyrecom_graphics_get_fps_limit(void);
void  skyrecom_graphics_set_max_texture_dim(uint32_t max_dim);
uint32_t skyrecom_graphics_get_max_texture_dim(void);
void  skyrecom_graphics_set_stretch_to_screen(uint32_t enabled);
uint32_t skyrecom_graphics_get_stretch_to_screen(void);
void  skyrecom_graphics_get_backbuffer_info(uint32_t* out_w, uint32_t* out_h, int* out_stretch);
int   skyrecom_graphics_is_ffp_overlay_recent(void);

/* D3DX9 PE32 plugin helpers (RaceMenu Sculpt / SKSE D3D9 mods) */
void skyrecom_d3dx9_bridge_CreateTexture_stdcall(void);
void skyrecom_d3dx9_bridge_CreateEffect_stdcall(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_GRAPHICS_INTERFACE_H */
