#ifndef SKYRECOM_LAUNCHER_CONFIG_H
#define SKYRECOM_LAUNCHER_CONFIG_H

#include "types.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SKYRECOM_QUALITY_LOW    = 0,
    SKYRECOM_QUALITY_MEDIUM = 1,
    SKYRECOM_QUALITY_HIGH   = 2,
    SKYRECOM_QUALITY_ULTRA  = 3
} skyrecom_quality_preset_t;

typedef enum {
    SKYRECOM_ASPECT_16_9   = 0,
    SKYRECOM_ASPECT_NATIVE = 1,
    SKYRECOM_ASPECT_21_9   = 2,
    SKYRECOM_ASPECT_4_3    = 3
} skyrecom_aspect_mode_t;

typedef enum {
    SKYRECOM_RES_640x360   = 0,
    SKYRECOM_RES_854x480   = 1,
    SKYRECOM_RES_960x540   = 2,
    SKYRECOM_RES_1280x720  = 3,
    SKYRECOM_RES_1600x900  = 4,
    SKYRECOM_RES_1920x1080 = 5,
    SKYRECOM_RES_NATIVE    = 6,
    SKYRECOM_RES_CUSTOM    = 7
} skyrecom_resolution_preset_t;

typedef enum {
    SKYRECOM_VSYNC_OFF = 0,
    SKYRECOM_VSYNC_ON  = 1
} skyrecom_vsync_mode_t;

typedef enum {
    SKYRECOM_ESM_SKYRIM      = 0,
    SKYRECOM_ESM_UPDATE      = 1,
    SKYRECOM_ESM_DAWNGUARD   = 2,
    SKYRECOM_ESM_HEARTHFIRES = 3,
    SKYRECOM_ESM_DRAGONBORN  = 4,
    SKYRECOM_ESM_COUNT       = 5
} skyrecom_esm_slot_t;

typedef enum {
    SKYRECOM_VAL_OK                    = 0,
    SKYRECOM_VAL_PERMISSION_DENIED     = 1,
    SKYRECOM_VAL_PATH_RESOLUTION_ERROR = 2,
    SKYRECOM_VAL_FILE_MISSING          = 3,
    SKYRECOM_VAL_VERSION_MISMATCH      = 4,
    SKYRECOM_VAL_BSA_MOUNT_FAILED      = 5,
    SKYRECOM_VAL_CONFIG_INVALID        = 6
} skyrecom_validation_error_t;

typedef struct {
    int  valid;
    int  error_code;              /* skyrecom_validation_error_t */
    int  has_tesv_unpacked;
    int  has_skyrim_esm;
    int  has_rw_access;
    int  bsa_verified_count;
    int  missing_required_count;
    int  dlc_present[SKYRECOM_ESM_COUNT];
    char tesv_version[32];
    char error_summary[512];
} skyrecom_game_validation_t;

const char* skyrecom_validation_error_name(int code);

typedef struct {
    char     game_root[512];
    int      quality;               /* skyrecom_quality_preset_t: 0..3 */
    int      aspect_mode;           /* 0=16:9, 1=Native, 2=21:9, 3=4:3 */
    int      res_preset;            /* skyrecom_resolution_preset_t: 0..7 */
    int      stretch_to_screen;     /* 0=Preserve aspect (black bars), 1=Stretch to fill screen */
    int      ultrawide_fix;         /* 0=Off, 1=Adaptive Ultrawide UI Fix for aspect > 16:9 (default 1) */
    uint32_t native_w;
    uint32_t native_h;
    uint32_t custom_w;              /* Custom resolution width (320..4096) */
    uint32_t custom_h;              /* Custom resolution height (240..2160) */
    int      aniso_level;           /* 0, 2, 4, 8, 16 */
    int      fxaa_enabled;          /* 0 or 1 */
    int      fps_limit;             /* 30 or 60 (default 60) */
    int      vsync;                 /* skyrecom_vsync_mode_t: 0 or 1 */
    int      malvyr_hud;            /* 0=Off, 1=FPS/Frametimes/GPU HUD, 2=Full HUD */
    int      malvyr_async;          /* 0=Sync (none), 1=Async shader compilation (default 1) */
    int      skip_bink_videos;      /* 0=Play Bink AOT when binkw32.dll present, 1=Always auto-skip */

    /* Skyrim Options -> Advanced -> Detail (no Windowed Mode, no MSAA) */
    int      tex_quality;           /* 0=Low(skip=2), 1=Medium(skip=1), 2=High(skip=0) */
    int      radial_blur;           /* 0=Low, 1=Medium, 2=High */
    int      shadow_detail;         /* 0=Low, 1=Medium, 2=High, 3=Ultra, 4=Off */
    int      ugrids_to_load;        /* 5=Default (5x5, buffer=36), 3=Reduced (3x3, buffer=16) */
    int      decal_quantity;        /* 0=None, 1=Medium, 2=High, 3=Ultra */
    int      water_reflect_land;    /* 0 or 1 */
    int      water_reflect_trees;   /* 0 or 1 */
    int      water_reflect_objects; /* 0 or 1 */
    int      water_reflect_sky;     /* 0 or 1 */

    /* Skyrim Options -> Advanced -> View Distance */
    int      fade_objects;          /* 1..15 (fLODFadeOutMultObjects) */
    int      fade_actors;           /* 1..15 (fLODFadeOutMultActors) */
    int      fade_grass;            /* 0..7  (fGrassStartFadeDistance = v * 1000) */
    int      fade_specularity;      /* 2..20 (fSpecularLODStartFade = v * 100) */
    int      fade_light;            /* 2..35 (fLightLODStartFade = v * 100) */
    int      fade_items;            /* 1..15 (fLODFadeOutMultItems) */
    int      distant_object_detail; /* 0=Low, 1=Medium, 2=High, 3=Ultra */
    int      object_detail_fade;    /* 0 or 1 (mesh/tree fade vs 9999999) */

    /* Load Order */
    int      dlc_enabled[SKYRECOM_ESM_COUNT]; /* [0]=1 mandatory, [1]=Update, [2..4]=DLCs */
    int      dlc_present[SKYRECOM_ESM_COUNT]; /* Populated by Data/ scan */
} skyrecom_launcher_config_t;

/* Canonical workspace directory creation & validation (<GAME_ROOT>/SKYRECOM/...) */
int  skyrecom_find_game_exe(const char* game_root, char* out_path, size_t out_cap, int* out_found_packed);
int  skyrecom_launcher_validate_game_root(const char* game_root, skyrecom_game_validation_t* out_val);
int  skyrecom_launcher_ensure_workspace(const char* game_root, char* out_err, size_t err_cap);

/* Resolve preset dimensions (preserving exact 16:9 when aspect_mode==16:9 or fixed 16:9 preset) */
void skyrecom_launcher_resolve_dimensions(const skyrecom_launcher_config_t* cfg, uint32_t* out_w, uint32_t* out_h);

/* Apply authentic Skyrim LE Detail/View Distance values for preset quality (0..3) */
void skyrecom_launcher_apply_preset_values(skyrecom_launcher_config_t* cfg, int quality);

/* Persist & apply configuration to SKYRECOM/Documents/Skyrim INIs, AppData plugins/DLCList, Recomp/malvyr9.conf & Recomp/Config */
void skyrecom_launcher_init_defaults(skyrecom_launcher_config_t* cfg, const char* game_root, uint32_t native_w, uint32_t native_h);
int  skyrecom_launcher_load_config(const char* game_root, uint32_t native_w, uint32_t native_h, skyrecom_launcher_config_t* out_cfg);
int  skyrecom_launcher_save_and_apply(skyrecom_launcher_config_t* cfg, char* out_err, size_t err_cap);

/* Configure runtime environment variables (MALVYR 9 caches/config/logs + VFS + graphics cache dirs) */
int  skyrecom_launcher_bind_runtime_paths(const char* game_root);

/* SKYRECOM Live Monitor persistent diagnostic writer -> <GAME_ROOT>/SKYRECOM/Recomp/Logs/ */
int  skyrecom_launcher_write_live_monitor(const char* game_root, const char* stage, const char* last_error);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_LAUNCHER_CONFIG_H */
