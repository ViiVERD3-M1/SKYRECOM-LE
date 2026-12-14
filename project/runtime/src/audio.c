/* ============================================================================
 * SKYRECOM LE — XAudio 2.6 + F3DAudio Guest COM ABI Bridge (FAudio + SDL3)
 *
 * Implements the 32-bit Win32 x86 COM ABI required by TESV.exe (Skyrim LE):
 *   - CLSID_XAudio2_6 ({3EDA9B49-2085-498B-9BB2-39A6778493DE})
 *   - CLSID_XAudio2_7 ({5A508685-A254-4FBA-9B82-9A24B00306AF})
 *   - CLSID_AudioReverb_2_6 ({CECEC95A-D894-491A-BEE3-5E106FB59F2D})
 *   - CLSID_AudioReverb_2_7 ({C2633B16-471B-4498-B8C5-4F0959E2EC09})
 *   - IXAudio2 (16 slots), IXAudio2MasteringVoice (19 slots),
 *     IXAudio2SubmixVoice (19 slots), IXAudio2SourceVoice (29 slots),
 *     IXAPO (Reverb IUnknown), IXAudio2VoiceCallback / IXAudio2EngineCallback
 *   - X3DAudio1_7 (X3DAudioInitialize / X3DAudioCalculate) via F3DAudio
 *
 * Dynamically loads libFAudio.so on Android ARM64 (SDL3 audio + LGPL WMAv2).
 * Never fabricates silent fake success: if libFAudio.so is unavailable,
 * CoCreateInstance returns REGDB_E_CLASSNOTREG honestly.
 * ============================================================================ */

#include "skyrecom/audio.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"

#include <FAudio.h>
#include <FAPO.h>
#include <FAudioFX.h>
#include <F3DAudio.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <pthread.h>
#else
#include <windows.h>
#endif

/* ============================================================================
 * Thunk Range & Guest Object Pool (inside [0x7E000000 .. 0x7E002000))
 *   D3D9:    0x7E000100 .. 0x7E0005B8
 *   XAudio2: 0x7E001A00 .. 0x7E001BC0
 *   DInput8: 0x7E001E00 .. 0x7E001EBC
 * ============================================================================ */

#define XA2_THUNK_ENG_BASE   0x7E001A00u /* 16 slots: IXAudio2 */
#define XA2_THUNK_VOX_BASE   0x7E001A80u /* 19 slots: IXAudio2Voice */
#define XA2_THUNK_SRC_BASE   0x7E001B00u /* 10 slots: IXAudio2SourceVoice[19..28] */
#define XA2_THUNK_APO_BASE   0x7E001B80u /*  4 slots: IXAPO IUnknown */

#define XA2_GUEST_MAGIC      0x58413236u /* 'XA26' */
#define XA2_MAX_OBJS         1024u
#define XA2_MAX_ENG_CBS      16u
#define XA2_CB_STACK_SIZE    131072u     /* 128 KiB isolated guest stack for audio callbacks */

#define XA2_S_OK                   0x00000000u
#define XA2_E_NOINTERFACE          0x80004002u
#define XA2_E_POINTER              0x80004003u
#define XA2_E_FAIL                 0x80004005u
#define XA2_E_OUTOFMEMORY          0x8007000Eu
#define XA2_E_INVALIDARG           0x80070057u
#define XA2_REGDB_E_CLASSNOTREG    0x80040154u

typedef enum {
    XA2_OBJ_NONE = 0,
    XA2_OBJ_ENGINE = 1,
    XA2_OBJ_MASTER = 2,
    XA2_OBJ_SUBMIX = 3,
    XA2_OBJ_SOURCE = 4,
    XA2_OBJ_APO    = 5
} xa2_obj_kind_t;

typedef struct {
    uint32_t vtbl_va;
    uint32_t slot_id;
    uint32_t magic;
    uint32_t kind;
} xa2_guest_obj32_t;

_Static_assert(sizeof(xa2_guest_obj32_t) == 16u, "Guest COM header must be 16 bytes");

/* 32-bit x86 XAudio 2.6 structs (#pragma pack(push, 1)) */
#pragma pack(push, 1)
typedef struct {
    uint32_t CreationFlags;
    uint32_t InputChannels;
    uint32_t InputSampleRate;
} xa2_voice_details_26_t;

typedef struct {
    uint32_t Flags;
    uint32_t pOutputVoice_va;
} xa2_send_desc32_t;

typedef struct {
    uint32_t SendCount;
    uint32_t pSends_va;
} xa2_voice_sends32_t;

typedef struct {
    uint32_t pEffect_va;
    int32_t  InitialState;
    uint32_t OutputChannels;
} xa2_effect_desc32_t;

typedef struct {
    uint32_t EffectCount;
    uint32_t pEffectDescriptors_va;
} xa2_effect_chain32_t;

typedef struct {
    uint32_t Flags;
    uint32_t AudioBytes;
    uint32_t pAudioData_va;
    uint32_t PlayBegin;
    uint32_t PlayLength;
    uint32_t LoopBegin;
    uint32_t LoopLength;
    uint32_t LoopCount;
    uint32_t pContext_va;
} xa2_buffer32_t;

typedef struct {
    uint32_t pDecodedPacketCumulativeBytes_va;
    uint32_t PacketCount;
} xa2_buffer_wma32_t;

typedef struct {
    uint32_t pCurrentBufferContext_va;
    uint32_t BuffersQueued;
    uint64_t SamplesPlayed;
} xa2_voice_state32_t;

typedef struct {
    uint32_t pPoints_va;
    uint32_t PointCount;
} x3d_curve32_t;

typedef struct {
    float OrientFront[3];
    float OrientTop[3];
    float Position[3];
    float Velocity[3];
    uint32_t pCone_va;
} x3d_listener32_t;

typedef struct {
    uint32_t pCone_va;
    float    OrientFront[3];
    float    OrientTop[3];
    float    Position[3];
    float    Velocity[3];
    float    InnerRadius;
    float    InnerRadiusAngle;
    uint32_t ChannelCount;
    float    ChannelRadius;
    uint32_t pChannelAzimuths_va;
    uint32_t pVolumeCurve_va;
    uint32_t pLFECurve_va;
    uint32_t pLPFDirectCurve_va;
    uint32_t pLPFReverbCurve_va;
    uint32_t pReverbCurve_va;
    float    CurveDistanceScaler;
    float    DopplerScaler;
} x3d_emitter32_t;

typedef struct {
    uint32_t pMatrixCoefficients_va;
    uint32_t pDelayTimes_va;
    uint32_t SrcChannelCount;
    uint32_t DstChannelCount;
    float    LPFDirectCoefficient;
    float    LPFReverbCoefficient;
    float    ReverbLevel;
    float    DopplerFactor;
    float    EmitterToListenerAngle;
    float    EmitterToListenerDistance;
    float    EmitterVelocityComponent;
    float    ListenerVelocityComponent;
} x3d_dsp_settings32_t;
#pragma pack(pop)

_Static_assert(sizeof(xa2_voice_details_26_t) == 12u, "XAudio 2.6 XAUDIO2_VOICE_DETAILS must be 12 bytes");
_Static_assert(sizeof(xa2_buffer32_t) == 36u, "x86 XAUDIO2_BUFFER must be 36 bytes");
_Static_assert(sizeof(xa2_buffer_wma32_t) == 8u, "x86 XAUDIO2_BUFFER_WMA must be 8 bytes");
_Static_assert(sizeof(xa2_voice_state32_t) == 16u, "x86 XAUDIO2_VOICE_STATE must be 16 bytes");
_Static_assert(sizeof(x3d_emitter32_t) == 100u, "x86 X3DAUDIO_EMITTER must be 100 bytes");
_Static_assert(sizeof(x3d_dsp_settings32_t) == 48u, "x86 X3DAUDIO_DSP_SETTINGS must be 48 bytes");

/* ============================================================================
 * GUIDs (Little-Endian Win32 Memory Layout)
 * ============================================================================ */

static const uint8_t k_guid_iunknown[16] = {
    0x00,0x00,0x00,0x00, 0x00,0x00, 0x00,0x00, 0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46
};
static const uint8_t k_clsid_xaudio2_6[16] = {
    0x49,0x9B,0xDA,0x3E, 0x85,0x20, 0x8B,0x49, 0x9B,0xB2,0x39,0xA6,0x77,0x84,0x93,0xDE
};
static const uint8_t k_clsid_xaudio2_7[16] = {
    0x85,0x86,0x50,0x5A, 0x54,0xA2, 0xBA,0x4F, 0x9B,0x82,0x9A,0x24,0xB0,0x03,0x06,0xAF
};
static const uint8_t k_iid_ixaudio2[16] = {
    0x58,0x1F,0xCF,0x8B, 0xE7,0x9F, 0x83,0x45, 0x8A,0xC6,0xE2,0xAD,0xC4,0x65,0xC8,0xBB
};
static const uint8_t k_clsid_reverb_2_6[16] = {
    0x5A,0xC9,0xCE,0xCE, 0x94,0xD8, 0x1A,0x49, 0xBE,0xE3,0x5E,0x10,0x6F,0xB5,0x9F,0x2D
};
static const uint8_t k_clsid_reverb_2_7[16] = {
    0x16,0x3B,0x63,0xC2, 0x1B,0x47, 0x98,0x44, 0xB8,0xC5,0x4F,0x09,0x59,0xE2,0xEC,0x09
};
static const uint8_t k_clsid_volmeter_2_6[16] = {
    0x4B,0x34,0x80,0xE1, 0x83,0xAC, 0x83,0x44, 0x95,0x9E,0x18,0xA5,0xC5,0x6A,0x5E,0x19
};
static const uint8_t k_clsid_volmeter_2_7[16] = {
    0x46,0x6F,0xC5,0xC0, 0xB1,0x29, 0xE9,0x44, 0x99,0x39,0xA3,0x2C,0xE8,0x68,0x67,0xE2
};

/* ============================================================================
 * Dynamic FAudio / F3DAudio Function Table (loaded from libFAudio.so)
 * ============================================================================ */

typedef struct {
    void* handle;
    int   loaded;
    uint32_t (*FAudioCOMConstructEXT)(FAudio**, uint8_t);
    uint32_t (*FAudio_AddRef)(FAudio*);
    uint32_t (*FAudio_Release)(FAudio*);
    uint32_t (*FAudio_GetDeviceCount)(FAudio*, uint32_t*);
    uint32_t (*FAudio_GetDeviceDetails)(FAudio*, uint32_t, FAudioDeviceDetails*);
    uint32_t (*FAudio_Initialize)(FAudio*, uint32_t, FAudioProcessor);
    uint32_t (*FAudio_RegisterForCallbacks)(FAudio*, FAudioEngineCallback*);
    void     (*FAudio_UnregisterForCallbacks)(FAudio*, FAudioEngineCallback*);
    uint32_t (*FAudio_CreateSourceVoice)(FAudio*, FAudioSourceVoice**, const FAudioWaveFormatEx*, uint32_t, float, FAudioVoiceCallback*, const FAudioVoiceSends*, const FAudioEffectChain*);
    uint32_t (*FAudio_CreateSubmixVoice)(FAudio*, FAudioSubmixVoice**, uint32_t, uint32_t, uint32_t, uint32_t, const FAudioVoiceSends*, const FAudioEffectChain*);
    uint32_t (*FAudio_CreateMasteringVoice)(FAudio*, FAudioMasteringVoice**, uint32_t, uint32_t, uint32_t, uint32_t, const FAudioEffectChain*);
    uint32_t (*FAudio_StartEngine)(FAudio*);
    void     (*FAudio_StopEngine)(FAudio*);
    uint32_t (*FAudio_CommitOperationSet)(FAudio*, uint32_t);
    void     (*FAudio_GetPerformanceData)(FAudio*, FAudioPerformanceData*);
    void     (*FAudio_SetDebugConfiguration)(FAudio*, FAudioDebugConfiguration*, void*);

    void     (*FAudioVoice_GetVoiceDetails)(FAudioVoice*, FAudioVoiceDetails*);
    uint32_t (*FAudioVoice_SetOutputVoices)(FAudioVoice*, const FAudioVoiceSends*);
    uint32_t (*FAudioVoice_SetEffectChain)(FAudioVoice*, const FAudioEffectChain*);
    uint32_t (*FAudioVoice_EnableEffect)(FAudioVoice*, uint32_t, uint32_t);
    uint32_t (*FAudioVoice_DisableEffect)(FAudioVoice*, uint32_t, uint32_t);
    void     (*FAudioVoice_GetEffectState)(FAudioVoice*, uint32_t, int32_t*);
    uint32_t (*FAudioVoice_SetEffectParameters)(FAudioVoice*, uint32_t, const void*, uint32_t, uint32_t);
    uint32_t (*FAudioVoice_GetEffectParameters)(FAudioVoice*, uint32_t, void*, uint32_t);
    uint32_t (*FAudioVoice_SetFilterParameters)(FAudioVoice*, const FAudioFilterParameters*, uint32_t);
    void     (*FAudioVoice_GetFilterParameters)(FAudioVoice*, FAudioFilterParameters*);
    uint32_t (*FAudioVoice_SetOutputFilterParameters)(FAudioVoice*, FAudioVoice*, const FAudioFilterParameters*, uint32_t);
    void     (*FAudioVoice_GetOutputFilterParameters)(FAudioVoice*, FAudioVoice*, FAudioFilterParameters*);
    uint32_t (*FAudioVoice_SetVolume)(FAudioVoice*, float, uint32_t);
    void     (*FAudioVoice_GetVolume)(FAudioVoice*, float*);
    uint32_t (*FAudioVoice_SetChannelVolumes)(FAudioVoice*, uint32_t, const float*, uint32_t);
    void     (*FAudioVoice_GetChannelVolumes)(FAudioVoice*, uint32_t, float*);
    uint32_t (*FAudioVoice_SetOutputMatrix)(FAudioVoice*, FAudioVoice*, uint32_t, uint32_t, const float*, uint32_t);
    void     (*FAudioVoice_GetOutputMatrix)(FAudioVoice*, FAudioVoice*, uint32_t, uint32_t, float*);
    void     (*FAudioVoice_DestroyVoice)(FAudioVoice*);

    uint32_t (*FAudioSourceVoice_Start)(FAudioSourceVoice*, uint32_t, uint32_t);
    uint32_t (*FAudioSourceVoice_Stop)(FAudioSourceVoice*, uint32_t, uint32_t);
    uint32_t (*FAudioSourceVoice_SubmitSourceBuffer)(FAudioSourceVoice*, const FAudioBuffer*, const FAudioBufferWMA*);
    uint32_t (*FAudioSourceVoice_FlushSourceBuffers)(FAudioSourceVoice*);
    uint32_t (*FAudioSourceVoice_Discontinuity)(FAudioSourceVoice*);
    uint32_t (*FAudioSourceVoice_ExitLoop)(FAudioSourceVoice*, uint32_t);
    void     (*FAudioSourceVoice_GetState)(FAudioSourceVoice*, FAudioVoiceState*, uint32_t);
    uint32_t (*FAudioSourceVoice_SetFrequencyRatio)(FAudioSourceVoice*, float, uint32_t);
    void     (*FAudioSourceVoice_GetFrequencyRatio)(FAudioSourceVoice*, float*);
    uint32_t (*FAudioSourceVoice_SetSourceSampleRate)(FAudioSourceVoice*, uint32_t);

    uint32_t (*FAudioCreateReverb)(FAPO**, uint32_t);
    uint32_t (*FAudioCreateVolumeMeter)(FAPO**, uint32_t);

    void     (*F3DAudioInitialize)(uint32_t, float, F3DAUDIO_HANDLE);
    void     (*F3DAudioCalculate)(const F3DAUDIO_HANDLE, const F3DAUDIO_LISTENER*, const F3DAUDIO_EMITTER*, uint32_t, F3DAUDIO_DSP_SETTINGS*);
} faudio_api_t;

static faudio_api_t s_fa;

/* ============================================================================
 * Wrapper Pool & Callback Contexts
 * ============================================================================ */

typedef struct {
    FAudioVoiceCallback cb;
    uint32_t            guest_cb_va;
    uint32_t            fn_va[7];
    recomp_func_t       fn_ptr[7];
} xa2_voice_cb_wrap_t;

typedef struct {
    FAudioEngineCallback cb;
    int                  in_use;
    FAudio*              engine;
    uint32_t             guest_cb_va;
    uint32_t             fn_va[3];
    recomp_func_t        fn_ptr[3];
} xa2_engine_cb_wrap_t;

typedef struct {
    int                  in_use;
    xa2_obj_kind_t       kind;
    void*                native_ptr;
    uint32_t             guest_va;
    uint32_t             ref_count;
    xa2_voice_cb_wrap_t* voice_cb;
    uint32_t             guest_channels;
    uint32_t             native_channels;
} xa2_obj_slot_t;

static volatile uint32_t s_master_guest_ch  = 0u;
static volatile uint32_t s_master_native_ch = 0u;

static volatile int s_audio_lock = 0;
static inline void audio_spin_pause(void) {
#if defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#endif
}
static inline void audio_lock(void) {
    while (__atomic_test_and_set(&s_audio_lock, __ATOMIC_ACQUIRE)) { audio_spin_pause(); }
}
static inline void audio_unlock(void) {
    __atomic_clear(&s_audio_lock, __ATOMIC_RELEASE);
}

static xa2_obj_slot_t       s_slots[XA2_MAX_OBJS];
static xa2_engine_cb_wrap_t s_eng_cbs[XA2_MAX_ENG_CBS];
static uint32_t             s_xa2_arena_va = 0u;
static uint32_t             s_vtbl_engine_va = 0u;
static uint32_t             s_vtbl_voice_va  = 0u;
static uint32_t             s_vtbl_source_va = 0u;
static uint32_t             s_vtbl_apo_va    = 0u;
static int                  s_xa2_thunks_ready = 0;
static volatile int         s_audio_shutting_down = 0;

static skyrecom_audio_stats_t s_stats;

/* ============================================================================
 * Guest x86 __stdcall Helpers
 * ============================================================================ */

static inline uint32_t xa_arg32(uint32_t idx) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* p = (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(ctx) + 4u + idx * 4u);
    return p ? *p : 0u;
}

static inline float xa_argf(uint32_t idx) {
    uint32_t bits = xa_arg32(idx);
    float f = 0.0f;
    memcpy(&f, &bits, 4u);
    return f;
}

static inline void xa_ret_stdcall(uint32_t ret_val, uint32_t arg_bytes) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = ret_val;
    SKYRECOM_REG_ESP(ctx) += 4u + arg_bytes;
}

static inline void xa_ret_void_stdcall(uint32_t arg_bytes) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_ESP(ctx) += 4u + arg_bytes;
}

/* ============================================================================
 * Isolated Per-Thread Guest Context for FAudio SDL3 Mixer Callbacks
 * ============================================================================ */

static _Thread_local int                  t_cb_ctx_ready = 0;
static _Thread_local SKYRECOM_CPU_CONTEXT t_cb_ctx;
static _Thread_local uint32_t             t_cb_stk_limit = 0u;
static _Thread_local uint32_t             t_cb_stk_base  = 0u;
static _Thread_local WIN32_TEB32*         t_cb_teb       = NULL;

static int ensure_audio_cb_guest_thread(void) {
    if (skyrecom_sync_is_shutting_down() || __atomic_load_n(&s_audio_shutting_down, __ATOMIC_ACQUIRE))
        return 0;
    /* Only reuse an existing context if THIS OS thread already has its own
     * bound SKYRECOM_CPU_CONTEXT (never fall back to g_main_cpu_ctx!). */
    if (skyrecom_cpu_ctx_get_bound() != NULL)
        return 1;
    if (!t_cb_ctx_ready) {
        skyrecom_cpu_enable_multithreading();
        uint32_t tid = skyrecom_alloc_guest_tid();
        skyrecom_cpu_ctx_init(&t_cb_ctx, tid, 0u, 0u);
        skyrecom_cpu_ctx_bind_current(&t_cb_ctx);
        t_cb_stk_limit = skyrecom_virtual_alloc(0, XA2_CB_STACK_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!t_cb_stk_limit) {
            skyrecom_cpu_ctx_bind_current(NULL);
            return 0;
        }
        t_cb_stk_base = t_cb_stk_limit + XA2_CB_STACK_SIZE;
        t_cb_teb = skyrecom_create_thread_teb(tid, t_cb_stk_base, t_cb_stk_limit);
        if (!t_cb_teb) {
            skyrecom_virtual_free(t_cb_stk_limit, 0, MEM_RELEASE);
            t_cb_stk_limit = 0u;
            skyrecom_cpu_ctx_bind_current(NULL);
            return 0;
        }
        uint32_t init_esp = (t_cb_stk_base - 0x80u) & ~0xFu;
        skyrecom_cpu_ctx_init(&t_cb_ctx, tid, t_cb_teb->Self, init_esp);
        t_cb_ctx.r_ebp   = init_esp + 0x40u;
        skyrecom_set_current_teb(t_cb_teb);
        t_cb_ctx_ready   = 1;
    } else {
        skyrecom_cpu_ctx_bind_current(&t_cb_ctx);
        skyrecom_set_current_teb(t_cb_teb);
    }
    return 1;
}

/* Stage 02: Inspect guest COM callback vtable slot ONCE at registration time.
 * Returns 1 if real non-trivial function (caching fn_va + recomp_func_t),
 * or 0 if missing or x86 no-op (`ret` 0xC3 / `ret N` 0xC2 xx 00) so FAudio receives NULL. */
static int xa2_resolve_cb_slot(uint32_t guest_obj_va, uint32_t vtbl_slot,
                               uint32_t* out_va, recomp_func_t* out_fn) {
    *out_va = 0u;
    *out_fn = NULL;
    if (!guest_obj_va) return 0;
    const uint32_t* obj_ptr = (const uint32_t*)guest_to_host_checked(guest_obj_va, 4u, 0);
    if (!obj_ptr || !*obj_ptr) return 0;
    const uint32_t* fn_ptr = (const uint32_t*)guest_to_host_checked(*obj_ptr + vtbl_slot * 4u, 4u, 0);
    if (!fn_ptr || !*fn_ptr) return 0;
    uint32_t fn_va = *fn_ptr;
    const uint8_t* op = (const uint8_t*)guest_to_host_checked(fn_va, 4u, 0);
    if (op) {
        if (op[0] == 0xC3u || (op[0] == 0xC2u && op[2] == 0x00u)) {
            return 0;
        }
    }
    recomp_func_t fn = recomp_lookup(fn_va);
    if (!fn) return 0;
    *out_va = fn_va;
    *out_fn = fn;
    return 1;
}

static void invoke_guest_com_callback_cached(uint32_t guest_obj_va, uint32_t fn_va,
                                             recomp_func_t fn, uint32_t argc, const uint32_t* args) {
    if (!guest_obj_va || !fn || !ensure_audio_cb_guest_thread()) return;

    __atomic_fetch_add(&s_stats.callbacks_fired, 1u, __ATOMIC_RELAXED);
#if defined(__aarch64__) && !defined(_WIN32)
    uint32_t full_args[8];
    uint32_t n = (argc > 7u) ? 7u : argc;
    full_args[0] = guest_obj_va;
    for (uint32_t i = 0; i < n; ++i) full_args[1u + i] = args[i];
    skyrecom_aot_invoke_stdcall_safe(fn, fn_va, guest_obj_va, 0xDEAD00A2u, 1u + n, full_args, NULL);
#else
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t saved_eax = SKYRECOM_REG_EAX(ctx), saved_ecx = SKYRECOM_REG_ECX(ctx), saved_edx = SKYRECOM_REG_EDX(ctx);
    uint32_t saved_ebx = SKYRECOM_REG_EBX(ctx), saved_esi = SKYRECOM_REG_ESI(ctx), saved_edi = SKYRECOM_REG_EDI(ctx);
    uint32_t saved_ebp = ctx->r_ebp, saved_esp = SKYRECOM_REG_ESP(ctx);
    uint32_t saved_func = ctx->cur_func;

    /* Reserve clean aligned stack frame: [esp+0]=retaddr, [esp+4]=this, [esp+8..]=args */
    uint32_t frame_bytes = (2u + argc) * 4u;
    uint32_t call_esp = (saved_esp - 64u - frame_bytes) & ~0xFu;
    uint32_t* sp = (uint32_t*)guest_to_host_checked(call_esp, frame_bytes, 1);
    if (!sp) return;
    sp[0] = 0xDEAD00A2u;
    sp[1] = guest_obj_va;
    for (uint32_t i = 0; i < argc; ++i) sp[2u + i] = args[i];

    SKYRECOM_REG_ESP(ctx)    = call_esp;
    SKYRECOM_REG_ECX(ctx)    = guest_obj_va; /* In case MSVC compiled callback as __thiscall */
    ctx->cur_func = fn_va;
    skyrecom_aot_invoke_pinned(fn);

    SKYRECOM_REG_EAX(ctx) = saved_eax; SKYRECOM_REG_ECX(ctx) = saved_ecx; SKYRECOM_REG_EDX(ctx) = saved_edx;
    SKYRECOM_REG_EBX(ctx) = saved_ebx; SKYRECOM_REG_ESI(ctx) = saved_esi; SKYRECOM_REG_EDI(ctx) = saved_edi;
    ctx->r_ebp = saved_ebp; SKYRECOM_REG_ESP(ctx) = saved_esp;
    ctx->cur_func = saved_func;
#endif
}

/* FAudioVoiceCallback -> Guest IXAudio2VoiceCallback (slots 0..6, cached) */
static void FAUDIOCALL xa2_cb_voice_pass_start(FAudioVoiceCallback* cb, uint32_t bytes_req) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    uint32_t a[1] = { bytes_req };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[0], w->fn_ptr[0], 1u, a);
}
static void FAUDIOCALL xa2_cb_voice_pass_end(FAudioVoiceCallback* cb) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[1], w->fn_ptr[1], 0u, NULL);
}
static void FAUDIOCALL xa2_cb_stream_end(FAudioVoiceCallback* cb) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[2], w->fn_ptr[2], 0u, NULL);
}
static void FAUDIOCALL xa2_cb_buffer_start(FAudioVoiceCallback* cb, void* pctx) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    uint32_t a[1] = { (uint32_t)(uintptr_t)pctx };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[3], w->fn_ptr[3], 1u, a);
}
static void FAUDIOCALL xa2_cb_buffer_end(FAudioVoiceCallback* cb, void* pctx) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    uint32_t a[1] = { (uint32_t)(uintptr_t)pctx };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[4], w->fn_ptr[4], 1u, a);
}
static void FAUDIOCALL xa2_cb_loop_end(FAudioVoiceCallback* cb, void* pctx) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    uint32_t a[1] = { (uint32_t)(uintptr_t)pctx };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[5], w->fn_ptr[5], 1u, a);
}
static void FAUDIOCALL xa2_cb_voice_error(FAudioVoiceCallback* cb, void* pctx, uint32_t err) {
    xa2_voice_cb_wrap_t* w = (xa2_voice_cb_wrap_t*)cb;
    uint32_t a[2] = { (uint32_t)(uintptr_t)pctx, err };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[6], w->fn_ptr[6], 2u, a);
}

/* FAudioEngineCallback -> Guest IXAudio2EngineCallback (slots 0..2, cached) */
static void FAUDIOCALL xa2_cb_eng_pass_start(FAudioEngineCallback* cb) {
    xa2_engine_cb_wrap_t* w = (xa2_engine_cb_wrap_t*)cb;
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[0], w->fn_ptr[0], 0u, NULL);
}
static void FAUDIOCALL xa2_cb_eng_pass_end(FAudioEngineCallback* cb) {
    xa2_engine_cb_wrap_t* w = (xa2_engine_cb_wrap_t*)cb;
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[1], w->fn_ptr[1], 0u, NULL);
}
static void FAUDIOCALL xa2_cb_eng_critical_err(FAudioEngineCallback* cb, uint32_t err) {
    xa2_engine_cb_wrap_t* w = (xa2_engine_cb_wrap_t*)cb;
    uint32_t a[1] = { err };
    invoke_guest_com_callback_cached(w->guest_cb_va, w->fn_va[2], w->fn_ptr[2], 1u, a);
}

/* ============================================================================
 * Guest Wrapper Slot Management
 * ============================================================================ */

static xa2_obj_slot_t* resolve_slot(uint32_t guest_va) {
    if (!guest_va) return NULL;
    const xa2_guest_obj32_t* hdr = (const xa2_guest_obj32_t*)guest_to_host_checked(guest_va, sizeof(xa2_guest_obj32_t), 0);
    if (!hdr || hdr->magic != XA2_GUEST_MAGIC || hdr->slot_id >= XA2_MAX_OBJS) return NULL;
    xa2_obj_slot_t* slot = &s_slots[hdr->slot_id];
    if (!slot->in_use || slot->guest_va != guest_va) return NULL;
    return slot;
}

static uint32_t alloc_guest_obj(xa2_obj_kind_t kind, void* native_ptr, xa2_voice_cb_wrap_t* vcb) {
    audio_lock();
    uint32_t id = XA2_MAX_OBJS;
    for (uint32_t i = 0; i < XA2_MAX_OBJS; ++i) {
        if (!s_slots[i].in_use) { id = i; break; }
    }
    if (id == XA2_MAX_OBJS || !s_xa2_arena_va) {
        audio_unlock();
        return 0u;
    }
    uint32_t vtbl = s_vtbl_engine_va;
    if (kind == XA2_OBJ_MASTER || kind == XA2_OBJ_SUBMIX) vtbl = s_vtbl_voice_va;
    else if (kind == XA2_OBJ_SOURCE) vtbl = s_vtbl_source_va;
    else if (kind == XA2_OBJ_APO) vtbl = s_vtbl_apo_va;

    uint32_t obj_va = s_xa2_arena_va + 1024u + id * 32u;
    xa2_guest_obj32_t* hdr = (xa2_guest_obj32_t*)guest_to_host(obj_va);
    hdr->vtbl_va = vtbl;
    hdr->slot_id = id;
    hdr->magic   = XA2_GUEST_MAGIC;
    hdr->kind    = (uint32_t)kind;

    s_slots[id].in_use     = 1;
    s_slots[id].kind       = kind;
    s_slots[id].native_ptr = native_ptr;
    s_slots[id].guest_va   = obj_va;
    s_slots[id].ref_count  = 1u;
    s_slots[id].voice_cb   = vcb;
    audio_unlock();
    return obj_va;
}

static void free_slot(xa2_obj_slot_t* slot) {
    if (!slot) return;
    audio_lock();
    if (slot->guest_va) {
        xa2_guest_obj32_t* hdr = (xa2_guest_obj32_t*)guest_to_host(slot->guest_va);
        if (hdr) memset(hdr, 0, sizeof(*hdr));
    }
    if (slot->voice_cb) {
        free(slot->voice_cb);
        slot->voice_cb = NULL;
    }
    slot->in_use     = 0;
    slot->native_ptr = NULL;
    slot->guest_va   = 0u;
    slot->kind       = XA2_OBJ_NONE;
    slot->ref_count  = 0u;
    audio_unlock();
}

/* ============================================================================
 * Struct Marshalling Helpers (SendList & EffectChain)
 * ============================================================================ */

#define XA2_MAX_SENDS   16u
#define XA2_MAX_EFFECTS 8u

static const FAudioVoiceSends* marshal_sends(
    uint32_t guest_va,
    FAudioVoiceSends* out_sends,
    FAudioSendDescriptor out_descs[XA2_MAX_SENDS]) {
    if (!guest_va) return NULL;
    const xa2_voice_sends32_t* gs = (const xa2_voice_sends32_t*)guest_to_host_checked(guest_va, sizeof(*gs), 0);
    if (!gs) return NULL;
    out_sends->SendCount = gs->SendCount;
    out_sends->pSends    = out_descs;
    if (gs->SendCount == 0u) return out_sends;
    if (gs->SendCount > XA2_MAX_SENDS) out_sends->SendCount = XA2_MAX_SENDS;
    const xa2_send_desc32_t* gd = (const xa2_send_desc32_t*)guest_to_host_checked(
        gs->pSends_va, out_sends->SendCount * sizeof(xa2_send_desc32_t), 0);
    if (!gd) { out_sends->SendCount = 0u; return out_sends; }
    uint32_t valid = 0u;
    for (uint32_t i = 0; i < out_sends->SendCount; ++i) {
        xa2_obj_slot_t* vs = resolve_slot(gd[i].pOutputVoice_va);
        if (vs && vs->native_ptr) {
            out_descs[valid].Flags        = gd[i].Flags;
            out_descs[valid].pOutputVoice = (FAudioVoice*)vs->native_ptr;
            valid++;
        }
    }
    out_sends->SendCount = valid;
    return out_sends;
}

static const FAudioEffectChain* marshal_effects(
    uint32_t guest_va,
    FAudioEffectChain* out_chain,
    FAudioEffectDescriptor out_descs[XA2_MAX_EFFECTS]) {
    if (!guest_va) return NULL;
    const xa2_effect_chain32_t* gc = (const xa2_effect_chain32_t*)guest_to_host_checked(guest_va, sizeof(*gc), 0);
    if (!gc) return NULL;
    out_chain->EffectCount        = gc->EffectCount;
    out_chain->pEffectDescriptors = out_descs;
    if (gc->EffectCount == 0u) return out_chain;
    if (gc->EffectCount > XA2_MAX_EFFECTS) out_chain->EffectCount = XA2_MAX_EFFECTS;
    const xa2_effect_desc32_t* gd = (const xa2_effect_desc32_t*)guest_to_host_checked(
        gc->pEffectDescriptors_va, out_chain->EffectCount * sizeof(xa2_effect_desc32_t), 0);
    if (!gd) { out_chain->EffectCount = 0u; return out_chain; }
    uint32_t valid = 0u;
    for (uint32_t i = 0; i < out_chain->EffectCount; ++i) {
        xa2_obj_slot_t* es = resolve_slot(gd[i].pEffect_va);
        if (es && es->kind == XA2_OBJ_APO && es->native_ptr) {
            out_descs[valid].pEffect        = (FAPO*)es->native_ptr;
            out_descs[valid].InitialState   = gd[i].InitialState;
            out_descs[valid].OutputChannels = gd[i].OutputChannels;
            valid++;
        }
    }
    out_chain->EffectCount = valid;
    return out_chain;
}

/* ============================================================================
 * IXAudio2 COM Methods (Slots 0..15)
 * ============================================================================ */

static void xa2_eng_QueryInterface(void) {
    uint32_t this_va = xa_arg32(0);
    uint32_t riid_va = xa_arg32(1);
    uint32_t ppv_va  = xa_arg32(2);
    xa2_obj_slot_t* s = resolve_slot(this_va);
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(ppv_va, 4u, 1);
    const uint8_t* riid = (const uint8_t*)guest_to_host_checked(riid_va, 16u, 0);
    if (!ppv) { xa_ret_stdcall(XA2_E_POINTER, 12u); return; }
    *ppv = 0u;
    if (!s || !riid) { xa_ret_stdcall(XA2_E_NOINTERFACE, 12u); return; }
    if (memcmp(riid, k_guid_iunknown, 16u) == 0 || memcmp(riid, k_iid_ixaudio2, 16u) == 0) {
        if (s_fa.FAudio_AddRef && s->native_ptr) s_fa.FAudio_AddRef((FAudio*)s->native_ptr);
        s->ref_count++;
        *ppv = this_va;
        xa_ret_stdcall(XA2_S_OK, 12u);
        return;
    }
    xa_ret_stdcall(XA2_E_NOINTERFACE, 12u);
}

static void xa2_eng_AddRef(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t rc = 0u;
    if (s && s->native_ptr && s_fa.FAudio_AddRef) rc = s_fa.FAudio_AddRef((FAudio*)s->native_ptr);
    else if (s) rc = ++s->ref_count;
    xa_ret_stdcall(rc, 4u);
}

static void xa2_eng_Release(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t rc = 0u;
    if (s) {
        if (s->native_ptr && s_fa.FAudio_Release) rc = s_fa.FAudio_Release((FAudio*)s->native_ptr);
        else if (s->ref_count > 0u) rc = --s->ref_count;
        if (rc == 0u) free_slot(s);
    }
    xa_ret_stdcall(rc, 4u);
}

static void xa2_eng_GetDeviceCount(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t* pcount = (uint32_t*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    if (!s || !s->native_ptr || !pcount) { xa_ret_stdcall(XA2_E_INVALIDARG, 8u); return; }
    uint32_t hr = s_fa.FAudio_GetDeviceCount((FAudio*)s->native_ptr, pcount);
    xa_ret_stdcall(hr, 8u);
}

static void xa2_eng_GetDeviceDetails(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t idx = xa_arg32(1);
    FAudioDeviceDetails* det = (FAudioDeviceDetails*)guest_to_host_checked(xa_arg32(2), sizeof(FAudioDeviceDetails), 1);
    if (!s || !s->native_ptr || !det) { xa_ret_stdcall(XA2_E_INVALIDARG, 12u); return; }
    uint32_t hr = s_fa.FAudio_GetDeviceDetails((FAudio*)s->native_ptr, idx, det);
    fprintf(stderr, "[SKYRECOM:XAUDIO2] GetDeviceDetails(idx=%u) -> 0x%08X (ch=%u rate=%u mask=0x%X)\n",
            idx, hr, det->OutputFormat.Format.nChannels,
            det->OutputFormat.Format.nSamplesPerSec, det->OutputFormat.dwChannelMask);
    xa_ret_stdcall(hr, 12u);
}

static void xa2_eng_Initialize(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t flags = xa_arg32(1);
    uint32_t proc  = xa_arg32(2);
    if (!s || !s->native_ptr) { xa_ret_stdcall(XA2_E_INVALIDARG, 12u); return; }
    uint32_t hr = s_fa.FAudio_Initialize((FAudio*)s->native_ptr, flags, proc);
    fprintf(stderr, "[SKYRECOM:XAUDIO2] IXAudio2::Initialize(flags=0x%X proc=0x%X) -> 0x%08X\n", flags, proc, hr);
    xa_ret_stdcall(hr, 12u);
}

static void xa2_eng_RegisterForCallbacks(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t cb_va = xa_arg32(1);
    if (!s || !s->native_ptr || !cb_va) { xa_ret_stdcall(XA2_E_INVALIDARG, 8u); return; }
    audio_lock();
    xa2_engine_cb_wrap_t* w = NULL;
    for (uint32_t i = 0; i < XA2_MAX_ENG_CBS; ++i) {
        if (!s_eng_cbs[i].in_use) { w = &s_eng_cbs[i]; w->in_use = 1; break; }
    }
    audio_unlock();
    if (!w) { xa_ret_stdcall(XA2_E_OUTOFMEMORY, 8u); return; }
    w->engine = (FAudio*)s->native_ptr;
    w->guest_cb_va = cb_va;
    int a0 = xa2_resolve_cb_slot(cb_va, 0u, &w->fn_va[0], &w->fn_ptr[0]);
    int a1 = xa2_resolve_cb_slot(cb_va, 1u, &w->fn_va[1], &w->fn_ptr[1]);
    int a2 = xa2_resolve_cb_slot(cb_va, 2u, &w->fn_va[2], &w->fn_ptr[2]);
    uint32_t active_mask = (a0 ? 1u : 0u) | (a1 ? 2u : 0u) | (a2 ? 4u : 0u);
    w->cb.OnProcessingPassStart = a0 ? xa2_cb_eng_pass_start   : NULL;
    w->cb.OnProcessingPassEnd   = a1 ? xa2_cb_eng_pass_end     : NULL;
    w->cb.OnCriticalError       = a2 ? xa2_cb_eng_critical_err : NULL;
    uint32_t hr = s_fa.FAudio_RegisterForCallbacks((FAudio*)s->native_ptr, &w->cb);
    fprintf(stderr, "[SKYRECOM:XAUDIO2] RegisterForCallbacks(cb=0x%08X active_mask=0x%X) -> 0x%08X\n",
            cb_va, active_mask, hr);
    xa_ret_stdcall(hr, 8u);
}

static void xa2_eng_UnregisterForCallbacks(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t cb_va = xa_arg32(1);
    if (s && s->native_ptr && cb_va) {
        for (uint32_t i = 0; i < XA2_MAX_ENG_CBS; ++i) {
            if (s_eng_cbs[i].in_use && s_eng_cbs[i].engine == (FAudio*)s->native_ptr && s_eng_cbs[i].guest_cb_va == cb_va) {
                s_fa.FAudio_UnregisterForCallbacks((FAudio*)s->native_ptr, &s_eng_cbs[i].cb);
                s_eng_cbs[i].in_use = 0;
                break;
            }
        }
    }
    xa_ret_void_stdcall(8u);
}

static void xa2_eng_CreateSourceVoice(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    const FAudioWaveFormatEx* fmt = (const FAudioWaveFormatEx*)guest_to_host_checked(xa_arg32(2), sizeof(FAudioWaveFormatEx), 0);
    uint32_t flags    = xa_arg32(3);
    float    max_freq = xa_argf(4);
    uint32_t cb_va    = xa_arg32(5);
    uint32_t sends_va = xa_arg32(6);
    uint32_t fx_va    = xa_arg32(7);
    if (ppv) *ppv = 0u;
    if (!s || !s->native_ptr || !ppv || !fmt) { xa_ret_stdcall(XA2_E_INVALIDARG, 32u); return; }

    xa2_voice_cb_wrap_t* vcb = NULL;
    uint32_t cb_active_mask = 0u;
    if (cb_va) {
        vcb = (xa2_voice_cb_wrap_t*)calloc(1, sizeof(*vcb));
        if (!vcb) { xa_ret_stdcall(XA2_E_OUTOFMEMORY, 32u); return; }
        vcb->guest_cb_va = cb_va;
        int a[7];
        for (uint32_t i = 0; i < 7u; ++i) {
            a[i] = xa2_resolve_cb_slot(cb_va, i, &vcb->fn_va[i], &vcb->fn_ptr[i]);
            if (a[i]) cb_active_mask |= (1u << i);
        }
        if (cb_active_mask == 0u) {
            /* All 7 slots are no-ops: pass NULL to FAudio */
            free(vcb);
            vcb = NULL;
        } else {
            vcb->cb.OnVoiceProcessingPassStart = a[0] ? xa2_cb_voice_pass_start : NULL;
            vcb->cb.OnVoiceProcessingPassEnd   = a[1] ? xa2_cb_voice_pass_end   : NULL;
            vcb->cb.OnStreamEnd                = a[2] ? xa2_cb_stream_end       : NULL;
            vcb->cb.OnBufferStart              = a[3] ? xa2_cb_buffer_start     : NULL;
            vcb->cb.OnBufferEnd                = a[4] ? xa2_cb_buffer_end       : NULL;
            vcb->cb.OnLoopEnd                  = a[5] ? xa2_cb_loop_end         : NULL;
            vcb->cb.OnVoiceError               = a[6] ? xa2_cb_voice_error      : NULL;
        }
    }

    FAudioVoiceSends sends_s;
    FAudioSendDescriptor send_descs[XA2_MAX_SENDS];
    const FAudioVoiceSends* p_sends = marshal_sends(sends_va, &sends_s, send_descs);

    FAudioEffectChain fx_s;
    FAudioEffectDescriptor fx_descs[XA2_MAX_EFFECTS];
    const FAudioEffectChain* p_fx = marshal_effects(fx_va, &fx_s, fx_descs);

    FAudioSourceVoice* nv = NULL;
    uint32_t hr = s_fa.FAudio_CreateSourceVoice(
        (FAudio*)s->native_ptr, &nv, fmt, flags, max_freq,
        vcb ? &vcb->cb : NULL, p_sends, p_fx);
    if (hr != 0u || !nv) {
        if (vcb) free(vcb);
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CreateSourceVoice(tag=0x%04X ch=%u rate=%u bps=%u blk=%u) FAILED hr=0x%08X\n",
                fmt->wFormatTag, fmt->nChannels, fmt->nSamplesPerSec, fmt->wBitsPerSample, fmt->nBlockAlign, hr);
        xa_ret_stdcall(hr ? hr : XA2_E_FAIL, 32u);
        return;
    }

    uint32_t gva = alloc_guest_obj(XA2_OBJ_SOURCE, nv, vcb);
    if (!gva) {
        s_fa.FAudioVoice_DestroyVoice(nv);
        if (vcb) free(vcb);
        xa_ret_stdcall(XA2_E_OUTOFMEMORY, 32u);
        return;
    }
    *ppv = gva;
    uint32_t cnt = __atomic_add_fetch(&s_stats.source_voices, 1u, __ATOMIC_RELAXED);
    static volatile uint32_t s_wma_voice_logs = 0u;
    int is_wma = (fmt->wFormatTag == 0x0161u || fmt->wFormatTag == 0x0162u);
    uint32_t wma_log_id = is_wma ? __atomic_add_fetch(&s_wma_voice_logs, 1u, __ATOMIC_RELAXED) : 999u;
    if (cnt <= 20u || (cnt % 50u) == 0u || wma_log_id <= 20u) {
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CreateSourceVoice #%u (tag=0x%04X ch=%u rate=%u bps=%u blk=%u avg=%u sends=%u cb=0x%08X) -> 0x%08X\n",
                cnt, fmt->wFormatTag, fmt->nChannels, fmt->nSamplesPerSec, fmt->wBitsPerSample, fmt->nBlockAlign,
                fmt->nAvgBytesPerSec, p_sends ? p_sends->SendCount : 0u, cb_va, gva);
    }
    xa_ret_stdcall(XA2_S_OK, 32u);
}

static void xa2_eng_CreateSubmixVoice(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    uint32_t ch    = xa_arg32(2);
    uint32_t rate  = xa_arg32(3);
    uint32_t flags = xa_arg32(4);
    uint32_t stage = xa_arg32(5);
    uint32_t sends_va = xa_arg32(6);
    uint32_t fx_va    = xa_arg32(7);
    if (ppv) *ppv = 0u;
    if (!s || !s->native_ptr || !ppv) { xa_ret_stdcall(XA2_E_INVALIDARG, 32u); return; }

    FAudioVoiceSends sends_s;
    FAudioSendDescriptor send_descs[XA2_MAX_SENDS];
    const FAudioVoiceSends* p_sends = marshal_sends(sends_va, &sends_s, send_descs);

    FAudioEffectChain fx_s;
    FAudioEffectDescriptor fx_descs[XA2_MAX_EFFECTS];
    const FAudioEffectChain* p_fx = marshal_effects(fx_va, &fx_s, fx_descs);

    FAudioSubmixVoice* nv = NULL;
    uint32_t hr = s_fa.FAudio_CreateSubmixVoice((FAudio*)s->native_ptr, &nv, ch, rate, flags, stage, p_sends, p_fx);
    if (hr != 0u || !nv) {
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CreateSubmixVoice(ch=%u rate=%u stage=%u) FAILED hr=0x%08X\n", ch, rate, stage, hr);
        xa_ret_stdcall(hr ? hr : XA2_E_FAIL, 32u);
        return;
    }
    uint32_t gva = alloc_guest_obj(XA2_OBJ_SUBMIX, nv, NULL);
    if (!gva) {
        s_fa.FAudioVoice_DestroyVoice(nv);
        xa_ret_stdcall(XA2_E_OUTOFMEMORY, 32u);
        return;
    }
    *ppv = gva;
    uint32_t scnt = __atomic_add_fetch(&s_stats.submix_voices, 1u, __ATOMIC_RELAXED);
    if (scnt <= 10u) {
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CreateSubmixVoice #%u (ch=%u rate=%u stage=0x%X sends=%u fx=%u) -> 0x%08X\n",
                scnt, ch, rate, stage, p_sends ? p_sends->SendCount : 0u, p_fx ? p_fx->EffectCount : 0u, gva);
    }
    xa_ret_stdcall(XA2_S_OK, 32u);
}

static void xa2_eng_CreateMasteringVoice(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    uint32_t ch    = xa_arg32(2);
    uint32_t rate  = xa_arg32(3);
    uint32_t flags = xa_arg32(4);
    uint32_t dev   = xa_arg32(5);
    uint32_t fx_va = xa_arg32(6);
    if (ppv) *ppv = 0u;
    if (!s || !s->native_ptr || !ppv) { xa_ret_stdcall(XA2_E_INVALIDARG, 28u); return; }

    FAudioEffectChain fx_s;
    FAudioEffectDescriptor fx_descs[XA2_MAX_EFFECTS];
    const FAudioEffectChain* p_fx = marshal_effects(fx_va, &fx_s, fx_descs);

    /* Stereo Downmix Optimization: Skyrim requests a 6-channel (5.1) mastering voice even when
     * GetDeviceDetails reported 2-channel Stereo, forcing FAudio_INTERNAL_Mix_1in_6out_Scalar
     * (3x mixing CPU on Android!). Create native 2-channel stereo mastering voice and apply
     * exact ITU-R BS.775 5.1->2.0 downmix in SetOutputMatrix (zero audio loss, zero dropped voices). */
    uint32_t native_ch = (ch > 2u) ? 2u : ch;
    FAudioMasteringVoice* nv = NULL;
    uint32_t hr = s_fa.FAudio_CreateMasteringVoice((FAudio*)s->native_ptr, &nv, native_ch, rate, flags, dev, p_fx);
    fprintf(stderr, "[SKYRECOM:XAUDIO2] CreateMasteringVoice(guest_ch=%u native_ch=%u rate=%u flags=0x%X dev=%u) -> 0x%08X\n",
            ch, native_ch, rate, flags, dev, hr);
    if (hr != 0u || !nv) {
        xa_ret_stdcall(hr ? hr : XA2_E_FAIL, 28u);
        return;
    }
    uint32_t gva = alloc_guest_obj(XA2_OBJ_MASTER, nv, NULL);
    if (!gva) {
        s_fa.FAudioVoice_DestroyVoice(nv);
        xa_ret_stdcall(XA2_E_OUTOFMEMORY, 28u);
        return;
    }
    xa2_obj_slot_t* mslot = resolve_slot(gva);
    if (mslot) {
        mslot->guest_channels  = ch;
        mslot->native_channels = native_ch;
    }
    __atomic_store_n(&s_master_guest_ch, ch, __ATOMIC_RELEASE);
    __atomic_store_n(&s_master_native_ch, native_ch, __ATOMIC_RELEASE);
    *ppv = gva;
    __atomic_fetch_add(&s_stats.mastering_voices, 1u, __ATOMIC_RELAXED);
    xa_ret_stdcall(XA2_S_OK, 28u);
}

static void xa2_eng_StartEngine(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr) ? s_fa.FAudio_StartEngine((FAudio*)s->native_ptr) : XA2_E_INVALIDARG;
    fprintf(stderr, "[SKYRECOM:XAUDIO2] StartEngine() -> 0x%08X\n", hr);
    xa_ret_stdcall(hr, 4u);
}

static void xa2_eng_StopEngine(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    if (s && s->native_ptr) s_fa.FAudio_StopEngine((FAudio*)s->native_ptr);
    xa_ret_void_stdcall(4u);
}

static void xa2_eng_CommitChanges(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t opset = xa_arg32(1);
    uint32_t hr = (s && s->native_ptr) ? s_fa.FAudio_CommitOperationSet((FAudio*)s->native_ptr, opset) : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 8u);
}

static void xa2_eng_GetPerformanceData(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    FAudioPerformanceData* pd = (FAudioPerformanceData*)guest_to_host_checked(xa_arg32(1), sizeof(FAudioPerformanceData), 1);
    if (s && s->native_ptr && pd) s_fa.FAudio_GetPerformanceData((FAudio*)s->native_ptr, pd);
    xa_ret_void_stdcall(8u);
}

static void xa2_eng_SetDebugConfiguration(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    FAudioDebugConfiguration* cfg = (FAudioDebugConfiguration*)guest_to_host_checked(xa_arg32(1), sizeof(FAudioDebugConfiguration), 0);
    if (s && s->native_ptr && cfg && s_fa.FAudio_SetDebugConfiguration)
        s_fa.FAudio_SetDebugConfiguration((FAudio*)s->native_ptr, cfg, NULL);
    xa_ret_void_stdcall(12u);
}

/* ============================================================================
 * IXAudio2Voice COM Methods (Slots 0..18)
 * ============================================================================ */

static void xa2_vox_GetVoiceDetails(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_voice_details_26_t* out = (xa2_voice_details_26_t*)guest_to_host_checked(xa_arg32(1), sizeof(*out), 1);
    if (s && s->native_ptr && out) {
        FAudioVoiceDetails vd;
        memset(&vd, 0, sizeof(vd));
        s_fa.FAudioVoice_GetVoiceDetails((FAudioVoice*)s->native_ptr, &vd);
        /* XAudio 2.6 layout is 12 bytes (no ActiveFlags field) */
        out->CreationFlags   = vd.CreationFlags;
        out->InputChannels   = (s->kind == XA2_OBJ_MASTER && s->guest_channels != 0u)
                                   ? s->guest_channels : vd.InputChannels;
        out->InputSampleRate = vd.InputSampleRate;
    }
    xa_ret_void_stdcall(8u);
}

static void xa2_vox_SetOutputVoices(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t sends_va = xa_arg32(1);
    if (!s || !s->native_ptr) { xa_ret_stdcall(XA2_E_INVALIDARG, 8u); return; }
    FAudioVoiceSends sends_s;
    FAudioSendDescriptor descs[XA2_MAX_SENDS];
    const FAudioVoiceSends* p = marshal_sends(sends_va, &sends_s, descs);
    uint32_t hr = s_fa.FAudioVoice_SetOutputVoices((FAudioVoice*)s->native_ptr, p);
    xa_ret_stdcall(hr, 8u);
}

static void xa2_vox_SetEffectChain(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t fx_va = xa_arg32(1);
    if (!s || !s->native_ptr) { xa_ret_stdcall(XA2_E_INVALIDARG, 8u); return; }
    FAudioEffectChain fx_s;
    FAudioEffectDescriptor descs[XA2_MAX_EFFECTS];
    const FAudioEffectChain* p = marshal_effects(fx_va, &fx_s, descs);
    uint32_t hr = s_fa.FAudioVoice_SetEffectChain((FAudioVoice*)s->native_ptr, p);
    xa_ret_stdcall(hr, 8u);
}

static void xa2_vox_EnableEffect(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioVoice_EnableEffect((FAudioVoice*)s->native_ptr, xa_arg32(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_vox_DisableEffect(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioVoice_DisableEffect((FAudioVoice*)s->native_ptr, xa_arg32(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_vox_GetEffectState(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    int32_t* pen = (int32_t*)guest_to_host_checked(xa_arg32(2), 4u, 1);
    if (s && s->native_ptr && pen)
        s_fa.FAudioVoice_GetEffectState((FAudioVoice*)s->native_ptr, xa_arg32(1), pen);
    xa_ret_void_stdcall(12u);
}

static void xa2_vox_SetEffectParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t idx  = xa_arg32(1);
    uint32_t sz   = xa_arg32(3);
    const void* p = guest_to_host_checked(xa_arg32(2), sz, 0);
    uint32_t op   = xa_arg32(4);
    uint32_t hr = (s && s->native_ptr && p)
        ? s_fa.FAudioVoice_SetEffectParameters((FAudioVoice*)s->native_ptr, idx, p, sz, op)
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 20u);
}

static void xa2_vox_GetEffectParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t idx = xa_arg32(1);
    uint32_t sz  = xa_arg32(3);
    void* p = guest_to_host_checked(xa_arg32(2), sz, 1);
    uint32_t hr = (s && s->native_ptr && p)
        ? s_fa.FAudioVoice_GetEffectParameters((FAudioVoice*)s->native_ptr, idx, p, sz)
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 16u);
}

static void xa2_vox_SetFilterParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    const FAudioFilterParameters* fp = (const FAudioFilterParameters*)guest_to_host_checked(xa_arg32(1), sizeof(*fp), 0);
    uint32_t hr = (s && s->native_ptr && fp)
        ? s_fa.FAudioVoice_SetFilterParameters((FAudioVoice*)s->native_ptr, fp, xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_vox_GetFilterParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    FAudioFilterParameters* fp = (FAudioFilterParameters*)guest_to_host_checked(xa_arg32(1), sizeof(*fp), 1);
    if (s && s->native_ptr && fp) s_fa.FAudioVoice_GetFilterParameters((FAudioVoice*)s->native_ptr, fp);
    xa_ret_void_stdcall(8u);
}

static void xa2_vox_SetOutputFilterParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_obj_slot_t* d = resolve_slot(xa_arg32(1));
    const FAudioFilterParameters* fp = (const FAudioFilterParameters*)guest_to_host_checked(xa_arg32(2), sizeof(*fp), 0);
    uint32_t hr = (s && s->native_ptr && fp)
        ? s_fa.FAudioVoice_SetOutputFilterParameters((FAudioVoice*)s->native_ptr,
            d ? (FAudioVoice*)d->native_ptr : NULL, fp, xa_arg32(3))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 16u);
}

static void xa2_vox_GetOutputFilterParameters(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_obj_slot_t* d = resolve_slot(xa_arg32(1));
    FAudioFilterParameters* fp = (FAudioFilterParameters*)guest_to_host_checked(xa_arg32(2), sizeof(*fp), 1);
    if (s && s->native_ptr && fp)
        s_fa.FAudioVoice_GetOutputFilterParameters((FAudioVoice*)s->native_ptr,
            d ? (FAudioVoice*)d->native_ptr : NULL, fp);
    xa_ret_void_stdcall(12u);
}

static void xa2_vox_SetVolume(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioVoice_SetVolume((FAudioVoice*)s->native_ptr, xa_argf(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_vox_GetVolume(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    float* pv = (float*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    if (s && s->native_ptr && pv) s_fa.FAudioVoice_GetVolume((FAudioVoice*)s->native_ptr, pv);
    xa_ret_void_stdcall(8u);
}

static void xa2_vox_SetChannelVolumes(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t ch = xa_arg32(1);
    const float* pv = (const float*)guest_to_host_checked(xa_arg32(2), ch * 4u, 0);
    uint32_t hr = XA2_E_INVALIDARG;
    if (s && s->native_ptr && pv) {
        if (s->kind == XA2_OBJ_MASTER && s->native_channels == 2u && ch > 2u) {
            float v2[2] = { pv[0], pv[1] };
            hr = s_fa.FAudioVoice_SetChannelVolumes((FAudioVoice*)s->native_ptr, 2u, v2, xa_arg32(3));
        } else {
            hr = s_fa.FAudioVoice_SetChannelVolumes((FAudioVoice*)s->native_ptr, ch, pv, xa_arg32(3));
        }
    }
    xa_ret_stdcall(hr, 16u);
}

static void xa2_vox_GetChannelVolumes(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t ch = xa_arg32(1);
    float* pv = (float*)guest_to_host_checked(xa_arg32(2), ch * 4u, 1);
    if (s && s->native_ptr && pv) {
        if (s->kind == XA2_OBJ_MASTER && s->native_channels == 2u && ch > 2u) {
            float v2[2] = { 1.0f, 1.0f };
            s_fa.FAudioVoice_GetChannelVolumes((FAudioVoice*)s->native_ptr, 2u, v2);
            pv[0] = v2[0];
            pv[1] = v2[1];
            float avg = 0.5f * (v2[0] + v2[1]);
            for (uint32_t i = 2u; i < ch; ++i) pv[i] = avg;
        } else {
            s_fa.FAudioVoice_GetChannelVolumes((FAudioVoice*)s->native_ptr, ch, pv);
        }
    }
    xa_ret_void_stdcall(12u);
}

static void xa2_vox_SetOutputMatrix(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_obj_slot_t* d = resolve_slot(xa_arg32(1));
    uint32_t src_ch = xa_arg32(2);
    uint32_t dst_ch = xa_arg32(3);
    const float* mat = (const float*)guest_to_host_checked(xa_arg32(4), src_ch * dst_ch * 4u, 0);
    uint32_t op = xa_arg32(5);
    uint32_t hr = XA2_E_INVALIDARG;
    if (s && s->native_ptr && mat) {
        uint32_t m_nat = __atomic_load_n(&s_master_native_ch, __ATOMIC_ACQUIRE);
        int to_master = (d == NULL || d->kind == XA2_OBJ_MASTER);
        if (to_master && m_nat == 2u && dst_ch == 6u && src_ch >= 1u && src_ch <= 8u) {
            /* ITU-R BS.775 5.1 -> Stereo folddown (exact XAudio2 matrix layout: [dst * src_ch + src]) */
            float mat2[16];
            for (uint32_t c = 0u; c < src_ch; ++c) {
                float fl  = mat[0u * src_ch + c];
                float fr  = mat[1u * src_ch + c];
                float fc  = mat[2u * src_ch + c];
                float lfe = mat[3u * src_ch + c];
                float bl  = mat[4u * src_ch + c];
                float br  = mat[5u * src_ch + c];
                mat2[0u * src_ch + c] = fl + 0.70710678f * (fc + bl) + 0.5f * lfe;
                mat2[1u * src_ch + c] = fr + 0.70710678f * (fc + br) + 0.5f * lfe;
            }
            hr = s_fa.FAudioVoice_SetOutputMatrix((FAudioVoice*)s->native_ptr,
                d ? (FAudioVoice*)d->native_ptr : NULL, src_ch, 2u, mat2, op);
        } else {
            hr = s_fa.FAudioVoice_SetOutputMatrix((FAudioVoice*)s->native_ptr,
                d ? (FAudioVoice*)d->native_ptr : NULL, src_ch, dst_ch, mat, op);
        }
    }
    if (hr != 0u) {
        static volatile uint32_t s_mat_err_logs = 0u;
        if (__atomic_add_fetch(&s_mat_err_logs, 1u, __ATOMIC_RELAXED) <= 12u) {
            fprintf(stderr, "[SKYRECOM:XAUDIO2] SetOutputMatrix(vox=0x%08X dst=0x%08X %ux%u) FAILED hr=0x%08X\n",
                    xa_arg32(0), xa_arg32(1), src_ch, dst_ch, hr);
        }
    }
    xa_ret_stdcall(hr, 24u);
}

static void xa2_vox_GetOutputMatrix(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_obj_slot_t* d = resolve_slot(xa_arg32(1));
    uint32_t src_ch = xa_arg32(2);
    uint32_t dst_ch = xa_arg32(3);
    float* mat = (float*)guest_to_host_checked(xa_arg32(4), src_ch * dst_ch * 4u, 1);
    if (s && s->native_ptr && mat) {
        uint32_t m_nat = __atomic_load_n(&s_master_native_ch, __ATOMIC_ACQUIRE);
        int to_master = (d == NULL || d->kind == XA2_OBJ_MASTER);
        if (to_master && m_nat == 2u && dst_ch == 6u && src_ch >= 1u && src_ch <= 8u) {
            float mat2[16];
            memset(mat2, 0, sizeof(mat2));
            s_fa.FAudioVoice_GetOutputMatrix((FAudioVoice*)s->native_ptr,
                d ? (FAudioVoice*)d->native_ptr : NULL, src_ch, 2u, mat2);
            memset(mat, 0, src_ch * 6u * sizeof(float));
            memcpy(mat, mat2, src_ch * 2u * sizeof(float));
        } else {
            s_fa.FAudioVoice_GetOutputMatrix((FAudioVoice*)s->native_ptr,
                d ? (FAudioVoice*)d->native_ptr : NULL, src_ch, dst_ch, mat);
        }
    }
    xa_ret_void_stdcall(20u);
}

static void xa2_vox_DestroyVoice(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    if (s) {
        if (s->native_ptr && s_fa.FAudioVoice_DestroyVoice)
            s_fa.FAudioVoice_DestroyVoice((FAudioVoice*)s->native_ptr);
        free_slot(s);
    }
    xa_ret_void_stdcall(4u);
}

/* ============================================================================
 * IXAudio2SourceVoice COM Methods (Slots 19..28)
 * ============================================================================ */

static void xa2_src_Start(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_Start((FAudioSourceVoice*)s->native_ptr, xa_arg32(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_src_Stop(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_Stop((FAudioSourceVoice*)s->native_ptr, xa_arg32(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_src_SubmitSourceBuffer(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    const xa2_buffer32_t* gb = (const xa2_buffer32_t*)guest_to_host_checked(xa_arg32(1), sizeof(*gb), 0);
    uint32_t wma_va = xa_arg32(2);
    if (!s || !s->native_ptr || !gb) { xa_ret_stdcall(XA2_E_INVALIDARG, 12u); return; }

    const uint8_t* audio_data = gb->AudioBytes
        ? (const uint8_t*)guest_to_host_checked(gb->pAudioData_va, gb->AudioBytes, 0)
        : NULL;
    if (gb->AudioBytes && !audio_data) { xa_ret_stdcall(XA2_E_INVALIDARG, 12u); return; }

    FAudioBuffer fb;
    fb.Flags      = gb->Flags;
    fb.AudioBytes = gb->AudioBytes;
    fb.pAudioData = audio_data;
    fb.PlayBegin  = gb->PlayBegin;
    fb.PlayLength = gb->PlayLength;
    fb.LoopBegin  = gb->LoopBegin;
    fb.LoopLength = gb->LoopLength;
    fb.LoopCount  = gb->LoopCount;
    fb.pContext   = (void*)(uintptr_t)gb->pContext_va;

    FAudioBufferWMA fwma;
    const FAudioBufferWMA* p_wma = NULL;
    if (wma_va) {
        const xa2_buffer_wma32_t* gw = (const xa2_buffer_wma32_t*)guest_to_host_checked(wma_va, sizeof(*gw), 0);
        if (gw && gw->PacketCount > 0u) {
            const uint32_t* cum = (const uint32_t*)guest_to_host_checked(
                gw->pDecodedPacketCumulativeBytes_va, gw->PacketCount * 4u, 0);
            if (cum) {
                fwma.pDecodedPacketCumulativeBytes = cum;
                fwma.PacketCount = gw->PacketCount;
                p_wma = &fwma;
                __atomic_fetch_add(&s_stats.wma_buffers_submitted, 1u, __ATOMIC_RELAXED);
            }
        }
    }

    uint32_t hr = s_fa.FAudioSourceVoice_SubmitSourceBuffer((FAudioSourceVoice*)s->native_ptr, &fb, p_wma);
    uint32_t cnt = __atomic_add_fetch(&s_stats.buffers_submitted, 1u, __ATOMIC_RELAXED);
    if (cnt <= 10u || hr != 0u) {
        fprintf(stderr, "[SKYRECOM:XAUDIO2] SubmitSourceBuffer #%u (bytes=%u flags=0x%X wma=%u) -> 0x%08X\n",
                cnt, gb->AudioBytes, gb->Flags, p_wma ? p_wma->PacketCount : 0u, hr);
    }
    xa_ret_stdcall(hr, 12u);
}

static void xa2_src_FlushSourceBuffers(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_FlushSourceBuffers((FAudioSourceVoice*)s->native_ptr)
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 4u);
}

static void xa2_src_Discontinuity(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_Discontinuity((FAudioSourceVoice*)s->native_ptr)
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 4u);
}

static void xa2_src_ExitLoop(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_ExitLoop((FAudioSourceVoice*)s->native_ptr, xa_arg32(1))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 8u);
}

static void xa2_src_GetState(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    xa2_voice_state32_t* gs = (xa2_voice_state32_t*)guest_to_host_checked(xa_arg32(1), sizeof(*gs), 1);
    if (s && s->native_ptr && gs) {
        FAudioVoiceState st;
        memset(&st, 0, sizeof(st));
        s_fa.FAudioSourceVoice_GetState((FAudioSourceVoice*)s->native_ptr, &st, 0u);
        gs->pCurrentBufferContext_va = (uint32_t)(uintptr_t)st.pCurrentBufferContext;
        gs->BuffersQueued            = st.BuffersQueued;
        gs->SamplesPlayed            = st.SamplesPlayed;
    }
    xa_ret_void_stdcall(8u); /* XAudio 2.6/2.7 GetState takes ONLY pVoiceState */
}

static void xa2_src_SetFrequencyRatio(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_SetFrequencyRatio((FAudioSourceVoice*)s->native_ptr, xa_argf(1), xa_arg32(2))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 12u);
}

static void xa2_src_GetFrequencyRatio(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    float* pr = (float*)guest_to_host_checked(xa_arg32(1), 4u, 1);
    if (s && s->native_ptr && pr) s_fa.FAudioSourceVoice_GetFrequencyRatio((FAudioSourceVoice*)s->native_ptr, pr);
    xa_ret_void_stdcall(8u);
}

static void xa2_src_SetSourceSampleRate(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t hr = (s && s->native_ptr)
        ? s_fa.FAudioSourceVoice_SetSourceSampleRate((FAudioSourceVoice*)s->native_ptr, xa_arg32(1))
        : XA2_E_INVALIDARG;
    xa_ret_stdcall(hr, 8u);
}

/* ============================================================================
 * IXAPO (AudioReverb / VolumeMeter) IUnknown Methods
 * ============================================================================ */

static void xa2_apo_QueryInterface(void) {
    uint32_t this_va = xa_arg32(0);
    uint32_t ppv_va  = xa_arg32(2);
    xa2_obj_slot_t* s = resolve_slot(this_va);
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(ppv_va, 4u, 1);
    if (!ppv) { xa_ret_stdcall(XA2_E_POINTER, 12u); return; }
    if (!s || !s->native_ptr) { *ppv = 0u; xa_ret_stdcall(XA2_E_NOINTERFACE, 12u); return; }
    FAPO* apo = (FAPO*)s->native_ptr;
    if (apo->AddRef) apo->AddRef(apo);
    s->ref_count++;
    *ppv = this_va;
    xa_ret_stdcall(XA2_S_OK, 12u);
}

static void xa2_apo_AddRef(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t rc = 0u;
    if (s && s->native_ptr) {
        FAPO* apo = (FAPO*)s->native_ptr;
        rc = apo->AddRef ? (uint32_t)apo->AddRef(apo) : ++s->ref_count;
    }
    xa_ret_stdcall(rc, 4u);
}

static void xa2_apo_Release(void) {
    xa2_obj_slot_t* s = resolve_slot(xa_arg32(0));
    uint32_t rc = 0u;
    if (s && s->native_ptr) {
        FAPO* apo = (FAPO*)s->native_ptr;
        rc = apo->Release ? (uint32_t)apo->Release(apo) : (s->ref_count ? --s->ref_count : 0u);
        if (rc == 0u) free_slot(s);
    }
    xa_ret_stdcall(rc, 4u);
}

/* ============================================================================
 * Thunk & Guest Arena Registration
 * ============================================================================ */

static void ensure_xa2_thunks_and_arena(void) {
    if (!s_xa2_thunks_ready) {
        static const recomp_func_t k_eng_fns[16] = {
            xa2_eng_QueryInterface,
            xa2_eng_AddRef,
            xa2_eng_Release,
            xa2_eng_GetDeviceCount,
            xa2_eng_GetDeviceDetails,
            xa2_eng_Initialize,
            xa2_eng_RegisterForCallbacks,
            xa2_eng_UnregisterForCallbacks,
            xa2_eng_CreateSourceVoice,
            xa2_eng_CreateSubmixVoice,
            xa2_eng_CreateMasteringVoice,
            xa2_eng_StartEngine,
            xa2_eng_StopEngine,
            xa2_eng_CommitChanges,
            xa2_eng_GetPerformanceData,
            xa2_eng_SetDebugConfiguration
        };
        static const recomp_func_t k_vox_fns[19] = {
            xa2_vox_GetVoiceDetails,
            xa2_vox_SetOutputVoices,
            xa2_vox_SetEffectChain,
            xa2_vox_EnableEffect,
            xa2_vox_DisableEffect,
            xa2_vox_GetEffectState,
            xa2_vox_SetEffectParameters,
            xa2_vox_GetEffectParameters,
            xa2_vox_SetFilterParameters,
            xa2_vox_GetFilterParameters,
            xa2_vox_SetOutputFilterParameters,
            xa2_vox_GetOutputFilterParameters,
            xa2_vox_SetVolume,
            xa2_vox_GetVolume,
            xa2_vox_SetChannelVolumes,
            xa2_vox_GetChannelVolumes,
            xa2_vox_SetOutputMatrix,
            xa2_vox_GetOutputMatrix,
            xa2_vox_DestroyVoice
        };
        static const recomp_func_t k_src_fns[10] = {
            xa2_src_Start,
            xa2_src_Stop,
            xa2_src_SubmitSourceBuffer,
            xa2_src_FlushSourceBuffers,
            xa2_src_Discontinuity,
            xa2_src_ExitLoop,
            xa2_src_GetState,
            xa2_src_SetFrequencyRatio,
            xa2_src_GetFrequencyRatio,
            xa2_src_SetSourceSampleRate
        };
        static const recomp_func_t k_apo_fns[3] = {
            xa2_apo_QueryInterface,
            xa2_apo_AddRef,
            xa2_apo_Release
        };

        for (uint32_t i = 0; i < 16u; ++i)
            skyrecom_dispatcher_register_function(XA2_THUNK_ENG_BASE + i * 4u, k_eng_fns[i]);
        for (uint32_t i = 0; i < 19u; ++i)
            skyrecom_dispatcher_register_function(XA2_THUNK_VOX_BASE + i * 4u, k_vox_fns[i]);
        for (uint32_t i = 0; i < 10u; ++i)
            skyrecom_dispatcher_register_function(XA2_THUNK_SRC_BASE + i * 4u, k_src_fns[i]);
        for (uint32_t i = 0; i < 3u; ++i)
            skyrecom_dispatcher_register_function(XA2_THUNK_APO_BASE + i * 4u, k_apo_fns[i]);
        s_xa2_thunks_ready = 1;
    }

    if (!s_xa2_arena_va) {
        /* 64 KiB guest arena: [0..1023] vtables, [1024..33791] 1024 COM objects @ 32B */
        uint32_t va = skyrecom_virtual_alloc(0, 65536u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!va) return;
        s_xa2_arena_va   = va;
        s_vtbl_engine_va = va + 0x000u; /* 16 * 4 = 64B */
        s_vtbl_voice_va  = va + 0x100u; /* 19 * 4 = 76B */
        s_vtbl_source_va = va + 0x200u; /* 29 * 4 = 116B */
        s_vtbl_apo_va    = va + 0x300u; /*  3 * 4 = 12B */

        uint32_t* vt_eng = (uint32_t*)guest_to_host(s_vtbl_engine_va);
        uint32_t* vt_vox = (uint32_t*)guest_to_host(s_vtbl_voice_va);
        uint32_t* vt_src = (uint32_t*)guest_to_host(s_vtbl_source_va);
        uint32_t* vt_apo = (uint32_t*)guest_to_host(s_vtbl_apo_va);

        for (uint32_t i = 0; i < 16u; ++i) vt_eng[i] = XA2_THUNK_ENG_BASE + i * 4u;
        for (uint32_t i = 0; i < 19u; ++i) {
            vt_vox[i] = XA2_THUNK_VOX_BASE + i * 4u;
            vt_src[i] = XA2_THUNK_VOX_BASE + i * 4u;
        }
        for (uint32_t i = 0; i < 10u; ++i) vt_src[19u + i] = XA2_THUNK_SRC_BASE + i * 4u;
        for (uint32_t i = 0; i < 3u; ++i)  vt_apo[i] = XA2_THUNK_APO_BASE + i * 4u;
    }
}

/* ============================================================================
 * Public Lifecycle & CoCreateInstance Hook
 * ============================================================================ */

static void load_faudio_library(void) {
    if (s_fa.loaded) return;
#if !defined(_WIN32)
    void* h = dlopen("libFAudio.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) h = dlopen("libFAudio.so", RTLD_LAZY | RTLD_GLOBAL);
    if (!h) {
        fprintf(stderr, "[SKYRECOM:XAUDIO2] libFAudio.so not loaded: %s\n", dlerror());
        return;
    }
    s_fa.handle = h;
#define RESOLVE_FA(sym) do { \
    *(void**)(&s_fa.sym) = dlsym(h, #sym); \
    if (!s_fa.sym) { fprintf(stderr, "[SKYRECOM:XAUDIO2] Missing symbol in libFAudio.so: %s\n", #sym); return; } \
} while (0)
    RESOLVE_FA(FAudioCOMConstructEXT);
    RESOLVE_FA(FAudio_AddRef);
    RESOLVE_FA(FAudio_Release);
    RESOLVE_FA(FAudio_GetDeviceCount);
    RESOLVE_FA(FAudio_GetDeviceDetails);
    RESOLVE_FA(FAudio_Initialize);
    RESOLVE_FA(FAudio_RegisterForCallbacks);
    RESOLVE_FA(FAudio_UnregisterForCallbacks);
    RESOLVE_FA(FAudio_CreateSourceVoice);
    RESOLVE_FA(FAudio_CreateSubmixVoice);
    RESOLVE_FA(FAudio_CreateMasteringVoice);
    RESOLVE_FA(FAudio_StartEngine);
    RESOLVE_FA(FAudio_StopEngine);
    RESOLVE_FA(FAudio_CommitOperationSet);
    RESOLVE_FA(FAudio_GetPerformanceData);
    RESOLVE_FA(FAudio_SetDebugConfiguration);
    RESOLVE_FA(FAudioVoice_GetVoiceDetails);
    RESOLVE_FA(FAudioVoice_SetOutputVoices);
    RESOLVE_FA(FAudioVoice_SetEffectChain);
    RESOLVE_FA(FAudioVoice_EnableEffect);
    RESOLVE_FA(FAudioVoice_DisableEffect);
    RESOLVE_FA(FAudioVoice_GetEffectState);
    RESOLVE_FA(FAudioVoice_SetEffectParameters);
    RESOLVE_FA(FAudioVoice_GetEffectParameters);
    RESOLVE_FA(FAudioVoice_SetFilterParameters);
    RESOLVE_FA(FAudioVoice_GetFilterParameters);
    RESOLVE_FA(FAudioVoice_SetOutputFilterParameters);
    RESOLVE_FA(FAudioVoice_GetOutputFilterParameters);
    RESOLVE_FA(FAudioVoice_SetVolume);
    RESOLVE_FA(FAudioVoice_GetVolume);
    RESOLVE_FA(FAudioVoice_SetChannelVolumes);
    RESOLVE_FA(FAudioVoice_GetChannelVolumes);
    RESOLVE_FA(FAudioVoice_SetOutputMatrix);
    RESOLVE_FA(FAudioVoice_GetOutputMatrix);
    RESOLVE_FA(FAudioVoice_DestroyVoice);
    RESOLVE_FA(FAudioSourceVoice_Start);
    RESOLVE_FA(FAudioSourceVoice_Stop);
    RESOLVE_FA(FAudioSourceVoice_SubmitSourceBuffer);
    RESOLVE_FA(FAudioSourceVoice_FlushSourceBuffers);
    RESOLVE_FA(FAudioSourceVoice_Discontinuity);
    RESOLVE_FA(FAudioSourceVoice_ExitLoop);
    RESOLVE_FA(FAudioSourceVoice_GetState);
    RESOLVE_FA(FAudioSourceVoice_SetFrequencyRatio);
    RESOLVE_FA(FAudioSourceVoice_GetFrequencyRatio);
    RESOLVE_FA(FAudioSourceVoice_SetSourceSampleRate);
    RESOLVE_FA(FAudioCreateReverb);
    RESOLVE_FA(FAudioCreateVolumeMeter);
    RESOLVE_FA(F3DAudioInitialize);
    RESOLVE_FA(F3DAudioCalculate);
#undef RESOLVE_FA
    s_fa.loaded = 1;
    s_stats.faudio_loaded = 1;
    fprintf(stderr, "[SKYRECOM:XAUDIO2] Loaded libFAudio.so (FAudio + F3DAudio + FAudioFX + SDL3 + WMAv2)\n");
#endif
}

int skyrecom_audio_init(void) {
    __atomic_store_n(&s_audio_shutting_down, 0, __ATOMIC_SEQ_CST);
    memset(&s_stats, 0, sizeof(s_stats));
    memset(s_slots, 0, sizeof(s_slots));
    memset(s_eng_cbs, 0, sizeof(s_eng_cbs));
    s_xa2_arena_va = 0u;
    s_xa2_thunks_ready = 0;
    load_faudio_library();
    s_stats.faudio_loaded = s_fa.loaded;
    return 0;
}

void skyrecom_audio_shutdown(void) {
    __atomic_store_n(&s_audio_shutting_down, 1, __ATOMIC_SEQ_CST);
    /* Stop all FAudio engines FIRST so mixer threads stop touching voices before teardown */
    for (uint32_t i = 0; i < XA2_MAX_OBJS; ++i) {
        if (s_slots[i].in_use && s_slots[i].kind == XA2_OBJ_ENGINE) {
            if (s_fa.loaded && s_slots[i].native_ptr && s_fa.FAudio_StopEngine) {
                s_fa.FAudio_StopEngine((FAudio*)s_slots[i].native_ptr);
            }
        }
    }
    /* Release engines directly (FAudio_Release safely tears down all remaining voices without UAF) */
    for (uint32_t i = 0; i < XA2_MAX_OBJS; ++i) {
        if (s_slots[i].in_use && (s_slots[i].kind == XA2_OBJ_SOURCE ||
                                  s_slots[i].kind == XA2_OBJ_SUBMIX ||
                                  s_slots[i].kind == XA2_OBJ_MASTER)) {
            free_slot(&s_slots[i]);
        }
    }
    for (uint32_t i = 0; i < XA2_MAX_OBJS; ++i) {
        if (s_slots[i].in_use && s_slots[i].kind == XA2_OBJ_ENGINE) {
            if (s_fa.loaded && s_slots[i].native_ptr && s_fa.FAudio_Release) {
                s_fa.FAudio_Release((FAudio*)s_slots[i].native_ptr);
            }
            free_slot(&s_slots[i]);
        }
    }
    for (uint32_t i = 0; i < XA2_MAX_OBJS; ++i) {
        if (s_slots[i].in_use && s_slots[i].kind == XA2_OBJ_APO) {
            FAPO* apo = (FAPO*)s_slots[i].native_ptr;
            if (apo && apo->Release) apo->Release(apo);
            free_slot(&s_slots[i]);
        }
    }
    s_xa2_arena_va = 0u;
    s_xa2_thunks_ready = 0;
}

int skyrecom_audio_co_create_instance(
    const uint8_t clsid[16],
    const uint8_t iid[16],
    uint32_t*     out_guest_va,
    uint32_t*     out_hr) {
    if (!clsid || !out_guest_va || !out_hr) return 0;
    *out_guest_va = 0u;

    int is_xa2_6   = (memcmp(clsid, k_clsid_xaudio2_6, 16u) == 0);
    int is_xa2_7   = (memcmp(clsid, k_clsid_xaudio2_7, 16u) == 0);
    int is_rev_6   = (memcmp(clsid, k_clsid_reverb_2_6, 16u) == 0);
    int is_rev_7   = (memcmp(clsid, k_clsid_reverb_2_7, 16u) == 0);
    int is_vm_6    = (memcmp(clsid, k_clsid_volmeter_2_6, 16u) == 0);
    int is_vm_7    = (memcmp(clsid, k_clsid_volmeter_2_7, 16u) == 0);
    if (!is_xa2_6 && !is_xa2_7 && !is_rev_6 && !is_rev_7 && !is_vm_6 && !is_vm_7)
        return 0;

    if (!s_fa.loaded) load_faudio_library();
    if (!s_fa.loaded) {
        *out_hr = XA2_REGDB_E_CLASSNOTREG;
        return 1;
    }

    ensure_xa2_thunks_and_arena();
    if (!s_xa2_arena_va) {
        *out_hr = XA2_E_OUTOFMEMORY;
        return 1;
    }

    if (is_xa2_6 || is_xa2_7) {
        if (iid && memcmp(iid, k_iid_ixaudio2, 16u) != 0 && memcmp(iid, k_guid_iunknown, 16u) != 0) {
            *out_hr = XA2_E_NOINTERFACE;
            return 1;
        }
        FAudio* engine = NULL;
        uint8_t ver = is_xa2_6 ? 6u : 7u;
        uint32_t hr = s_fa.FAudioCOMConstructEXT(&engine, ver);
        if (hr != 0u || !engine) {
            *out_hr = hr ? hr : XA2_E_FAIL;
            return 1;
        }
        uint32_t gva = alloc_guest_obj(XA2_OBJ_ENGINE, engine, NULL);
        if (!gva) {
            s_fa.FAudio_Release(engine);
            *out_hr = XA2_E_OUTOFMEMORY;
            return 1;
        }
        *out_guest_va = gva;
        *out_hr = XA2_S_OK;
        __atomic_fetch_add(&s_stats.engines_created, 1u, __ATOMIC_RELAXED);
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CoCreateInstance(CLSID_XAudio2_%u) -> S_OK (IXAudio2=0x%08X)\n", ver, gva);
        return 1;
    }

    if (is_rev_6 || is_rev_7 || is_vm_6 || is_vm_7) {
        FAPO* apo = NULL;
        uint32_t hr = (is_rev_6 || is_rev_7)
            ? s_fa.FAudioCreateReverb(&apo, 0u)
            : s_fa.FAudioCreateVolumeMeter(&apo, 0u);
        if (hr != 0u || !apo) {
            *out_hr = hr ? hr : XA2_E_FAIL;
            return 1;
        }
        uint32_t gva = alloc_guest_obj(XA2_OBJ_APO, apo, NULL);
        if (!gva) {
            if (apo->Release) apo->Release(apo);
            *out_hr = XA2_E_OUTOFMEMORY;
            return 1;
        }
        *out_guest_va = gva;
        *out_hr = XA2_S_OK;
        fprintf(stderr, "[SKYRECOM:XAUDIO2] CoCreateInstance(%s) -> S_OK (IXAPO=0x%08X)\n",
                (is_rev_6 || is_rev_7) ? "CLSID_AudioReverb" : "CLSID_AudioVolumeMeter", gva);
        return 1;
    }
    return 0;
}

/* ============================================================================
 * X3DAudio1_7 -> F3DAudio (32-bit guest -> 64-bit host marshalling)
 * ============================================================================ */

static F3DAUDIO_DISTANCE_CURVE* marshal_curve(uint32_t guest_va, F3DAUDIO_DISTANCE_CURVE* dst) {
    if (!guest_va) return NULL;
    const x3d_curve32_t* gc = (const x3d_curve32_t*)guest_to_host_checked(guest_va, sizeof(*gc), 0);
    if (!gc || gc->PointCount == 0u || !gc->pPoints_va) return NULL;
    F3DAUDIO_DISTANCE_CURVE_POINT* pts = (F3DAUDIO_DISTANCE_CURVE_POINT*)guest_to_host_checked(
        gc->pPoints_va, gc->PointCount * sizeof(F3DAUDIO_DISTANCE_CURVE_POINT), 0);
    if (!pts) return NULL;
    dst->pPoints    = pts;
    dst->PointCount = gc->PointCount;
    return dst;
}

void skyrecom_x3daudio_initialize(uint32_t speaker_mask, float speed_of_sound, uint32_t instance_va) {
    uint8_t* inst = (uint8_t*)guest_to_host_checked(instance_va, F3DAUDIO_HANDLE_BYTESIZE, 1);
    if (!inst) return;
    if (!s_fa.loaded) load_faudio_library();
    if (s_fa.loaded && s_fa.F3DAudioInitialize) {
        s_fa.F3DAudioInitialize(speaker_mask ? speaker_mask : SPEAKER_STEREO,
                                (speed_of_sound > 1.0f) ? speed_of_sound : 343.5f,
                                inst);
        return;
    }
    /* Host-only fallback when libFAudio.so is not present (Windows unit tests) */
    memset(inst, 0, F3DAUDIO_HANDLE_BYTESIZE);
    uint32_t mask = speaker_mask ? speaker_mask : SPEAKER_STEREO;
    float sos = (speed_of_sound > 1.0f) ? speed_of_sound : 343.5f;
    memcpy(inst + 0, &mask, 4u);
    memcpy(inst + 4, &sos, 4u);
}

void skyrecom_x3daudio_calculate(
    uint32_t instance_va,
    uint32_t listener_va,
    uint32_t emitter_va,
    uint32_t flags,
    uint32_t dsp_settings_va) {
    const uint8_t* inst = (const uint8_t*)guest_to_host_checked(instance_va, F3DAUDIO_HANDLE_BYTESIZE, 0);
    const x3d_listener32_t* gl = (const x3d_listener32_t*)guest_to_host_checked(listener_va, 48u, 0);
    const x3d_emitter32_t*  ge = (const x3d_emitter32_t*)guest_to_host_checked(emitter_va, sizeof(x3d_emitter32_t), 0);
    x3d_dsp_settings32_t*   gd = (x3d_dsp_settings32_t*)guest_to_host_checked(dsp_settings_va, sizeof(x3d_dsp_settings32_t), 1);
    if (!inst || !gl || !ge || !gd) return;
    __atomic_fetch_add(&s_stats.x3d_calls, 1u, __ATOMIC_RELAXED);

    if (s_fa.loaded && s_fa.F3DAudioCalculate) {
        F3DAUDIO_LISTENER nl;
        memset(&nl, 0, sizeof(nl));
        memcpy(&nl.OrientFront, gl->OrientFront, 12u);
        memcpy(&nl.OrientTop,   gl->OrientTop,   12u);
        memcpy(&nl.Position,    gl->Position,    12u);
        memcpy(&nl.Velocity,    gl->Velocity,    12u);
        if (guest_to_host_checked(listener_va, sizeof(x3d_listener32_t), 0) && gl->pCone_va)
            nl.pCone = (F3DAUDIO_CONE*)guest_to_host_checked(gl->pCone_va, sizeof(F3DAUDIO_CONE), 0);

        F3DAUDIO_EMITTER ne;
        memset(&ne, 0, sizeof(ne));
        if (ge->pCone_va)
            ne.pCone = (F3DAUDIO_CONE*)guest_to_host_checked(ge->pCone_va, sizeof(F3DAUDIO_CONE), 0);
        memcpy(&ne.OrientFront, ge->OrientFront, 12u);
        memcpy(&ne.OrientTop,   ge->OrientTop,   12u);
        memcpy(&ne.Position,    ge->Position,    12u);
        memcpy(&ne.Velocity,    ge->Velocity,    12u);
        ne.InnerRadius         = ge->InnerRadius;
        ne.InnerRadiusAngle    = ge->InnerRadiusAngle;
        ne.ChannelCount        = ge->ChannelCount ? ge->ChannelCount : 1u;
        ne.ChannelRadius       = ge->ChannelRadius;
        if (ge->pChannelAzimuths_va && ne.ChannelCount <= 16u)
            ne.pChannelAzimuths = (float*)guest_to_host_checked(ge->pChannelAzimuths_va, ne.ChannelCount * 4u, 0);

        F3DAUDIO_DISTANCE_CURVE c_vol, c_lfe, c_lpfd, c_lpfr, c_rev;
        ne.pVolumeCurve        = marshal_curve(ge->pVolumeCurve_va, &c_vol);
        ne.pLFECurve           = marshal_curve(ge->pLFECurve_va, &c_lfe);
        ne.pLPFDirectCurve     = marshal_curve(ge->pLPFDirectCurve_va, &c_lpfd);
        ne.pLPFReverbCurve     = marshal_curve(ge->pLPFReverbCurve_va, &c_lpfr);
        ne.pReverbCurve        = marshal_curve(ge->pReverbCurve_va, &c_rev);
        ne.CurveDistanceScaler = ge->CurveDistanceScaler;
        ne.DopplerScaler       = ge->DopplerScaler;

        F3DAUDIO_DSP_SETTINGS nd;
        memset(&nd, 0, sizeof(nd));
        nd.SrcChannelCount = gd->SrcChannelCount;
        nd.DstChannelCount = gd->DstChannelCount;
        if (gd->pMatrixCoefficients_va && gd->SrcChannelCount <= 16u && gd->DstChannelCount <= 16u)
            nd.pMatrixCoefficients = (float*)guest_to_host_checked(
                gd->pMatrixCoefficients_va, gd->SrcChannelCount * gd->DstChannelCount * 4u, 1);
        if (gd->pDelayTimes_va && gd->DstChannelCount <= 16u)
            nd.pDelayTimes = (float*)guest_to_host_checked(gd->pDelayTimes_va, gd->DstChannelCount * 4u, 1);

        s_fa.F3DAudioCalculate(inst, &nl, &ne, flags, &nd);

        gd->LPFDirectCoefficient      = nd.LPFDirectCoefficient;
        gd->LPFReverbCoefficient      = nd.LPFReverbCoefficient;
        gd->ReverbLevel               = nd.ReverbLevel;
        gd->DopplerFactor             = nd.DopplerFactor;
        gd->EmitterToListenerAngle    = nd.EmitterToListenerAngle;
        gd->EmitterToListenerDistance = nd.EmitterToListenerDistance;
        gd->EmitterVelocityComponent  = nd.EmitterVelocityComponent;
        gd->ListenerVelocityComponent = nd.ListenerVelocityComponent;
        return;
    }

    /* Host-only deterministic 3D math fallback for Windows unit tests (when libFAudio.so is absent) */
    float dx = ge->Position[0] - gl->Position[0];
    float dy = ge->Position[1] - gl->Position[1];
    float dz = ge->Position[2] - gl->Position[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    float scaler = (ge->CurveDistanceScaler > 1e-6f) ? ge->CurveDistanceScaler : 1.0f;
    float atten = (dist <= scaler) ? 1.0f : (scaler / dist);
    if (atten > 1.0f) atten = 1.0f;
    if (atten < 0.0f) atten = 0.0f;

    float rx = gl->OrientTop[1] * gl->OrientFront[2] - gl->OrientTop[2] * gl->OrientFront[1];
    float ry = gl->OrientTop[2] * gl->OrientFront[0] - gl->OrientTop[0] * gl->OrientFront[2];
    float rz = gl->OrientTop[0] * gl->OrientFront[1] - gl->OrientTop[1] * gl->OrientFront[0];
    float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
    float pan = 0.0f;
    if (dist > 1e-5f && rlen > 1e-5f) {
        pan = (dx * rx + dy * ry + dz * rz) / (dist * rlen);
        if (pan < -1.0f) pan = -1.0f;
        if (pan >  1.0f) pan =  1.0f;
    }

    if ((flags & F3DAUDIO_CALCULATE_MATRIX) && gd->pMatrixCoefficients_va &&
        gd->SrcChannelCount > 0u && gd->DstChannelCount > 0u &&
        gd->SrcChannelCount <= 16u && gd->DstChannelCount <= 16u) {
        float* mat = (float*)guest_to_host_checked(
            gd->pMatrixCoefficients_va, gd->SrcChannelCount * gd->DstChannelCount * 4u, 1);
        if (mat) {
            float lg = atten * sqrtf(0.5f * (1.0f - pan));
            float rg = atten * sqrtf(0.5f * (1.0f + pan));
            for (uint32_t d = 0; d < gd->DstChannelCount; ++d) {
                float g = (gd->DstChannelCount == 1u) ? atten : (d == 0u ? lg : (d == 1u ? rg : 0.0f));
                for (uint32_t sc = 0; sc < gd->SrcChannelCount; ++sc) {
                    mat[d * gd->SrcChannelCount + sc] = g;
                }
            }
        }
    }
    gd->LPFDirectCoefficient      = 1.0f;
    gd->LPFReverbCoefficient      = 1.0f;
    gd->ReverbLevel               = 0.0f;
    gd->DopplerFactor             = 1.0f;
    gd->EmitterToListenerAngle    = 0.0f;
    gd->EmitterToListenerDistance = dist;
    gd->EmitterVelocityComponent  = 0.0f;
    gd->ListenerVelocityComponent = 0.0f;
}

void skyrecom_audio_get_stats(skyrecom_audio_stats_t* out_stats) {
    if (!out_stats) return;
    *out_stats = s_stats;
}

/* ============================================================================
 * Isolated WINMM waveOut -> Dedicated FAudio SourceVoice Bridge (BINK-AOT)
 *
 * Completely isolated from Skyrim's XAudio2 engines/voices: opens its own
 * FAudio engine + MasteringVoice + SourceVoice on demand and tears it down
 * cleanly on waveOutClose(). Marks WHDR_DONE atomically on FAudio OnBufferEnd
 * so Bink's native A/V sync polls waveOut completion with zero guest callbacks.
 * ============================================================================ */

#define WAVEOUT_MAX_DEVS      4u
#define WAVEOUT_HANDLE_BASE   0x574F0001u /* 'WO\0\1' */
#define WAVEOUT_MAX_QUEUED    64u

#define WHDR_DONE             0x00000001u
#define WHDR_PREPARED         0x00000002u
#define WHDR_INQUEUE          0x00000010u

#define MMSYSERR_NOERROR      0u
#define MMSYSERR_ERROR        1u
#define MMSYSERR_INVALHANDLE  5u
#define MMSYSERR_INVALPARAM   11u
#define MMSYSERR_NOMEM        7u

typedef struct {
    uint32_t lpData_va;
    uint32_t dwBufferLength;
    uint32_t dwBytesRecorded;
    uint32_t dwUser;
    uint32_t dwFlags;
    uint32_t dwLoops;
    uint32_t lpNext_va;
    uint32_t reserved;
} winmm_wavehdr32_t;
_Static_assert(sizeof(winmm_wavehdr32_t) == 32u, "x86 WAVEHDR must be 32 bytes");

typedef struct {
    int      in_use;
    uint32_t pwh_va;
    uint8_t* pcm_buf;  /* Reusable per-slot buffer: never freed on real-time audio callback */
    uint32_t pcm_cap;
} waveout_buf_slot_t;

typedef struct {
    int                   in_use;
    FAudio*               engine;
    FAudioMasteringVoice* master;
    FAudioSourceVoice*    source;
    FAudioVoiceCallback   cb;
    uint32_t              sample_rate;
    uint16_t              channels;
    uint16_t              bits_per_sample;
    int                   started;
    uint32_t              prebuf_bytes;
    uint32_t              prebuf_target;
    uint32_t              prebuf_chunks;
    volatile int          closing;
    waveout_buf_slot_t    bufs[WAVEOUT_MAX_QUEUED];
} waveout_dev_t;

static waveout_dev_t s_wo_devs[WAVEOUT_MAX_DEVS];
static volatile int  s_wo_lock = 0;

static inline void wo_lock(void) {
    while (__atomic_test_and_set(&s_wo_lock, __ATOMIC_ACQUIRE)) { audio_spin_pause(); }
}
static inline void wo_unlock(void) {
    __atomic_clear(&s_wo_lock, __ATOMIC_RELEASE);
}

static void FAUDIOCALL wo_cb_voice_start(FAudioVoiceCallback* cb, uint32_t req) { (void)cb; (void)req; }
static void FAUDIOCALL wo_cb_voice_end(FAudioVoiceCallback* cb) { (void)cb; }
static void FAUDIOCALL wo_cb_stream_end(FAudioVoiceCallback* cb) { (void)cb; }
static void FAUDIOCALL wo_cb_buf_start(FAudioVoiceCallback* cb, void* ctx) { (void)cb; (void)ctx; }
static void FAUDIOCALL wo_cb_loop_end(FAudioVoiceCallback* cb, void* ctx) { (void)cb; (void)ctx; }
static void FAUDIOCALL wo_cb_error(FAudioVoiceCallback* cb, void* ctx, uint32_t err) { (void)cb; (void)ctx; (void)err; }

static void FAUDIOCALL wo_cb_buf_end(FAudioVoiceCallback* cb, void* ctx) {
    (void)cb;
    waveout_buf_slot_t* slot = (waveout_buf_slot_t*)ctx;
    if (!slot) return;
    uint32_t pwh_va = __atomic_load_n(&slot->pwh_va, __ATOMIC_ACQUIRE);
    __atomic_store_n(&slot->pwh_va, 0u, __ATOMIC_RELEASE);
    /* Mark WHDR_DONE BEFORE releasing slot so guest polling observes completion immediately with zero heap ops */
    if (pwh_va) {
        winmm_wavehdr32_t* wh = (winmm_wavehdr32_t*)guest_to_host_checked(pwh_va, sizeof(winmm_wavehdr32_t), 1);
        if (wh) {
            uint32_t fl = __atomic_load_n(&wh->dwFlags, __ATOMIC_RELAXED);
            fl = (fl & ~WHDR_INQUEUE) | WHDR_DONE;
            __atomic_store_n(&wh->dwFlags, fl, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&slot->in_use, 0, __ATOMIC_RELEASE);
}

static waveout_dev_t* wo_get_dev(uint32_t hwo) {
    if (hwo < WAVEOUT_HANDLE_BASE) return NULL;
    uint32_t idx = hwo - WAVEOUT_HANDLE_BASE;
    if (idx >= WAVEOUT_MAX_DEVS || !s_wo_devs[idx].in_use) return NULL;
    return &s_wo_devs[idx];
}

uint32_t skyrecom_waveout_open(uint32_t phwo_va, uint32_t dev_id, uint32_t pwfx_va,
                               uint32_t cb_va, uint32_t inst_va, uint32_t fdw_open) {
    (void)dev_id; (void)cb_va; (void)inst_va;
    if (!pwfx_va) return MMSYSERR_INVALPARAM;
    const FAudioWaveFormatEx* gwfx = (const FAudioWaveFormatEx*)guest_to_host_checked(pwfx_va, 16u, 0);
    if (!gwfx) return MMSYSERR_INVALPARAM;
    if (fdw_open & 0x00000001u /* WAVE_FORMAT_QUERY */) {
        return (gwfx->wFormatTag == 1u) ? MMSYSERR_NOERROR : MMSYSERR_ERROR;
    }
    if (!phwo_va) return MMSYSERR_INVALPARAM;
    uint32_t* out_h = (uint32_t*)guest_to_host_checked(phwo_va, 4u, 1);
    if (!out_h) return MMSYSERR_INVALPARAM;

    /* Ensure FAudio library is loaded if available */
    if (!s_fa.loaded) {
        skyrecom_audio_init();
    }

    wo_lock();
    int free_idx = -1;
    for (uint32_t i = 0; i < WAVEOUT_MAX_DEVS; ++i) {
        if (!s_wo_devs[i].in_use) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) {
        wo_unlock();
        return MMSYSERR_NOMEM;
    }
    waveout_dev_t* d = &s_wo_devs[free_idx];
    memset(d, 0, sizeof(*d));
    d->in_use          = 1;
    d->sample_rate     = gwfx->nSamplesPerSec ? gwfx->nSamplesPerSec : 44100u;
    d->channels        = gwfx->nChannels ? gwfx->nChannels : 2u;
    d->bits_per_sample = gwfx->wBitsPerSample ? gwfx->wBitsPerSample : 16u;
    uint32_t block_align = (uint32_t)((d->channels * d->bits_per_sample) / 8u);
    if (block_align == 0u) block_align = 4u;
    /* Pre-buffer ~120 ms of PCM before starting playback to prevent underruns/crackling during boot I/O */
    d->prebuf_target   = (d->sample_rate * block_align * 120u) / 1000u;
    d->started         = 0;
    d->cb.OnVoiceProcessingPassStart = wo_cb_voice_start;
    d->cb.OnVoiceProcessingPassEnd   = wo_cb_voice_end;
    d->cb.OnStreamEnd                = wo_cb_stream_end;
    d->cb.OnBufferStart              = wo_cb_buf_start;
    d->cb.OnBufferEnd                = wo_cb_buf_end;
    d->cb.OnLoopEnd                  = wo_cb_loop_end;
    d->cb.OnVoiceError               = wo_cb_error;

    if (s_fa.loaded && s_fa.FAudioCOMConstructEXT && s_fa.FAudio_Initialize &&
        s_fa.FAudio_CreateMasteringVoice && s_fa.FAudio_CreateSourceVoice &&
        s_fa.FAudio_StartEngine && s_fa.FAudioSourceVoice_Start) {
        FAudioWaveFormatEx wfx;
        memset(&wfx, 0, sizeof(wfx));
        wfx.wFormatTag      = 1u; /* WAVE_FORMAT_PCM */
        wfx.nChannels       = d->channels;
        wfx.nSamplesPerSec  = d->sample_rate;
        wfx.wBitsPerSample  = d->bits_per_sample;
        wfx.nBlockAlign     = (uint16_t)block_align;
        wfx.nAvgBytesPerSec = d->sample_rate * block_align;

        /* Output MasteringVoice at native Android 48 kHz so FAudio resamples cleanly without AudioTrack jitter */
        uint32_t master_rate = (d->sample_rate < 48000u) ? 48000u : d->sample_rate;
        uint32_t hr = s_fa.FAudioCOMConstructEXT(&d->engine, 6u);
        if (hr == 0u && d->engine) hr = s_fa.FAudio_Initialize(d->engine, 0u, FAUDIO_DEFAULT_PROCESSOR);
        if (hr == 0u && d->engine) hr = s_fa.FAudio_CreateMasteringVoice(d->engine, &d->master, d->channels, master_rate, 0u, 0u, NULL);
        if (hr == 0u && d->engine) hr = s_fa.FAudio_CreateSourceVoice(d->engine, &d->source, &wfx, 0u, 2.0f, &d->cb, NULL, NULL);
        if (hr == 0u && d->engine) hr = s_fa.FAudio_StartEngine(d->engine);
        if (hr != 0u) {
            fprintf(stderr, "[SKYRECOM:WAVEOUT] FAudio init failed hr=0x%08X (rate=%u ch=%u bits=%u)\n",
                    hr, d->sample_rate, d->channels, d->bits_per_sample);
            if (d->source && s_fa.FAudioVoice_DestroyVoice) s_fa.FAudioVoice_DestroyVoice((FAudioVoice*)d->source);
            if (d->master && s_fa.FAudioVoice_DestroyVoice) s_fa.FAudioVoice_DestroyVoice((FAudioVoice*)d->master);
            if (d->engine && s_fa.FAudio_Release) s_fa.FAudio_Release(d->engine);
            memset(d, 0, sizeof(*d));
            wo_unlock();
            return MMSYSERR_ERROR;
        }
        fprintf(stderr, "[SKYRECOM:WAVEOUT] Opened dedicated FAudio voice hwo=0x%08X (%u Hz -> %u Hz master, %u ch, %u-bit PCM, prebuf=%u B)\n",
                WAVEOUT_HANDLE_BASE + (uint32_t)free_idx, d->sample_rate, master_rate, d->channels, d->bits_per_sample, d->prebuf_target);
    }

    *out_h = WAVEOUT_HANDLE_BASE + (uint32_t)free_idx;
    wo_unlock();
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_prepare_header(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh) {
    if (!wo_get_dev(hwo)) return MMSYSERR_INVALHANDLE;
    if (!pwh_va || cbwh < sizeof(winmm_wavehdr32_t)) return MMSYSERR_INVALPARAM;
    winmm_wavehdr32_t* wh = (winmm_wavehdr32_t*)guest_to_host_checked(pwh_va, sizeof(winmm_wavehdr32_t), 1);
    if (!wh) return MMSYSERR_INVALPARAM;
    uint32_t fl = __atomic_load_n(&wh->dwFlags, __ATOMIC_RELAXED);
    fl = (fl | WHDR_PREPARED) & ~(WHDR_DONE | WHDR_INQUEUE);
    __atomic_store_n(&wh->dwFlags, fl, __ATOMIC_RELEASE);
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_write(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh) {
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) return MMSYSERR_INVALHANDLE;
    if (!pwh_va || cbwh < sizeof(winmm_wavehdr32_t)) return MMSYSERR_INVALPARAM;
    winmm_wavehdr32_t* wh = (winmm_wavehdr32_t*)guest_to_host_checked(pwh_va, sizeof(winmm_wavehdr32_t), 1);
    if (!wh) return MMSYSERR_INVALPARAM;

    uint32_t len = wh->dwBufferLength;
    const void* src = (len > 0u && wh->lpData_va) ? guest_to_host_checked(wh->lpData_va, len, 0) : NULL;
    if (!d->source || !s_fa.FAudioSourceVoice_SubmitSourceBuffer || !src || len == 0u) {
        /* Host unit test (no libFAudio.so) or zero-length buffer: mark DONE cleanly */
        uint32_t fl = __atomic_load_n(&wh->dwFlags, __ATOMIC_RELAXED);
        fl = (fl & ~WHDR_INQUEUE) | WHDR_DONE;
        __atomic_store_n(&wh->dwFlags, fl, __ATOMIC_RELEASE);
        return MMSYSERR_NOERROR;
    }

    waveout_buf_slot_t* slot = NULL;
    for (uint32_t i = 0; i < WAVEOUT_MAX_QUEUED; ++i) {
        int expected = 0;
        if (__atomic_compare_exchange_n(&d->bufs[i].in_use, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            slot = &d->bufs[i];
            break;
        }
    }
    if (!slot) {
        return MMSYSERR_NOMEM;
    }
    if (len > slot->pcm_cap) {
        uint8_t* grown = (uint8_t*)realloc(slot->pcm_buf, len);
        if (!grown) {
            __atomic_store_n(&slot->in_use, 0, __ATOMIC_RELEASE);
            return MMSYSERR_NOMEM;
        }
        slot->pcm_buf = grown;
        slot->pcm_cap = len;
    }
    memcpy(slot->pcm_buf, src, len);
    __atomic_store_n(&slot->pwh_va, pwh_va, __ATOMIC_RELEASE);

    uint32_t fl = __atomic_load_n(&wh->dwFlags, __ATOMIC_RELAXED);
    fl = (fl & ~WHDR_DONE) | WHDR_INQUEUE;
    __atomic_store_n(&wh->dwFlags, fl, __ATOMIC_RELEASE);

    FAudioBuffer fbuf;
    memset(&fbuf, 0, sizeof(fbuf));
    fbuf.AudioBytes = len;
    fbuf.pAudioData = slot->pcm_buf;
    fbuf.pContext   = (void*)slot;
    uint32_t hr = s_fa.FAudioSourceVoice_SubmitSourceBuffer(d->source, &fbuf, NULL);
    if (hr != 0u) {
        wo_cb_buf_end(&d->cb, slot);
        return MMSYSERR_ERROR;
    }
    if (!d->started) {
        d->prebuf_bytes += len;
        d->prebuf_chunks++;
        if (d->prebuf_bytes >= d->prebuf_target || d->prebuf_chunks >= 3u) {
            d->started = 1;
            if (s_fa.FAudioSourceVoice_Start) {
                s_fa.FAudioSourceVoice_Start(d->source, 0u, FAUDIO_COMMIT_NOW);
            }
        }
    }
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_unprepare_header(uint32_t hwo, uint32_t pwh_va, uint32_t cbwh) {
    if (!wo_get_dev(hwo)) return MMSYSERR_INVALHANDLE;
    if (!pwh_va || cbwh < sizeof(winmm_wavehdr32_t)) return MMSYSERR_INVALPARAM;
    winmm_wavehdr32_t* wh = (winmm_wavehdr32_t*)guest_to_host_checked(pwh_va, sizeof(winmm_wavehdr32_t), 1);
    if (!wh) return MMSYSERR_INVALPARAM;
    uint32_t fl = __atomic_load_n(&wh->dwFlags, __ATOMIC_RELAXED);
    fl &= ~(WHDR_PREPARED | WHDR_INQUEUE);
    __atomic_store_n(&wh->dwFlags, fl, __ATOMIC_RELEASE);
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_pause(uint32_t hwo) {
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) return MMSYSERR_INVALHANDLE;
    if (d->source && s_fa.FAudioSourceVoice_Stop) {
        s_fa.FAudioSourceVoice_Stop(d->source, 0u, FAUDIO_COMMIT_NOW);
    }
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_restart(uint32_t hwo) {
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) return MMSYSERR_INVALHANDLE;
    d->started = 1;
    if (d->source && s_fa.FAudioSourceVoice_Start) {
        s_fa.FAudioSourceVoice_Start(d->source, 0u, FAUDIO_COMMIT_NOW);
    }
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_reset(uint32_t hwo) {
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) return MMSYSERR_INVALHANDLE;
    if (d->source && s_fa.FAudioSourceVoice_Stop) {
        s_fa.FAudioSourceVoice_Stop(d->source, 0u, FAUDIO_COMMIT_NOW);
    }
    if (d->source && s_fa.FAudioSourceVoice_FlushSourceBuffers) {
        s_fa.FAudioSourceVoice_FlushSourceBuffers(d->source);
    }
    /* Ensure any pending buffers are marked WHDR_DONE */
    for (uint32_t i = 0; i < WAVEOUT_MAX_QUEUED; ++i) {
        if (__atomic_load_n(&d->bufs[i].in_use, __ATOMIC_ACQUIRE)) {
            wo_cb_buf_end(&d->cb, &d->bufs[i]);
        }
    }
    d->started = 0;
    d->prebuf_bytes = 0u;
    d->prebuf_chunks = 0u;
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_set_volume(uint32_t hwo, uint32_t volume) {
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) return MMSYSERR_INVALHANDLE;
    if (d->source && s_fa.FAudioVoice_SetVolume) {
        uint32_t lo = volume & 0xFFFFu;
        uint32_t hi = (volume >> 16) & 0xFFFFu;
        float gain = (float)(lo > hi ? lo : hi) / 65535.0f;
        s_fa.FAudioVoice_SetVolume((FAudioVoice*)d->source, gain, FAUDIO_COMMIT_NOW);
    }
    return MMSYSERR_NOERROR;
}

uint32_t skyrecom_waveout_close(uint32_t hwo) {
    wo_lock();
    waveout_dev_t* d = wo_get_dev(hwo);
    if (!d) {
        wo_unlock();
        return MMSYSERR_INVALHANDLE;
    }
    d->closing = 1;
    if (d->source && s_fa.FAudioSourceVoice_Stop) {
        s_fa.FAudioSourceVoice_Stop(d->source, 0u, FAUDIO_COMMIT_NOW);
    }
    if (d->source && s_fa.FAudioSourceVoice_FlushSourceBuffers) {
        s_fa.FAudioSourceVoice_FlushSourceBuffers(d->source);
    }
    if (d->source && s_fa.FAudioVoice_DestroyVoice) {
        s_fa.FAudioVoice_DestroyVoice((FAudioVoice*)d->source);
    }
    if (d->master && s_fa.FAudioVoice_DestroyVoice) {
        s_fa.FAudioVoice_DestroyVoice((FAudioVoice*)d->master);
    }
    if (d->engine && s_fa.FAudio_Release) {
        s_fa.FAudio_Release(d->engine);
    }
    for (uint32_t i = 0; i < WAVEOUT_MAX_QUEUED; ++i) {
        if (__atomic_load_n(&d->bufs[i].in_use, __ATOMIC_ACQUIRE)) {
            wo_cb_buf_end(&d->cb, &d->bufs[i]);
        }
        if (d->bufs[i].pcm_buf) {
            free(d->bufs[i].pcm_buf);
            d->bufs[i].pcm_buf = NULL;
            d->bufs[i].pcm_cap = 0u;
        }
    }
    memset(d, 0, sizeof(*d));
    wo_unlock();
    return MMSYSERR_NOERROR;
}

void skyrecom_waveout_shutdown_all(void) {
    for (uint32_t i = 0; i < WAVEOUT_MAX_DEVS; ++i) {
        if (s_wo_devs[i].in_use) {
            skyrecom_waveout_close(WAVEOUT_HANDLE_BASE + i);
        }
    }
}
