#ifndef SKYRECOM_AUDIO_H
#define SKYRECOM_AUDIO_H

#include "types.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * SKYRECOM LE — XAudio 2.6 + F3DAudio Guest COM ABI Bridge (FAudio + SDL3)
 *
 * Canonical owner of:
 *   - CoCreateInstance for CLSID_XAudio2_6 / CLSID_XAudio2_7 / CLSID_AudioReverb_2_6
 *   - 32-bit x86 COM ABI vtables for IXAudio2, IXAudio2MasteringVoice,
 *     IXAudio2SubmixVoice, IXAudio2SourceVoice, IXAPO (Reverb)
 *   - Guest IXAudio2VoiceCallback / IXAudio2EngineCallback invocation on
 *     isolated per-thread SKYRECOM_CPU_CONTEXT + TEB + guest stack
 *   - X3DAudio1_7.dll (X3DAudioInitialize / X3DAudioCalculate) backed by F3DAudio
 * ============================================================================ */

int  skyrecom_audio_init(void);
void skyrecom_audio_shutdown(void);

/* Returns 1 if CLSID was recognized (XAudio2 / AudioReverb) and handled
 * (writing *out_hr and *ppv_guest_va), or 0 if CLSID is unrelated. */
int  skyrecom_audio_co_create_instance(
    const uint8_t clsid[16],
    const uint8_t iid[16],
    uint32_t*     out_guest_va,
    uint32_t*     out_hr);

/* X3DAudio1_7.dll bridges backed by F3DAudio (from libFAudio.so when loaded) */
void skyrecom_x3daudio_initialize(uint32_t speaker_mask, float speed_of_sound, uint32_t instance_va);
void skyrecom_x3daudio_calculate(
    uint32_t instance_va,
    uint32_t listener_va,
    uint32_t emitter_va,
    uint32_t flags,
    uint32_t dsp_settings_va);

/* Telemetry counters for diagnostics & tests */
typedef struct {
    int      faudio_loaded;
    uint32_t engines_created;
    uint32_t mastering_voices;
    uint32_t submix_voices;
    uint32_t source_voices;
    uint32_t buffers_submitted;
    uint32_t wma_buffers_submitted;
    uint32_t callbacks_fired;
    uint32_t x3d_calls;
} skyrecom_audio_stats_t;

void skyrecom_audio_get_stats(skyrecom_audio_stats_t* out_stats);

/* Isolated WINMM waveOut -> dedicated FAudio SourceVoice bridge (for AOT Bink audio) */
uint32_t skyrecom_waveout_open(uint32_t phwo_va, uint32_t dev_id, uint32_t pwfx_va,
                               uint32_t cb_va, uint32_t inst_va, uint32_t fdw_open);
uint32_t skyrecom_waveout_prepare_header(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh);
uint32_t skyrecom_waveout_write(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh);
uint32_t skyrecom_waveout_unprepare_header(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh);
uint32_t skyrecom_waveout_pause(uint32_t hwo);
uint32_t skyrecom_waveout_restart(uint32_t hwo);
uint32_t skyrecom_waveout_reset(uint32_t hwo);
uint32_t skyrecom_waveout_close(uint32_t hwo);
uint32_t skyrecom_waveout_set_volume(uint32_t hwo, uint32_t volume);
void     skyrecom_waveout_shutdown_all(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_AUDIO_H */
