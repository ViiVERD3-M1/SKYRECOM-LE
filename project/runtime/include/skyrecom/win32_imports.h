#ifndef SKYRECOM_WIN32_IMPORTS_H
#define SKYRECOM_WIN32_IMPORTS_H

#include "types.h"
#include "dispatcher.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Canonical emulated module handles (never returned for nonexistent modules) */
#define SKYRECOM_HMOD_TESV      0x00400000u
#define SKYRECOM_HMOD_KERNEL32  0x76000000u
#define SKYRECOM_HMOD_USER32    0x76100000u
#define SKYRECOM_HMOD_WINMM     0x76200000u
#define SKYRECOM_HMOD_ADVAPI32  0x76300000u
#define SKYRECOM_HMOD_NTDLL     0x76400000u
#define SKYRECOM_HMOD_D3D9      0x76500000u
#define SKYRECOM_HMOD_D3DX9_42  0x76600000u

/* Synthetic internal service trampolines inside IAT range for GetProcAddress */
#define SKYRECOM_PROC_ENCODE_POINTER 0x0106B4C0u
#define SKYRECOM_PROC_DECODE_POINTER 0x0106B4C4u

typedef struct {
    uint32_t registered_bridges;
    uint32_t iat_slots_bound;
} skyrecom_win32_registry_stats_t;

/* Initialize and register all implemented Win32 IAT bridges into the dispatcher */
int  skyrecom_win32_imports_init(void);
void skyrecom_win32_get_registry_stats(skyrecom_win32_registry_stats_t* out_stats);

/* Configure runtime executable path / working directory (replaces hardcoded host paths) */
void skyrecom_win32_set_paths(const char* exe_path, const char* current_dir, const char* cmd_line);

/* Optional termination / fatal dialog hook (for unit tests; production fails fast) */
typedef void (*skyrecom_process_exit_hook_t)(uint32_t exit_code, const char* api_name);
void skyrecom_win32_set_exit_hook(skyrecom_process_exit_hook_t hook);
void skyrecom_win32_request_clean_exit(uint32_t exit_code, const char* api_name);

/* Explicit test-fixture deterministic clock override (disabled by default in production) */
void skyrecom_win32_set_test_clock(int enabled, uint64_t qpc_val, uint64_t filetime_val);

/* Optional CLOCK_MONOTONIC clock mode (disabled by default; fixes slow-motion on custom ROMs with bad cntfrq_el0) */
void skyrecom_win32_set_use_monotonic_clock(int enabled);
int  skyrecom_win32_get_use_monotonic_clock(void);

/* EncodePointer / DecodePointer helpers */
uint32_t skyrecom_encode_pointer(uint32_t ptr);
uint32_t skyrecom_decode_pointer(uint32_t ptr);

/* Bind all 266 PE IAT slots so MEM32(iat_slot) returns iat_slot */
void skyrecom_bind_iat(void);

/* Dynamically parse & bind a guest DLL's PE Import Directory (e.g. binkw32.dll at 0x10000000) */
int  skyrecom_bind_dll_iat(uint32_t module_base_va);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_WIN32_IMPORTS_H */
