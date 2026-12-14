#ifndef SKYRECOM_ARE_H
#define SKYRECOM_ARE_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _ARE_TARGET_CLASS {
    ARE_CLASS_UNKNOWN = 0,
    ARE_CLASS_MISSING_FUNCTION,
    ARE_CLASS_UNREGISTERED_PRESENT,
    ARE_CLASS_ALT_ENTRY,
    ARE_CLASS_THUNK,
    ARE_CLASS_JUMP_TABLE,
    ARE_CLASS_INTERNAL_BLOCK,
    ARE_CLASS_WIN32_IMPORT,
    ARE_CLASS_CALLBACK,
    ARE_CLASS_CORRUPT_POINTER,
    ARE_CLASS_DATA_REFERENCE
} ARE_TARGET_CLASS;

typedef enum _ARE_TRANSFER_TYPE {
    ARE_TRANSFER_ICALL    = 1,
    ARE_TRANSFER_IJUMP    = 2,
    ARE_TRANSFER_CALLBACK = 3,
    ARE_TRANSFER_IMPORT   = 4,
    ARE_TRANSFER_DATA_PTR = 5
} ARE_TRANSFER_TYPE;

typedef struct _ARE_CAPTURED_STATE {
    uint32_t target_va;
    uint32_t caller_va;
    uint32_t thread_id;
    int      transfer_type;
    uint32_t eax, ebx, ecx, edx;
    uint32_t esi, edi, ebp, esp;
    uint32_t eflags;
    uint32_t flag_k, flag_a, flag_b, flag_cf;
    uint32_t stack_peek[16];
    uint8_t  stack_valid;
    uint8_t  code_bytes[32];
    uint8_t  code_valid;
    uint32_t dispatcher_static_count;
    uint32_t dispatcher_import_count;
    uint64_t dispatcher_misses;
    ARE_TARGET_CLASS classification;
    char reason[192];
} ARE_CAPTURED_STATE;

int  skyrecom_are_init(const char* log_path);
void skyrecom_are_cleanup(void);
int  skyrecom_are_capture(uint32_t target_va, uint32_t caller_va, int transfer_type, ARE_CAPTURED_STATE* out_state);
ARE_TARGET_CLASS skyrecom_are_classify(uint32_t target_va, const uint8_t* code_bytes, size_t code_len);
const char* skyrecom_are_class_to_string(ARE_TARGET_CLASS cls);

/* Retrieve last captured diagnostic state for offline ARE tooling / tests */
int skyrecom_are_get_last_capture(ARE_CAPTURED_STATE* out_state);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_ARE_H */
