#ifndef SKYRECOM_D3D9_GUEST_ABI_H
#define SKYRECOM_D3D9_GUEST_ABI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Canonical 32-bit Win32 x86 Guest D3D9 Struct Layouts (TESV.exe ABI)
 * Kept strictly distinct from 64-bit ARM64/host LP64 MALVYR 9 structs.
 * ============================================================================ */

#define SKYRECOM_D3D9_GUEST_MAGIC 0x44334439u /* 'D3D9' */

/* Synthetic guest __stdcall COM thunk slots in dispatcher O(1) range [0x7E000000 .. 0x7E002000) */
#define SKYRECOM_PROC_DIRECT3DCREATE9   0x7E000000u
#define SKYRECOM_PROC_D3DPERF_SETOPTIONS 0x7E000004u
#define SKYRECOM_D3D9_VTBL_THUNK_BASE   0x7E000100u

typedef enum {
    SKYRECOM_D3D9_IFACE_DIRECT3D9 = 0,
    SKYRECOM_D3D9_IFACE_DEVICE9,
    SKYRECOM_D3D9_IFACE_SWAPCHAIN9,
    SKYRECOM_D3D9_IFACE_SURFACE9,
    SKYRECOM_D3D9_IFACE_TEXTURE9,
    SKYRECOM_D3D9_IFACE_CUBETEXTURE9,
    SKYRECOM_D3D9_IFACE_VOLUMETEXTURE9,
    SKYRECOM_D3D9_IFACE_VOLUME9,
    SKYRECOM_D3D9_IFACE_VERTEXBUFFER9,
    SKYRECOM_D3D9_IFACE_INDEXBUFFER9,
    SKYRECOM_D3D9_IFACE_VERTEXDECLARATION9,
    SKYRECOM_D3D9_IFACE_VERTEXSHADER9,
    SKYRECOM_D3D9_IFACE_PIXELSHADER9,
    SKYRECOM_D3D9_IFACE_STATEBLOCK9,
    SKYRECOM_D3D9_IFACE_QUERY9,
    SKYRECOM_D3D9_IFACE_D3DXBUFFER,
    SKYRECOM_D3D9_IFACE_D3DXEFFECT,
    SKYRECOM_D3D9_IFACE_COUNT
} skyrecom_d3d9_iface_t;

/* 32-bit guest COM object layout visible to recompiled TESV.exe code */
typedef struct {
    uint32_t vtbl_va;
    uint32_t handle_id;
    uint32_t magic;
    uint32_t iface_kind;
} SKYRECOM_D3D9_GUEST_OBJ32;

_Static_assert(sizeof(SKYRECOM_D3D9_GUEST_OBJ32) == 16u, "Guest COM object header must be 16 bytes");

/* 32-bit x86 D3DPRESENT_PARAMETERS (56 bytes; hDeviceWindow at +28, Windowed at +32) */
typedef struct {
    uint32_t BackBufferWidth;
    uint32_t BackBufferHeight;
    uint32_t BackBufferFormat;
    uint32_t BackBufferCount;
    uint32_t MultiSampleType;
    uint32_t MultiSampleQuality;
    uint32_t SwapEffect;
    uint32_t hDeviceWindow;
    int32_t  Windowed;
    int32_t  EnableAutoDepthStencil;
    uint32_t AutoDepthStencilFormat;
    uint32_t Flags;
    uint32_t FullScreen_RefreshRateInHz;
    uint32_t PresentationInterval;
} SKYRECOM_D3D9_PRESENT_PARAMETERS32;

_Static_assert(sizeof(SKYRECOM_D3D9_PRESENT_PARAMETERS32) == 56u, "x86 D3DPRESENT_PARAMETERS must be 56 bytes");
_Static_assert(offsetof(SKYRECOM_D3D9_PRESENT_PARAMETERS32, hDeviceWindow) == 28u, "x86 hDeviceWindow offset must be 28");
_Static_assert(offsetof(SKYRECOM_D3D9_PRESENT_PARAMETERS32, Windowed) == 32u, "x86 Windowed offset must be 32");

/* 32-bit x86 D3DDISPLAYMODE (16 bytes) */
typedef struct {
    uint32_t Width;
    uint32_t Height;
    uint32_t RefreshRate;
    uint32_t Format;
} SKYRECOM_D3D9_DISPLAYMODE32;

_Static_assert(sizeof(SKYRECOM_D3D9_DISPLAYMODE32) == 16u, "x86 D3DDISPLAYMODE must be 16 bytes");

/* 32-bit x86 D3DADAPTER_IDENTIFIER9 (1100 bytes under Win32 pack(4)/x86 or 1104 padded tail) */
#pragma pack(push, 4)
typedef struct {
    char     Driver[512];
    char     Description[512];
    char     DeviceName[32];
    uint32_t DriverVersionLowPart;
    int32_t  DriverVersionHighPart;
    uint32_t VendorId;
    uint32_t DeviceId;
    uint32_t SubSysId;
    uint32_t Revision;
    uint8_t  DeviceIdentifier[16];
    uint32_t WHQLLevel;
} SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32;
#pragma pack(pop)

_Static_assert(sizeof(SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32) == 1100u, "x86 D3DADAPTER_IDENTIFIER9 must be 1100 bytes");
_Static_assert(offsetof(SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32, VendorId) == 1064u, "x86 VendorId offset must be 1064");
_Static_assert(offsetof(SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32, WHQLLevel) == 1096u, "x86 WHQLLevel offset must be 1096");

/* 32-bit x86 D3DLOCKED_RECT (8 bytes: Pitch + 32-bit pBits) */
typedef struct {
    int32_t  Pitch;
    uint32_t pBits;
} SKYRECOM_D3D9_LOCKED_RECT32;

_Static_assert(sizeof(SKYRECOM_D3D9_LOCKED_RECT32) == 8u, "x86 D3DLOCKED_RECT must be 8 bytes");
_Static_assert(offsetof(SKYRECOM_D3D9_LOCKED_RECT32, pBits) == 4u, "x86 D3DLOCKED_RECT pBits offset must be 4");

/* 32-bit x86 D3DLOCKED_BOX (12 bytes: RowPitch + SlicePitch + 32-bit pBits) */
typedef struct {
    int32_t  RowPitch;
    int32_t  SlicePitch;
    uint32_t pBits;
} SKYRECOM_D3D9_LOCKED_BOX32;

_Static_assert(sizeof(SKYRECOM_D3D9_LOCKED_BOX32) == 12u, "x86 D3DLOCKED_BOX must be 12 bytes");
_Static_assert(offsetof(SKYRECOM_D3D9_LOCKED_BOX32, pBits) == 8u, "x86 D3DLOCKED_BOX pBits offset must be 8");

/* 32-bit x86 D3DDEVICE_CREATION_PARAMETERS (16 bytes) */
typedef struct {
    uint32_t AdapterOrdinal;
    uint32_t DeviceType;
    uint32_t hFocusWindow;
    uint32_t BehaviorFlags;
} SKYRECOM_D3D9_CREATION_PARAMS32;

_Static_assert(sizeof(SKYRECOM_D3D9_CREATION_PARAMS32) == 16u, "x86 D3DDEVICE_CREATION_PARAMETERS must be 16 bytes");

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_D3D9_GUEST_ABI_H */
