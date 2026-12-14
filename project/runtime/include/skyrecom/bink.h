#ifndef SKYRECOM_BINK_H
#define SKYRECOM_BINK_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Canonical Bink Video Conditional AOT & Auto-Skip Layer (Mission 06 H.4 / BINK-AOT)
 * - Clean-room: NEVER embeds binkw32.dll, proprietary tables, or .bik files in APK.
 * - When <GAME_ROOT>/binkw32.dll is present and user auto-skip is OFF, maps .rdata/.data
 *   at runtime into guest VA 0x10000000..0x10047000, binds its PE IAT, loads
 *   libskyrecom_bink_aot.so, and executes real AOT-recompiled Bink video + FAudio audio.
 * - When <GAME_ROOT>/binkw32.dll is absent or user auto-skip is ON, gracefully skips
 *   BGS_Logo.bik and any PlayBink call without stalls or traps.
 */

#define SKYRECOM_BINK_IMAGE_BASE        0x10000000u
#define SKYRECOM_BINK_SIZE_OF_IMAGE     0x00047000u
#define SKYRECOM_BINK_ENTRYPOINT_VA     0x10002240u

/* Known AOT entrypoints inside binkw32.dll (preferred ImageBase 0x10000000) */
#define SKYRECOM_BINK_VA_OPEN                 0x10010690u
#define SKYRECOM_BINK_VA_OPEN_DIRECTSOUND     0x10015150u
#define SKYRECOM_BINK_VA_OPEN_WAVEOUT         0x10014330u
#define SKYRECOM_BINK_VA_NEXT_FRAME           0x10011770u
#define SKYRECOM_BINK_VA_WAIT                 0x100121F0u
#define SKYRECOM_BINK_VA_PAUSE                0x10012370u
#define SKYRECOM_BINK_VA_SET_SOUND_SYSTEM     0x1000D630u
#define SKYRECOM_BINK_VA_DO_FRAME             0x100116F0u
#define SKYRECOM_BINK_VA_COPY_TO_BUFFER_RECT  0x100108D0u
#define SKYRECOM_BINK_VA_CLOSE                0x10011CD0u

typedef enum {
    SKYRECOM_BINK_UNAVAILABLE          = 0,
    SKYRECOM_BINK_SKIPPED_NO_DLL       = 1,
    SKYRECOM_BINK_SKIPPED_MISSING_FILE = 2,
    SKYRECOM_BINK_AOT_READY            = 3,
    SKYRECOM_BINK_SKIPPED_USER_TOGGLE  = 4
} skyrecom_bink_status_t;

typedef struct {
    uint32_t (*open_fn)(const char* file_name, uint32_t flags);
    uint32_t (*do_frame_fn)(uint32_t hbink);
    uint32_t (*wait_fn)(uint32_t hbink);
    void     (*next_frame_fn)(uint32_t hbink);
    uint32_t (*pause_fn)(uint32_t hbink, uint32_t pause_state);
    uint32_t (*copy_to_buffer_rect_fn)(uint32_t hbink, uint32_t buf, int32_t pitch,
                                       uint32_t dest_h, uint32_t dest_x, uint32_t dest_y,
                                       uint32_t src_x, uint32_t src_y,
                                       uint32_t src_w, uint32_t src_h, uint32_t flags);
    void     (*close_fn)(uint32_t hbink);
} skyrecom_bink_aot_provider_t;

void     skyrecom_bink_reset(void);
void     skyrecom_bink_set_dll_available(int available);
void     skyrecom_bink_set_user_skip(int skip);
int      skyrecom_bink_get_user_skip(void);
int      skyrecom_bink_is_aot_active(void);
const char* skyrecom_bink_status_string(void);
void     skyrecom_bink_register_aot_provider(const skyrecom_bink_aot_provider_t* provider);
skyrecom_bink_status_t skyrecom_bink_check_availability(const char* guest_bik_path);
int      skyrecom_bink_sync_intro_ini(const char* guest_ini_path, char* out_prev_seq, size_t out_cap);

/* Runtime clean-room PE loader for <GAME_ROOT>/binkw32.dll + libskyrecom_bink_aot.so */
int      skyrecom_bink_dll_exists_in_root(const char* game_root);
int      skyrecom_bink_load_runtime_dll(const char* game_root, int user_skip);
void     skyrecom_bink_unload_runtime_dll(void);

/* Clean Win32/Bink ABI delegation entrypoints (stub/provider mode) */
uint32_t skyrecom_bink_open(uint32_t name_va, uint32_t flags);
uint32_t skyrecom_bink_open_directsound(uint32_t param);
void     skyrecom_bink_next_frame(uint32_t hbink);
uint32_t skyrecom_bink_wait(uint32_t hbink);
uint32_t skyrecom_bink_pause(uint32_t hbink, uint32_t pause_val);
uint32_t skyrecom_bink_set_sound_system(uint32_t open_fn, uint32_t param);
uint32_t skyrecom_bink_do_frame(uint32_t hbink);
uint32_t skyrecom_bink_copy_to_buffer_rect(uint32_t hbink, uint32_t buf_va, int32_t pitch,
                                            uint32_t dest_h, uint32_t dest_x, uint32_t dest_y,
                                            uint32_t src_x, uint32_t src_y,
                                            uint32_t src_w, uint32_t src_h, uint32_t flags);
void     skyrecom_bink_close(uint32_t hbink);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_BINK_H */
