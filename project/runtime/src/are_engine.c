#include "skyrecom/are.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE* s_are_log_file = NULL;
static ARE_CAPTURED_STATE s_last_capture;
static int s_has_last_capture = 0;

static uint32_t compute_eflags_snapshot(uint32_t kind_raw, uint32_t a, uint32_t b, uint32_t cf_in) {
    uint32_t kind = kind_raw & 0xFFu;
    uint32_t cf = cf_in & 1u, of = 0u, r = 0u;
    if (kind == 8u /* FK_EFLAGS */) return (a & 0x8D5u) | 0x202u;
    if (kind == 0u || kind == 5u) return 0x202u | cf;
    if (kind == 2u || kind == 6u) {
        r = a + b;
        if (kind == 2u) cf = (r < a) ? 1u : 0u;
        of = (~(a ^ b) & (a ^ r)) >> 31;
    } else if (kind == 3u) {
        r = a & b;
    } else if (kind == 4u) {
        return 0x202u | ((a >> (b & 31u)) & 1u);
    } else {
        r = a - b;
        if (kind == 1u) cf = (a < b) ? 1u : 0u;
        of = ((a ^ b) & (a ^ r)) >> 31;
    }
    uint32_t zf = (r == 0u) ? 0x40u : 0u;
    uint32_t sf = (r & 0x80000000u) ? 0x80u : 0u;
    uint8_t p = (uint8_t)(r & 0xFFu);
    p ^= (uint8_t)(p >> 4); p ^= (uint8_t)(p >> 2); p ^= (uint8_t)(p >> 1);
    uint32_t pf = ((~p) & 1u) ? 0x04u : 0u;
    return 0x202u | cf | pf | zf | sf | (of ? 0x800u : 0u);
}

int skyrecom_are_init(const char* log_path) {
    memset(&s_last_capture, 0, sizeof(s_last_capture));
    s_has_last_capture = 0;
    if (log_path && *log_path) {
        s_are_log_file = fopen(log_path, "a");
    }
    return 0;
}

void skyrecom_are_cleanup(void) {
    if (s_are_log_file) {
        fclose(s_are_log_file);
        s_are_log_file = NULL;
    }
}

const char* skyrecom_are_class_to_string(ARE_TARGET_CLASS cls) {
    switch (cls) {
        case ARE_CLASS_MISSING_FUNCTION:     return "MISSING_FUNCTION";
        case ARE_CLASS_UNREGISTERED_PRESENT: return "UNREGISTERED_PRESENT";
        case ARE_CLASS_ALT_ENTRY:            return "ALT_ENTRY";
        case ARE_CLASS_THUNK:                return "THUNK";
        case ARE_CLASS_JUMP_TABLE:           return "JUMP_TABLE";
        case ARE_CLASS_INTERNAL_BLOCK:       return "INTERNAL_BLOCK";
        case ARE_CLASS_WIN32_IMPORT:         return "WIN32_IMPORT";
        case ARE_CLASS_CALLBACK:             return "CALLBACK";
        case ARE_CLASS_CORRUPT_POINTER:      return "CORRUPT_POINTER";
        case ARE_CLASS_DATA_REFERENCE:       return "DATA_REFERENCE";
        default:                             return "UNKNOWN";
    }
}

ARE_TARGET_CLASS skyrecom_are_classify(uint32_t target_va, const uint8_t* code_bytes, size_t code_len) {
    /* Reject NULL page, sentinels, and out-of-image pointers */
    if (target_va < 0x00401000u || target_va >= 0x01D88000u) {
        return ARE_CLASS_CORRUPT_POINTER;
    }

    /* IAT range: 0x0106B000 - 0x0106B500 */
    if (target_va >= 0x0106B000u && target_va < 0x0106B500u) {
        return ARE_CLASS_WIN32_IMPORT;
    }

    /* Non-executable PE sections (.rdata/.data/.tls/.rsrc/.reloc) */
    if (target_va >= 0x0106A31Au) {
        return ARE_CLASS_DATA_REFERENCE;
    }

    if (!code_bytes || code_len < 4) {
        return ARE_CLASS_CORRUPT_POINTER;
    }

    /* Padding / invalid opcode bytes (INT3/NOP sleds are not valid function entries) */
    if (code_bytes[0] == 0xCC && code_bytes[1] == 0xCC) {
        return ARE_CLASS_CORRUPT_POINTER;
    }

    /* Indirect jump-table dispatch (FF 24 85 ... -> jmp [table + reg*4]) */
    if (code_bytes[0] == 0xFF && (code_bytes[1] == 0x24 || code_bytes[1] == 0x25)) {
        if (code_bytes[1] == 0x24) return ARE_CLASS_JUMP_TABLE;
        return ARE_CLASS_THUNK;
    }

    /* Standard thunks: call/jmp [IAT]+ret, jmp rel32, call rel32+ret */
    if (code_bytes[0] == 0xFF && code_bytes[1] == 0x15) {
        if (code_len >= 7 && (code_bytes[6] == 0xC3 || code_bytes[6] == 0xC2)) {
            return ARE_CLASS_THUNK;
        }
    }
    if (code_bytes[0] == 0xE9) {
        return ARE_CLASS_THUNK;
    }
    if (code_bytes[0] == 0xE8 && code_len >= 6 && (code_bytes[5] == 0xC3 || code_bytes[5] == 0xC2)) {
        return ARE_CLASS_THUNK;
    }

    /* Standard MSVC x86 function prologues */
    if (code_len >= 3 && code_bytes[0] == 0x55 && code_bytes[1] == 0x8B && code_bytes[2] == 0xEC) {
        return ARE_CLASS_MISSING_FUNCTION;
    }
    if (code_len >= 5 && code_bytes[0] == 0x8B && code_bytes[1] == 0xFF &&
        code_bytes[2] == 0x55 && code_bytes[3] == 0x8B && code_bytes[4] == 0xEC) {
        return ARE_CLASS_MISSING_FUNCTION;
    }
    if (code_len >= 3 && code_bytes[0] == 0x83 && code_bytes[1] == 0xEC) {
        return ARE_CLASS_MISSING_FUNCTION;
    }
    if (code_len >= 6 && code_bytes[0] == 0x81 && code_bytes[1] == 0xEC) {
        return ARE_CLASS_MISSING_FUNCTION;
    }
    /* MSVC SEH prologue: push -1 (6A FF) / push imm32 (68 ...) followed by mov eax, fs:[0] */
    if (code_len >= 4 && code_bytes[0] == 0x6A && code_bytes[1] == 0xFF && code_bytes[2] == 0x68) {
        return ARE_CLASS_MISSING_FUNCTION;
    }

    /* Default for arbitrary executable bytes inside .text: internal block, NOT function entry */
    return ARE_CLASS_INTERNAL_BLOCK;
}

int skyrecom_are_capture(uint32_t target_va, uint32_t caller_va, int transfer_type, ARE_CAPTURED_STATE* out_state) {
    if (!out_state) return -1;
    memset(out_state, 0, sizeof(ARE_CAPTURED_STATE));

    out_state->target_va = target_va;
    out_state->caller_va = (caller_va != 0u) ? caller_va : g_cur_func;
    out_state->transfer_type = transfer_type;
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    out_state->thread_id = teb ? teb->ThreadId : 1u;

    /* Capture GPRs & lazy EFLAGS */
    out_state->eax = g_eax;
    out_state->ebx = g_ebx;
    out_state->ecx = g_ecx;
    out_state->edx = g_edx;
    out_state->esi = g_esi;
    out_state->edi = g_edi;
    out_state->ebp = g_ebp;
    out_state->esp = g_esp;
    out_state->flag_k  = g_flag_k;
    out_state->flag_a  = g_flag_a;
    out_state->flag_b  = g_flag_b;
    out_state->flag_cf = g_flag_cf;
    out_state->eflags  = compute_eflags_snapshot(g_flag_k, g_flag_a, g_flag_b, g_flag_cf);

    /* Dispatcher state snapshot */
    skyrecom_dispatcher_stats_t dst;
    skyrecom_dispatcher_get_stats(&dst);
    out_state->dispatcher_static_count = dst.static_func_count;
    out_state->dispatcher_import_count = dst.import_count;
    out_state->dispatcher_misses       = dst.misses;

    /* Safe stack peek only if region is verified readable */
    if (skyrecom_memory_is_readable(g_esp, sizeof(out_state->stack_peek))) {
        const uint32_t* sp = (const uint32_t*)guest_to_host(g_esp);
        if (sp) {
            memcpy(out_state->stack_peek, sp, sizeof(out_state->stack_peek));
            out_state->stack_valid = 1;
        }
    }

    /* Read target code bytes only if PE image range is actually mapped & readable */
    if (target_va >= 0x00401000u && target_va + 32u <= 0x0106A31Au &&
        skyrecom_memory_is_readable(target_va, 32u)) {
        const uint8_t* ptr = (const uint8_t*)guest_to_host(target_va);
        if (ptr) {
            memcpy(out_state->code_bytes, ptr, 32);
            out_state->code_valid = 1;
        }
    }

    if (transfer_type == ARE_TRANSFER_CALLBACK && target_va >= 0x00401000u && target_va < 0x0106A31Au) {
        out_state->classification = out_state->code_valid
            ? skyrecom_are_classify(target_va, out_state->code_bytes, 32)
            : ARE_CLASS_CALLBACK;
    } else {
        out_state->classification = skyrecom_are_classify(
            target_va,
            out_state->code_valid ? out_state->code_bytes : NULL,
            out_state->code_valid ? 32 : 0
        );
    }

    snprintf(out_state->reason, sizeof(out_state->reason),
             "Class=%s Target=0x%08X Caller=0x%08X Type=%d EFLAGS=0x%04X DispStatic=%u",
             skyrecom_are_class_to_string(out_state->classification),
             target_va, out_state->caller_va, transfer_type,
             out_state->eflags, out_state->dispatcher_static_count);

    s_last_capture = *out_state;
    s_has_last_capture = 1;

    if (s_are_log_file) {
        fprintf(s_are_log_file,
                "{\"event\":\"ARE_TRAP\",\"target_va\":\"0x%08X\",\"caller_va\":\"0x%08X\","
                "\"thread_id\":%u,\"transfer_type\":%d,\"classification\":\"%s\","
                "\"eax\":\"0x%08X\",\"ebx\":\"0x%08X\",\"ecx\":\"0x%08X\",\"edx\":\"0x%08X\","
                "\"esi\":\"0x%08X\",\"edi\":\"0x%08X\",\"ebp\":\"0x%08X\",\"esp\":\"0x%08X\","
                "\"eflags\":\"0x%04X\",\"dispatcher_static\":%u,\"dispatcher_imports\":%u}\n",
                target_va, out_state->caller_va, out_state->thread_id, transfer_type,
                skyrecom_are_class_to_string(out_state->classification),
                out_state->eax, out_state->ebx, out_state->ecx, out_state->edx,
                out_state->esi, out_state->edi, out_state->ebp, out_state->esp,
                out_state->eflags, out_state->dispatcher_static_count, out_state->dispatcher_import_count);
        fflush(s_are_log_file);
    }

    return 0;
}

int skyrecom_are_get_last_capture(ARE_CAPTURED_STATE* out_state) {
    if (!out_state || !s_has_last_capture) return -1;
    *out_state = s_last_capture;
    return 0;
}
