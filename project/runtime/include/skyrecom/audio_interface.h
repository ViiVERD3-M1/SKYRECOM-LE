#ifndef SKYRECOM_AUDIO_INTERFACE_H
#define SKYRECOM_AUDIO_INTERFACE_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* XAudio2 / X3DAudio Native Bridge Contracts */
typedef struct {
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t buffer_frames;
} audio_device_config_t;

/* Audio Lifecycle */
int  skyrecom_audio_init(const audio_device_config_t* config);
void skyrecom_audio_shutdown(void);

/* XAudio2 Entrypoint Bridge */
uint32_t skyrecom_XAudio2Create(void** ppXAudio2, uint32_t Flags, uint32_t XAudio2Processor);

/* X3DAudio Entrypoint Bridges */
uint32_t skyrecom_X3DAudioInitialize(uint32_t SpeakerChannelMask, float SpeedOfSound, void* Instance);
void     skyrecom_X3DAudioCalculate(const void* Instance, const void* Listener, const void* Emitter, uint32_t Flags, void* DSPsettings);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_AUDIO_INTERFACE_H */
