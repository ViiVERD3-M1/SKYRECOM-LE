#ifndef SKYRECOM_TYPES_H
#define SKYRECOM_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else

#ifdef __cplusplus
extern "C" {
#endif

/* Common Win32 32-bit types */
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef float    FLOAT;
typedef int32_t  INT;
typedef uint32_t UINT;
typedef void*    LPVOID;
typedef const void* LPCVOID;
typedef char*    LPSTR;
typedef const char* LPCSTR;
typedef uint16_t WCHAR;
typedef WCHAR*   LPWSTR;
typedef const WCHAR* LPCWSTR;
typedef uint32_t ULONG_PTR;
typedef int32_t  LONG_PTR;
typedef int32_t  LONG;
typedef uint32_t ULONG;
typedef void*    HANDLE;

#ifndef TRUE
#define TRUE  1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef INVALID_HANDLE_VALUE
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#endif

/* Memory constants */
#define PAGE_NOACCESS          0x01
#define PAGE_READONLY          0x02
#define PAGE_READWRITE         0x04
#define PAGE_WRITECOPY         0x08
#define PAGE_EXECUTE           0x10
#define PAGE_EXECUTE_READ      0x20
#define PAGE_EXECUTE_READWRITE 0x40
#define PAGE_GUARD             0x100

#define MEM_COMMIT             0x1000
#define MEM_RESERVE            0x2000
#define MEM_DECOMMIT           0x4000
#define MEM_RELEASE            0x8000
#define MEM_RESET              0x80000

#ifdef __cplusplus
}
#endif

#endif /* !_WIN32 */

#endif /* SKYRECOM_TYPES_H */
