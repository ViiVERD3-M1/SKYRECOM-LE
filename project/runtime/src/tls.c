#include "skyrecom/tls.h"
#include "skyrecom/memory.h"
#include "skyrecom/pe_layout.h"
#include "skyrecom/cpu_context.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#define BITMAP_WORDS (WIN32_TLS_TOTAL_SLOTS / 32)
static uint32_t s_tls_bitmap[BITMAP_WORDS] = {0};

/* Static PE TLS module templates (slot 0 = TESV.exe; slots 1..63 = dynamically loaded PE32 DLLs) */
typedef struct {
    skyrecom_gva_t template_va;
    uint32_t       raw_size;
    uint32_t       zero_fill;
    skyrecom_gva_t index_va;
    int            active;
} skyrecom_pe_tls_mod_t;

static skyrecom_pe_tls_mod_t s_pe_tls_modules[SKYRECOM_MAX_PE_TLS_MODULES];
static uint32_t              s_pe_tls_module_count = 1u;

static void tls_ensure_slot0_locked(void) {
    if (!s_pe_tls_modules[0].active) {
        s_pe_tls_modules[0].template_va = SKYRECOM_TLS_START_VA;
        s_pe_tls_modules[0].raw_size    = (SKYRECOM_TLS_END_VA - SKYRECOM_TLS_START_VA);
        s_pe_tls_modules[0].zero_fill   = 0x200u;
        s_pe_tls_modules[0].index_va    = SKYRECOM_TLS_INDEX_VA;
        s_pe_tls_modules[0].active      = 1;
    }
    if (s_pe_tls_module_count == 0u) s_pe_tls_module_count = 1u;
}

static uint32_t alloc_and_init_tls_block(const skyrecom_pe_tls_mod_t* mod) {
    uint32_t total_tls_bytes = mod->raw_size + mod->zero_fill;
    if (total_tls_bytes == 0u) total_tls_bytes = 0x1000u;
    uint32_t block_va = skyrecom_virtual_alloc(0, total_tls_bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (block_va == 0u) return 0u;
    uint8_t* dst = (uint8_t*)guest_to_host(block_va);
    memset(dst, 0, total_tls_bytes);
    if (mod->template_va >= SKYRECOM_MIN_VALID_VA && mod->raw_size > 0u) {
        int can_copy = skyrecom_memory_is_readable(mod->template_va, mod->raw_size);
#if !defined(_WIN32)
        if (!can_copy && mod->template_va == SKYRECOM_TLS_START_VA) {
            const uint8_t* pe_hdr = (const uint8_t*)guest_to_host(SKYRECOM_PE_IMAGE_BASE);
            if (pe_hdr && pe_hdr[0] == 'M' && pe_hdr[1] == 'Z') {
                can_copy = 1;
            }
        }
#endif
        if (can_copy) {
            const uint8_t* src = (const uint8_t*)guest_to_host(mod->template_va);
            if (src) memcpy(dst, src, mod->raw_size);
        }
    }
    return block_va;
}

/* Monotonic 32-bit guest thread ID generator (never truncates pthread_t) */
static uint32_t s_next_guest_tid = 1u;

/* Per-OS-thread current guest TEB pointer & TID (isolated from Android/Bionic TLS) */
static _Thread_local WIN32_TEB32* t_current_teb = NULL;
static _Thread_local uint32_t     t_current_tid = 0u;

#if defined(_WIN32)
static INIT_ONCE s_tls_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_tls_cs;
static BOOL CALLBACK init_tls_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_tls_cs);
    return TRUE;
}
static inline void tls_lock(void) {
    InitOnceExecuteOnce(&s_tls_lock_once, init_tls_cs, NULL, NULL);
    EnterCriticalSection(&s_tls_cs);
}
static inline void tls_unlock(void) { LeaveCriticalSection(&s_tls_cs); }
#else
static pthread_mutex_t s_tls_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void tls_lock(void)   { pthread_mutex_lock(&s_tls_mutex); }
static inline void tls_unlock(void) { pthread_mutex_unlock(&s_tls_mutex); }
#endif

/* Registry of all live guest TEBs so TlsAlloc/TlsFree clear slots across ALL threads
 * per Win32 semantics (prevents dangling TLS pointers across in-game save reloads!). */
#define SKYRECOM_MAX_LIVE_TEBS 256
static WIN32_TEB32* s_live_tebs[SKYRECOM_MAX_LIVE_TEBS];
static uint32_t     s_live_teb_count = 0u;

static void teb_registry_add_locked(WIN32_TEB32* teb) {
    if (!teb) return;
    for (uint32_t i = 0u; i < s_live_teb_count; ++i) {
        if (s_live_tebs[i] == teb) return;
    }
    if (s_live_teb_count < SKYRECOM_MAX_LIVE_TEBS) {
        s_live_tebs[s_live_teb_count++] = teb;
    }
}

static void teb_registry_remove_locked(WIN32_TEB32* teb) {
    if (!teb) return;
    for (uint32_t i = 0u; i < s_live_teb_count; ++i) {
        if (s_live_tebs[i] == teb) {
            s_live_tebs[i] = s_live_tebs[--s_live_teb_count];
            s_live_tebs[s_live_teb_count] = NULL;
            return;
        }
    }
}

_Static_assert((offsetof(WIN32_TEB32, TlsSlots) % 4u) == 0u,
               "WIN32_TEB32.TlsSlots must be 4-byte aligned");
_Static_assert((offsetof(WIN32_TEB32, TlsExpansionSlots) % 4u) == 0u,
               "WIN32_TEB32.TlsExpansionSlots must be 4-byte aligned");

static void teb_clear_tls_slot_all_locked(DWORD dwTlsIndex) {
    if (dwTlsIndex >= WIN32_TLS_TOTAL_SLOTS) return;
    for (uint32_t i = 0u; i < s_live_teb_count; ++i) {
        WIN32_TEB32* teb = s_live_tebs[i];
        if (!teb) continue;
        if (dwTlsIndex < WIN32_TLS_MINIMUM_AVAILABLE) {
            /* WIN32_TEB32 is page-aligned and TlsSlots is at offset 0xE10 (4-byte aligned);
             * compute aligned uint32_t* via uintptr_t so packed struct attribute does not emit
             * misaligned out-of-line __atomic_store calls. */
            uint32_t* slot = (uint32_t*)((uintptr_t)teb + offsetof(WIN32_TEB32, TlsSlots)) + dwTlsIndex;
            __atomic_store_n(slot, 0u, __ATOMIC_RELEASE);
        } else {
            uint32_t* exp_va_ptr = (uint32_t*)((uintptr_t)teb + offsetof(WIN32_TEB32, TlsExpansionSlots));
            uint32_t exp_va = __atomic_load_n(exp_va_ptr, __ATOMIC_ACQUIRE);
            if (exp_va != 0u) {
                uint32_t* exp_table = (uint32_t*)guest_to_host(exp_va);
                if (exp_table) {
                    __atomic_store_n(&exp_table[dwTlsIndex - WIN32_TLS_MINIMUM_AVAILABLE], 0u, __ATOMIC_RELEASE);
                }
            }
        }
    }
}

int skyrecom_tls_system_init(void) {
    tls_lock();
    memset(s_tls_bitmap, 0, sizeof(s_tls_bitmap));
    memset(s_live_tebs, 0, sizeof(s_live_tebs));
    memset(s_pe_tls_modules, 0, sizeof(s_pe_tls_modules));
    s_pe_tls_module_count = 1u;
    tls_ensure_slot0_locked();
    s_live_teb_count = 0u;
    s_next_guest_tid = 1u;
    tls_unlock();
    return 0;
}

void skyrecom_tls_system_cleanup(void) {
    tls_lock();
    memset(s_tls_bitmap, 0, sizeof(s_tls_bitmap));
    memset(s_live_tebs, 0, sizeof(s_live_tebs));
    memset(s_pe_tls_modules, 0, sizeof(s_pe_tls_modules));
    s_pe_tls_module_count = 1u;
    s_live_teb_count = 0u;
    t_current_teb = NULL;
    t_current_tid = 0u;
    tls_unlock();
}

void skyrecom_tls_configure_pe_template(skyrecom_gva_t template_va, uint32_t raw_size,
                                        uint32_t zero_fill_size, skyrecom_gva_t index_va) {
    tls_lock();
    s_pe_tls_modules[0].template_va = template_va;
    s_pe_tls_modules[0].raw_size    = raw_size;
    s_pe_tls_modules[0].zero_fill   = zero_fill_size;
    s_pe_tls_modules[0].index_va    = index_va;
    s_pe_tls_modules[0].active      = 1;
    if (s_pe_tls_module_count == 0u) s_pe_tls_module_count = 1u;
    tls_unlock();
}

int skyrecom_tls_register_module_template(skyrecom_gva_t template_va, uint32_t raw_size,
                                          uint32_t zero_fill_size, skyrecom_gva_t index_va) {
    tls_lock();
    tls_ensure_slot0_locked();
    if (s_pe_tls_module_count >= SKYRECOM_MAX_PE_TLS_MODULES) {
        tls_unlock();
        return -1;
    }
    uint32_t idx = s_pe_tls_module_count++;
    skyrecom_pe_tls_mod_t mod;
    mod.template_va = template_va;
    mod.raw_size    = raw_size;
    mod.zero_fill   = zero_fill_size;
    mod.index_va    = index_va;
    mod.active      = 1;
    s_pe_tls_modules[idx] = mod;

    if (index_va >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_writable(index_va, 4u)) {
        uint32_t* idx_ptr = (uint32_t*)guest_to_host(index_va);
        if (idx_ptr) *idx_ptr = idx;
    }

    /* Populate the new module's static TLS block in every currently live TEB */
    WIN32_TEB32* tebs_snap[SKYRECOM_MAX_LIVE_TEBS];
    uint32_t teb_cnt = s_live_teb_count;
    if (teb_cnt > SKYRECOM_MAX_LIVE_TEBS) teb_cnt = SKYRECOM_MAX_LIVE_TEBS;
    for (uint32_t i = 0u; i < teb_cnt; ++i) tebs_snap[i] = s_live_tebs[i];
    tls_unlock();

    for (uint32_t i = 0u; i < teb_cnt; ++i) {
        WIN32_TEB32* teb = tebs_snap[i];
        if (!teb || teb->ThreadLocalStoragePointer == 0u) continue;
        uint32_t* vec = (uint32_t*)guest_to_host(teb->ThreadLocalStoragePointer);
        if (!vec) continue;
        uint32_t blk_va = alloc_and_init_tls_block(&mod);
        if (blk_va != 0u) {
            __atomic_store_n(&vec[idx], blk_va, __ATOMIC_RELEASE);
        }
    }
    return (int)idx;
}

uint32_t skyrecom_alloc_guest_tid(void) {
    return __atomic_fetch_add(&s_next_guest_tid, 1u, __ATOMIC_SEQ_CST);
}

uint32_t skyrecom_get_current_tid(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_get_bound();
    if (__builtin_expect(ctx != NULL && ctx->guest_tid != 0u, 1)) return ctx->guest_tid;
    if (t_current_tid != 0u) return t_current_tid;
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    if (teb && teb->ThreadId != 0u) {
        t_current_tid = teb->ThreadId;
        return t_current_tid;
    }
    /* Assign a unique deterministic 32-bit guest TID lazily to any native thread */
    t_current_tid = skyrecom_alloc_guest_tid();
    return t_current_tid;
}

void skyrecom_set_current_teb(WIN32_TEB32* teb) {
    t_current_teb = teb;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_get_bound();
    if (teb) {
        t_current_tid = teb->ThreadId;
        if (ctx) {
            ctx->guest_tid = teb->ThreadId;
            ctx->fs_base   = teb->Self;
            ctx->teb_va    = teb->Self;
        } else {
            g_fs_base = teb->Self;
        }
    } else if (ctx) {
        ctx->teb_va = 0u;
    }
}

WIN32_TEB32* skyrecom_create_thread_teb(uint32_t thread_id, uint32_t stack_base, uint32_t stack_limit) {
    if (g_mem_base == 0) {
        if (skyrecom_memory_init() != 0) return NULL;
    }

    uint32_t tid = (thread_id != 0u) ? thread_id : skyrecom_alloc_guest_tid();

    /* 1. Allocate TEB inside guest memory */
    uint32_t teb_va = skyrecom_virtual_alloc(0, (uint32_t)sizeof(WIN32_TEB32),
                                             MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (teb_va == 0u) {
        fprintf(stderr, "[SKYRECOM:TLS] Failed to allocate guest TEB\n");
        return NULL;
    }

    WIN32_TEB32* teb = (WIN32_TEB32*)guest_to_host(teb_va);
    memset(teb, 0, sizeof(WIN32_TEB32));

    teb->ExceptionList = 0xFFFFFFFFu;
    teb->StackBase     = stack_base;
    teb->StackLimit    = stack_limit;
    teb->Self          = teb_va;
    teb->ProcessId     = 0x1337u;
    teb->ThreadId      = tid;
    teb->LastErrorValue = 0u;

    /* 2. Prepare Static PE TLS blocks + pointer vector (fs:[0x2C]) for TESV.exe + all loaded DLLs */
    skyrecom_pe_tls_mod_t mods_snap[SKYRECOM_MAX_PE_TLS_MODULES];
    uint32_t mod_cnt = 0u;
    tls_lock();
    tls_ensure_slot0_locked();
    mod_cnt = s_pe_tls_module_count;
    if (mod_cnt > SKYRECOM_MAX_PE_TLS_MODULES) mod_cnt = SKYRECOM_MAX_PE_TLS_MODULES;
    for (uint32_t i = 0u; i < mod_cnt; ++i) mods_snap[i] = s_pe_tls_modules[i];
    tls_unlock();

    uint32_t tls_vec_va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (tls_vec_va != 0u) {
        uint32_t* tls_vec_host = (uint32_t*)guest_to_host(tls_vec_va);
        memset(tls_vec_host, 0, 0x1000u);
        for (uint32_t i = 0u; i < mod_cnt; ++i) {
            if (!mods_snap[i].active) continue;
            uint32_t blk_va = alloc_and_init_tls_block(&mods_snap[i]);
            tls_vec_host[i] = blk_va;
            if (mods_snap[i].index_va >= SKYRECOM_MIN_VALID_VA &&
                skyrecom_memory_is_writable(mods_snap[i].index_va, 4u)) {
                uint32_t* idx_ptr = (uint32_t*)guest_to_host(mods_snap[i].index_va);
                if (idx_ptr) *idx_ptr = i;
            }
        }
        teb->ThreadLocalStoragePointer = tls_vec_va;
    }

    tls_lock();
    teb_registry_add_locked(teb);
    tls_unlock();

    t_current_teb = teb;
    t_current_tid = tid;
    {
        SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
        ctx->fs_base   = teb_va;
        ctx->teb_va    = teb_va;
        ctx->guest_tid = tid;
    }
    return teb;
}

void skyrecom_destroy_thread_teb(WIN32_TEB32* teb) {
    if (!teb) return;
    tls_lock();
    teb_registry_remove_locked(teb);
    tls_unlock();
    uint32_t teb_va = teb->Self;
    if (teb->ThreadLocalStoragePointer != 0u) {
        uint32_t vec_va = teb->ThreadLocalStoragePointer;
        uint32_t* vec = (uint32_t*)guest_to_host(vec_va);
        if (vec) {
            for (uint32_t i = 0u; i < SKYRECOM_MAX_PE_TLS_MODULES; ++i) {
                if (vec[i] != 0u) {
                    skyrecom_virtual_free(vec[i], 0, MEM_RELEASE);
                    vec[i] = 0u;
                }
            }
        }
        skyrecom_virtual_free(vec_va, 0, MEM_RELEASE);
    }
    if (teb->TlsExpansionSlots != 0u) {
        skyrecom_virtual_free(teb->TlsExpansionSlots, 0, MEM_RELEASE);
    }
    skyrecom_virtual_free(teb_va, 0, MEM_RELEASE);
    if (t_current_teb == teb) {
        t_current_teb = NULL;
    }
    {
        SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
        if (ctx->fs_base == teb_va) {
            ctx->fs_base = 0u;
            ctx->teb_va  = 0u;
        }
    }
}

WIN32_TEB32* skyrecom_get_current_teb(void) {
    /* Wave 1: Read per-thread teb_va from bound SKYRECOM_CPU_CONTEXT first (eliminates Android __emutls_get_address!) */
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_get_bound();
    if (__builtin_expect(ctx != NULL && ctx->teb_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        return (WIN32_TEB32*)((uintptr_t)g_mem_base + (uintptr_t)ctx->teb_va);
    }
    if (t_current_teb != NULL) {
        return t_current_teb;
    }
    if (ctx != NULL && ctx->fs_base >= SKYRECOM_MIN_VALID_VA) {
        return (WIN32_TEB32*)((uintptr_t)g_mem_base + (uintptr_t)ctx->fs_base);
    }
    if (g_fs_base >= SKYRECOM_MIN_VALID_VA) {
        return (WIN32_TEB32*)guest_to_host(g_fs_base);
    }
    return NULL;
}

uint32_t skyrecom_get_current_teb_guest_va(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_get_bound();
    if (__builtin_expect(ctx != NULL && ctx->teb_va >= SKYRECOM_MIN_VALID_VA, 1)) return ctx->teb_va;
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    return teb ? teb->Self : g_fs_base;
}

DWORD skyrecom_tls_alloc(void) {
    tls_lock();
    DWORD allocated_idx = TLS_OUT_OF_INDEXES;

    for (DWORD i = 0; i < WIN32_TLS_TOTAL_SLOTS; ++i) {
        DWORD word_idx = i / 32u;
        DWORD bit_idx  = i % 32u;
        if (!(s_tls_bitmap[word_idx] & (1u << bit_idx))) {
            s_tls_bitmap[word_idx] |= (1u << bit_idx);
            allocated_idx = i;
            break;
        }
    }
    if (allocated_idx != TLS_OUT_OF_INDEXES) {
        teb_clear_tls_slot_all_locked(allocated_idx);
    }
    tls_unlock();

    if (allocated_idx != TLS_OUT_OF_INDEXES) {
        skyrecom_tls_set_value32(allocated_idx, 0u);
    }
    return allocated_idx;
}

BOOL skyrecom_tls_free(DWORD dwTlsIndex) {
    if (dwTlsIndex >= WIN32_TLS_TOTAL_SLOTS) {
        skyrecom_set_last_error(87u); /* ERROR_INVALID_PARAMETER */
        return FALSE;
    }

    tls_lock();
    DWORD word_idx = dwTlsIndex / 32u;
    DWORD bit_idx  = dwTlsIndex % 32u;
    if (!(s_tls_bitmap[word_idx] & (1u << bit_idx))) {
        tls_unlock();
        skyrecom_set_last_error(87u);
        return FALSE;
    }
    s_tls_bitmap[word_idx] &= ~(1u << bit_idx);
    teb_clear_tls_slot_all_locked(dwTlsIndex);
    tls_unlock();

    skyrecom_tls_set_value32(dwTlsIndex, 0u);
    return TRUE;
}

uint32_t skyrecom_tls_get_value32(DWORD dwTlsIndex) {
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    if (__builtin_expect(!teb || dwTlsIndex >= WIN32_TLS_TOTAL_SLOTS, 0)) {
        if (teb) teb->LastErrorValue = 87u;
        return 0u;
    }

    teb->LastErrorValue = 0u;
    if (__builtin_expect(dwTlsIndex < WIN32_TLS_MINIMUM_AVAILABLE, 1)) {
        return teb->TlsSlots[dwTlsIndex];
    }

    if (teb->TlsExpansionSlots == 0u) return 0u;
    const uint32_t* exp_table = (const uint32_t*)((uintptr_t)g_mem_base + (uintptr_t)teb->TlsExpansionSlots);
    return exp_table[dwTlsIndex - WIN32_TLS_MINIMUM_AVAILABLE];
}

BOOL skyrecom_tls_set_value32(DWORD dwTlsIndex, uint32_t dwTlsValue) {
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    if (!teb || dwTlsIndex >= WIN32_TLS_TOTAL_SLOTS) {
        skyrecom_set_last_error(87u);
        return FALSE;
    }

    if (dwTlsIndex < WIN32_TLS_MINIMUM_AVAILABLE) {
        teb->TlsSlots[dwTlsIndex] = dwTlsValue;
        return TRUE;
    }

    if (teb->TlsExpansionSlots == 0u) {
        uint32_t exp_va = skyrecom_virtual_alloc(0, WIN32_TLS_EXPANSION_SLOTS * sizeof(uint32_t),
                                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (exp_va == 0u) {
            skyrecom_set_last_error(14u); /* ERROR_OUTOFMEMORY */
            return FALSE;
        }
        uint32_t* exp_host = (uint32_t*)guest_to_host(exp_va);
        memset(exp_host, 0, WIN32_TLS_EXPANSION_SLOTS * sizeof(uint32_t));
        uint32_t* exp_va_ptr = (uint32_t*)((uintptr_t)teb + offsetof(WIN32_TEB32, TlsExpansionSlots));
        __atomic_store_n(exp_va_ptr, exp_va, __ATOMIC_RELEASE);
    }

    uint32_t* exp_table = (uint32_t*)guest_to_host(teb->TlsExpansionSlots);
    if (!exp_table) return FALSE;
    exp_table[dwTlsIndex - WIN32_TLS_MINIMUM_AVAILABLE] = dwTlsValue;
    return TRUE;
}

LPVOID skyrecom_tls_get_value(DWORD dwTlsIndex) {
    return (LPVOID)(uintptr_t)skyrecom_tls_get_value32(dwTlsIndex);
}

BOOL skyrecom_tls_set_value(DWORD dwTlsIndex, LPVOID lpTlsValue) {
    return skyrecom_tls_set_value32(dwTlsIndex, (uint32_t)(uintptr_t)lpTlsValue);
}

DWORD skyrecom_get_last_error(void) {
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    return teb ? teb->LastErrorValue : 0u;
}

void skyrecom_set_last_error(DWORD dwErrCode) {
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    if (teb) {
        teb->LastErrorValue = dwErrCode;
    }
}
