#ifndef SKYRECOM_WIN32_PE_BRIDGES_H
#define SKYRECOM_WIN32_PE_BRIDGES_H

/*
 * SKYRECOM LE — Canonical Win32 & CRT Bridge Registry for PE32 DLLs
 *
 * Assigns a single canonical synthetic VA (0x7E020000..0x7E030000) to every
 * supported Win32 (__stdcall) and MSVC/UCRT (__cdecl) bridge, shared across
 * all loaded PE32 DLL IATs and GetProcAddress().
 *
 * Any unbridged import receives a diagnostic VA (0x7E030000..0x7E034000) that
 * logs the exact missing "dll!func" if ever actually invoked at runtime.
 */

#include "skyrecom/types.h"
#include "skyrecom/dispatcher.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize / reset canonical Win32+CRT thunk tables */
int  skyrecom_win32_pe_bridges_init(void);
void skyrecom_win32_pe_bridges_cleanup(void);

/* Returns 1 if dll_name is an emulated Windows system or MSVC/UCRT runtime DLL */
int  skyrecom_win32_is_emulated_dll(const char* dll_name);

/* Lookup emulated pseudo-HMODULE (0x76000000..0x76FF0000) for a system/CRT DLL, or 0 */
uint32_t skyrecom_win32_lookup_emulated_hmod(const char* dll_name);
int      skyrecom_win32_is_emulated_hmod(uint32_t hmod);
const char* skyrecom_win32_emulated_hmod_name(uint32_t hmod);

/* Resolve (dll_name, proc_name_or_null, ordinal) -> canonical thunk VA in 0x7E020000..0x7E030000,
 * or 0 if not bridged (use alloc_unbridged=1 to allocate a diagnostic thunk in 0x7E030000..0x7E034000). */
uint32_t skyrecom_win32_resolve_import_va(const char* dll_name, const char* proc_name,
                                          uint16_t ordinal, int alloc_unbridged);

/* Helper exposed by win32_imports.c so win32_pe_bridges.c reuses all existing ~220 bridges */
recomp_func_t skyrecom_win32_find_core_bridge(const char* name);

/* Retrieve human-readable "dll!func" label for a diagnostic unbridged thunk VA */
const char* skyrecom_win32_get_unbridged_label(uint32_t thunk_va);

/* Close a bridge-owned Win32 handle (e.g. file mapping 0x62000000, toolhelp 0x63000000); returns 1 if handled */
int skyrecom_win32_pe_close_handle(uint32_t raw_handle);

/* Wrap SKSEPlugin_Query / SKSEPlugin_Load with startup-only fault isolation (zero gameplay overhead) */
uint32_t skyrecom_win32_wrap_skse_plugin_entry(uint32_t hmod, const char* proc_name, uint32_t target_va);

/* Statistics for audits/tests */
uint32_t skyrecom_win32_get_canonical_thunk_count(void);
uint32_t skyrecom_win32_get_unbridged_thunk_count(void);

/* Android/host clipboard integration hook (optional; falls back to in-memory buffer) */
typedef int (*skyrecom_clipboard_get_cb_t)(char* out_utf8, size_t max_len);
typedef int (*skyrecom_clipboard_set_cb_t)(const char* utf8_text);
void skyrecom_win32_set_clipboard_callbacks(skyrecom_clipboard_get_cb_t getter,
                                            skyrecom_clipboard_set_cb_t setter);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_WIN32_PE_BRIDGES_H */
