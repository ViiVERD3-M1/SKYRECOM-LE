#ifndef SKYRECOM_D3D9_SHIM_WINDOWS_H
#define SKYRECOM_D3D9_SHIM_WINDOWS_H

#if defined(_WIN32)
#include_next <windows.h>
#ifndef WINBOOL
typedef int WINBOOL;
#endif
#ifndef __MSABI_LONG
#define __MSABI_LONG(x) x##L
#endif
#else

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef WINAPI
#define WINAPI
#endif
#ifndef STDAPICALLTYPE
#define STDAPICALLTYPE
#endif
#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef CONST
#define CONST const
#endif
#ifndef __MSABI_LONG
#define __MSABI_LONG(x) ((int32_t)(x))
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif

#ifndef SKYRECOM_TYPES_H
typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint32_t UINT;
typedef int32_t  INT;
typedef int32_t  LONG;
typedef uint32_t ULONG;
typedef uint32_t DWORD;
typedef float    FLOAT;
typedef void*    LPVOID;
typedef const void* LPCVOID;
typedef char*    LPSTR;
typedef const char* LPCSTR;
typedef uint16_t WCHAR;
typedef WCHAR*   LPWSTR;
typedef const WCHAR* LPCWSTR;
typedef void*    HANDLE;
#endif
typedef int32_t  WINBOOL;
typedef uint16_t USHORT;
typedef int16_t  SHORT;
typedef double   DOUBLE;
typedef void     VOID;
typedef void*    PVOID;
typedef char     CHAR;
typedef int32_t  HRESULT;
typedef void*    HWND;
typedef void*    HMODULE;
typedef void*    HMONITOR;
typedef void*    HDC;
typedef uint64_t UINT64;
typedef uint64_t ULONGLONG;
typedef uint32_t UINT32;
typedef int32_t  INT32;
typedef uint16_t UINT16;
typedef int64_t  LONGLONG;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;
typedef GUID IID;
typedef GUID CLSID;
#ifdef __cplusplus
typedef const IID& REFIID;
typedef const GUID& REFGUID;
#else
typedef const IID* REFIID;
typedef const GUID* REFGUID;
#endif

typedef union _LARGE_INTEGER {
    struct {
        uint32_t LowPart;
        int32_t  HighPart;
    };
    int64_t QuadPart;
} LARGE_INTEGER;

typedef struct _LUID {
    uint32_t LowPart;
    int32_t  HighPart;
} LUID;

typedef struct tagRECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
} RECT, *PRECT, *LPRECT;

typedef struct tagPOINT {
    LONG x;
    LONG y;
} POINT, *PPOINT, *LPPOINT;

typedef struct tagPALETTEENTRY {
    BYTE peRed;
    BYTE peGreen;
    BYTE peBlue;
    BYTE peFlags;
} PALETTEENTRY, *PPALETTEENTRY, *LPPALETTEENTRY;

typedef struct _RGNDATAHEADER {
    DWORD dwSize;
    DWORD iType;
    DWORD nCount;
    DWORD nRgnSize;
    RECT  rcBound;
} RGNDATAHEADER, *PRGNDATAHEADER;

typedef struct _RGNDATA {
    RGNDATAHEADER rdh;
    char          Buffer[1];
} RGNDATA, *PRGNDATA, *LPRGNDATA;

#ifndef MAKE_HRESULT
#define MAKE_HRESULT(sev, fac, code) \
    ((HRESULT)(((uint32_t)(sev) << 31) | ((uint32_t)(fac) << 16) | ((uint32_t)(code))))
#endif
#ifndef S_OK
#define S_OK ((HRESULT)0)
#endif
#ifndef S_FALSE
#define S_FALSE ((HRESULT)1)
#endif
#ifndef E_FAIL
#define E_FAIL ((HRESULT)0x80004005u)
#endif
#ifndef E_NOINTERFACE
#define E_NOINTERFACE ((HRESULT)0x80004002u)
#endif
#ifndef E_INVALIDARG
#define E_INVALIDARG ((HRESULT)0x80070057u)
#endif
#ifndef E_OUTOFMEMORY
#define E_OUTOFMEMORY ((HRESULT)0x8007000Eu)
#endif
#ifndef SUCCEEDED
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#endif
#ifndef FAILED
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#endif
#ifndef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    static const GUID name = { (uint32_t)(l), (uint16_t)(w1), (uint16_t)(w2), { (b1),(b2),(b3),(b4),(b5),(b6),(b7),(b8) } }
#endif

#ifdef __cplusplus
}
#endif

#endif /* !_WIN32 */
#endif /* SKYRECOM_D3D9_SHIM_WINDOWS_H */
