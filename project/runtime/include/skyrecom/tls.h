#ifndef SKYRECOM_TLS_H
#define SKYRECOM_TLS_H

#include "types.h"
#include "memory.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIN32_TLS_MINIMUM_AVAILABLE 64
#define WIN32_TLS_EXPANSION_SLOTS   1024
#define WIN32_TLS_TOTAL_SLOTS       (WIN32_TLS_MINIMUM_AVAILABLE + WIN32_TLS_EXPANSION_SLOTS)
#ifndef TLS_OUT_OF_INDEXES
#define TLS_OUT_OF_INDEXES          ((DWORD)(uint32_t)-1)
#endif

/* Win32 x86 Thread Information Block (TIB / TEB) structure */
#pragma pack(push, 1)
typedef struct _WIN32_TEB32 {
    uint32_t ExceptionList;                 /* 0x00 */
    uint32_t StackBase;                     /* 0x04 */
    uint32_t StackLimit;                    /* 0x08 */
    uint32_t SubSystemTib;                  /* 0x0C */
    uint32_t FiberData;                     /* 0x10 */
    uint32_t ArbitraryUserPointer;          /* 0x14 */
    uint32_t Self;                          /* 0x18 (Linear VA of this TEB) */
    uint32_t EnvironmentPointer;            /* 0x1C */
    uint32_t ProcessId;                     /* 0x20 */
    uint32_t ThreadId;                      /* 0x24 */
    uint32_t ActiveRpcHandle;               /* 0x28 */
    uint32_t ThreadLocalStoragePointer;     /* 0x2C (VA of static PE TLS pointer array) */
    uint32_t ProcessEnvironmentBlock;       /* 0x30 */
    uint32_t LastErrorValue;                /* 0x34 */
    uint32_t CountOfOwnedCriticalSections;  /* 0x38 */
    uint32_t CsrClientThread;               /* 0x3C */
    uint32_t Win32ThreadInfo;               /* 0x40 */
    uint8_t  Reserved1[0xDCC];              /* 0x44 to 0xE10 */
    uint32_t TlsSlots[WIN32_TLS_MINIMUM_AVAILABLE]; /* 0xE10 to 0xF10 (Slots 0..63) */
    uint8_t  Reserved2[132];                /* 0xF10 to 0xF94 */
    uint32_t TlsExpansionSlots;             /* 0xF94 (VA of expansion slots array) */
    uint8_t  StaticUnicodeBuffer[520];      /* 0xF98 */
} WIN32_TEB32;
#pragma pack(pop)

/* TLS Subsystem Initialization */
int  skyrecom_tls_system_init(void);
void skyrecom_tls_system_cleanup(void);

/* Configure static PE TLS template (defaults to TESV.exe 0x01BC2000..0x01BC4600, index VA 0x01BBEB54) */
void skyrecom_tls_configure_pe_template(skyrecom_gva_t template_va, uint32_t raw_size,
                                        uint32_t zero_fill_size, skyrecom_gva_t index_va);

/* Register an additional dynamically loaded PE DLL's static .tls template (slots 1..63).
 * Writes assigned TLS index to *index_va and populates all currently live TEBs.
 * Returns assigned TLS index (>= 1), or -1 on failure. */
#define SKYRECOM_MAX_PE_TLS_MODULES 64u
int  skyrecom_tls_register_module_template(skyrecom_gva_t template_va, uint32_t raw_size,
                                           uint32_t zero_fill_size, skyrecom_gva_t index_va);

/* Per-Thread Monotonic 32-bit Guest Thread ID (never truncates pthread_t) */
uint32_t skyrecom_alloc_guest_tid(void);
uint32_t skyrecom_get_current_tid(void);

/* Per-Thread TEB + Static PE TLS Creation and Lifetime */
WIN32_TEB32* skyrecom_create_thread_teb(uint32_t thread_id, uint32_t stack_base, uint32_t stack_limit);
void         skyrecom_destroy_thread_teb(WIN32_TEB32* teb);
WIN32_TEB32* skyrecom_get_current_teb(void);
uint32_t     skyrecom_get_current_teb_guest_va(void);
void         skyrecom_set_current_teb(WIN32_TEB32* teb);

/* Win32 Dynamic TLS API Emulation (explicit 32-bit guest value + LPVOID convenience wrapper) */
DWORD    skyrecom_tls_alloc(void);
BOOL     skyrecom_tls_free(DWORD dwTlsIndex);
uint32_t skyrecom_tls_get_value32(DWORD dwTlsIndex);
BOOL     skyrecom_tls_set_value32(DWORD dwTlsIndex, uint32_t dwTlsValue);
LPVOID   skyrecom_tls_get_value(DWORD dwTlsIndex);
BOOL     skyrecom_tls_set_value(DWORD dwTlsIndex, LPVOID lpTlsValue);

/* Win32 Error Code Handling (per-thread TEB->LastErrorValue) */
DWORD skyrecom_get_last_error(void);
void  skyrecom_set_last_error(DWORD dwErrCode);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_TLS_H */
