#ifndef SKYRECOM_BINK_INTERFACE_H
#define SKYRECOM_BINK_INTERFACE_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bink Video Player Abstract Interface Contracts */
typedef struct BINK_STRUCT* HBINK;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t frames;
    uint32_t frame_rate;
    uint32_t frame_rate_div;
} bink_playback_info_t;

/* Bink APIs used by Skyrim PE */
HBINK    skyrecom_BinkOpen(const char* name, uint32_t flags);
int32_t  skyrecom_BinkDoFrame(HBINK bnk);
void     skyrecom_BinkNextFrame(HBINK bnk);
int32_t  skyrecom_BinkWait(HBINK bnk);
void     skyrecom_BinkClose(HBINK bnk);
int32_t  skyrecom_BinkCopyToBuffer(HBINK bnk, void* dest, int32_t dest_pitch, uint32_t dest_height, uint32_t dest_x, uint32_t dest_y, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_BINK_INTERFACE_H */
