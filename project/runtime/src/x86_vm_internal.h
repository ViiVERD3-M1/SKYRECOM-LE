#ifndef SKYRECOM_X86_VM_INTERNAL_H
#define SKYRECOM_X86_VM_INTERNAL_H

#include "skyrecom/x86_vm.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"

#define ZYDIS_STATIC_BUILD  1
#define ZYCORE_STATIC_BUILD 1
#include "Zydis.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* EFLAGS bit masks */
#define X86_CF  0x00000001u
#define X86_PF  0x00000004u
#define X86_AF  0x00000010u
#define X86_ZF  0x00000040u
#define X86_SF  0x00000080u
#define X86_DF  0x00000400u
#define X86_OF  0x00000800u
#define X86_RES 0x00000002u

/* x87 FPU status word condition bits */
#define FPU_C0  0x0100u
#define FPU_C1  0x0200u
#define FPU_C2  0x0400u
#define FPU_C3  0x4000u

#define RECOMP_VM_RETADDR 0xDEAD0000u

typedef struct {
    SKYRECOM_CPU_CONTEXT* ctx;
    uint32_t              eip;
    uint32_t              eflags;
    uint16_t              fpu_sw;
    uint16_t              _pad;
    uintptr_t             mem_base;
} x86_vm_state_t;

/* Fast even-parity lookup table for low 8 bits */
extern const uint8_t g_x86_parity_lut[256];

static inline uint32_t vm_sign_mask(uint32_t bits) {
    return (bits == 8u) ? 0x80u : ((bits == 16u) ? 0x8000u : 0x80000000u);
}

static inline uint32_t vm_val_mask(uint32_t bits) {
    return (bits == 8u) ? 0xFFu : ((bits == 16u) ? 0xFFFFu : 0xFFFFFFFFu);
}

static inline int32_t vm_sext32(uint32_t v, uint32_t bits) {
    if (bits == 8u)  return (int32_t)(int8_t)(uint8_t)v;
    if (bits == 16u) return (int32_t)(int16_t)(uint16_t)v;
    return (int32_t)v;
}

static inline void vm_set_zsp(x86_vm_state_t* s, uint32_t res, uint32_t bits) {
    uint32_t m = vm_val_mask(bits);
    uint32_t r = res & m;
    uint32_t f = s->eflags & ~(X86_ZF | X86_SF | X86_PF);
    if (r == 0u) f |= X86_ZF;
    if (r & vm_sign_mask(bits)) f |= X86_SF;
    if (g_x86_parity_lut[r & 0xFFu]) f |= X86_PF;
    s->eflags = f;
}

static inline int vm_check_cc(uint32_t eflags, int cc) {
    int cf = (eflags & X86_CF) != 0u;
    int pf = (eflags & X86_PF) != 0u;
    int zf = (eflags & X86_ZF) != 0u;
    int sf = (eflags & X86_SF) != 0u;
    int of = (eflags & X86_OF) != 0u;
    switch (cc & 0xF) {
        case 0x0: return of;                  /* O  */
        case 0x1: return !of;                 /* NO */
        case 0x2: return cf;                  /* B/C/NAE */
        case 0x3: return !cf;                 /* NB/NC/AE */
        case 0x4: return zf;                  /* Z/E */
        case 0x5: return !zf;                 /* NZ/NE */
        case 0x6: return cf || zf;            /* BE/NA */
        case 0x7: return !cf && !zf;          /* NBE/A */
        case 0x8: return sf;                  /* S */
        case 0x9: return !sf;                 /* NS */
        case 0xA: return pf;                  /* P/PE */
        case 0xB: return !pf;                 /* NP/PO */
        case 0xC: return sf != of;            /* L/NGE */
        case 0xD: return sf == of;            /* NL/GE */
        case 0xE: return zf || (sf != of);    /* LE/NG */
        case 0xF: return !zf && (sf == of);   /* NLE/G */
    }
    return 0;
}

/* Guest RAM checked direct accessors */
static inline void* vm_ptr(x86_vm_state_t* s, uint32_t va) {
    if (__builtin_expect(va < SKYRECOM_MIN_VALID_VA, 0)) return NULL;
    return (void*)(s->mem_base + (uintptr_t)va);
}

static inline uint8_t vm_rd8(x86_vm_state_t* s, uint32_t va) {
    const uint8_t* p = (const uint8_t*)vm_ptr(s, va);
    return p ? *p : 0u;
}
static inline uint16_t vm_rd16(x86_vm_state_t* s, uint32_t va) {
    const uint8_t* p = (const uint8_t*)vm_ptr(s, va);
    uint16_t v = 0u;
    if (p) memcpy(&v, p, 2);
    return v;
}
static inline uint32_t vm_rd32(x86_vm_state_t* s, uint32_t va) {
    const uint8_t* p = (const uint8_t*)vm_ptr(s, va);
    uint32_t v = 0u;
    if (p) memcpy(&v, p, 4);
    return v;
}
static inline uint64_t vm_rd64(x86_vm_state_t* s, uint32_t va) {
    const uint8_t* p = (const uint8_t*)vm_ptr(s, va);
    uint64_t v = 0u;
    if (p) memcpy(&v, p, 8);
    return v;
}
static inline void vm_rd128(x86_vm_state_t* s, uint32_t va, SKYRECOM_XMM_REG* out) {
    const uint8_t* p = (const uint8_t*)vm_ptr(s, va);
    if (p) memcpy(out->u8, p, 16);
    else memset(out->u8, 0, 16);
}

static inline void vm_wr8(x86_vm_state_t* s, uint32_t va, uint8_t v) {
    uint8_t* p = (uint8_t*)vm_ptr(s, va);
    if (p) *p = v;
}
static inline void vm_wr16(x86_vm_state_t* s, uint32_t va, uint16_t v) {
    uint8_t* p = (uint8_t*)vm_ptr(s, va);
    if (p) memcpy(p, &v, 2);
}
static inline void vm_wr32(x86_vm_state_t* s, uint32_t va, uint32_t v) {
    uint8_t* p = (uint8_t*)vm_ptr(s, va);
    if (p) memcpy(p, &v, 4);
}
static inline void vm_wr64(x86_vm_state_t* s, uint32_t va, uint64_t v) {
    uint8_t* p = (uint8_t*)vm_ptr(s, va);
    if (p) memcpy(p, &v, 8);
}
static inline void vm_wr128(x86_vm_state_t* s, uint32_t va, const SKYRECOM_XMM_REG* in) {
    uint8_t* p = (uint8_t*)vm_ptr(s, va);
    if (p) memcpy(p, in->u8, 16);
}

static inline void vm_push32(x86_vm_state_t* s, uint32_t v) {
    uint32_t sp = SKYRECOM_REG_ESP(s->ctx) - 4u;
    SKYRECOM_REG_ESP(s->ctx) = sp;
    vm_wr32(s, sp, v);
}

static inline uint32_t vm_pop32(x86_vm_state_t* s) {
    uint32_t sp = SKYRECOM_REG_ESP(s->ctx);
    uint32_t v = vm_rd32(s, sp);
    SKYRECOM_REG_ESP(s->ctx) = sp + 4u;
    return v;
}

/* Register accessors */
static inline uint32_t vm_read_reg(const x86_vm_state_t* s, ZydisRegister reg) {
    const SKYRECOM_CPU_CONTEXT* c = s->ctx;
    switch (reg) {
        case ZYDIS_REGISTER_EAX: return SKYRECOM_REG_EAX(c);
        case ZYDIS_REGISTER_ECX: return SKYRECOM_REG_ECX(c);
        case ZYDIS_REGISTER_EDX: return SKYRECOM_REG_EDX(c);
        case ZYDIS_REGISTER_EBX: return SKYRECOM_REG_EBX(c);
        case ZYDIS_REGISTER_ESP: return SKYRECOM_REG_ESP(c);
        case ZYDIS_REGISTER_EBP: return SKYRECOM_REG_EBP(c);
        case ZYDIS_REGISTER_ESI: return SKYRECOM_REG_ESI(c);
        case ZYDIS_REGISTER_EDI: return SKYRECOM_REG_EDI(c);
        case ZYDIS_REGISTER_AX:  return SKYRECOM_REG_EAX(c) & 0xFFFFu;
        case ZYDIS_REGISTER_CX:  return SKYRECOM_REG_ECX(c) & 0xFFFFu;
        case ZYDIS_REGISTER_DX:  return SKYRECOM_REG_EDX(c) & 0xFFFFu;
        case ZYDIS_REGISTER_BX:  return SKYRECOM_REG_EBX(c) & 0xFFFFu;
        case ZYDIS_REGISTER_SP:  return SKYRECOM_REG_ESP(c) & 0xFFFFu;
        case ZYDIS_REGISTER_BP:  return SKYRECOM_REG_EBP(c) & 0xFFFFu;
        case ZYDIS_REGISTER_SI:  return SKYRECOM_REG_ESI(c) & 0xFFFFu;
        case ZYDIS_REGISTER_DI:  return SKYRECOM_REG_EDI(c) & 0xFFFFu;
        case ZYDIS_REGISTER_AL:  return SKYRECOM_REG_EAX(c) & 0xFFu;
        case ZYDIS_REGISTER_CL:  return SKYRECOM_REG_ECX(c) & 0xFFu;
        case ZYDIS_REGISTER_DL:  return SKYRECOM_REG_EDX(c) & 0xFFu;
        case ZYDIS_REGISTER_BL:  return SKYRECOM_REG_EBX(c) & 0xFFu;
        case ZYDIS_REGISTER_AH:  return (SKYRECOM_REG_EAX(c) >> 8) & 0xFFu;
        case ZYDIS_REGISTER_CH:  return (SKYRECOM_REG_ECX(c) >> 8) & 0xFFu;
        case ZYDIS_REGISTER_DH:  return (SKYRECOM_REG_EDX(c) >> 8) & 0xFFu;
        case ZYDIS_REGISTER_BH:  return (SKYRECOM_REG_EBX(c) >> 8) & 0xFFu;
        case ZYDIS_REGISTER_CS:  return c->seg_cs;
        case ZYDIS_REGISTER_DS:  return c->seg_ds;
        case ZYDIS_REGISTER_ES:  return c->seg_es;
        case ZYDIS_REGISTER_FS:  return c->seg_fs;
        case ZYDIS_REGISTER_GS:  return c->seg_gs;
        case ZYDIS_REGISTER_SS:  return c->seg_ss;
        default: return 0u;
    }
}

static inline void vm_write_reg(x86_vm_state_t* s, ZydisRegister reg, uint32_t v) {
    SKYRECOM_CPU_CONTEXT* c = s->ctx;
    switch (reg) {
        case ZYDIS_REGISTER_EAX: SKYRECOM_REG_EAX(c) = v; break;
        case ZYDIS_REGISTER_ECX: SKYRECOM_REG_ECX(c) = v; break;
        case ZYDIS_REGISTER_EDX: SKYRECOM_REG_EDX(c) = v; break;
        case ZYDIS_REGISTER_EBX: SKYRECOM_REG_EBX(c) = v; break;
        case ZYDIS_REGISTER_ESP: SKYRECOM_REG_ESP(c) = v; break;
        case ZYDIS_REGISTER_EBP: SKYRECOM_REG_EBP(c) = v; break;
        case ZYDIS_REGISTER_ESI: SKYRECOM_REG_ESI(c) = v; break;
        case ZYDIS_REGISTER_EDI: SKYRECOM_REG_EDI(c) = v; break;
        case ZYDIS_REGISTER_AX:  SKYRECOM_REG_EAX(c) = (SKYRECOM_REG_EAX(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_CX:  SKYRECOM_REG_ECX(c) = (SKYRECOM_REG_ECX(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_DX:  SKYRECOM_REG_EDX(c) = (SKYRECOM_REG_EDX(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_BX:  SKYRECOM_REG_EBX(c) = (SKYRECOM_REG_EBX(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_SP:  SKYRECOM_REG_ESP(c) = (SKYRECOM_REG_ESP(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_BP:  SKYRECOM_REG_EBP(c) = (SKYRECOM_REG_EBP(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_SI:  SKYRECOM_REG_ESI(c) = (SKYRECOM_REG_ESI(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_DI:  SKYRECOM_REG_EDI(c) = (SKYRECOM_REG_EDI(c) & 0xFFFF0000u) | (v & 0xFFFFu); break;
        case ZYDIS_REGISTER_AL:  SKYRECOM_REG_EAX(c) = (SKYRECOM_REG_EAX(c) & 0xFFFFFF00u) | (v & 0xFFu); break;
        case ZYDIS_REGISTER_CL:  SKYRECOM_REG_ECX(c) = (SKYRECOM_REG_ECX(c) & 0xFFFFFF00u) | (v & 0xFFu); break;
        case ZYDIS_REGISTER_DL:  SKYRECOM_REG_EDX(c) = (SKYRECOM_REG_EDX(c) & 0xFFFFFF00u) | (v & 0xFFu); break;
        case ZYDIS_REGISTER_BL:  SKYRECOM_REG_EBX(c) = (SKYRECOM_REG_EBX(c) & 0xFFFFFF00u) | (v & 0xFFu); break;
        case ZYDIS_REGISTER_AH:  SKYRECOM_REG_EAX(c) = (SKYRECOM_REG_EAX(c) & 0xFFFF00FFu) | ((v & 0xFFu) << 8); break;
        case ZYDIS_REGISTER_CH:  SKYRECOM_REG_ECX(c) = (SKYRECOM_REG_ECX(c) & 0xFFFF00FFu) | ((v & 0xFFu) << 8); break;
        case ZYDIS_REGISTER_DH:  SKYRECOM_REG_EDX(c) = (SKYRECOM_REG_EDX(c) & 0xFFFF00FFu) | ((v & 0xFFu) << 8); break;
        case ZYDIS_REGISTER_BH:  SKYRECOM_REG_EBX(c) = (SKYRECOM_REG_EBX(c) & 0xFFFF00FFu) | ((v & 0xFFu) << 8); break;
        default: break;
    }
}

static inline uint32_t vm_calc_ea(const x86_vm_state_t* s, const ZydisDecodedOperand* op, int include_seg) {
    uint32_t ea = 0u;
    if (op->mem.base != ZYDIS_REGISTER_NONE) {
        ea += vm_read_reg(s, op->mem.base);
    }
    if (op->mem.index != ZYDIS_REGISTER_NONE) {
        ea += vm_read_reg(s, op->mem.index) * (uint32_t)op->mem.scale;
    }
    if (op->mem.disp.has_displacement) {
        ea += (uint32_t)(int32_t)op->mem.disp.value;
    }
    if (include_seg) {
        if (op->mem.segment == ZYDIS_REGISTER_FS) ea += s->ctx->fs_base;
        else if (op->mem.segment == ZYDIS_REGISTER_GS) ea += s->ctx->gs_base;
    }
    return ea;
}

static inline uint32_t vm_read_op(x86_vm_state_t* s, const ZydisDecodedOperand* op, uint32_t bits) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return vm_read_reg(s, op->reg.value) & vm_val_mask(bits);
    }
    if (op->type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
        return (uint32_t)op->imm.value.u & vm_val_mask(bits);
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        uint32_t ea = vm_calc_ea(s, op, 1);
        uint32_t v = (bits == 8u) ? vm_rd8(s, ea) : ((bits == 16u) ? vm_rd16(s, ea) : vm_rd32(s, ea));
        if (op->mem.base != ZYDIS_REGISTER_ESP) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
        }
        return v;
    }
    return 0u;
}

static inline void vm_write_op(x86_vm_state_t* s, const ZydisDecodedOperand* op, uint32_t val, uint32_t bits) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        vm_write_reg(s, op->reg.value, val);
    } else if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        uint32_t ea = vm_calc_ea(s, op, 1);
        if (op->mem.base != ZYDIS_REGISTER_ESP) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
        }
        if (bits == 8u)       vm_wr8(s, ea, (uint8_t)val);
        else if (bits == 16u) vm_wr16(s, ea, (uint16_t)val);
        else                  vm_wr32(s, ea, val);
    }
}

/* x87 / MMX / SSE / SSE2 / SSE3 / SSSE3 / SSE4.1 dispatcher in x86_vm_fpu_sse.c.
 * Returns 1 if handled, 0 if not an FPU/MMX/SSE instruction, -1 on unsupported/fault. */
int x86_vm_exec_fpu_sse(x86_vm_state_t* s, const ZydisDecodedInstruction* insn,
                        const ZydisDecodedOperand* ops);

#endif /* SKYRECOM_X86_VM_INTERNAL_H */
