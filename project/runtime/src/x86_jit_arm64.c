/* ============================================================================
 * SKYRECOM-PE32-JIT: Generic Native ARM64 + NEON Basic-Block JIT Compiler
 *
 * Clean-room GPLv3 x86-32 -> AArch64 translator for SKYRECOM-PE32-VM.
 * Accelerates hot PE32 .dll code (e.g. Havok SSE physics, SKSE plugins) and
 * patched TESV.exe blocks while falling back seamlessly to the Zydis
 * interpreter for rare/unhandled opcodes and AOT/Win32 bridge transitions.
 *
 * Register allocation inside JIT execution (saved/restored by enter/exit stubs):
 *   w19..w26 : Guest EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI (all 8 GPRs pinned!)
 *   v0..v7   : Guest XMM0..XMM7 (all 8 128-bit SSE regs pinned in NEON!)
 *   x27      : SKYRECOM_CPU_CONTEXT* ctx
 *   x28      : uintptr_t g_mem_base (4 GiB guest RAM base)
 *   x29      : void* jit_rx_base (for 64-bit packed atomic LUT dispatch)
 *   w14      : Guest EFLAGS (canonical when flags_mode == FLAGS_IN_W14)
 *   x15      : g_jit_lut base pointer (32,768 * 8-byte atomic packed entries)
 *   w16      : Current 10-bit JIT epoch (for lock-free cache invalidation)
 *   w0..w13  : Scratch GPRs (w13 also holds last ALU result low-byte for PF)
 *   v16..v23 : Scratch 128-bit NEON registers (caller-saved in AAPCS64)
 *   (x18 and v8..v15 are NEVER touched -> 100% Android/AAPCS64 compliant!)
 * ============================================================================ */

#include "skyrecom/x86_jit_arm64.h"
#include "x86_vm_internal.h"
#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <errno.h>
#if defined(__linux__)
#include <linux/futex.h>
#endif
#endif

/* ============================================================================
 * Constants & Register Map
 * ============================================================================ */
#define JIT_ARENA_SIZE      (48u * 1024u * 1024u) /* 48 MiB lazy executable arena (<= 24-bit word offset) */
#define JIT_LUT_SET_BITS    16u
#define JIT_LUT_SETS        (1u << JIT_LUT_SET_BITS) /* 65,536 sets */
#define JIT_LUT_WAYS        4u                         /* 4 ways/set = 32 B (half cache line!) */
#define JIT_LUT_SIZE        (JIT_LUT_SETS * JIT_LUT_WAYS) /* 262,144 entries * 8 B = 2 MiB */
#define JIT_LUT_SET_MASK    (JIT_LUT_SETS - 1u)
#define JIT_MAX_BLOCK_INSNS 48u
#define JIT_MAX_BLOCK_WORDS 4096u                 /* 16 KiB max emitted ARM64 per superblock */

/* ARM64 register numbers */
enum {
    R0 = 0, R1, R2, R3, R4, R5, R6, R7,
    R8, R9, R10, R11, R12, R13, R14, R15,
    R16, R17, R18, R19, R20, R21, R22, R23,
    R24, R25, R26, R27, R28, R29, R30, RZR = 31
};

/* Pinned guest GPR -> ARM64 W-register */
#define G_EAX R19
#define G_ECX R20
#define G_EDX R21
#define G_EBX R22
#define G_ESP R23
#define G_EBP R24
#define G_ESI R25
#define G_EDI R26

/* Fixed JIT runtime registers */
#define R_EFLAGS   R14
#define R_LUT      R15
#define R_EPOCH    R16
#define R_CTX      R27
#define R_MEM      R28
#define R_RXBASE   R29
#define R_PF_RES   R13  /* Holds ALU result for lazy exact PF materialization */

/* ARM64 condition codes */
enum {
    CC_EQ = 0x0, CC_NE = 0x1, CC_HS = 0x2, CC_LO = 0x3,
    CC_MI = 0x4, CC_PL = 0x5, CC_VS = 0x6, CC_VC = 0x7,
    CC_HI = 0x8, CC_LS = 0x9, CC_GE = 0xA, CC_LT = 0xB,
    CC_GT = 0xC, CC_LE = 0xD, CC_AL = 0xE
};

/* Local block EFLAGS tracking state */
enum {
    FLAGS_IN_W14      = 0,
    FLAGS_ARM64_CMP   = 1, /* 32/16/8-bit SUBS/CMP: ARM64 C inverted vs x86 CF */
    FLAGS_ARM64_ADD   = 2, /* 32-bit ADDS: ARM64 C == x86 CF */
    FLAGS_ARM64_LOGIC = 3, /* ANDS/TST: CF=0, OF=0, N/Z valid */
    FLAGS_ARM64_FCMP  = 4, /* FCMP s/d: IEEE NaN-exact */
    FLAGS_ARM64_INC   = 5  /* INC/DEC: N/Z/V valid, preserve CF in w14 */
};

/* ============================================================================
 * Machine-Verified ARM64 Instruction Emitter
 * ============================================================================ */
typedef struct {
    uint32_t* buf;
    uint32_t  pos;
    uint32_t  cap;
    int       overflow;
} arm64_emit_t;

static inline void em_put(arm64_emit_t* e, uint32_t insn) {
    if (e->pos < e->cap) e->buf[e->pos++] = insn;
    else e->overflow = 1;
}

/* Data processing — immediates & moves */
static inline void em_movz(arm64_emit_t* e, int sf, int rd, uint16_t imm16, int hw) {
    em_put(e, ((uint32_t)sf << 31) | 0x52800000u | ((uint32_t)(hw & 3) << 21) |
              ((uint32_t)imm16 << 5) | (uint32_t)(rd & 31));
}
static inline void em_movk(arm64_emit_t* e, int sf, int rd, uint16_t imm16, int hw) {
    em_put(e, ((uint32_t)sf << 31) | 0x72800000u | ((uint32_t)(hw & 3) << 21) |
              ((uint32_t)imm16 << 5) | (uint32_t)(rd & 31));
}
static inline void em_mov_imm32(arm64_emit_t* e, int rd, uint32_t imm) {
    em_movz(e, 0, rd, (uint16_t)(imm & 0xFFFFu), 0);
    if ((imm >> 16) != 0u) {
        em_movk(e, 0, rd, (uint16_t)(imm >> 16), 1);
    }
}
static inline void em_mov_imm64(arm64_emit_t* e, int rd, uint64_t imm) {
    em_movz(e, 1, rd, (uint16_t)(imm & 0xFFFFu), 0);
    if ((imm >> 16) & 0xFFFFu) em_movk(e, 1, rd, (uint16_t)((imm >> 16) & 0xFFFFu), 1);
    if ((imm >> 32) & 0xFFFFu) em_movk(e, 1, rd, (uint16_t)((imm >> 32) & 0xFFFFu), 2);
    if ((imm >> 48) & 0xFFFFu) em_movk(e, 1, rd, (uint16_t)((imm >> 48) & 0xFFFFu), 3);
}
static inline void em_mov_reg(arm64_emit_t* e, int sf, int rd, int rm) {
    em_put(e, ((uint32_t)sf << 31) | 0x2A0003E0u | ((uint32_t)(rm & 31) << 16) | (uint32_t)(rd & 31));
}

/* ADD / SUB immediate (imm12, optional shift12) */
static inline void em_add_imm(arm64_emit_t* e, int sf, int setf, int rd, int rn, uint32_t imm12, int sh12) {
    em_put(e, ((uint32_t)sf << 31) | ((uint32_t)setf << 29) | 0x11000000u |
              ((uint32_t)(sh12 & 1) << 22) | ((imm12 & 0xFFFu) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_sub_imm(arm64_emit_t* e, int sf, int setf, int rd, int rn, uint32_t imm12, int sh12) {
    em_put(e, ((uint32_t)sf << 31) | ((uint32_t)setf << 29) | 0x51000000u |
              ((uint32_t)(sh12 & 1) << 22) | ((imm12 & 0xFFFu) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}

/* ADD / SUB / AND / ANDS / BIC / ORR / ORN / EOR shifted register (shift: 0=LSL, 1=LSR, 2=ASR) */
static inline void em_add_reg(arm64_emit_t* e, int sf, int setf, int rd, int rn, int rm, int sh, int amt) {
    em_put(e, ((uint32_t)sf << 31) | ((uint32_t)setf << 29) | 0x0B000000u |
              ((uint32_t)(sh & 3) << 22) | ((uint32_t)(rm & 31) << 16) |
              ((uint32_t)(amt & 63) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_sub_reg(arm64_emit_t* e, int sf, int setf, int rd, int rn, int rm, int sh, int amt) {
    em_put(e, ((uint32_t)sf << 31) | ((uint32_t)setf << 29) | 0x4B000000u |
              ((uint32_t)(sh & 3) << 22) | ((uint32_t)(rm & 31) << 16) |
              ((uint32_t)(amt & 63) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_and_reg(arm64_emit_t* e, int sf, int setf, int rd, int rn, int rm, int sh, int amt) {
    uint32_t opc = setf ? 0x6A000000u : 0x0A000000u;
    em_put(e, ((uint32_t)sf << 31) | opc | ((uint32_t)(sh & 3) << 22) |
              ((uint32_t)(rm & 31) << 16) | ((uint32_t)(amt & 63) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_orr_reg(arm64_emit_t* e, int sf, int rd, int rn, int rm, int sh, int amt) {
    em_put(e, ((uint32_t)sf << 31) | 0x2A000000u | ((uint32_t)(sh & 3) << 22) |
              ((uint32_t)(rm & 31) << 16) | ((uint32_t)(amt & 63) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_mvn_reg(arm64_emit_t* e, int sf, int rd, int rm) {
    em_put(e, ((uint32_t)sf << 31) | 0x2A2003E0u | ((uint32_t)(rm & 31) << 16) | (uint32_t)(rd & 31));
}
static inline void em_eor_reg(arm64_emit_t* e, int sf, int rd, int rn, int rm, int sh, int amt) {
    em_put(e, ((uint32_t)sf << 31) | 0x4A000000u | ((uint32_t)(sh & 3) << 22) |
              ((uint32_t)(rm & 31) << 16) | ((uint32_t)(amt & 63) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}

/* Shifts, bitfields, multiply, conditional select */
static inline void em_sbfm32(arm64_emit_t* e, int rd, int rn, int immr, int imms) {
    em_put(e, 0x13000000u | ((uint32_t)(immr & 31) << 16) | ((uint32_t)(imms & 31) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_ubfm32(arm64_emit_t* e, int rd, int rn, int immr, int imms) {
    em_put(e, 0x53000000u | ((uint32_t)(immr & 31) << 16) | ((uint32_t)(imms & 31) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_ubfm64(arm64_emit_t* e, int rd, int rn, int immr, int imms) {
    em_put(e, 0xD3400000u | ((uint32_t)(immr & 63) << 16) | ((uint32_t)(imms & 63) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_bfi32(arm64_emit_t* e, int rd, int rn, int lsb, int width) {
    int immr = (-lsb) & 31;
    int imms = width - 1;
    em_put(e, 0x33000000u | ((uint32_t)immr << 16) | ((uint32_t)imms << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_lsl32_imm(arm64_emit_t* e, int rd, int rn, int n) {
    if (n == 0) { if (rd != rn) em_mov_reg(e, 0, rd, rn); }
    else em_ubfm32(e, rd, rn, (32 - n) & 31, 31 - n);
}
static inline void em_lsr32_imm(arm64_emit_t* e, int rd, int rn, int n) {
    if (n == 0) { if (rd != rn) em_mov_reg(e, 0, rd, rn); }
    else em_ubfm32(e, rd, rn, n, 31);
}
static inline void em_asr32_imm(arm64_emit_t* e, int rd, int rn, int n) {
    if (n == 0) { if (rd != rn) em_mov_reg(e, 0, rd, rn); }
    else em_sbfm32(e, rd, rn, n, 31);
}
static inline void em_ror32_imm(arm64_emit_t* e, int rd, int rn, int n) {
    n &= 31;
    if (n == 0) { if (rd != rn) em_mov_reg(e, 0, rd, rn); }
    else em_put(e, 0x13800000u | ((uint32_t)(rn & 31) << 16) | ((uint32_t)n << 10) |
                   ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_shift32_var(arm64_emit_t* e, int rd, int rn, int rm, int op2) {
    /* op2: 0=LSLV, 1=LSRV, 2=ASRV, 3=RORV */
    em_put(e, 0x1AC02000u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(op2 & 3) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_mul32(arm64_emit_t* e, int rd, int rn, int rm) {
    em_put(e, 0x1B007C00u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_smull(arm64_emit_t* e, int rd, int rn, int rm) {
    em_put(e, 0x9B207C00u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_umull(arm64_emit_t* e, int rd, int rn, int rm) {
    /* UMULL Xd, Wn, Wm (llvm-objdump verified: 0x9BA07C00) */
    em_put(e, 0x9BA07C00u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_udiv64(arm64_emit_t* e, int rd, int rn, int rm) {
    /* UDIV Xd, Xn, Xm (llvm-objdump verified: 0x9AC00800) */
    em_put(e, 0x9AC00800u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_sdiv64(arm64_emit_t* e, int rd, int rn, int rm) {
    /* SDIV Xd, Xn, Xm (llvm-objdump verified: 0x9AC00C00) */
    em_put(e, 0x9AC00C00u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_msub64(arm64_emit_t* e, int rd, int rn, int rm, int ra) {
    /* MSUB Xd, Xn, Xm, Xa (llvm-objdump verified: 0x9B008000) */
    em_put(e, 0x9B008000u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(ra & 31) << 10) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_adr_words(arm64_emit_t* e, int rd, int32_t rel_words) {
    /* ADR Xd, #(rel_words * 4) (llvm-objdump verified: 0x10000000 | (rel_words << 5) | rd) */
    em_put(e, 0x10000000u | (((uint32_t)rel_words & 0x7FFFFu) << 5) | (uint32_t)(rd & 31));
}
static inline void em_and_imm_15(arm64_emit_t* e, int rd, int rn) {
    /* AND Wd, Wn, #15 (llvm-objdump verified: 0x12000C00) */
    em_put(e, 0x12000C00u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_rev32(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x5AC00800u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
/* Machine-verified ARM64 bitscan & LL/SC atomic emitters (NDK 29 clang + llvm-objdump) */
static inline void em_rbit32(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x5AC00000u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_clz32(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x5AC01000u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_ldaxr32(arm64_emit_t* e, int rt, int rn) {
    em_put(e, 0x885FFC00u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_stlxr32(arm64_emit_t* e, int rs, int rt, int rn) {
    em_put(e, 0x8800FC00u | ((uint32_t)(rs & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_stlr32(arm64_emit_t* e, int rt, int rn) {
    /* STLR Wt, [Xn] (llvm-objdump verified: 0x889FFC00 | (rn<<5) | rt) */
    em_put(e, 0x889FFC00u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_nop(arm64_emit_t* e) {
    em_put(e, 0xD503201Fu);
}
static inline void em_svc0(arm64_emit_t* e) {
    em_put(e, 0xD4000001u);
}
static inline void em_clrex(arm64_emit_t* e) {
    em_put(e, 0xD5033F5Fu);
}
static inline void em_add_x_uxtw(arm64_emit_t* e, int rd, int rn, int rm) {
    /* ADD Xd, Xn, Wm, UXTW -> 0x8B204000 | (rm<<16) | (rn<<5) | rd */
    em_put(e, 0x8B204000u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_csel32(arm64_emit_t* e, int rd, int rn, int rm, int cond) {
    em_put(e, 0x1A800000u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(cond & 15) << 12) |
              ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_cset32(arm64_emit_t* e, int rd, int cond) {
    em_put(e, 0x1A9F07E0u | ((uint32_t)((cond ^ 1) & 15) << 12) | (uint32_t)(rd & 31));
}

/* Loads / Stores */
static inline void em_ldr_w_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0xB9400000u | (((byte_off >> 2) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_str_w_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0xB9000000u | (((byte_off >> 2) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_ldr_x_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0xF9400000u | (((byte_off >> 3) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_str_x_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0xF9000000u | (((byte_off >> 3) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_ldr_x_reg_lsl3(arm64_emit_t* e, int rt, int rn, int rm) {
    /* LDR Xt, [Xn, Xm, LSL #3] -> size=11, V=0, opc=01, option=011, S=1 */
    em_put(e, 0xF8607800u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_stp64(arm64_emit_t* e, int rt1, int rt2, int rn, int byte_off) {
    em_put(e, 0xA9000000u | ((((uint32_t)(byte_off >> 3)) & 0x7Fu) << 15) |
              ((uint32_t)(rt2 & 31) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt1 & 31));
}
static inline void em_ldp64(arm64_emit_t* e, int rt1, int rt2, int rn, int byte_off) {
    em_put(e, 0xA9400000u | ((((uint32_t)(byte_off >> 3)) & 0x7Fu) << 15) |
              ((uint32_t)(rt2 & 31) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt1 & 31));
}
static inline void em_stp32(arm64_emit_t* e, int rt1, int rt2, int rn, int byte_off) {
    em_put(e, 0x29000000u | ((((uint32_t)(byte_off >> 2)) & 0x7Fu) << 15) |
              ((uint32_t)(rt2 & 31) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt1 & 31));
}
static inline void em_ldp32(arm64_emit_t* e, int rt1, int rt2, int rn, int byte_off) {
    em_put(e, 0x29400000u | ((((uint32_t)(byte_off >> 2)) & 0x7Fu) << 15) |
              ((uint32_t)(rt2 & 31) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt1 & 31));
}

/* Guest-RAM register-offset loads/stores: [x28, xm] */
static inline void em_ldrb_reg(arm64_emit_t* e, int rt, int rn, int rm)  { em_put(e, 0x38606800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_ldrsb_reg(arm64_emit_t* e, int rt, int rn, int rm) { em_put(e, 0x38E06800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_ldrh_reg(arm64_emit_t* e, int rt, int rn, int rm)  { em_put(e, 0x78606800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_ldrsh_reg(arm64_emit_t* e, int rt, int rn, int rm) { em_put(e, 0x78E06800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_ldr32_reg(arm64_emit_t* e, int rt, int rn, int rm) { em_put(e, 0xB8606800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_strb_reg(arm64_emit_t* e, int rt, int rn, int rm)  { em_put(e, 0x38206800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_strh_reg(arm64_emit_t* e, int rt, int rn, int rm)  { em_put(e, 0x78206800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }
static inline void em_str32_reg(arm64_emit_t* e, int rt, int rn, int rm) { em_put(e, 0xB8206800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rt); }

static inline void em_ldr_s_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0xBC606800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_str_s_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0xBC206800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_ldr_d_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0xFC606800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_str_d_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0xFC206800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_ldr_q_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0x3CE06800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_str_q_reg(arm64_emit_t* e, int vt, int rn, int rm) { em_put(e, 0x3CA06800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)vt); }
static inline void em_ldr_q_uoff(arm64_emit_t* e, int vt, int rn, uint32_t byte_off) {
    em_put(e, 0x3DC00000u | (((byte_off >> 4) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(vt & 31));
}
static inline void em_str_q_uoff(arm64_emit_t* e, int vt, int rn, uint32_t byte_off) {
    em_put(e, 0x3D800000u | (((byte_off >> 4) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(vt & 31));
}

/* Branches */
static inline void em_b(arm64_emit_t* e, int32_t rel_words) {
    em_put(e, 0x14000000u | ((uint32_t)rel_words & 0x03FFFFFFu));
}
static inline void em_bl(arm64_emit_t* e, int32_t rel_words) {
    /* BL rel26 (llvm-objdump verified: 0x94000000 | (rel & 0x03FFFFFF)) */
    em_put(e, 0x94000000u | ((uint32_t)rel_words & 0x03FFFFFFu));
}
static inline void em_bcond(arm64_emit_t* e, int cond, int32_t rel_words) {
    em_put(e, 0x54000000u | (((uint32_t)rel_words & 0x7FFFFu) << 5) | (uint32_t)(cond & 15));
}
static inline void em_cbz32(arm64_emit_t* e, int rt, int32_t rel_words) {
    em_put(e, 0x34000000u | (((uint32_t)rel_words & 0x7FFFFu) << 5) | (uint32_t)(rt & 31));
}
static inline void em_cbnz32(arm64_emit_t* e, int rt, int32_t rel_words) {
    em_put(e, 0x35000000u | (((uint32_t)rel_words & 0x7FFFFu) << 5) | (uint32_t)(rt & 31));
}
static inline void em_tbz32(arm64_emit_t* e, int rt, int bit5, int32_t rel_words) {
    em_put(e, 0x36000000u | (((uint32_t)(bit5 & 31)) << 19) | (((uint32_t)rel_words & 0x3FFFu) << 5) | (uint32_t)(rt & 31));
}
static inline void em_tbnz32(arm64_emit_t* e, int rt, int bit5, int32_t rel_words) {
    em_put(e, 0x37000000u | (((uint32_t)(bit5 & 31)) << 19) | (((uint32_t)rel_words & 0x3FFFu) << 5) | (uint32_t)(rt & 31));
}
static inline void em_br(arm64_emit_t* e, int rn) {
    em_put(e, 0xD61F0000u | ((uint32_t)(rn & 31) << 5));
}
static inline void em_blr(arm64_emit_t* e, int rn) {
    /* BLR Xn (llvm-objdump verified: 0xD63F0000 | (rn << 5)) */
    em_put(e, 0xD63F0000u | ((uint32_t)(rn & 31) << 5));
}
static inline void em_ret(arm64_emit_t* e) {
    em_put(e, 0xD65F03C0u);
}
/* ARM64 Memory Ordering Barriers (100% unaligned-safe, llvm-objdump verified).
 * Plain non-atomic loads/stores intentionally omit per-access DMB ISHLD/ISHST
 * (matching SKYRECOM AOT libTESV.so): explicit x86 synchronization (LOCK ops,
 * XCHG [mem], PAUSE, and Win32 sync bridges) already emit full ARM64
 * LDAXR/STLXR/DMB ISH barriers. */
static inline void em_dmb_ish(arm64_emit_t* e)   { em_put(e, 0xD5033BBFu); }
static inline void em_yield(arm64_emit_t* e)     { em_put(e, 0xD503203Fu); }
static inline void em_mrs_cntvct(arm64_emit_t* e, int rd) {
    /* MRS Xd, CNTVCT_EL0 (llvm-objdump verified: 0xD53BE040 | rd) */
    em_put(e, 0xD53BE040u | (uint32_t)(rd & 31));
}

/* NEON / FP instructions (100% llvm-objdump verified) */
static inline void em_vmov16b(arm64_emit_t* e, int vd, int vs) { em_put(e, 0x4EA01C00u | ((uint32_t)vs << 16) | ((uint32_t)vs << 5) | (uint32_t)vd); }
static inline void em_vorr16b(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4EA01C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_vand16b(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E201C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_vbic16b(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E601C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_veor16b(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x6E201C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_vbsl16b(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x6E601C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_vnot16b(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x6E205800u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_vzero(arm64_emit_t* e, int vd)                   { em_put(e, 0x4F00E400u | (uint32_t)vd); }

static inline void em_fadd4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4E20D400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsub4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4EA0D400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmul4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6E20DC00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fdiv4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6E20FC00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsqrt4s(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x6EA1F800u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmov4s_one(arm64_emit_t* e, int vd)              { em_put(e, 0x4F03F600u | (uint32_t)vd); }
static inline void em_faddp4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x6E20D400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcmeq4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E20E400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcmge4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x6E20E400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcmgt4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x6EA0E400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }

static inline void em_fadd2d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4E60D400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsub2d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4EE0D400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmul2d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6E60DC00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fdiv2d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6E60FC00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsqrt2d(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x6EE1F800u | ((uint32_t)vn << 5) | (uint32_t)vd); }

static inline void em_fadd_s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E202800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsub_s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E203800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmul_s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E200800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fdiv_s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E201800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsqrt_s(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x1E21C000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmov_s_one(arm64_emit_t* e, int vd)              { em_put(e, 0x1E2E1000u | (uint32_t)vd); }
static inline void em_fcmp_s(arm64_emit_t* e, int vn, int vm)          { em_put(e, 0x1E202000u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5)); }
static inline void em_fcsel_s(arm64_emit_t* e, int vd, int vn, int vm, int cond) {
    em_put(e, 0x1E200C00u | ((uint32_t)vm << 16) | ((uint32_t)(cond & 15) << 12) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_fmov_sw(arm64_emit_t* e, int vd, int rn)         { em_put(e, 0x1E270000u | ((uint32_t)rn << 5) | (uint32_t)vd); }
static inline void em_fmov_ws(arm64_emit_t* e, int rd, int vn)         { em_put(e, 0x1E260000u | ((uint32_t)vn << 5) | (uint32_t)rd); }
static inline void em_scvtf_sw(arm64_emit_t* e, int vd, int rn)        { em_put(e, 0x1E220000u | ((uint32_t)rn << 5) | (uint32_t)vd); }
static inline void em_fcvtzs_ws(arm64_emit_t* e, int rd, int vn)       { em_put(e, 0x1E380000u | ((uint32_t)vn << 5) | (uint32_t)rd); }
static inline void em_fcvtns_ws(arm64_emit_t* e, int rd, int vn)       { em_put(e, 0x1E200000u | ((uint32_t)vn << 5) | (uint32_t)rd); }
static inline void em_fcvt_ds(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x1E22C000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcvt_sd(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x1E624000u | ((uint32_t)vn << 5) | (uint32_t)vd); }

static inline void em_fadd_d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E602800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsub_d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E603800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmul_d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E600800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fdiv_d(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x1E601800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fsqrt_d(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x1E61C000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fmov_dd(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x1E604000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcmp_d(arm64_emit_t* e, int vn, int vm)          { em_put(e, 0x1E602000u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5)); }
static inline void em_fcsel_d(arm64_emit_t* e, int vd, int vn, int vm, int cond) {
    em_put(e, 0x1E600C00u | ((uint32_t)vm << 16) | ((uint32_t)(cond & 15) << 12) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_scvtf_dw(arm64_emit_t* e, int vd, int rn)        { em_put(e, 0x1E620000u | ((uint32_t)rn << 5) | (uint32_t)vd); }
static inline void em_scvtf_dx(arm64_emit_t* e, int vd, int rn)        { em_put(e, 0x9E620000u | ((uint32_t)rn << 5) | (uint32_t)vd); }
static inline void em_fcvtzs_wd(arm64_emit_t* e, int rd, int vn)       { em_put(e, 0x1E780000u | ((uint32_t)vn << 5) | (uint32_t)rd); }
static inline void em_fcvtns_wd(arm64_emit_t* e, int rd, int vn)       { em_put(e, 0x1E600000u | ((uint32_t)vn << 5) | (uint32_t)rd); }
static inline void em_fmov_d_one(arm64_emit_t* e, int vd)              { em_put(e, 0x1E6E1000u | (uint32_t)vd); }
static inline void em_fneg_d(arm64_emit_t* e, int vd, int vn)          { em_put(e, 0x1E614000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fabs_d(arm64_emit_t* e, int vd, int vn)          { em_put(e, 0x1E60C000u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_ldrh_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0x79400000u | (((byte_off >> 1) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_strh_uoff(arm64_emit_t* e, int rt, int rn, uint32_t byte_off) {
    em_put(e, 0x79000000u | (((byte_off >> 1) & 0xFFFu) << 10) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_ldr_d_reg_lsl3(arm64_emit_t* e, int vt, int rn, int rm) {
    em_put(e, 0xFC607800u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(vt & 31));
}
static inline void em_str_d_reg_lsl3(arm64_emit_t* e, int vt, int rn, int rm) {
    em_put(e, 0xFC207800u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(vt & 31));
}
static inline void em_ldr64_reg(arm64_emit_t* e, int rt, int rn, int rm) {
    em_put(e, 0xF8606800u | ((uint32_t)(rm & 31) << 16) | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rt & 31));
}
static inline void em_and_imm_7(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x12000800u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(rd & 31));
}

static inline void em_dup4s(arm64_emit_t* e, int vd, int vn, int lane) {
    em_put(e, 0x4E040400u | ((uint32_t)(lane & 3) << 19) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_dup2d(arm64_emit_t* e, int vd, int vn, int lane) {
    em_put(e, 0x4E080400u | ((uint32_t)(lane & 1) << 20) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_ins_s(arm64_emit_t* e, int vd, int dst_i, int vn, int src_i) {
    em_put(e, 0x6E040400u | ((uint32_t)(dst_i & 3) << 19) | ((uint32_t)(src_i & 3) << 13) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_ins_d(arm64_emit_t* e, int vd, int dst_i, int vn, int src_i) {
    em_put(e, 0x6E080400u | ((uint32_t)(dst_i & 1) << 20) | ((uint32_t)(src_i & 1) << 14) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_zip1_4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E803800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_zip2_4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E807800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_zip1_2d(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4EC03800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_zip2_2d(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4EC07800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_trn1_4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E802800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_trn2_4s(arm64_emit_t* e, int vd, int vn, int vm) { em_put(e, 0x4E806800u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }

static inline void em_add16b(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4E208400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_sub16b(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6E208400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_add8h(arm64_emit_t* e, int vd, int vn, int vm)   { em_put(e, 0x4E608400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_sub8h(arm64_emit_t* e, int vd, int vn, int vm)   { em_put(e, 0x6E608400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_shl8h(arm64_emit_t* e, int vd, int vn, int sh)   { em_put(e, 0x4F105400u | ((uint32_t)(sh & 15) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_ushr8h(arm64_emit_t* e, int vd, int vn, int sh)  { em_put(e, 0x6F000400u | ((uint32_t)(32 - sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_sshr8h(arm64_emit_t* e, int vd, int vn, int sh)  { em_put(e, 0x4F000400u | ((uint32_t)(32 - sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_ext16b(arm64_emit_t* e, int vd, int vn, int vm, int imm4) {
    em_put(e, 0x6E000000u | ((uint32_t)vm << 16) | ((uint32_t)(imm4 & 15) << 11) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_ins_h_gpr(arm64_emit_t* e, int vd, int lane, int rn) {
    em_put(e, 0x4E021C00u | ((uint32_t)(lane & 7) << 18) | ((uint32_t)rn << 5) | (uint32_t)vd);
}
static inline void em_umov_h_gpr(arm64_emit_t* e, int rd, int vn, int lane) {
    /* UMOV Wd, Vn.H[lane] (llvm-objdump verified) */
    uint32_t imm5 = (uint32_t)(((lane & 7) << 2) | 2);
    em_put(e, 0x0E003C00u | (imm5 << 16) | ((uint32_t)(vn & 31) << 5) | (uint32_t)(rd & 31));
}
static inline void em_cmeq16b(arm64_emit_t* e, int vd, int vn, int vm) {
    em_put(e, 0x6E208C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_cmlt16b_zero(arm64_emit_t* e, int vd, int vn) {
    em_put(e, 0x4E20A800u | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_dup2d_gpr(arm64_emit_t* e, int vd, int rn) {
    em_put(e, 0x4E080C00u | ((uint32_t)(rn & 31) << 5) | (uint32_t)(vd & 31));
}
static inline void em_addp16b(arm64_emit_t* e, int vd, int vn, int vm) {
    em_put(e, 0x4E20BC00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_fcvtl_2d_2s(arm64_emit_t* e, int vd, int vn) {
    em_put(e, 0x0E617800u | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_fcvtn_2s_2d(arm64_emit_t* e, int vd, int vn) {
    em_put(e, 0x0E616800u | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_sxtl_2d_2s(arm64_emit_t* e, int vd, int vn) {
    em_put(e, 0x0F20A400u | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_scvtf2d(arm64_emit_t* e, int vd, int vn) {
    em_put(e, 0x4E61D800u | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_ushr2d(arm64_emit_t* e, int vd, int vn, int sh) {
    em_put(e, 0x6F000400u | ((uint32_t)(128 - sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_shl2d(arm64_emit_t* e, int vd, int vn, int sh) {
    em_put(e, 0x4F005400u | ((uint32_t)(64 + sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd);
}
static inline void em_sbc32(arm64_emit_t* e, int s, int rd, int rn, int rm) {
    em_put(e, (s ? 0x7A000000u : 0x5A000000u) | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static inline void em_adc32(arm64_emit_t* e, int s, int rd, int rn, int rm) {
    em_put(e, (s ? 0x3A000000u : 0x1A000000u) | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static inline void em_clear_bit0_32(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x121F7800u | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static inline void em_and_bit0_32(arm64_emit_t* e, int rd, int rn) {
    em_put(e, 0x12000000u | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static inline void em_sxtw(arm64_emit_t* e, int xd, int wn) {
    em_put(e, 0x93407C00u | ((uint32_t)wn << 5) | (uint32_t)xd);
}

static inline void em_add4s(arm64_emit_t* e, int vd, int vn, int vm)   { em_put(e, 0x4EA08400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_sub4s(arm64_emit_t* e, int vd, int vn, int vm)   { em_put(e, 0x6EA08400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_cmeq4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x6EA08C00u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_cmgt4s(arm64_emit_t* e, int vd, int vn, int vm)  { em_put(e, 0x4EA03400u | ((uint32_t)vm << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_shl4s(arm64_emit_t* e, int vd, int vn, int sh)   { em_put(e, 0x4F205400u | ((uint32_t)(sh & 31) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_ushr4s(arm64_emit_t* e, int vd, int vn, int sh)  { em_put(e, 0x6F000400u | ((uint32_t)(64 - sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_sshr4s(arm64_emit_t* e, int vd, int vn, int sh)  { em_put(e, 0x4F000400u | ((uint32_t)(64 - sh) << 16) | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_scvtf4s(arm64_emit_t* e, int vd, int vn)         { em_put(e, 0x4E21D800u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcvtzs4s(arm64_emit_t* e, int vd, int vn)        { em_put(e, 0x4EA1B800u | ((uint32_t)vn << 5) | (uint32_t)vd); }
static inline void em_fcvtns4s(arm64_emit_t* e, int vd, int vn)        { em_put(e, 0x4E21A800u | ((uint32_t)vn << 5) | (uint32_t)vd); }

/* ============================================================================
 * Arena State & Lock-Free 64-Bit Packed LUT
 *   entry = ((epoch8 & 0xFF) << 56) | ((off_words & 0xFFFFFF) << 32) | eip
 *   Single 64-bit aligned atomic load -> 100% torn-read-free across cores!
 * ============================================================================ */
#if defined(__aarch64__) && !defined(_WIN32)

typedef uint32_t (*skyrecom_jit_enter_fn_t)(
    void* block_code,
    SKYRECOM_CPU_CONTEXT* ctx,
    uintptr_t mem_base,
    uint32_t* io_eflags,
    void* jit_lut_base,
    uint32_t epoch_8bit,
    void* rx_base
);

static pthread_mutex_t s_jit_mutex = PTHREAD_MUTEX_INITIALIZER;
static ZydisDecoder    s_jit_decoder;
static int             s_jit_initialized = 0;
static int             s_jit_available   = 0;
static int             s_jit_alloc_mode  = 0;

static uint8_t*        s_rx_base         = NULL;
static uint8_t*        s_rw_base         = NULL;
static uint32_t        s_arena_words     = 0u; /* Next free 32-bit word index in arena */
static uint32_t        s_arena_cap_words = JIT_ARENA_SIZE / 4u;

static uint32_t        s_enter_stub_w    = 0u;
static uint32_t        s_exit_stub_w     = 0u;
static uint32_t        s_dispatch_stub_w = 0u;
static uint32_t        s_ccall_tramp_w   = 0u;

static uint32_t        s_jit_epoch       = 1u;
static uint64_t        s_jit_lut[JIT_LUT_SIZE] __attribute__((aligned(64)));

/* Direct Branch Backpatching Table (guarded by s_jit_mutex, ARMv8 CMODX-safe NOP -> B) */
#define JIT_BP_BUCKETS   16384u
#define JIT_BP_MASK      (JIT_BP_BUCKETS - 1u)
#define JIT_BP_MAX_NODES 131072u
#define JIT_BP_NONE      0xFFFFFFFFu

typedef struct {
    uint32_t target_va;
    uint32_t site_w; /* Bit 31: 1 = BL target_w (0x94000000), 0 = B target_w (0x14000000) */
    uint32_t next;
} jit_bp_node_t;

typedef struct {
    uint32_t target_va;
    uint32_t rel_pos;
    uint8_t  is_bl;
} jit_bp_pending_t;

typedef struct {
    jit_bp_pending_t items[12];
    uint32_t         count;
} jit_bp_local_t;

static uint32_t      s_bp_epoch = 0u;
static uint32_t      s_bp_head[JIT_BP_BUCKETS];
static jit_bp_node_t s_bp_nodes[JIT_BP_MAX_NODES];
static uint32_t      s_bp_node_count = 0u;

/* Cached hot Win32 core bridge pointers & canonical thunk VAs for zero-exit inline fast-paths */
static int           s_hot_br_resolved   = 0;
static recomp_func_t s_fn_tls_get_value  = NULL;
static recomp_func_t s_fn_enter_cs       = NULL;
static recomp_func_t s_fn_leave_cs       = NULL;
static recomp_func_t s_fn_get_cur_tid    = NULL;
static recomp_func_t s_fn_get_last_err   = NULL;
static recomp_func_t s_fn_set_last_err   = NULL;
static recomp_func_t s_fn_inter_inc      = NULL;
static recomp_func_t s_fn_inter_dec      = NULL;
static recomp_func_t s_fn_inter_xadd     = NULL;
static recomp_func_t s_fn_inter_cmpxchg  = NULL;
static recomp_func_t s_fn_heap_alloc     = NULL;
static recomp_func_t s_fn_heap_free      = NULL;
static recomp_func_t s_fn_heap_realloc   = NULL;
static recomp_func_t s_fn_heap_size      = NULL;
static recomp_func_t s_fn_get_proc_heap  = NULL;
static uint32_t      s_va_tls_get_value  = 0u;

/* Direct zero-exit C helpers called via BL s_ccall_tramp_w (preserves full JIT frame + 16-entry RAS!) */
static uint32_t jit_ccall_heap_alloc(uint32_t hHeap, uint32_t dwFlags, uint32_t dwBytes) {
    uint32_t res = skyrecom_heap_alloc(hHeap, dwFlags, dwBytes);
    if (__builtin_expect(res == 0u, 0)) skyrecom_set_last_error(8u);
    return res;
}
static uint32_t jit_ccall_heap_free(uint32_t hHeap, uint32_t dwFlags, uint32_t lpMem) {
    BOOL res = skyrecom_heap_free(hHeap, dwFlags, lpMem);
    if (__builtin_expect(!res, 0)) skyrecom_set_last_error(87u);
    return res ? 1u : 0u;
}
static uint32_t jit_ccall_heap_realloc(uint32_t hHeap, uint32_t dwFlags, uint32_t lpMem, uint32_t dwBytes) {
    uint32_t res = skyrecom_heap_realloc(hHeap, dwFlags, lpMem, dwBytes);
    if (__builtin_expect(res == 0u, 0)) skyrecom_set_last_error(8u);
    return res;
}
static uint32_t jit_ccall_heap_size(uint32_t hHeap, uint32_t dwFlags, uint32_t lpMem) {
    return skyrecom_heap_size(hHeap, dwFlags, lpMem);
}

static void jit_bp_reset_locked(uint32_t epoch8) {
    memset(s_bp_head, 0xFF, sizeof(s_bp_head));
    s_bp_node_count = 0u;
    s_bp_epoch = epoch8;
}

static inline uint32_t jit_bp_hash(uint32_t va) {
    return ((va * 0x9E3779B1u) >> 18) & JIT_BP_MASK;
}

static void jit_bp_add_locked(uint32_t target_va, uint32_t site_w, uint32_t epoch8) {
    if (s_bp_epoch != epoch8) jit_bp_reset_locked(epoch8);
    if (s_bp_node_count >= JIT_BP_MAX_NODES) return;
    uint32_t idx = s_bp_node_count++;
    uint32_t b   = jit_bp_hash(target_va);
    s_bp_nodes[idx].target_va = target_va;
    s_bp_nodes[idx].site_w    = site_w;
    s_bp_nodes[idx].next      = s_bp_head[b];
    s_bp_head[b]              = idx;
}

static void jit_resolve_hot_win32_locked(void) {
    if (!s_hot_br_resolved) {
        s_fn_tls_get_value = skyrecom_win32_find_core_bridge("TlsGetValue");
        s_fn_enter_cs      = skyrecom_win32_find_core_bridge("EnterCriticalSection");
        s_fn_leave_cs      = skyrecom_win32_find_core_bridge("LeaveCriticalSection");
        s_fn_get_cur_tid   = skyrecom_win32_find_core_bridge("GetCurrentThreadId");
        s_fn_get_last_err  = skyrecom_win32_find_core_bridge("GetLastError");
        s_fn_set_last_err  = skyrecom_win32_find_core_bridge("SetLastError");
        s_fn_inter_inc     = skyrecom_win32_find_core_bridge("InterlockedIncrement");
        s_fn_inter_dec     = skyrecom_win32_find_core_bridge("InterlockedDecrement");
        s_fn_inter_xadd    = skyrecom_win32_find_core_bridge("InterlockedExchangeAdd");
        s_fn_inter_cmpxchg = skyrecom_win32_find_core_bridge("InterlockedCompareExchange");
        s_fn_heap_alloc    = skyrecom_win32_find_core_bridge("HeapAlloc");
        s_fn_heap_free     = skyrecom_win32_find_core_bridge("HeapFree");
        s_fn_heap_realloc  = skyrecom_win32_find_core_bridge("HeapReAlloc");
        s_fn_heap_size     = skyrecom_win32_find_core_bridge("HeapSize");
        s_fn_get_proc_heap = skyrecom_win32_find_core_bridge("GetProcessHeap");
        s_hot_br_resolved  = 1;
    }
    if (s_va_tls_get_value == 0u && s_fn_tls_get_value != NULL) {
        uint32_t va = skyrecom_win32_resolve_import_va("KERNEL32.dll", "TlsGetValue", 0u, 0);
        if (va != 0u) s_va_tls_get_value = va;
    }
}

/* Stats */
static uint64_t        s_stat_blocks     = 0u;
static uint64_t        s_stat_insns      = 0u;
static uint64_t        s_stat_entries    = 0u;
static uint64_t        s_stat_chains     = 0u;

static inline uint32_t jit_lut_set_idx(uint32_t eip) {
    return ((eip * 0x9E3779B1u) >> (32u - JIT_LUT_SET_BITS)) & JIT_LUT_SET_MASK;
}

static inline void jit_flush_icache(uint32_t start_word, uint32_t word_count) {
    size_t off = (size_t)start_word * 4u;
    size_t len = (size_t)word_count * 4u;
    if (s_rw_base != s_rx_base) {
        __builtin___clear_cache((char*)(s_rw_base + off), (char*)(s_rw_base + off + len));
    }
    __builtin___clear_cache((char*)(s_rx_base + off), (char*)(s_rx_base + off + len));
}

/* Backpatch all waiting NOP->B and BL->BL sites targeting entry_eip (MUST run AFTER target icache flush!) */
static void jit_bp_patch_target_locked(uint32_t target_va, uint32_t target_w, uint32_t epoch8) {
    if (s_bp_epoch != epoch8) return;
    uint32_t b = jit_bp_hash(target_va);
    uint32_t* pp = &s_bp_head[b];
    uint32_t* rw32 = (uint32_t*)s_rw_base;
    while (*pp != JIT_BP_NONE) {
        uint32_t idx = *pp;
        if (s_bp_nodes[idx].target_va == target_va) {
            uint32_t raw_site = s_bp_nodes[idx].site_w;
            uint32_t site_w = raw_site & 0x7FFFFFFFu;
            uint32_t opcode = (raw_site & 0x80000000u) ? 0x94000000u : 0x14000000u;
            int32_t rel = (int32_t)target_w - (int32_t)site_w;
            uint32_t b_insn = opcode | ((uint32_t)rel & 0x03FFFFFFu);
            __atomic_store_n(&rw32[site_w], b_insn, __ATOMIC_RELEASE);
            jit_flush_icache(site_w, 1u);
            s_stat_chains++;
            *pp = s_bp_nodes[idx].next;
        } else {
            pp = &s_bp_nodes[idx].next;
        }
    }
}

/* Lookup word offset in 4-way set-associative s_jit_lut; returns 0 if miss */
static inline uint32_t jit_lut_lookup_word(uint32_t eip, uint32_t epoch8) {
    uint32_t base = jit_lut_set_idx(eip) * JIT_LUT_WAYS;
    for (uint32_t w = 0u; w < JIT_LUT_WAYS; ++w) {
        uint64_t entry = __atomic_load_n(&s_jit_lut[base + w], __ATOMIC_ACQUIRE);
        if ((uint32_t)entry == eip && ((uint32_t)(entry >> 56) & 0xFFu) == epoch8) {
            return (uint32_t)((entry >> 32) & 0xFFFFFFu);
        }
    }
    return 0u;
}

static inline void jit_lut_insert_locked(uint32_t eip, uint32_t block_base_w, uint32_t epoch8) {
    uint32_t base = jit_lut_set_idx(eip) * JIT_LUT_WAYS;
    uint64_t packed = ((uint64_t)epoch8 << 56) | ((uint64_t)(block_base_w & 0xFFFFFFu) << 32) | (uint64_t)eip;
    uint32_t victim = JIT_LUT_WAYS;
    for (uint32_t w = 0u; w < JIT_LUT_WAYS; ++w) {
        uint64_t ent = s_jit_lut[base + w];
        if ((uint32_t)ent == eip) {
            __atomic_store_n(&s_jit_lut[base + w], packed, __ATOMIC_RELEASE);
            return;
        }
        if (victim == JIT_LUT_WAYS && (ent == 0u || ((uint32_t)(ent >> 56) & 0xFFu) != epoch8)) {
            victim = w;
        }
    }
    if (victim >= JIT_LUT_WAYS) victim = (uint32_t)(s_stat_blocks & (JIT_LUT_WAYS - 1u));
    __atomic_store_n(&s_jit_lut[base + victim], packed, __ATOMIC_RELEASE);
}

/* Emit inline 4-way set-associative s_jit_lut probe for target VA in w0.
 * On HIT: falls through with native ARM64 RX address in x11.
 * On MISS: jumps to the two placeholder branch indices returned in out_miss1 / out_miss2 (CC_NE). */
static void emit_lut_probe_4way(arm64_emit_t* e, uint32_t* out_miss1, uint32_t* out_miss2) {
    em_mov_imm32(e, R9, 0x9E3779B1u);
    em_mul32(e, R9, R0, R9);
    em_lsr32_imm(e, R9, R9, (int)(32u - JIT_LUT_SET_BITS));
    em_add_reg(e, 1, 0, R9, R_LUT, R9, 0, 5); /* x9 = &s_jit_lut[set_idx * 4] (32-B half-line) */

    uint32_t hit_br[3];
    for (uint32_t w = 0u; w < 3u; ++w) {
        em_ldr_x_uoff(e, R11, R9, w * 8u);
        em_sub_reg(e, 0, 1, RZR, R11, R0, 0, 0);
        uint32_t next_w = e->pos; em_bcond(e, CC_NE, 0);
        em_ubfm64(e, R12, R11, 56, 63);
        em_sub_reg(e, 0, 1, RZR, R12, R_EPOCH, 0, 0);
        hit_br[w] = e->pos; em_bcond(e, CC_EQ, 0);
        uint32_t nw_lbl = e->pos;
        e->buf[next_w] = 0x54000000u | ((((uint32_t)(nw_lbl - next_w)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
    }
    /* Way 3 (last way) */
    em_ldr_x_uoff(e, R11, R9, 24u);
    em_sub_reg(e, 0, 1, RZR, R11, R0, 0, 0);
    *out_miss1 = e->pos; em_bcond(e, CC_NE, 0);
    em_ubfm64(e, R12, R11, 56, 63);
    em_sub_reg(e, 0, 1, RZR, R12, R_EPOCH, 0, 0);
    *out_miss2 = e->pos; em_bcond(e, CC_NE, 0);

    uint32_t hit_lbl = e->pos;
    for (uint32_t w = 0u; w < 3u; ++w) {
        e->buf[hit_br[w]] = 0x54000000u | ((((uint32_t)(hit_lbl - hit_br[w])) & 0x7FFFFu) << 5) | (uint32_t)CC_EQ;
    }
    em_ubfm64(e, R11, R11, 32, 55);
    em_add_reg(e, 1, 0, R11, R_RXBASE, R11, 0, 2);
}

/* ============================================================================
 * Shared ARM64 Enter / Exit / Fast-Dispatch Stubs
 * ============================================================================ */
static void jit_emit_shared_stubs(void) {
    arm64_emit_t e;
    e.buf      = (uint32_t*)s_rw_base;
    e.pos      = 0u;
    e.cap      = 256u;
    e.overflow = 0;

    /* 1. Enter stub (word 0):
     *    x0=block_code, x1=ctx, x2=mem_base, x3=io_eflags, x4=jit_lut, w5=epoch10, x6=rx_base
     *    Host frame (416 B): [0..111] saved callee regs + io_eflags ptr,
     *                        [112..367] 16-entry circular shadow return stack {guest_ret_eip, host_ret_pc},
     *                        [368..415] scratch save area for zero-exit direct C-call stub (x14..x17, x30) */
    s_enter_stub_w = e.pos;
    em_sub_imm(&e, 1, 0, RZR, RZR, 416u, 0); /* sub sp, sp, #416 */
    em_stp64(&e, R19, R20, RZR, 0);
    em_stp64(&e, R21, R22, RZR, 16);
    em_stp64(&e, R23, R24, RZR, 32);
    em_stp64(&e, R25, R26, RZR, 48);
    em_stp64(&e, R27, R28, RZR, 64);
    em_stp64(&e, R29, R30, RZR, 80);
    em_str_x_uoff(&e, R3, RZR, 96u);         /* save io_eflags ptr */
    /* Zero all 16 shadow return stack slots once per JIT entry (~4 ns) so RET never matches stale stack */
    for (int s = 0; s < 16; ++s) {
        em_stp64(&e, RZR, RZR, RZR, 112 + s * 16);
    }

    em_mov_reg(&e, 1, R_CTX,    R1);         /* x27 = ctx */
    em_mov_reg(&e, 1, R_MEM,    R2);         /* x28 = mem_base */
    em_ldr_w_uoff(&e, R_EFLAGS, R3, 0u);     /* w14 = *io_eflags */
    em_mov_reg(&e, 1, R_LUT,    R4);         /* x15 = jit_lut_base */
    em_mov_reg(&e, 0, R_EPOCH,  R5);         /* w16 = epoch10 */
    em_movz(&e, 0, R17, 0u, 0);              /* w17 = 0 (16-entry shadow RAS ring index) */
    em_mov_reg(&e, 1, R_RXBASE, R6);         /* x29 = rx_base */

    /* Load all 8 guest GPRs from ctx->r_eax..r_edi (offsets 0x00..0x1C) */
    em_ldp32(&e, G_EAX, G_ECX, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_eax));
    em_ldp32(&e, G_EDX, G_EBX, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_edx));
    em_ldp32(&e, G_ESP, G_EBP, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_esp));
    em_ldp32(&e, G_ESI, G_EDI, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_esi));

    /* Load all 8 guest XMM registers into NEON q0..q7 */
    uint32_t xmm_off = (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, xmm);
    for (int i = 0; i < 8; ++i) {
        em_ldr_q_uoff(&e, i, R_CTX, xmm_off + (uint32_t)i * 16u);
    }
    em_br(&e, R0);

    /* 2. Exit stub (entered with w0 = next_eip): store state & return w0 to C */
    s_exit_stub_w = e.pos;
    em_stp32(&e, G_EAX, G_ECX, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_eax));
    em_stp32(&e, G_EDX, G_EBX, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_edx));
    em_stp32(&e, G_ESP, G_EBP, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_esp));
    em_stp32(&e, G_ESI, G_EDI, R_CTX, (int)offsetof(SKYRECOM_CPU_CONTEXT, r_esi));
    for (int i = 0; i < 8; ++i) {
        em_str_q_uoff(&e, i, R_CTX, xmm_off + (uint32_t)i * 16u);
    }
    em_ldr_x_uoff(&e, R3, RZR, 96u);         /* restore io_eflags ptr */
    em_str_w_uoff(&e, R_EFLAGS, R3, 0u);     /* *io_eflags = w14 */
    em_ldp64(&e, R19, R20, RZR, 0);
    em_ldp64(&e, R21, R22, RZR, 16);
    em_ldp64(&e, R23, R24, RZR, 32);
    em_ldp64(&e, R25, R26, RZR, 48);
    em_ldp64(&e, R27, R28, RZR, 64);
    em_ldp64(&e, R29, R30, RZR, 80);
    em_add_imm(&e, 1, 0, RZR, RZR, 416u, 0); /* add sp, sp, #416 */
    em_ret(&e);

    /* 3. Fast Lock-Free 4-Way Dispatch Stub (entered with w0 = target_eip):
     *    Probes 4-way set-associative s_jit_lut -> chains or exits! */
    s_dispatch_stub_w = e.pos;
    uint32_t dmiss1 = 0u, dmiss2 = 0u;
    emit_lut_probe_4way(&e, &dmiss1, &dmiss2);
    em_br(&e, R11);
    uint32_t dmiss_lbl = e.pos;
    e.buf[dmiss1] = 0x54000000u | ((((uint32_t)(dmiss_lbl - dmiss1)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
    e.buf[dmiss2] = 0x54000000u | ((((uint32_t)(dmiss_lbl - dmiss2)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
    em_b(&e, (int32_t)s_exit_stub_w - (int32_t)e.pos);

    /* 4. Zero-Exit Direct C-Call Trampoline (entered via BL with x8=fn, w0..w3=args):
     *    Calls native ARM64 C helper (HeapAlloc/HeapFree/HeapReAlloc/HeapSize) directly,
     *    storing w0 -> G_EAX while keeping ALL guest GPRs, XMM0..7, AND the 16-entry RAS stack intact! */
    s_ccall_tramp_w = e.pos;
    em_stp64(&e, R14, R15, RZR, 368);
    em_stp64(&e, R16, R17, RZR, 384);
    em_str_x_uoff(&e, R30, RZR, 400u);
    for (int i = 0; i < 8; ++i) {
        em_str_q_uoff(&e, i, R_CTX, xmm_off + (uint32_t)i * 16u);
    }
    em_blr(&e, R8);
    em_mov_reg(&e, 0, G_EAX, R0);
    for (int i = 0; i < 8; ++i) {
        em_ldr_q_uoff(&e, i, R_CTX, xmm_off + (uint32_t)i * 16u);
    }
    em_ldr_x_uoff(&e, R30, RZR, 400u);
    em_ldp64(&e, R16, R17, RZR, 384);
    em_ldp64(&e, R14, R15, RZR, 368);
    em_ret(&e);

    /* Align first block start to 192 words (768 bytes) so valid off_words is always >= 192 */
    while (e.pos < 192u) em_put(&e, 0xD503201Fu); /* NOP */
    s_arena_words = e.pos;
    jit_flush_icache(0u, s_arena_words);
}

/* ============================================================================
 * Codegen Helpers: Guest Register Mapping, EA, Operands, EFLAGS
 * ============================================================================ */
static int map_gpr32(ZydisRegister r) {
    switch (r) {
        case ZYDIS_REGISTER_EAX: return G_EAX;
        case ZYDIS_REGISTER_ECX: return G_ECX;
        case ZYDIS_REGISTER_EDX: return G_EDX;
        case ZYDIS_REGISTER_EBX: return G_EBX;
        case ZYDIS_REGISTER_ESP: return G_ESP;
        case ZYDIS_REGISTER_EBP: return G_EBP;
        case ZYDIS_REGISTER_ESI: return G_ESI;
        case ZYDIS_REGISTER_EDI: return G_EDI;
        default: return -1;
    }
}

static int map_xmm(ZydisRegister r) {
    if (r >= ZYDIS_REGISTER_XMM0 && r <= ZYDIS_REGISTER_XMM7) {
        return (int)(r - ZYDIS_REGISTER_XMM0);
    }
    return -1;
}

/* Read any 8/16/32-bit guest GPR into dst_w (zero-extended for 8/16-bit). Returns 1 on ok. */
static int emit_read_gpr(arm64_emit_t* e, ZydisRegister r, int dst_w) {
    int g = map_gpr32(r);
    if (g >= 0) {
        if (dst_w != g) em_mov_reg(e, 0, dst_w, g);
        return 1;
    }
    switch (r) {
        case ZYDIS_REGISTER_AX: em_ubfm32(e, dst_w, G_EAX, 0, 15); return 1;
        case ZYDIS_REGISTER_CX: em_ubfm32(e, dst_w, G_ECX, 0, 15); return 1;
        case ZYDIS_REGISTER_DX: em_ubfm32(e, dst_w, G_EDX, 0, 15); return 1;
        case ZYDIS_REGISTER_BX: em_ubfm32(e, dst_w, G_EBX, 0, 15); return 1;
        case ZYDIS_REGISTER_SP: em_ubfm32(e, dst_w, G_ESP, 0, 15); return 1;
        case ZYDIS_REGISTER_BP: em_ubfm32(e, dst_w, G_EBP, 0, 15); return 1;
        case ZYDIS_REGISTER_SI: em_ubfm32(e, dst_w, G_ESI, 0, 15); return 1;
        case ZYDIS_REGISTER_DI: em_ubfm32(e, dst_w, G_EDI, 0, 15); return 1;
        case ZYDIS_REGISTER_AL: em_ubfm32(e, dst_w, G_EAX, 0, 7);  return 1;
        case ZYDIS_REGISTER_CL: em_ubfm32(e, dst_w, G_ECX, 0, 7);  return 1;
        case ZYDIS_REGISTER_DL: em_ubfm32(e, dst_w, G_EDX, 0, 7);  return 1;
        case ZYDIS_REGISTER_BL: em_ubfm32(e, dst_w, G_EBX, 0, 7);  return 1;
        case ZYDIS_REGISTER_AH: em_ubfm32(e, dst_w, G_EAX, 8, 15); return 1;
        case ZYDIS_REGISTER_CH: em_ubfm32(e, dst_w, G_ECX, 8, 15); return 1;
        case ZYDIS_REGISTER_DH: em_ubfm32(e, dst_w, G_EDX, 8, 15); return 1;
        case ZYDIS_REGISTER_BH: em_ubfm32(e, dst_w, G_EBX, 8, 15); return 1;
        default: return 0;
    }
}

/* Write src_w into any 8/16/32-bit guest GPR (preserving upper/sibling bits). Returns 1 on ok. */
static int emit_write_gpr(arm64_emit_t* e, ZydisRegister r, int src_w) {
    int g = map_gpr32(r);
    if (g >= 0) {
        if (g != src_w) em_mov_reg(e, 0, g, src_w);
        return 1;
    }
    switch (r) {
        case ZYDIS_REGISTER_AX: em_bfi32(e, G_EAX, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_CX: em_bfi32(e, G_ECX, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_DX: em_bfi32(e, G_EDX, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_BX: em_bfi32(e, G_EBX, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_SP: em_bfi32(e, G_ESP, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_BP: em_bfi32(e, G_EBP, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_SI: em_bfi32(e, G_ESI, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_DI: em_bfi32(e, G_EDI, src_w, 0, 16); return 1;
        case ZYDIS_REGISTER_AL: em_bfi32(e, G_EAX, src_w, 0, 8);  return 1;
        case ZYDIS_REGISTER_CL: em_bfi32(e, G_ECX, src_w, 0, 8);  return 1;
        case ZYDIS_REGISTER_DL: em_bfi32(e, G_EDX, src_w, 0, 8);  return 1;
        case ZYDIS_REGISTER_BL: em_bfi32(e, G_EBX, src_w, 0, 8);  return 1;
        case ZYDIS_REGISTER_AH: em_bfi32(e, G_EAX, src_w, 8, 8);  return 1;
        case ZYDIS_REGISTER_CH: em_bfi32(e, G_ECX, src_w, 8, 8);  return 1;
        case ZYDIS_REGISTER_DH: em_bfi32(e, G_EDX, src_w, 8, 8);  return 1;
        case ZYDIS_REGISTER_BH: em_bfi32(e, G_EBX, src_w, 8, 8);  return 1;
        default: return 0;
    }
}

/* Compute guest 32-bit EA into dst_w (zero-extended into 64-bit x_dst). Uses R8 as scratch! */
static int emit_calc_ea(arm64_emit_t* e, const ZydisDecodedOperand* op, int include_seg, int dst_w) {
    if (op->type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
    int has_val = 0;

    if (op->mem.base != ZYDIS_REGISTER_NONE) {
        int bg = map_gpr32(op->mem.base);
        if (bg < 0) return 0;
        em_mov_reg(e, 0, dst_w, bg);
        has_val = 1;
    }
    if (op->mem.index != ZYDIS_REGISTER_NONE) {
        int ig = map_gpr32(op->mem.index);
        if (ig < 0) return 0;
        int sh = (op->mem.scale == 8u) ? 3 : ((op->mem.scale == 4u) ? 2 : ((op->mem.scale == 2u) ? 1 : 0));
        if (!has_val) {
            em_lsl32_imm(e, dst_w, ig, sh);
            has_val = 1;
        } else {
            em_add_reg(e, 0, 0, dst_w, dst_w, ig, 0, sh);
        }
    }
    if (op->mem.disp.has_displacement && op->mem.disp.value != 0) {
        int32_t disp = (int32_t)op->mem.disp.value;
        if (!has_val) {
            em_mov_imm32(e, dst_w, (uint32_t)disp);
            has_val = 1;
        } else if (disp > 0 && disp < 4096) {
            em_add_imm(e, 0, 0, dst_w, dst_w, (uint32_t)disp, 0);
        } else if (disp < 0 && disp > -4096) {
            em_sub_imm(e, 0, 0, dst_w, dst_w, (uint32_t)(-disp), 0);
        } else {
            em_mov_imm32(e, R8, (uint32_t)disp);
            em_add_reg(e, 0, 0, dst_w, dst_w, R8, 0, 0);
        }
    }
    if (!has_val) {
        em_movz(e, 0, dst_w, 0, 0);
    }
    if (include_seg) {
        if (op->mem.segment == ZYDIS_REGISTER_FS) {
            em_ldr_w_uoff(e, R8, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fs_base));
            em_add_reg(e, 0, 0, dst_w, dst_w, R8, 0, 0);
        } else if (op->mem.segment == ZYDIS_REGISTER_GS) {
            em_ldr_w_uoff(e, R8, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, gs_base));
            em_add_reg(e, 0, 0, dst_w, dst_w, R8, 0, 0);
        }
    }
    return 1;
}

/* Zero-copy EA helper: returns pinned GPR directly when operand is pure [base] (zero disp/index/seg),
 * else computes EA into scratch_w and returns scratch_w (or -1 on error). */
static inline int emit_get_ea_reg(arm64_emit_t* e, const ZydisDecodedOperand* op, int include_seg, int scratch_w) {
    if (op->type != ZYDIS_OPERAND_TYPE_MEMORY) return -1;
    if (op->mem.base != ZYDIS_REGISTER_NONE &&
        op->mem.index == ZYDIS_REGISTER_NONE &&
        (!op->mem.disp.has_displacement || op->mem.disp.value == 0) &&
        (!include_seg || (op->mem.segment != ZYDIS_REGISTER_FS && op->mem.segment != ZYDIS_REGISTER_GS))) {
        int bg = map_gpr32(op->mem.base);
        if (bg >= 0) return bg;
    }
    return emit_calc_ea(e, op, include_seg, scratch_w) ? scratch_w : -1;
}

/* Read integer operand (8/16/32) into dst_w. Uses R8/R9 as scratch if memory. */
static int emit_read_op(arm64_emit_t* e, const ZydisDecodedOperand* op, uint32_t bits, int dst_w) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return emit_read_gpr(e, op->reg.value, dst_w);
    }
    if (op->type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
        uint32_t v = (bits == 8u) ? ((uint32_t)op->imm.value.u & 0xFFu)
                   : ((bits == 16u) ? ((uint32_t)op->imm.value.u & 0xFFFFu)
                   : (uint32_t)(int32_t)op->imm.value.s);
        em_mov_imm32(e, dst_w, v);
        return 1;
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        int ea_r = emit_get_ea_reg(e, op, 1, R9);
        if (ea_r < 0) return 0;
        if (bits == 8u)       em_ldrb_reg(e, dst_w, R_MEM, ea_r);
        else if (bits == 16u) em_ldrh_reg(e, dst_w, R_MEM, ea_r);
        else                  em_ldr32_reg(e, dst_w, R_MEM, ea_r);
        return 1;
    }
    return 0;
}

static int emit_write_op(arm64_emit_t* e, const ZydisDecodedOperand* op, uint32_t bits, int src_w) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return emit_write_gpr(e, op->reg.value, src_w);
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        int ea_r = emit_get_ea_reg(e, op, 1, R9);
        if (ea_r < 0) return 0;
        if (bits == 8u)       em_strb_reg(e, src_w, R_MEM, ea_r);
        else if (bits == 16u) em_strh_reg(e, src_w, R_MEM, ea_r);
        else                  em_str32_reg(e, src_w, R_MEM, ea_r);
        return 1;
    }
    return 0;
}

/* Materialize ARM64 NZCV (+ R_PF_RES) into canonical x86 EFLAGS in R_EFLAGS (w14).
 * Preserves DF (0x400), sets RES (0x002), exact CF/PF/ZF/SF/OF. Uses R10/R11 scratch. */
static void emit_materialize_eflags(arm64_emit_t* e, int* flags_mode) {
    int mode = *flags_mode;
    if (mode == FLAGS_IN_W14) return;

    if (mode == FLAGS_ARM64_INC) {
        /* Preserve DF (0x400) AND CF (0x001) */
        em_mov_imm32(e, R10, 0x0401u);
        em_and_reg(e, 0, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
        em_mov_imm32(e, R10, 0x0002u);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
    } else {
        /* Preserve DF (0x400), set RES (0x002) */
        em_mov_imm32(e, R10, 0x0400u);
        em_and_reg(e, 0, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
        em_mov_imm32(e, R10, 0x0002u);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
    }

    if (mode == FLAGS_ARM64_FCMP) {
        /* Unordered (VS): ZF|PF|CF (0x45); EQ: ZF (0x40); MI (LT): CF (0x01); GT: 0 */
        em_cset32(e, R10, CC_MI);
        em_cset32(e, R11, CC_EQ);
        em_orr_reg(e, 0, R10, R10, R11, 0, 6);
        em_mov_imm32(e, R11, 0x0045u);
        em_csel32(e, R10, R11, R10, CC_VS);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
        *flags_mode = FLAGS_IN_W14;
        return;
    }

    if (mode == FLAGS_ARM64_CMP) {
        em_cset32(e, R10, CC_LO); /* ARM64 C==0 => x86 CF==1 */
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
        em_cset32(e, R10, CC_VS);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
    } else if (mode == FLAGS_ARM64_ADD) {
        em_cset32(e, R10, CC_HS); /* ARM64 C==1 => x86 CF==1 */
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
        em_cset32(e, R10, CC_VS);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
    } else if (mode == FLAGS_ARM64_INC) {
        em_cset32(e, R10, CC_VS);
        em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
    }

    /* ZF (bit 6) and SF (bit 7) */
    em_cset32(e, R10, CC_EQ);
    em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 6);
    em_cset32(e, R10, CC_MI);
    em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 7);

    /* Exact PF (bit 2) from low 8 bits of R_PF_RES (even parity -> 1) */
    em_eor_reg(e, 0, R10, R_PF_RES, R_PF_RES, 1, 4);
    em_eor_reg(e, 0, R10, R10, R10, 1, 2);
    em_eor_reg(e, 0, R10, R10, R10, 1, 1);
    em_mvn_reg(e, 0, R10, R10);
    em_movz(e, 0, R11, 1u, 0);
    em_and_reg(e, 0, 0, R10, R10, R11, 0, 0);
    em_orr_reg(e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 2);

    *flags_mode = FLAGS_IN_W14;
}

/* Map x86 condition code (0..15) directly to ARM64 condition when flags are in NZCV.
 * Returns ARM64 cond (0..13), or -1 if must read from materialized R_EFLAGS (w14). */
static int map_x86_cc_to_arm64(int x86_cc, int flags_mode) {
    if (flags_mode == FLAGS_ARM64_CMP) {
        switch (x86_cc) {
            case 0x0: return CC_VS; /* O   */
            case 0x1: return CC_VC; /* NO  */
            case 0x2: return CC_LO; /* B   */
            case 0x3: return CC_HS; /* NB  */
            case 0x4: return CC_EQ; /* Z   */
            case 0x5: return CC_NE; /* NZ  */
            case 0x6: return CC_LS; /* BE  */
            case 0x7: return CC_HI; /* NBE */
            case 0x8: return CC_MI; /* S   */
            case 0x9: return CC_PL; /* NS  */
            case 0xC: return CC_LT; /* L   */
            case 0xD: return CC_GE; /* NL  */
            case 0xE: return CC_LE; /* LE  */
            case 0xF: return CC_GT; /* NLE */
            default:  return -1;    /* PF/NPF -> w14 */
        }
    }
    if (flags_mode == FLAGS_ARM64_ADD) {
        switch (x86_cc) {
            case 0x0: return CC_VS;
            case 0x1: return CC_VC;
            case 0x2: return CC_HS; /* CF=1 => C=1 */
            case 0x3: return CC_LO; /* CF=0 => C=0 */
            case 0x4: return CC_EQ;
            case 0x5: return CC_NE;
            case 0x8: return CC_MI;
            case 0x9: return CC_PL;
            case 0xC: return CC_LT;
            case 0xD: return CC_GE;
            case 0xE: return CC_LE;
            case 0xF: return CC_GT;
            default:  return -1;
        }
    }
    if (flags_mode == FLAGS_ARM64_LOGIC) {
        /* CF=0, OF=0 -> L==S, NL==NS, LE==(Z||S), NLE==(!Z&&!S) */
        switch (x86_cc) {
            case 0x4: return CC_EQ;
            case 0x5: return CC_NE;
            case 0x6: return CC_EQ; /* CF=0 => BE == Z */
            case 0x7: return CC_NE; /* CF=0 => NBE == NZ */
            case 0x8: return CC_MI;
            case 0x9: return CC_PL;
            case 0xC: return CC_MI; /* OF=0 => L == S */
            case 0xD: return CC_PL; /* OF=0 => NL == NS */
            case 0xE: return CC_LE; /* Note: ANDS sets V=0! So LE (Z || N!=0) == Z||N exact! */
            case 0xF: return CC_GT; /* V=0 => GT (!Z && N==0) == !Z&&!N exact! */
            default:  return -1;
        }
    }
    if (flags_mode == FLAGS_ARM64_FCMP) {
        /* 100% IEEE NaN-exact mapping of COMISS/UCOMISS to ARM64 FCMP! */
        switch (x86_cc) {
            case 0x2: return CC_LT; /* JB  (CF: a<b || NaN) */
            case 0x3: return CC_GE; /* JAE (!CF: a>=b, !NaN) */
            case 0x6: return CC_LE; /* JBE (CF||ZF: a<=b || NaN) */
            case 0x7: return CC_GT; /* JA  (!CF&&!ZF: a>b, !NaN) */
            case 0xA: return CC_VS; /* JP  (PF: NaN) */
            case 0xB: return CC_VC; /* JNP (!PF: !NaN) */
            default:  return -1;    /* JZ/JNZ after COMISS needs NaN-aware w14 */
        }
    }
    return -1;
}

/* Compute x86 condition (0..15) as 0/1 in dst_w. Uses R10/R11 scratch.
 * May materialize w14 ONLY if direct NZCV mapping isn't available! */
static void emit_eval_cc_to_reg(arm64_emit_t* e, int x86_cc, int* flags_mode, int dst_w) {
    int acc = map_x86_cc_to_arm64(x86_cc, *flags_mode);
    if (acc >= 0) {
        em_cset32(e, dst_w, acc);
        return;
    }
    emit_materialize_eflags(e, flags_mode);
    /* Read bit(s) from w14 */
    switch (x86_cc) {
        case 0x0: em_ubfm32(e, dst_w, R_EFLAGS, 11, 11); break; /* OF */
        case 0x1: em_ubfm32(e, dst_w, R_EFLAGS, 11, 11); em_movz(e, 0, R10, 1, 0); em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0); break;
        case 0x2: em_ubfm32(e, dst_w, R_EFLAGS, 0, 0);   break; /* CF */
        case 0x3: em_ubfm32(e, dst_w, R_EFLAGS, 0, 0);   em_movz(e, 0, R10, 1, 0); em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0); break;
        case 0x4: em_ubfm32(e, dst_w, R_EFLAGS, 6, 6);   break; /* ZF */
        case 0x5: em_ubfm32(e, dst_w, R_EFLAGS, 6, 6);   em_movz(e, 0, R10, 1, 0); em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0); break;
        case 0x6: /* CF || ZF */
            em_ubfm32(e, dst_w, R_EFLAGS, 0, 0);
            em_ubfm32(e, R10,   R_EFLAGS, 6, 6);
            em_orr_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        case 0x7: /* !CF && !ZF */
            em_ubfm32(e, dst_w, R_EFLAGS, 0, 0);
            em_ubfm32(e, R10,   R_EFLAGS, 6, 6);
            em_orr_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            em_movz(e, 0, R10, 1, 0);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        case 0x8: em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);   break; /* SF */
        case 0x9: em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);   em_movz(e, 0, R10, 1, 0); em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0); break;
        case 0xA: em_ubfm32(e, dst_w, R_EFLAGS, 2, 2);   break; /* PF */
        case 0xB: em_ubfm32(e, dst_w, R_EFLAGS, 2, 2);   em_movz(e, 0, R10, 1, 0); em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0); break;
        case 0xC: /* SF != OF */
            em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);
            em_ubfm32(e, R10,   R_EFLAGS, 11, 11);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        case 0xD: /* SF == OF */
            em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);
            em_ubfm32(e, R10,   R_EFLAGS, 11, 11);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            em_movz(e, 0, R10, 1, 0);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        case 0xE: /* ZF || (SF != OF) */
            em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);
            em_ubfm32(e, R10,   R_EFLAGS, 11, 11);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            em_ubfm32(e, R10,   R_EFLAGS, 6, 6);
            em_orr_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        case 0xF: /* !ZF && (SF == OF) */
            em_ubfm32(e, dst_w, R_EFLAGS, 7, 7);
            em_ubfm32(e, R10,   R_EFLAGS, 11, 11);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            em_ubfm32(e, R10,   R_EFLAGS, 6, 6);
            em_orr_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            em_movz(e, 0, R10, 1, 0);
            em_eor_reg(e, 0, dst_w, dst_w, R10, 0, 0);
            break;
        default: em_movz(e, 0, dst_w, 0, 0); break;
    }
}

/* Emit transfer to constant guest target VA (chains directly via B if already compiled,
 * otherwise emits CMODX-safe NOP backpatch slot + s_dispatch_stub_w fallback!) */
static void emit_jump_to_va(arm64_emit_t* e, uint32_t block_base_w, uint32_t target_va,
                            uint32_t self_eip, uint32_t epoch10, int allow_dispatch,
                            jit_bp_local_t* bp_local) {
    if (allow_dispatch) {
        if (target_va == self_eip) {
            /* Direct tight loop back to start of THIS block (1 cycle B!) */
            int32_t rel = -(int32_t)e->pos;
            em_b(e, rel);
            s_stat_chains++;
            return;
        }
        uint32_t target_w = jit_lut_lookup_word(target_va, epoch10);
        if (target_w != 0u) {
            int32_t cur_abs = (int32_t)(block_base_w + e->pos);
            em_b(e, (int32_t)target_w - cur_abs);
            s_stat_chains++;
            return;
        }
        if (bp_local && bp_local->count < 12u) {
            bp_local->items[bp_local->count].target_va = target_va;
            bp_local->items[bp_local->count].rel_pos   = e->pos;
            bp_local->items[bp_local->count].is_bl     = 0u;
            bp_local->count++;
            em_nop(e); /* ARMv8 CMODX-safe slot patched atomically to `B target_w` on compile */
        }
        em_mov_imm32(e, R0, target_va);
        em_b(e, (int32_t)s_dispatch_stub_w - (int32_t)(block_base_w + e->pos));
    } else {
        em_mov_imm32(e, R0, target_va);
        em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));
    }
}

/* Inline Win32 Fast-Paths (100% generic, bail cleanly to interpreter at ieip before side effects!) */
static void emit_inline_tls_get_value(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    /* [ESP] = dwTlsIndex (stdcall 1 arg); fast path for teb_va >= 0x10000 && idx < 64 */
    em_ldr32_reg(e, R10, R_MEM, G_ESP);
    em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, teb_va));
    em_lsr32_imm(e, R12, R11, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_sub_imm(e, 0, 1, RZR, R10, (uint32_t)WIN32_TLS_MINIMUM_AVAILABLE, 0);
    uint32_t bail2 = e->pos; em_bcond(e, CC_HS, 0);
    em_add_x_uxtw(e, R8, R_MEM, R11);
    em_str_w_uoff(e, RZR, R8, (uint32_t)offsetof(WIN32_TEB32, LastErrorValue));
    em_add_reg(e, 1, 0, R9, R8, R10, 0, 2); /* x9 = teb + idx*4 (w10 zero-ext) */
    em_ldr_w_uoff(e, G_EAX, R9, (uint32_t)offsetof(WIN32_TEB32, TlsSlots));
    em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
    uint32_t done_br = e->pos; em_b(e, 0);

    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail2] = 0x54000000u | ((((uint32_t)(bail_lbl - bail2)) & 0x7FFFFu) << 5) | (uint32_t)CC_HS;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));

    uint32_t done_lbl = e->pos;
    e->buf[done_br] = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
}

static void emit_inline_get_cur_tid(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, guest_tid));
    uint32_t bail1 = e->pos; em_cbz32(e, R10, 0);
    em_mov_reg(e, 0, G_EAX, R10);
    uint32_t done_br = e->pos; em_b(e, 0);

    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R10;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));

    uint32_t done_lbl = e->pos;
    e->buf[done_br] = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
}

static void emit_inline_enter_cs(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    /* [ESP] = lpCriticalSection (stdcall 1 arg); exact match to skyrecom_enter_critical_section */
    em_ldr32_reg(e, R10, R_MEM, G_ESP);
    em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, guest_tid));
    em_lsr32_imm(e, R12, R10, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_ubfm32(e, R12, R10, 0, 1);
    uint32_t bail2 = e->pos; em_cbnz32(e, R12, 0);
    uint32_t bail3 = e->pos; em_cbz32(e, R11, 0);

    em_add_x_uxtw(e, R8, R_MEM, R10);
    em_ldr_w_uoff(e, R12, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, OwningThread));
    em_sub_reg(e, 0, 1, RZR, R12, R11, 0, 0);
    uint32_t rec_br = e->pos; em_bcond(e, CC_EQ, 0);
    uint32_t bail4 = e->pos; em_cbnz32(e, R12, 0); /* Contended -> C spin/futex */

    /* Uncontended LL/SC ACQ_REL acquire: OwningThread 0 -> tid */
    em_add_imm(e, 1, 0, R9, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, OwningThread), 0);
    uint32_t cas_loop = e->pos;
    em_ldaxr32(e, R12, R9);
    uint32_t bail_clrex_br = e->pos; em_cbnz32(e, R12, 0);
    em_stlxr32(e, R7, R11, R9);
    em_cbnz32(e, R7, (int32_t)cas_loop - (int32_t)e->pos);
    em_movz(e, 0, R6, 1u, 0);
    em_str_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, RecursionCount));
    em_ldr_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_add_imm(e, 0, 0, R6, R6, 1u, 0);
    em_str_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
    uint32_t done1 = e->pos; em_b(e, 0);

    /* Recursive re-enter (OwningThread == tid) */
    uint32_t rec_lbl = e->pos;
    e->buf[rec_br] = 0x54000000u | ((((uint32_t)(rec_lbl - rec_br)) & 0x7FFFFu) << 5) | (uint32_t)CC_EQ;
    em_ldr_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, RecursionCount));
    em_add_imm(e, 0, 0, R6, R6, 1u, 0);
    em_str_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, RecursionCount));
    em_ldr_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_add_imm(e, 0, 0, R6, R6, 1u, 0);
    em_str_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
    uint32_t done2 = e->pos; em_b(e, 0);

    uint32_t clrex_lbl = e->pos;
    e->buf[bail_clrex_br] = 0x35000000u | ((((uint32_t)(clrex_lbl - bail_clrex_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    em_clrex(e);

    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail2] = 0x35000000u | ((((uint32_t)(bail_lbl - bail2)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail3] = 0x34000000u | ((((uint32_t)(bail_lbl - bail3)) & 0x7FFFFu) << 5) | (uint32_t)R11;
    e->buf[bail4] = 0x35000000u | ((((uint32_t)(bail_lbl - bail4)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));

    uint32_t done_lbl = e->pos;
    e->buf[done1] = 0x14000000u | (((uint32_t)(done_lbl - done1)) & 0x03FFFFFFu);
    e->buf[done2] = 0x14000000u | (((uint32_t)(done_lbl - done2)) & 0x03FFFFFFu);
}

static void emit_inline_leave_cs(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    /* [ESP] = lpCriticalSection (stdcall 1 arg); exact Dekker SEQ_CST match to skyrecom_leave_critical_section */
    em_ldr32_reg(e, R10, R_MEM, G_ESP);
    em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, guest_tid));
    em_lsr32_imm(e, R12, R10, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_ubfm32(e, R12, R10, 0, 1);
    uint32_t bail2 = e->pos; em_cbnz32(e, R12, 0);
    uint32_t bail3 = e->pos; em_cbz32(e, R11, 0);

    em_add_x_uxtw(e, R8, R_MEM, R10);
    em_ldr_w_uoff(e, R12, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, OwningThread));
    em_sub_reg(e, 0, 1, RZR, R12, R11, 0, 0);
    uint32_t bail4 = e->pos; em_bcond(e, CC_NE, 0);
    em_ldr_w_uoff(e, R7, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, RecursionCount));
    uint32_t bail5 = e->pos; em_cbz32(e, R7, 0);

    em_ldr_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_sub_imm(e, 0, 0, R6, R6, 1u, 0);
    em_str_w_uoff(e, R6, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockCount));
    em_sub_imm(e, 0, 0, R7, R7, 1u, 0);
    em_str_w_uoff(e, R7, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, RecursionCount));
    uint32_t still_held = e->pos; em_cbnz32(e, R7, 0);

    /* Final unlock: STLR wzr, [&OwningThread]; DMB ISH (SEQ_CST Dekker pair) + futex wake if waiters */
    em_add_imm(e, 1, 0, R9, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, OwningThread), 0);
    em_stlr32(e, RZR, R9);
    em_dmb_ish(e);
    em_ldr_w_uoff(e, R12, R8, (uint32_t)offsetof(WIN32_CRITICAL_SECTION, LockSemaphore));
    uint32_t no_waiters = e->pos; em_cbz32(e, R12, 0);
#if defined(__linux__)
    em_mov_reg(e, 1, R0, R9);
    em_movz(e, 0, R1, (uint16_t)FUTEX_WAKE_PRIVATE, 0);
    em_movz(e, 0, R2, 1u, 0);
    em_movz(e, 0, R8, (uint16_t)SYS_futex, 0);
    em_svc0(e);
#endif
    uint32_t done_br = e->pos; em_b(e, 0);

    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail2] = 0x35000000u | ((((uint32_t)(bail_lbl - bail2)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail3] = 0x34000000u | ((((uint32_t)(bail_lbl - bail3)) & 0x7FFFFu) << 5) | (uint32_t)R11;
    e->buf[bail4] = 0x54000000u | ((((uint32_t)(bail_lbl - bail4)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
    e->buf[bail5] = 0x34000000u | ((((uint32_t)(bail_lbl - bail5)) & 0x7FFFFu) << 5) | (uint32_t)R7;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));

    uint32_t done_lbl = e->pos;
    e->buf[still_held] = 0x35000000u | ((((uint32_t)(done_lbl - still_held)) & 0x7FFFFu) << 5) | (uint32_t)R7;
    e->buf[no_waiters] = 0x34000000u | ((((uint32_t)(done_lbl - no_waiters)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[done_br]    = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
    em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
}

static void emit_inline_get_last_err(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, teb_va));
    em_lsr32_imm(e, R12, R11, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_add_x_uxtw(e, R8, R_MEM, R11);
    em_ldr_w_uoff(e, G_EAX, R8, (uint32_t)offsetof(WIN32_TEB32, LastErrorValue));
    uint32_t done_br = e->pos; em_b(e, 0);
    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));
    uint32_t done_lbl = e->pos;
    e->buf[done_br] = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
}

static void emit_inline_set_last_err(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip) {
    em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, teb_va));
    em_lsr32_imm(e, R12, R11, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_ldr32_reg(e, R10, R_MEM, G_ESP);
    em_add_x_uxtw(e, R8, R_MEM, R11);
    em_str_w_uoff(e, R10, R8, (uint32_t)offsetof(WIN32_TEB32, LastErrorValue));
    em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
    uint32_t done_br = e->pos; em_b(e, 0);
    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));
    uint32_t done_lbl = e->pos;
    e->buf[done_br] = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
}

/* kind: 0=InterlockedIncrement, 1=InterlockedDecrement, 2=InterlockedExchangeAdd, 3=InterlockedCompareExchange */
static void emit_inline_interlocked(arm64_emit_t* e, uint32_t block_base_w, uint32_t ieip, int kind) {
    em_ldr32_reg(e, R9, R_MEM, G_ESP); /* arg0 = Addend/Dest VA */
    em_lsr32_imm(e, R12, R9, 16);
    uint32_t bail1 = e->pos; em_cbz32(e, R12, 0);
    em_ubfm32(e, R12, R9, 0, 1);
    uint32_t bail2 = e->pos; em_cbnz32(e, R12, 0);
    em_add_x_uxtw(e, R8, R_MEM, R9);
    if (kind == 0 || kind == 1) {
        uint32_t loop_pos = e->pos;
        em_ldaxr32(e, R10, R8);
        if (kind == 0) em_add_imm(e, 0, 0, R11, R10, 1u, 0);
        else           em_sub_imm(e, 0, 0, R11, R10, 1u, 0);
        em_stlxr32(e, R12, R11, R8);
        em_cbnz32(e, R12, (int32_t)loop_pos - (int32_t)e->pos);
        em_mov_reg(e, 0, G_EAX, R11);
        em_add_imm(e, 0, 0, G_ESP, G_ESP, 4u, 0);
    } else if (kind == 2) {
        em_add_imm(e, 0, 0, R7, G_ESP, 4u, 0);
        em_ldr32_reg(e, R7, R_MEM, R7); /* arg1 = Value */
        uint32_t loop_pos = e->pos;
        em_ldaxr32(e, R10, R8);
        em_add_reg(e, 0, 0, R11, R10, R7, 0, 0);
        em_stlxr32(e, R12, R11, R8);
        em_cbnz32(e, R12, (int32_t)loop_pos - (int32_t)e->pos);
        em_mov_reg(e, 0, G_EAX, R10); /* returns OLD value */
        em_add_imm(e, 0, 0, G_ESP, G_ESP, 8u, 0);
    } else {
        em_add_imm(e, 0, 0, R6, G_ESP, 4u, 0);
        em_ldr32_reg(e, R6, R_MEM, R6); /* arg1 = Exchange */
        em_add_imm(e, 0, 0, R7, G_ESP, 8u, 0);
        em_ldr32_reg(e, R7, R_MEM, R7); /* arg2 = Comperand */
        uint32_t loop_pos = e->pos;
        em_ldaxr32(e, R10, R8);
        em_sub_reg(e, 0, 1, RZR, R10, R7, 0, 0);
        uint32_t ne_br = e->pos; em_bcond(e, CC_NE, 0);
        em_stlxr32(e, R12, R6, R8);
        em_cbnz32(e, R12, (int32_t)loop_pos - (int32_t)e->pos);
        uint32_t ok_br = e->pos; em_b(e, 0);
        uint32_t ne_lbl = e->pos;
        e->buf[ne_br] = 0x54000000u | ((((uint32_t)(ne_lbl - ne_br)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
        em_clrex(e);
        uint32_t ok_lbl = e->pos;
        e->buf[ok_br] = 0x14000000u | (((uint32_t)(ok_lbl - ok_br)) & 0x03FFFFFFu);
        em_mov_reg(e, 0, G_EAX, R10);
        em_add_imm(e, 0, 0, G_ESP, G_ESP, 12u, 0);
    }
    uint32_t done_br = e->pos; em_b(e, 0);
    uint32_t bail_lbl = e->pos;
    e->buf[bail1] = 0x34000000u | ((((uint32_t)(bail_lbl - bail1)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    e->buf[bail2] = 0x35000000u | ((((uint32_t)(bail_lbl - bail2)) & 0x7FFFFu) << 5) | (uint32_t)R12;
    em_mov_imm32(e, R0, ieip);
    em_b(e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e->pos));
    uint32_t done_lbl = e->pos;
    e->buf[done_br] = 0x14000000u | (((uint32_t)(done_lbl - done_br)) & 0x03FFFFFFu);
}

/* Helper: classify x86 Jcc/CMOVcc/SETcc mnemonic -> 0..15, or -1 */
static int mnemonic_to_jcc(ZydisMnemonic m) {
    switch (m) {
        case ZYDIS_MNEMONIC_JO:   return 0x0; case ZYDIS_MNEMONIC_JNO:  return 0x1;
        case ZYDIS_MNEMONIC_JB:   return 0x2; case ZYDIS_MNEMONIC_JNB:  return 0x3;
        case ZYDIS_MNEMONIC_JZ:   return 0x4; case ZYDIS_MNEMONIC_JNZ:  return 0x5;
        case ZYDIS_MNEMONIC_JBE:  return 0x6; case ZYDIS_MNEMONIC_JNBE: return 0x7;
        case ZYDIS_MNEMONIC_JS:   return 0x8; case ZYDIS_MNEMONIC_JNS:  return 0x9;
        case ZYDIS_MNEMONIC_JP:   return 0xA; case ZYDIS_MNEMONIC_JNP:  return 0xB;
        case ZYDIS_MNEMONIC_JL:   return 0xC; case ZYDIS_MNEMONIC_JNL:  return 0xD;
        case ZYDIS_MNEMONIC_JLE:  return 0xE; case ZYDIS_MNEMONIC_JNLE: return 0xF;
        default: return -1;
    }
}
static int mnemonic_to_setcc(ZydisMnemonic m) {
    switch (m) {
        case ZYDIS_MNEMONIC_SETO:   return 0x0; case ZYDIS_MNEMONIC_SETNO:  return 0x1;
        case ZYDIS_MNEMONIC_SETB:   return 0x2; case ZYDIS_MNEMONIC_SETNB:  return 0x3;
        case ZYDIS_MNEMONIC_SETZ:   return 0x4; case ZYDIS_MNEMONIC_SETNZ:  return 0x5;
        case ZYDIS_MNEMONIC_SETBE:  return 0x6; case ZYDIS_MNEMONIC_SETNBE: return 0x7;
        case ZYDIS_MNEMONIC_SETS:   return 0x8; case ZYDIS_MNEMONIC_SETNS:  return 0x9;
        case ZYDIS_MNEMONIC_SETP:   return 0xA; case ZYDIS_MNEMONIC_SETNP:  return 0xB;
        case ZYDIS_MNEMONIC_SETL:   return 0xC; case ZYDIS_MNEMONIC_SETNL:  return 0xD;
        case ZYDIS_MNEMONIC_SETLE:  return 0xE; case ZYDIS_MNEMONIC_SETNLE: return 0xF;
        default: return -1;
    }
}
static int mnemonic_to_cmovcc(ZydisMnemonic m) {
    switch (m) {
        case ZYDIS_MNEMONIC_CMOVO:   return 0x0; case ZYDIS_MNEMONIC_CMOVNO:  return 0x1;
        case ZYDIS_MNEMONIC_CMOVB:   return 0x2; case ZYDIS_MNEMONIC_CMOVNB:  return 0x3;
        case ZYDIS_MNEMONIC_CMOVZ:   return 0x4; case ZYDIS_MNEMONIC_CMOVNZ:  return 0x5;
        case ZYDIS_MNEMONIC_CMOVBE:  return 0x6; case ZYDIS_MNEMONIC_CMOVNBE: return 0x7;
        case ZYDIS_MNEMONIC_CMOVS:   return 0x8; case ZYDIS_MNEMONIC_CMOVNS:  return 0x9;
        case ZYDIS_MNEMONIC_CMOVP:   return 0xA; case ZYDIS_MNEMONIC_CMOVNP:  return 0xB;
        case ZYDIS_MNEMONIC_CMOVL:   return 0xC; case ZYDIS_MNEMONIC_CMOVNL:  return 0xD;
        case ZYDIS_MNEMONIC_CMOVLE:  return 0xE; case ZYDIS_MNEMONIC_CMOVNLE: return 0xF;
        default: return -1;
    }
}

/* ============================================================================
 * SSE / SSE2 / SSE3 / SSE4.1 Native NEON Emitter
 * Uses v16..v19 as scratch. Returns 1 if emitted, 0 if unsupported (bail out).
 * ============================================================================ */
static int emit_load_xmm128(arm64_emit_t* e, const ZydisDecodedOperand* op, int scratch_v) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        int r = map_xmm(op->reg.value);
        return (r >= 0) ? r : -1;
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        if (!emit_calc_ea(e, op, 1, R9)) return -1;
        em_ldr_q_reg(e, scratch_v, R_MEM, R9);
        return scratch_v;
    }
    return -1;
}

static int emit_load_xmm_s(arm64_emit_t* e, const ZydisDecodedOperand* op, int scratch_v) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        int r = map_xmm(op->reg.value);
        return (r >= 0) ? r : -1;
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        if (!emit_calc_ea(e, op, 1, R9)) return -1;
        em_ldr_s_reg(e, scratch_v, R_MEM, R9);
        return scratch_v;
    }
    return -1;
}

static int emit_load_xmm_d(arm64_emit_t* e, const ZydisDecodedOperand* op, int scratch_v) {
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        int r = map_xmm(op->reg.value);
        return (r >= 0) ? r : -1;
    }
    if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        if (!emit_calc_ea(e, op, 1, R9)) return -1;
        em_ldr_d_reg(e, scratch_v, R_MEM, R9);
        return scratch_v;
    }
    return -1;
}

static int emit_sse_insn(arm64_emit_t* e, const ZydisDecodedInstruction* insn,
                         const ZydisDecodedOperand* ops, int* flags_mode, int flags_live) {
    ZydisMnemonic m = insn->mnemonic;

    /* 128-bit move */
    switch (m) {
        case ZYDIS_MNEMONIC_MOVAPS: case ZYDIS_MNEMONIC_MOVUPS:
        case ZYDIS_MNEMONIC_MOVAPD: case ZYDIS_MNEMONIC_MOVUPD:
        case ZYDIS_MNEMONIC_MOVDQA: case ZYDIS_MNEMONIC_MOVDQU:
        case ZYDIS_MNEMONIC_LDDQU: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vd = map_xmm(ops[0].reg.value);
                if (vd < 0) return 0;
                if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int vs = map_xmm(ops[1].reg.value);
                    if (vs < 0) return 0;
                    if (vd != vs) em_vmov16b(e, vd, vs);
                    return 1;
                }
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                    em_ldr_q_reg(e, vd, R_MEM, R9);
                    return 1;
                }
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0) return 0;
                if (!emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_str_q_reg(e, vs, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVSS: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vd = map_xmm(ops[0].reg.value);
                if (vd < 0) return 0;
                if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int vs = map_xmm(ops[1].reg.value);
                    if (vs < 0) return 0;
                    if (vd != vs) em_ins_s(e, vd, 0, vs, 0); /* preserves upper 96 bits */
                    return 1;
                }
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                    em_ldr_s_reg(e, vd, R_MEM, R9); /* ARM64 ldr sD zeroes upper 96 bits! */
                    return 1;
                }
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0) return 0;
                if (!emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_str_s_reg(e, vs, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVSD: {
            /* Only SSE 2-operand form */
            if (insn->operand_count_visible < 2u ||
                (ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type != ZYDIS_OPERAND_TYPE_REGISTER)) {
                return 0;
            }
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vd = map_xmm(ops[0].reg.value);
                if (vd < 0) return 0;
                if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int vs = map_xmm(ops[1].reg.value);
                    if (vs < 0) return 0;
                    if (vd != vs) em_ins_d(e, vd, 0, vs, 0); /* preserves upper 64 bits */
                    return 1;
                }
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                    em_ldr_d_reg(e, vd, R_MEM, R9); /* zeroes upper 64 bits */
                    return 1;
                }
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0) return 0;
                if (!emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_str_d_reg(e, vs, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVD: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && map_xmm(ops[0].reg.value) >= 0) {
                int vd = map_xmm(ops[0].reg.value);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                    em_ldr_s_reg(e, vd, R_MEM, R9);
                    return 1;
                }
                int rs = map_gpr32(ops[1].reg.value);
                if (rs < 0) return 0;
                em_fmov_sw(e, vd, rs); /* zeroes upper 96 bits! */
                return 1;
            }
            if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && map_xmm(ops[1].reg.value) >= 0) {
                int vs = map_xmm(ops[1].reg.value);
                if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                    em_str_s_reg(e, vs, R_MEM, R9);
                    return 1;
                }
                int rd = map_gpr32(ops[0].reg.value);
                if (rd < 0) return 0;
                em_fmov_ws(e, rd, vs);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVQ: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && map_xmm(ops[0].reg.value) >= 0) {
                int vd = map_xmm(ops[0].reg.value);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                    em_ldr_d_reg(e, vd, R_MEM, R9);
                    return 1;
                }
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0) return 0;
                em_fmov_dd(e, vd, vs); /* zeroes upper 64 bits! */
                return 1;
            }
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0) return 0;
                if (!emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_str_d_reg(e, vs, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVLPS: case ZYDIS_MNEMONIC_MOVLPD: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                int vd = map_xmm(ops[0].reg.value);
                if (vd < 0 || !emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                em_ldr_d_reg(e, 16, R_MEM, R9);
                em_ins_d(e, vd, 0, 16, 0);
                return 1;
            }
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0 || !emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_str_d_reg(e, vs, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVHPS: case ZYDIS_MNEMONIC_MOVHPD: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                int vd = map_xmm(ops[0].reg.value);
                if (vd < 0 || !emit_calc_ea(e, &ops[1], 1, R9)) return 0;
                em_ldr_d_reg(e, 16, R_MEM, R9);
                em_ins_d(e, vd, 1, 16, 0);
                return 1;
            }
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int vs = map_xmm(ops[1].reg.value);
                if (vs < 0 || !emit_calc_ea(e, &ops[0], 1, R9)) return 0;
                em_ins_d(e, 16, 0, vs, 1);
                em_str_d_reg(e, 16, R_MEM, R9);
                return 1;
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_MOVLHPS: {
            int vd = map_xmm(ops[0].reg.value), vs = map_xmm(ops[1].reg.value);
            if (vd < 0 || vs < 0) return 0;
            em_ins_d(e, vd, 1, vs, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVHLPS: {
            int vd = map_xmm(ops[0].reg.value), vs = map_xmm(ops[1].reg.value);
            if (vd < 0 || vs < 0) return 0;
            em_ins_d(e, vd, 0, vs, 1);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVSLDUP: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_trn1_4s(e, vd, vs, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVSHDUP: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_trn2_4s(e, vd, vs, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVDDUP: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_dup2d(e, vd, vs, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVMSKPS: {
            int rd = map_gpr32(ops[0].reg.value);
            int vs = map_xmm(ops[1].reg.value);
            if (rd < 0 || vs < 0) return 0;
            /* Extract 4 float sign bits cleanly into rd[3:0] */
            em_fmov_ws(e, rd, vs);
            em_lsr32_imm(e, rd, rd, 31);
            em_ins_s(e, 16, 0, vs, 1); em_fmov_ws(e, R10, 16); em_lsr32_imm(e, R10, R10, 31); em_orr_reg(e, 0, rd, rd, R10, 0, 1);
            em_ins_s(e, 16, 0, vs, 2); em_fmov_ws(e, R10, 16); em_lsr32_imm(e, R10, R10, 31); em_orr_reg(e, 0, rd, rd, R10, 0, 2);
            em_ins_s(e, 16, 0, vs, 3); em_fmov_ws(e, R10, 16); em_lsr32_imm(e, R10, R10, 31); em_orr_reg(e, 0, rd, rd, R10, 0, 3);
            return 1;
        }

        /* Packed 4x float arithmetic */
        case ZYDIS_MNEMONIC_ADDPS: case ZYDIS_MNEMONIC_SUBPS:
        case ZYDIS_MNEMONIC_MULPS: case ZYDIS_MNEMONIC_DIVPS:
        case ZYDIS_MNEMONIC_MAXPS: case ZYDIS_MNEMONIC_MINPS: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_ADDPS)      em_fadd4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SUBPS) em_fsub4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_MULPS) em_fmul4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_DIVPS) em_fdiv4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_MAXPS) {
                /* x86 MAXPS: a > b ? a : b (NaN returns second operand vs!) */
                em_fcmgt4s(e, 17, vd, vs);
                em_vbsl16b(e, 17, vd, vs);
                em_vmov16b(e, vd, 17);
            } else {
                /* x86 MINPS: a < b ? a : b (NaN returns second operand vs!) */
                em_fcmgt4s(e, 17, vs, vd);
                em_vbsl16b(e, 17, vd, vs);
                em_vmov16b(e, vd, 17);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_SQRTPS: case ZYDIS_MNEMONIC_RCPPS: case ZYDIS_MNEMONIC_RSQRTPS: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_SQRTPS) {
                em_fsqrt4s(e, vd, vs);
            } else if (m == ZYDIS_MNEMONIC_RCPPS) {
                em_fmov4s_one(e, 17);
                em_fdiv4s(e, vd, 17, vs);
            } else {
                em_fsqrt4s(e, 17, vs);
                em_fmov4s_one(e, 18);
                em_fdiv4s(e, vd, 18, 17);
            }
            return 1;
        }

        /* Packed 2x double arithmetic */
        case ZYDIS_MNEMONIC_ADDPD: case ZYDIS_MNEMONIC_SUBPD:
        case ZYDIS_MNEMONIC_MULPD: case ZYDIS_MNEMONIC_DIVPD:
        case ZYDIS_MNEMONIC_SQRTPD: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_ADDPD)      em_fadd2d(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SUBPD) em_fsub2d(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_MULPD) em_fmul2d(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_DIVPD) em_fdiv2d(e, vd, vd, vs);
            else                                em_fsqrt2d(e, vd, vs);
            return 1;
        }

        /* Scalar single arithmetic (MUST preserve upper 96 bits of vd!) */
        case ZYDIS_MNEMONIC_ADDSS: case ZYDIS_MNEMONIC_SUBSS:
        case ZYDIS_MNEMONIC_MULSS: case ZYDIS_MNEMONIC_DIVSS:
        case ZYDIS_MNEMONIC_MAXSS: case ZYDIS_MNEMONIC_MINSS:
        case ZYDIS_MNEMONIC_SQRTSS: case ZYDIS_MNEMONIC_RCPSS: case ZYDIS_MNEMONIC_RSQRTSS: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm_s(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_ADDSS)      em_fadd_s(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SUBSS) em_fsub_s(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_MULSS) em_fmul_s(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_DIVSS) em_fdiv_s(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SQRTSS) em_fsqrt_s(e, 17, vs);
            else if (m == ZYDIS_MNEMONIC_RCPSS)  { em_fmov_s_one(e, 17); em_fdiv_s(e, 17, 17, vs); }
            else if (m == ZYDIS_MNEMONIC_RSQRTSS){ em_fsqrt_s(e, 18, vs); em_fmov_s_one(e, 17); em_fdiv_s(e, 17, 17, 18); }
            else {
                /* MAXSS/MINSS uses FCMP -> only emit if flags aren't clobbered! */
                if (*flags_mode != FLAGS_IN_W14) emit_materialize_eflags(e, flags_mode);
                em_fcmp_s(e, vd, vs);
                em_fcsel_s(e, 17, vd, vs, (m == ZYDIS_MNEMONIC_MAXSS) ? CC_GT : CC_MI);
            }
            em_ins_s(e, vd, 0, 17, 0);
            return 1;
        }

        /* Scalar double arithmetic (MUST preserve upper 64 bits of vd!) */
        case ZYDIS_MNEMONIC_ADDSD: case ZYDIS_MNEMONIC_SUBSD:
        case ZYDIS_MNEMONIC_MULSD: case ZYDIS_MNEMONIC_DIVSD:
        case ZYDIS_MNEMONIC_MAXSD: case ZYDIS_MNEMONIC_MINSD:
        case ZYDIS_MNEMONIC_SQRTSD: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_ADDSD)       em_fadd_d(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SUBSD)  em_fsub_d(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_MULSD)  em_fmul_d(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_DIVSD)  em_fdiv_d(e, 17, vd, vs);
            else if (m == ZYDIS_MNEMONIC_SQRTSD) em_fsqrt_d(e, 17, vs);
            else {
                if (*flags_mode != FLAGS_IN_W14) emit_materialize_eflags(e, flags_mode);
                em_fcmp_d(e, vd, vs);
                em_fcsel_d(e, 17, vd, vs, (m == ZYDIS_MNEMONIC_MAXSD) ? CC_GT : CC_MI);
            }
            em_ins_d(e, vd, 0, 17, 0);
            return 1;
        }

        /* Bitwise 128-bit SIMD */
        case ZYDIS_MNEMONIC_XORPS: case ZYDIS_MNEMONIC_XORPD: case ZYDIS_MNEMONIC_PXOR: {
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && map_xmm(ops[1].reg.value) == vd) {
                em_vzero(e, vd);
                return 1;
            }
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vs < 0) return 0;
            em_veor16b(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_ANDPS: case ZYDIS_MNEMONIC_ANDPD: case ZYDIS_MNEMONIC_PAND: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_vand16b(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_ANDNPS: case ZYDIS_MNEMONIC_ANDNPD: case ZYDIS_MNEMONIC_PANDN: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_vbic16b(e, vd, vs, vd); /* (~vd) & vs */
            return 1;
        }
        case ZYDIS_MNEMONIC_ORPS: case ZYDIS_MNEMONIC_ORPD: case ZYDIS_MNEMONIC_POR: {
            int vd = map_xmm(ops[0].reg.value);
            int vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_vorr16b(e, vd, vd, vs);
            return 1;
        }

        /* Unpacks & Shuffles (Havok vector math core!) */
        case ZYDIS_MNEMONIC_UNPCKLPS: case ZYDIS_MNEMONIC_PUNPCKLDQ: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_zip1_4s(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKHPS: case ZYDIS_MNEMONIC_PUNPCKHDQ: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_zip2_4s(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKLPD: case ZYDIS_MNEMONIC_PUNPCKLQDQ: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_zip1_2d(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKHPD: case ZYDIS_MNEMONIC_PUNPCKHQDQ: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_zip2_2d(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_SHUFPS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            int i0 = imm & 3, i1 = (imm >> 2) & 3, i2 = (imm >> 4) & 3, i3 = (imm >> 6) & 3;
            if (vd == vs && i0 == i1 && i1 == i2 && i2 == i3) {
                em_dup4s(e, vd, vd, i0);
            } else {
                em_ins_s(e, 17, 0, vd, i0);
                em_ins_s(e, 17, 1, vd, i1);
                em_ins_s(e, 17, 2, vs, i2);
                em_ins_s(e, 17, 3, vs, i3);
                em_vmov16b(e, vd, 17);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            int i0 = imm & 3, i1 = (imm >> 2) & 3, i2 = (imm >> 4) & 3, i3 = (imm >> 6) & 3;
            if (i0 == i1 && i1 == i2 && i2 == i3) {
                em_dup4s(e, vd, vs, i0);
            } else {
                em_ins_s(e, 17, 0, vs, i0);
                em_ins_s(e, 17, 1, vs, i1);
                em_ins_s(e, 17, 2, vs, i2);
                em_ins_s(e, 17, 3, vs, i3);
                em_vmov16b(e, vd, 17);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPPS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint8_t pred = (uint8_t)ops[2].imm.value.u & 7u;
            switch (pred) {
                case 0: em_fcmeq4s(e, vd, vd, vs); break;
                case 1: em_fcmgt4s(e, vd, vs, vd); break;
                case 2: em_fcmge4s(e, vd, vs, vd); break;
                case 3: em_fcmeq4s(e, 17, vd, vd); em_fcmeq4s(e, 18, vs, vs); em_vand16b(e, vd, 17, 18); em_vnot16b(e, vd, vd); break;
                case 4: em_fcmeq4s(e, vd, vd, vs); em_vnot16b(e, vd, vd); break;
                case 5: em_fcmgt4s(e, vd, vs, vd); em_vnot16b(e, vd, vd); break;
                case 6: em_fcmge4s(e, vd, vs, vd); em_vnot16b(e, vd, vd); break;
                case 7: em_fcmeq4s(e, 17, vd, vd); em_fcmeq4s(e, 18, vs, vs); em_vand16b(e, vd, 17, 18); break;
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPSS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_s(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint8_t pred = (uint8_t)ops[2].imm.value.u & 7u;
            switch (pred) {
                case 0: em_fcmeq4s(e, 17, vd, vs); break;
                case 1: em_fcmgt4s(e, 17, vs, vd); break;
                case 2: em_fcmge4s(e, 17, vs, vd); break;
                case 3: em_fcmeq4s(e, 17, vd, vd); em_fcmeq4s(e, 18, vs, vs); em_vand16b(e, 17, 17, 18); em_vnot16b(e, 17, 17); break;
                case 4: em_fcmeq4s(e, 17, vd, vs); em_vnot16b(e, 17, 17); break;
                case 5: em_fcmgt4s(e, 17, vs, vd); em_vnot16b(e, 17, 17); break;
                case 6: em_fcmge4s(e, 17, vs, vd); em_vnot16b(e, 17, 17); break;
                case 7: em_fcmeq4s(e, 17, vd, vd); em_fcmeq4s(e, 18, vs, vs); em_vand16b(e, 17, 17, 18); break;
            }
            em_ins_s(e, vd, 0, 17, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_COMISS: case ZYDIS_MNEMONIC_UCOMISS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_s(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (flags_live) {
                em_fcmp_s(e, vd, vs);
                *flags_mode = FLAGS_ARM64_FCMP;
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_COMISD: case ZYDIS_MNEMONIC_UCOMISD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (flags_live) {
                em_fcmp_d(e, vd, vs);
                *flags_mode = FLAGS_ARM64_FCMP;
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_DPPS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            em_fmul4s(e, 17, vd, vs);
            em_vzero(e, 18);
            for (int lane = 0; lane < 4; ++lane) {
                if (!((imm >> (4 + lane)) & 1u)) em_ins_s(e, 17, lane, 18, 0);
            }
            em_faddp4s(e, 17, 17, 17);
            em_faddp4s(e, 17, 17, 17);
            em_vzero(e, vd);
            for (int lane = 0; lane < 4; ++lane) {
                if ((imm >> lane) & 1u) em_ins_s(e, vd, lane, 17, 0);
            }
            return 1;
        }

        /* Integer 8/16/32-bit SIMD + Byte Shifts + Insert + MXCSR (ARMv8.0 verified) */
        case ZYDIS_MNEMONIC_PADDB: case ZYDIS_MNEMONIC_PSUBB:
        case ZYDIS_MNEMONIC_PADDW: case ZYDIS_MNEMONIC_PSUBW: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_PADDB)      em_add16b(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_PSUBB) em_sub16b(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_PADDW) em_add8h(e, vd, vd, vs);
            else                                em_sub8h(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSLLW: case ZYDIS_MNEMONIC_PSRLW: case ZYDIS_MNEMONIC_PSRAW: {
            if (ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            uint32_t cnt = (uint32_t)ops[1].imm.value.u;
            if (cnt == 0u) return 1;
            if (cnt >= 16u) {
                if (m == ZYDIS_MNEMONIC_PSRAW) em_sshr8h(e, vd, vd, 15);
                else em_vzero(e, vd);
                return 1;
            }
            if (m == ZYDIS_MNEMONIC_PSLLW)      em_shl8h(e, vd, vd, (int)cnt);
            else if (m == ZYDIS_MNEMONIC_PSRLW) em_ushr8h(e, vd, vd, (int)cnt);
            else                                em_sshr8h(e, vd, vd, (int)cnt);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSRLDQ: case ZYDIS_MNEMONIC_PSLLDQ: {
            if (ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            uint32_t cnt = (uint32_t)ops[1].imm.value.u;
            if (cnt == 0u) return 1;
            if (cnt >= 16u) {
                em_vzero(e, vd);
                return 1;
            }
            em_vzero(e, 16);
            if (m == ZYDIS_MNEMONIC_PSRLDQ) em_ext16b(e, vd, vd, 16, (int)cnt);
            else                            em_ext16b(e, vd, 16, vd, 16 - (int)cnt);
            return 1;
        }
        case ZYDIS_MNEMONIC_PINSRW: {
            if (ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[2].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            uint32_t src_bits = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? 16u : ops[1].size;
            if (src_bits != 16u && src_bits != 32u) return 0;
            if (!emit_read_op(e, &ops[1], src_bits, R10)) return 0;
            em_ins_h_gpr(e, vd, (int)(ops[2].imm.value.u & 7u), R10);
            return 1;
        }
        case ZYDIS_MNEMONIC_PEXTRW: {
            if (ops[1].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[2].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vs = map_xmm(ops[1].reg.value);
            if (vs < 0) return 0;
            int lane = (int)(ops[2].imm.value.u & 7u);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int rd = map_gpr32(ops[0].reg.value);
                if (rd < 0) return 0;
                em_umov_h_gpr(e, rd, vs, lane);
                return 1;
            }
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                em_umov_h_gpr(e, R10, vs, lane);
                return emit_write_op(e, &ops[0], 16u, R10);
            }
            return 0;
        }
        case ZYDIS_MNEMONIC_PCMPEQB: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_cmeq16b(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_PMOVMSKB: {
            /* MSVC CRT SSE2 strlen/strcmp/memchr hot-path: extract 16 MSBs -> 16-bit bitmask in rd */
            if (ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[1].type != ZYDIS_OPERAND_TYPE_REGISTER) return 0;
            int rd = map_gpr32(ops[0].reg.value), vs = map_xmm(ops[1].reg.value);
            if (rd < 0 || vs < 0) return 0;
            em_cmlt16b_zero(e, 16, vs);         /* 0xFF for bytes with MSB==1, else 0x00 */
            em_movz(e, 1, R10, 0x0201u, 0);     /* x10 = 0x8040201008040201 */
            em_movk(e, 1, R10, 0x0804u, 1);
            em_movk(e, 1, R10, 0x2010u, 2);
            em_movk(e, 1, R10, 0x8040u, 3);
            em_dup2d_gpr(e, 17, R10);           /* v17 = {1,2,4,8,16,32,64,128, 1,2,4,8,16,32,64,128} */
            em_vand16b(e, 16, 16, 17);
            em_addp16b(e, 16, 16, 16);
            em_addp16b(e, 16, 16, 16);
            em_addp16b(e, 16, 16, 16);          /* byte0 = bits 0..7, byte1 = bits 8..15 */
            em_umov_h_gpr(e, rd, 16, 0);        /* rd = zero_extend(v16.h[0]) */
            return 1;
        }
        case ZYDIS_MNEMONIC_PALIGNR: {
            if (ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[2].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            uint32_t imm = (uint32_t)ops[2].imm.value.u;
            if (imm == 0u) {
                if (vd != vs) em_vmov16b(e, vd, vs);
            } else if (imm < 16u) {
                em_ext16b(e, vd, vs, vd, (int)imm);
            } else if (imm < 32u) {
                em_vzero(e, 17);
                em_ext16b(e, vd, vd, 17, (int)(imm - 16u));
            } else {
                em_vzero(e, vd);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_PSRLQ: case ZYDIS_MNEMONIC_PSLLQ: {
            if (ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            uint32_t cnt = (uint32_t)ops[1].imm.value.u;
            if (cnt == 0u) return 1;
            if (cnt >= 64u) { em_vzero(e, vd); return 1; }
            if (m == ZYDIS_MNEMONIC_PSRLQ) em_ushr2d(e, vd, vd, (int)cnt);
            else                           em_shl2d(e, vd, vd, (int)cnt);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTPS2PD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_fcvtl_2d_2s(e, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTPD2PS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_fcvtn_2s_2d(e, vd, vs); /* zeroes upper 64 bits automatically! */
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTDQ2PD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_sxtl_2d_2s(e, 17, vs);
            em_scvtf2d(e, vd, 17);
            return 1;
        }
        case ZYDIS_MNEMONIC_STMXCSR: {
            if (ops[0].type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
            em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, mxcsr));
            return emit_write_op(e, &ops[0], 32u, R10);
        }
        case ZYDIS_MNEMONIC_LDMXCSR: {
            if (ops[0].type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
            if (!emit_read_op(e, &ops[0], 32u, R10)) return 0;
            em_str_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, mxcsr));
            return 1;
        }

        /* Integer 32-bit SIMD */
        case ZYDIS_MNEMONIC_PADDD: case ZYDIS_MNEMONIC_PSUBD:
        case ZYDIS_MNEMONIC_PCMPEQD: case ZYDIS_MNEMONIC_PCMPGTD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            if (m == ZYDIS_MNEMONIC_PADDD)        em_add4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_PSUBD)   em_sub4s(e, vd, vd, vs);
            else if (m == ZYDIS_MNEMONIC_PCMPEQD) em_cmeq4s(e, vd, vd, vs);
            else                                  em_cmgt4s(e, vd, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSLLD: case ZYDIS_MNEMONIC_PSRLD: case ZYDIS_MNEMONIC_PSRAD: {
            if (ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return 0;
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0) return 0;
            uint32_t cnt = (uint32_t)ops[1].imm.value.u;
            if (cnt == 0u) return 1;
            if (cnt >= 32u) {
                if (m == ZYDIS_MNEMONIC_PSRAD) em_sshr4s(e, vd, vd, 31);
                else em_vzero(e, vd);
                return 1;
            }
            if (m == ZYDIS_MNEMONIC_PSLLD)      em_shl4s(e, vd, vd, (int)cnt);
            else if (m == ZYDIS_MNEMONIC_PSRLD) em_ushr4s(e, vd, vd, (int)cnt);
            else                                em_sshr4s(e, vd, vd, (int)cnt);
            return 1;
        }

        /* Conversions */
        case ZYDIS_MNEMONIC_CVTSI2SS: {
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0 || !emit_read_op(e, &ops[1], 32u, R10)) return 0;
            em_scvtf_sw(e, 17, R10);
            em_ins_s(e, vd, 0, 17, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTSI2SD: {
            int vd = map_xmm(ops[0].reg.value);
            if (vd < 0 || !emit_read_op(e, &ops[1], 32u, R10)) return 0;
            em_scvtf_dw(e, 17, R10);
            em_ins_d(e, vd, 0, 17, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTTSS2SI: case ZYDIS_MNEMONIC_CVTSS2SI: {
            int rd = map_gpr32(ops[0].reg.value), vs = emit_load_xmm_s(e, &ops[1], 16);
            if (rd < 0 || vs < 0) return 0;
            /* Match x86 exact NaN / +Inf / >=2^31 -> 0x80000000 indefinite integer */
            if (*flags_mode != FLAGS_IN_W14) emit_materialize_eflags(e, flags_mode);
            em_movz(e, 0, R10, 0x4F00u, 1);  /* +2147483648.0f (0x4F000000) */
            em_fmov_sw(e, 17, R10);
            em_fcmp_s(e, vs, 17);            /* CC_MI iff finite (or -Inf) and vs < 2^31 */
            if (m == ZYDIS_MNEMONIC_CVTTSS2SI) em_fcvtzs_ws(e, rd, vs);
            else                               em_fcvtns_ws(e, rd, vs);
            em_movz(e, 0, R11, 0x8000u, 1);  /* 0x80000000 */
            em_csel32(e, rd, rd, R11, CC_MI);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTTSD2SI: case ZYDIS_MNEMONIC_CVTSD2SI:
            /* Rare scalar double->int: delegate to exact x86 NaN/overflow interpreter handler */
            return 0;
        case ZYDIS_MNEMONIC_CVTSS2SD: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_s(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_fcvt_ds(e, 17, vs);
            em_ins_d(e, vd, 0, 17, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTSD2SS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm_d(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_fcvt_sd(e, 17, vs);
            em_ins_s(e, vd, 0, 17, 0);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTDQ2PS: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            em_scvtf4s(e, vd, vs);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTTPS2DQ:
        case ZYDIS_MNEMONIC_CVTPS2DQ: {
            int vd = map_xmm(ops[0].reg.value), vs = emit_load_xmm128(e, &ops[1], 16);
            if (vd < 0 || vs < 0) return 0;
            /* Exact x86 indefinite integer (0x80000000) for NaN, +Inf, or >= +2^31 */
            em_movz(e, 0, R10, 0x4F00u, 1);  /* +2147483648.0f (0x4F000000) */
            em_fmov_sw(e, 18, R10);
            em_dup4s(e, 18, 18, 0);
            em_fcmgt4s(e, 17, 18, vs);       /* mask = (2^31 > vs); 0 for NaN / >=2^31 */
            if (m == ZYDIS_MNEMONIC_CVTTPS2DQ) em_fcvtzs4s(e, vd, vs);
            else                               em_fcvtns4s(e, vd, vs);
            em_movz(e, 0, R10, 0x8000u, 1);  /* 0x80000000 */
            em_fmov_sw(e, 18, R10);
            em_dup4s(e, 18, 18, 0);
            em_vbsl16b(e, 17, vd, 18);
            em_vmov16b(e, vd, 17);
            return 1;
        }
        default:
            return 0;
    }
}

/* ============================================================================
 * x87 FPU Native ARM64 Emitter (operates directly on ctx->st[8], fp_top, fpu_sw)
 * Uses R8..R12 and d16..d18 as scratch. Returns 1 if emitted, 0 if fallback.
 * Eliminates interpreter bailouts in SKSE plugins & patched MSVC TESV.exe funcs!
 * ============================================================================ */
static int map_st_reg(ZydisRegister r) {
    if (r >= ZYDIS_REGISTER_ST0 && r <= ZYDIS_REGISTER_ST7) {
        return (int)(r - ZYDIS_REGISTER_ST0);
    }
    return -1;
}

static void emit_fpu_load_st(arm64_emit_t* e, int rel, int vd) {
    em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
    if (rel != 0) em_add_imm(e, 0, 0, R10, R10, (uint32_t)(rel & 7), 0);
    em_and_imm_7(e, R10, R10);
    em_add_imm(e, 1, 0, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, st), 0);
    em_ldr_d_reg_lsl3(e, vd, R11, R10);
}

static void emit_fpu_store_st(arm64_emit_t* e, int rel, int vs) {
    em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
    if (rel != 0) em_add_imm(e, 0, 0, R10, R10, (uint32_t)(rel & 7), 0);
    em_and_imm_7(e, R10, R10);
    em_add_imm(e, 1, 0, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, st), 0);
    em_str_d_reg_lsl3(e, vs, R11, R10);
}

static void emit_fpu_push(arm64_emit_t* e, int vs) {
    em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
    em_sub_imm(e, 0, 0, R10, R10, 1u, 0);
    em_and_imm_7(e, R10, R10);
    em_str_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
    em_add_imm(e, 1, 0, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, st), 0);
    em_str_d_reg_lsl3(e, vs, R11, R10);
}

static void emit_fpu_pop_n(arm64_emit_t* e, uint32_t n) {
    em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
    em_add_imm(e, 0, 0, R10, R10, n, 0);
    em_and_imm_7(e, R10, R10);
    em_str_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
}

static int emit_fpu_load_mem_fp(arm64_emit_t* e, const ZydisDecodedOperand* op, int vd) {
    if (op->type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
    if (op->size != 32u && op->size != 64u) return 0;
    if (!emit_calc_ea(e, op, 1, R9)) return 0;
    if (op->size == 32u) {
        em_ldr_s_reg(e, vd, R_MEM, R9);
        em_fcvt_ds(e, vd, vd);
    } else {
        em_ldr_d_reg(e, vd, R_MEM, R9);
    }
    return 1;
}

static int emit_fpu_store_mem_fp(arm64_emit_t* e, const ZydisDecodedOperand* op, int vs) {
    if (op->type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
    if (op->size != 32u && op->size != 64u) return 0;
    if (!emit_calc_ea(e, op, 1, R9)) return 0;
    if (op->size == 32u) {
        em_fcvt_sd(e, 18, vs);
        em_str_s_reg(e, 18, R_MEM, R9);
    } else {
        em_str_d_reg(e, vs, R_MEM, R9);
    }
    return 1;
}

static int emit_fpu_load_mem_int(arm64_emit_t* e, const ZydisDecodedOperand* op, int vd) {
    if (op->type != ZYDIS_OPERAND_TYPE_MEMORY) return 0;
    if (op->size != 16u && op->size != 32u && op->size != 64u) return 0;
    if (!emit_calc_ea(e, op, 1, R9)) return 0;
    if (op->size == 16u) {
        em_ldrsh_reg(e, R10, R_MEM, R9);
        em_scvtf_dw(e, vd, R10);
    } else if (op->size == 32u) {
        em_ldr32_reg(e, R10, R_MEM, R9);
        em_scvtf_dw(e, vd, R10);
    } else {
        em_ldr64_reg(e, R10, R_MEM, R9);
        em_scvtf_dx(e, vd, R10);
    }
    return 1;
}

/* Exact x87 C0/C2/C3 update in ctx->fpu_sw without clobbering guest EFLAGS */
static void emit_fpu_set_cmp_sw(arm64_emit_t* e, int va_d, int vb_d, int* flags_mode) {
    if (*flags_mode != FLAGS_IN_W14) emit_materialize_eflags(e, flags_mode);
    em_fcmp_d(e, va_d, vb_d);
    em_cset32(e, R10, CC_MI);                     /* ordered a < b -> C0 (0x0100) */
    em_lsl32_imm(e, R10, R10, 8);
    em_cset32(e, R11, CC_EQ);                     /* ordered a == b -> C3 (0x4000) */
    em_orr_reg(e, 0, R10, R10, R11, 0, 14);
    em_movz(e, 0, R11, 0x4500u, 0);               /* NaN unordered -> C0|C2|C3 */
    em_csel32(e, R10, R11, R10, CC_VS);
    em_ldrh_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fpu_sw));
    em_movz(e, 0, R12, 0xBAFFu, 0);               /* ~(C0|C2|C3) */
    em_and_reg(e, 0, 0, R11, R11, R12, 0, 0);
    em_orr_reg(e, 0, R11, R11, R10, 0, 0);
    em_strh_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fpu_sw));
}

static int emit_x87_insn(arm64_emit_t* e, const ZydisDecodedInstruction* insn,
                         const ZydisDecodedOperand* ops, int* flags_mode) {
    ZydisMnemonic m = insn->mnemonic;
    switch (m) {
        case ZYDIS_MNEMONIC_FWAIT:
        case ZYDIS_MNEMONIC_FNOP:
        case ZYDIS_MNEMONIC_FFREE:
        case ZYDIS_MNEMONIC_EMMS:
            return 1;
        case ZYDIS_MNEMONIC_FFREEP:
        case ZYDIS_MNEMONIC_FINCSTP:
            emit_fpu_pop_n(e, 1u);
            return 1;
        case ZYDIS_MNEMONIC_FDECSTP:
            em_ldr_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
            em_sub_imm(e, 0, 0, R10, R10, 1u, 0);
            em_and_imm_7(e, R10, R10);
            em_str_w_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
            return 1;

        case ZYDIS_MNEMONIC_FLD: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int idx = map_st_reg(ops[0].reg.value);
                if (idx < 0) return 0;
                emit_fpu_load_st(e, idx, 16);
                emit_fpu_push(e, 16);
                return 1;
            }
            if (!emit_fpu_load_mem_fp(e, &ops[0], 16)) return 0;
            emit_fpu_push(e, 16);
            return 1;
        }
        case ZYDIS_MNEMONIC_FILD: {
            if (!emit_fpu_load_mem_int(e, &ops[0], 16)) return 0;
            emit_fpu_push(e, 16);
            return 1;
        }
        case ZYDIS_MNEMONIC_FLDZ:
            em_vzero(e, 16);
            emit_fpu_push(e, 16);
            return 1;
        case ZYDIS_MNEMONIC_FLD1:
            em_fmov_d_one(e, 16);
            emit_fpu_push(e, 16);
            return 1;

        case ZYDIS_MNEMONIC_FST: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int idx = map_st_reg(ops[0].reg.value);
                if (idx < 0) return 0;
                if (idx != 0) {
                    emit_fpu_load_st(e, 0, 16);
                    emit_fpu_store_st(e, idx, 16);
                }
                return 1;
            }
            if (ops[0].type != ZYDIS_OPERAND_TYPE_MEMORY || (ops[0].size != 32u && ops[0].size != 64u)) return 0;
            emit_fpu_load_st(e, 0, 16);
            return emit_fpu_store_mem_fp(e, &ops[0], 16);
        }
        case ZYDIS_MNEMONIC_FSTP:
        case ZYDIS_MNEMONIC_FSTPNCE: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int idx = map_st_reg(ops[0].reg.value);
                if (idx < 0) return 0;
                if (idx != 0) {
                    emit_fpu_load_st(e, 0, 16);
                    emit_fpu_store_st(e, idx, 16);
                }
                emit_fpu_pop_n(e, 1u);
                return 1;
            }
            if (ops[0].type != ZYDIS_OPERAND_TYPE_MEMORY || (ops[0].size != 32u && ops[0].size != 64u)) return 0;
            emit_fpu_load_st(e, 0, 16);
            if (!emit_fpu_store_mem_fp(e, &ops[0], 16)) return 0;
            emit_fpu_pop_n(e, 1u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FXCH: {
            int idx = (insn->operand_count_visible >= 1u && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER)
                      ? map_st_reg(ops[0].reg.value) : 1;
            if (idx < 0) return 0;
            if (idx == 0) return 1;
            emit_fpu_load_st(e, 0, 16);
            emit_fpu_load_st(e, idx, 17);
            emit_fpu_store_st(e, 0, 17);
            emit_fpu_store_st(e, idx, 16);
            return 1;
        }

        case ZYDIS_MNEMONIC_FCHS:
        case ZYDIS_MNEMONIC_FABS:
        case ZYDIS_MNEMONIC_FSQRT: {
            emit_fpu_load_st(e, 0, 16);
            if (m == ZYDIS_MNEMONIC_FCHS)      em_fneg_d(e, 16, 16);
            else if (m == ZYDIS_MNEMONIC_FABS) em_fabs_d(e, 16, 16);
            else                               em_fsqrt_d(e, 16, 16);
            emit_fpu_store_st(e, 0, 16);
            return 1;
        }

        case ZYDIS_MNEMONIC_FADD:   case ZYDIS_MNEMONIC_FADDP:
        case ZYDIS_MNEMONIC_FSUB:   case ZYDIS_MNEMONIC_FSUBP:
        case ZYDIS_MNEMONIC_FSUBR:  case ZYDIS_MNEMONIC_FSUBRP:
        case ZYDIS_MNEMONIC_FMUL:   case ZYDIS_MNEMONIC_FMULP:
        case ZYDIS_MNEMONIC_FDIV:   case ZYDIS_MNEMONIC_FDIVP:
        case ZYDIS_MNEMONIC_FDIVR:  case ZYDIS_MNEMONIC_FDIVRP:
        case ZYDIS_MNEMONIC_FIADD:  case ZYDIS_MNEMONIC_FISUB:
        case ZYDIS_MNEMONIC_FISUBR: case ZYDIS_MNEMONIC_FIMUL:
        case ZYDIS_MNEMONIC_FIDIV:  case ZYDIS_MNEMONIC_FIDIVR: {
            int pop = (m == ZYDIS_MNEMONIC_FADDP || m == ZYDIS_MNEMONIC_FSUBP || m == ZYDIS_MNEMONIC_FSUBRP ||
                       m == ZYDIS_MNEMONIC_FMULP || m == ZYDIS_MNEMONIC_FDIVP || m == ZYDIS_MNEMONIC_FDIVRP);
            int is_int = (m == ZYDIS_MNEMONIC_FIADD || m == ZYDIS_MNEMONIC_FISUB || m == ZYDIS_MNEMONIC_FISUBR ||
                          m == ZYDIS_MNEMONIC_FIMUL || m == ZYDIS_MNEMONIC_FIDIV || m == ZYDIS_MNEMONIC_FIDIVR);
            int dst = 0;
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                if (is_int) {
                    if (!emit_fpu_load_mem_int(e, &ops[0], 17)) return 0;
                } else {
                    if (!emit_fpu_load_mem_fp(e, &ops[0], 17)) return 0;
                }
                emit_fpu_load_st(e, 0, 16);
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                dst = map_st_reg(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2u) ? map_st_reg(ops[1].reg.value) : 0;
                if (dst < 0 || src < 0) return 0;
                emit_fpu_load_st(e, dst, 16);
                emit_fpu_load_st(e, src, 17);
            } else {
                return 0;
            }
            switch (m) {
                case ZYDIS_MNEMONIC_FADD: case ZYDIS_MNEMONIC_FADDP: case ZYDIS_MNEMONIC_FIADD:
                    em_fadd_d(e, 16, 16, 17); break;
                case ZYDIS_MNEMONIC_FSUB: case ZYDIS_MNEMONIC_FSUBP: case ZYDIS_MNEMONIC_FISUB:
                    em_fsub_d(e, 16, 16, 17); break;
                case ZYDIS_MNEMONIC_FSUBR: case ZYDIS_MNEMONIC_FSUBRP: case ZYDIS_MNEMONIC_FISUBR:
                    em_fsub_d(e, 16, 17, 16); break;
                case ZYDIS_MNEMONIC_FMUL: case ZYDIS_MNEMONIC_FMULP: case ZYDIS_MNEMONIC_FIMUL:
                    em_fmul_d(e, 16, 16, 17); break;
                case ZYDIS_MNEMONIC_FDIV: case ZYDIS_MNEMONIC_FDIVP: case ZYDIS_MNEMONIC_FIDIV:
                    em_fdiv_d(e, 16, 16, 17); break;
                case ZYDIS_MNEMONIC_FDIVR: case ZYDIS_MNEMONIC_FDIVRP: case ZYDIS_MNEMONIC_FIDIVR:
                    em_fdiv_d(e, 16, 17, 16); break;
                default: return 0;
            }
            emit_fpu_store_st(e, dst, 16);
            if (pop) emit_fpu_pop_n(e, 1u);
            return 1;
        }

        case ZYDIS_MNEMONIC_FCOM:  case ZYDIS_MNEMONIC_FCOMP:
        case ZYDIS_MNEMONIC_FUCOM: case ZYDIS_MNEMONIC_FUCOMP: {
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                if (!emit_fpu_load_mem_fp(e, &ops[0], 17)) return 0;
            } else if (insn->operand_count_visible >= 2u) {
                int rhs_i = map_st_reg(ops[1].reg.value);
                if (rhs_i < 0) return 0;
                emit_fpu_load_st(e, rhs_i, 17);
            } else if (insn->operand_count_visible == 1u) {
                int rhs_i = map_st_reg(ops[0].reg.value);
                if (rhs_i < 0) return 0;
                emit_fpu_load_st(e, rhs_i, 17);
            } else {
                emit_fpu_load_st(e, 1, 17);
            }
            emit_fpu_load_st(e, 0, 16);
            emit_fpu_set_cmp_sw(e, 16, 17, flags_mode);
            if (m == ZYDIS_MNEMONIC_FCOMP || m == ZYDIS_MNEMONIC_FUCOMP) emit_fpu_pop_n(e, 1u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FCOMPP:
        case ZYDIS_MNEMONIC_FUCOMPP: {
            emit_fpu_load_st(e, 0, 16);
            emit_fpu_load_st(e, 1, 17);
            emit_fpu_set_cmp_sw(e, 16, 17, flags_mode);
            emit_fpu_pop_n(e, 2u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FTST: {
            emit_fpu_load_st(e, 0, 16);
            em_vzero(e, 17);
            emit_fpu_set_cmp_sw(e, 16, 17, flags_mode);
            return 1;
        }
        case ZYDIS_MNEMONIC_FCOMI:  case ZYDIS_MNEMONIC_FCOMIP:
        case ZYDIS_MNEMONIC_FUCOMI: case ZYDIS_MNEMONIC_FUCOMIP: {
            int rhs_i = (insn->operand_count_visible >= 2u)
                        ? map_st_reg(ops[1].reg.value) : map_st_reg(ops[0].reg.value);
            if (rhs_i < 0) return 0;
            emit_fpu_load_st(e, 0, 16);
            emit_fpu_load_st(e, rhs_i, 17);
            if (m == ZYDIS_MNEMONIC_FCOMIP || m == ZYDIS_MNEMONIC_FUCOMIP) emit_fpu_pop_n(e, 1u);
            em_fcmp_d(e, 16, 17);
            *flags_mode = FLAGS_ARM64_FCMP;
            return 1;
        }
        case ZYDIS_MNEMONIC_FNSTSW: {
            em_ldrh_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fpu_sw));
            em_movz(e, 0, R11, 0xC7FFu, 0); /* ~0x3800 */
            em_and_reg(e, 0, 0, R10, R10, R11, 0, 0);
            em_ldr_w_uoff(e, R11, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fp_top));
            em_and_imm_7(e, R11, R11);
            em_orr_reg(e, 0, R10, R10, R11, 0, 11);
            return emit_write_op(e, &ops[0], 16u, R10);
        }
        case ZYDIS_MNEMONIC_FNSTCW: {
            em_ldrh_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fpu_cw));
            return emit_write_op(e, &ops[0], 16u, R10);
        }
        case ZYDIS_MNEMONIC_FLDCW: {
            if (!emit_read_op(e, &ops[0], 16u, R10)) return 0;
            em_strh_uoff(e, R10, R_CTX, (uint32_t)offsetof(SKYRECOM_CPU_CONTEXT, fpu_cw));
            return 1;
        }
        default:
            return 0;
    }
}

/* True if target VA is guaranteed VM/JIT-local (loaded PE32 DLL or patched TESV.exe function) */
static inline int jit_va_is_vm_local(uint32_t target) {
    if (skyrecom_pe_dll_is_exec_va(target)) return 1;
    if (target >= SKYRECOM_TEXT_BASE_VA && target < SKYRECOM_TEXT_END_VA &&
        skyrecom_text_patch_is_fn_patched(target)) {
        return 1;
    }
    return 0;
}

typedef struct {
    uint32_t                eip;
    ZydisDecodedInstruction insn;
    ZydisDecodedOperand     ops[4];
} jit_dec_insn_t;

/* ============================================================================
 * Backward Flag-Liveness Analysis for Basic Block
 * ============================================================================ */
static int can_jit_clobber_all_flags_safely(const jit_dec_insn_t* d) {
    if ((d->insn.attributes & ZYDIS_ATTRIB_HAS_LOCK) != 0u) return 0;
    ZydisMnemonic m = d->insn.mnemonic;
    uint32_t sz = d->ops[0].size;
    /* Only treat register/immediate forms as guaranteed-to-emit flag clobberers so a mid-block
     * bailout on an exotic memory operand can NEVER leave prior dead-flag ops unmaterialized! */
    int reg_only_0 = (d->ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER);
    int simple_1   = (d->ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER ||
                      d->ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE);
    switch (m) {
        case ZYDIS_MNEMONIC_CMP:
        case ZYDIS_MNEMONIC_TEST:
            return reg_only_0 && simple_1 && (sz == 8u || sz == 16u || sz == 32u);
        case ZYDIS_MNEMONIC_ADD:
        case ZYDIS_MNEMONIC_SUB:
        case ZYDIS_MNEMONIC_AND:
        case ZYDIS_MNEMONIC_OR:
        case ZYDIS_MNEMONIC_XOR:
            return reg_only_0 && simple_1 && (sz == 32u) && map_gpr32(d->ops[0].reg.value) >= 0;
        case ZYDIS_MNEMONIC_NEG:
            return reg_only_0 && (sz == 32u) && map_gpr32(d->ops[0].reg.value) >= 0;
        case ZYDIS_MNEMONIC_COMISS:
        case ZYDIS_MNEMONIC_UCOMISS:
        case ZYDIS_MNEMONIC_COMISD:
        case ZYDIS_MNEMONIC_UCOMISD:
            return reg_only_0 && (d->ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) &&
                   map_xmm(d->ops[0].reg.value) >= 0 && map_xmm(d->ops[1].reg.value) >= 0;
        default:
            return 0;
    }
}

static int insn_reads_flags(ZydisMnemonic m) {
    if (mnemonic_to_jcc(m) >= 0 || mnemonic_to_setcc(m) >= 0 || mnemonic_to_cmovcc(m) >= 0) return 1;
    switch (m) {
        case ZYDIS_MNEMONIC_ADC: case ZYDIS_MNEMONIC_SBB: case ZYDIS_MNEMONIC_PUSHFD:
        case ZYDIS_MNEMONIC_LAHF: case ZYDIS_MNEMONIC_SAHF:
        case ZYDIS_MNEMONIC_LOOPE: case ZYDIS_MNEMONIC_LOOPNE:
        case ZYDIS_MNEMONIC_RCL: case ZYDIS_MNEMONIC_RCR:
        case ZYDIS_MNEMONIC_INC: case ZYDIS_MNEMONIC_DEC: /* Preserves CF! */
        case ZYDIS_MNEMONIC_BT: /* Preserves ZF/SF/OF/PF! */
        case ZYDIS_MNEMONIC_BSF: case ZYDIS_MNEMONIC_BSR: /* Preserves non-ZF bits! */
        case ZYDIS_MNEMONIC_MOVSB: case ZYDIS_MNEMONIC_MOVSD:
        case ZYDIS_MNEMONIC_STOSB: case ZYDIS_MNEMONIC_STOSD: /* Reads DF! */
            return 1;
        default:
            return 0;
    }
}

/* Conservative forward lookahead (up to 8 insns): returns 0 ONLY if target is mathematically
 * guaranteed to overwrite all 6 arithmetic flags (CF/PF/AF/ZF/SF/OF) before any flag read! */
static int jit_target_needs_eflags(uint32_t va, uintptr_t mem_base) {
    if (va < SKYRECOM_MIN_VALID_VA || !jit_va_is_vm_local(va)) return 1;
    uint32_t cur = va;
    for (int step = 0; step < 8; ++step) {
        if (cur < SKYRECOM_MIN_VALID_VA || !skyrecom_memory_is_readable(cur, 15u)) return 1;
        const uint8_t* code = (const uint8_t*)(mem_base + (uintptr_t)cur);
        ZydisDecodedInstruction insn;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&s_jit_decoder, code, 15u, &insn, ops))) return 1;
        ZydisMnemonic m = insn.mnemonic;
        if ((insn.attributes & ZYDIS_ATTRIB_HAS_LOCK) != 0u) return 1;
        /* INC/DEC overwrite ZF/SF/OF/PF/AF and do NOT read CF (merely leave CF untouched):
         * keep scanning so `inc esi; cmp byte [esi], ...` still proves all 6 flags dead! */
        if (m == ZYDIS_MNEMONIC_INC || m == ZYDIS_MNEMONIC_DEC) {
            cur += (uint32_t)insn.length;
            continue;
        }
        if (insn_reads_flags(m)) return 1;
        switch (m) {
            /* Unconditionally clobbers all 6 arithmetic flags (CF/PF/AF/ZF/SF/OF) */
            case ZYDIS_MNEMONIC_CMP: case ZYDIS_MNEMONIC_TEST:
            case ZYDIS_MNEMONIC_ADD: case ZYDIS_MNEMONIC_SUB:
            case ZYDIS_MNEMONIC_AND: case ZYDIS_MNEMONIC_OR: case ZYDIS_MNEMONIC_XOR:
            case ZYDIS_MNEMONIC_NEG:
            case ZYDIS_MNEMONIC_COMISS: case ZYDIS_MNEMONIC_UCOMISS:
            case ZYDIS_MNEMONIC_COMISD: case ZYDIS_MNEMONIC_UCOMISD:
                return 0;
            /* Pure flag-neutral instructions -> keep scanning */
            case ZYDIS_MNEMONIC_MOV: case ZYDIS_MNEMONIC_MOVZX: case ZYDIS_MNEMONIC_MOVSX:
            case ZYDIS_MNEMONIC_LEA: case ZYDIS_MNEMONIC_PUSH: case ZYDIS_MNEMONIC_POP:
            case ZYDIS_MNEMONIC_NOP: case ZYDIS_MNEMONIC_CDQ: case ZYDIS_MNEMONIC_CWDE:
            case ZYDIS_MNEMONIC_BSWAP: case ZYDIS_MNEMONIC_NOT: case ZYDIS_MNEMONIC_LEAVE:
            case ZYDIS_MNEMONIC_MOVSS: case ZYDIS_MNEMONIC_MOVSD:
            case ZYDIS_MNEMONIC_MOVAPS: case ZYDIS_MNEMONIC_MOVUPS:
            case ZYDIS_MNEMONIC_MOVDQA: case ZYDIS_MNEMONIC_MOVDQU:
            case ZYDIS_MNEMONIC_MOVD: case ZYDIS_MNEMONIC_MOVQ:
            case ZYDIS_MNEMONIC_ADDSS: case ZYDIS_MNEMONIC_SUBSS:
            case ZYDIS_MNEMONIC_MULSS: case ZYDIS_MNEMONIC_DIVSS:
            case ZYDIS_MNEMONIC_XORPS: case ZYDIS_MNEMONIC_XORPD:
            case ZYDIS_MNEMONIC_PXOR: case ZYDIS_MNEMONIC_FLD: case ZYDIS_MNEMONIC_FSTP:
                cur += (uint32_t)insn.length;
                break;
            case ZYDIS_MNEMONIC_JMP:
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    cur = (uint32_t)(cur + (uint32_t)insn.length + (int32_t)ops[0].imm.value.s);
                    if (!jit_va_is_vm_local(cur)) return 1;
                    break;
                }
                return 1;
            default:
                return 1;
        }
    }
    return 1;
}

/* ============================================================================
 * Basic Block Compiler (Decode up to 64 x86 insns -> Native ARM64)
 * ============================================================================ */
static void* jit_compile_block_locked(uint32_t entry_eip, uintptr_t mem_base) {
    uint32_t epoch8 = __atomic_load_n(&s_jit_epoch, __ATOMIC_ACQUIRE) & 0xFFu;
    uint32_t existing_w = jit_lut_lookup_word(entry_eip, epoch8);
    if (existing_w != 0u) {
        return (void*)(s_rx_base + (size_t)existing_w * 4u);
    }
    if (s_arena_words + JIT_MAX_BLOCK_WORDS >= s_arena_cap_words) {
        return NULL; /* Arena full -> graceful interpreter fallback */
    }
    jit_resolve_hot_win32_locked();

    /* 1. Decode candidate superblock (continues across up to 4 forward Jcc fallthroughs!) */
    jit_dec_insn_t blk[JIT_MAX_BLOCK_INSNS];
    uint32_t count = 0u;
    uint32_t cur_eip = entry_eip;
    uint32_t fwd_jcc_cnt = 0u;
    while (count < JIT_MAX_BLOCK_INSNS) {
        if (cur_eip < SKYRECOM_MIN_VALID_VA) break;
        const uint8_t* code = (const uint8_t*)(mem_base + (uintptr_t)cur_eip);
        ZydisDecodedOperand tmp_ops[ZYDIS_MAX_OPERAND_COUNT];
        ZyanStatus st = ZydisDecoderDecodeFull(&s_jit_decoder, code, 15u, &blk[count].insn, tmp_ops);
        if (!ZYAN_SUCCESS(st)) break;
        blk[count].eip = cur_eip;
        uint32_t nc = (blk[count].insn.operand_count < 4u) ? blk[count].insn.operand_count : 4u;
        memset(blk[count].ops, 0, sizeof(blk[count].ops));
        if (nc > 0u) memcpy(blk[count].ops, tmp_ops, sizeof(ZydisDecodedOperand) * nc);
        ZydisMnemonic m = blk[count].insn.mnemonic;
        uint32_t ieip_cur = cur_eip;
        cur_eip += (uint32_t)blk[count].insn.length;
        count++;

        /* Stop decoding at unconditional/call/ret/backward-branch terminators */
        if (m == ZYDIS_MNEMONIC_JMP || m == ZYDIS_MNEMONIC_CALL || m == ZYDIS_MNEMONIC_RET ||
            m == ZYDIS_MNEMONIC_JECXZ || m == ZYDIS_MNEMONIC_LOOP ||
            m == ZYDIS_MNEMONIC_LOOPE || m == ZYDIS_MNEMONIC_LOOPNE ||
            m == ZYDIS_MNEMONIC_INT3 || m == ZYDIS_MNEMONIC_UD2) {
            break;
        }
        if (mnemonic_to_jcc(m) >= 0) {
            uint32_t tgt = (uint32_t)(cur_eip + (int32_t)blk[count - 1u].ops[0].imm.value.s);
            /* Backward Jcc closes a loop -> end superblock here; forward Jcc continues fallthrough up to 4x! */
            if (tgt <= ieip_cur || fwd_jcc_cnt >= 4u || !jit_va_is_vm_local(cur_eip)) {
                break;
            }
            fwd_jcc_cnt++;
        }
    }
    if (count == 0u) return SKYRECOM_JIT_INTERP_ONLY;

    /* 2. Backward flag-liveness pass (arithmetic flags volatile across C/C++ CALL & RET; DF stays in w14!) */
    uint8_t flag_live[JIT_MAX_BLOCK_INSNS];
    ZydisMnemonic end_m = blk[count - 1u].insn.mnemonic;
    int live = (end_m == ZYDIS_MNEMONIC_RET || end_m == ZYDIS_MNEMONIC_CALL) ? 0 : 1;
    for (int i = (int)count - 1; i >= 0; --i) {
        flag_live[i] = (uint8_t)live;
        if (can_jit_clobber_all_flags_safely(&blk[i])) live = 0;
        if (insn_reads_flags(blk[i].insn.mnemonic)) live = 1;
    }

    /* 3. Emit ARM64 code into temporary buffer, then commit to executable arena */
    uint32_t tmp_words[JIT_MAX_BLOCK_WORDS];
    arm64_emit_t e;
    e.buf      = tmp_words;
    e.pos      = 0u;
    e.cap      = JIT_MAX_BLOCK_WORDS;
    e.overflow = 0;

    uint32_t block_base_w = s_arena_words;
    int flags_mode = FLAGS_IN_W14;
    uint32_t emitted_insns = 0u;
    int terminated = 0;
    uint32_t fallthrough_eip = entry_eip;
    jit_bp_local_t bp_local;
    bp_local.count = 0u;

    /* Superblock local instruction start positions & deferred cold side-exit stubs */
    uint32_t blk_pos[JIT_MAX_BLOCK_INSNS];
    uint8_t  blk_fmod[JIT_MAX_BLOCK_INSNS];
    typedef struct {
        uint32_t patch_pos;
        uint32_t target_va;
        int      flags_mode;
        uint8_t  need_mat;
        uint8_t  is_cbnz;
        uint8_t  cond;
    } jit_side_exit_t;
    jit_side_exit_t side_exits[8];
    uint32_t side_exit_cnt = 0u;

    for (uint32_t i = 0u; i < count; ++i) {
        blk_pos[i]  = e.pos;
        blk_fmod[i] = (uint8_t)flags_mode;
        const ZydisDecodedInstruction* insn = &blk[i].insn;
        const ZydisDecodedOperand*     ops  = blk[i].ops;
        const uint32_t ieip     = blk[i].eip;
        const uint32_t next_eip = ieip + (uint32_t)insn->length;
        const ZydisMnemonic m   = insn->mnemonic;
        const int flive         = (int)flag_live[i];

        /* Wave 20: Native ARM64 LL/SC (LDAXR/STLXR) for hot LOCK atomics in modern C++ SKSE DLLs
         * (Themis_OAR, Coeus, LockOn, Rhea, KHAOS, JContainers, hdtPE: std::shared_ptr / std::atomic / BSFixedString).
         * Unaligned addresses safely bail out to the C interpreter with zero side effects! */
        if ((insn->attributes & ZYDIS_ATTRIB_HAS_LOCK) != 0u) {
            uint32_t l_save_pos  = e.pos;
            int      l_save_fmod = flags_mode;
            int      l_handled   = 0;

            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[0].size == 32u) {
                if (m == ZYDIS_MNEMONIC_XADD && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].size == 32u) {
                    int rsrc = map_gpr32(ops[1].reg.value);
                    if (rsrc >= 0 && emit_calc_ea(&e, &ops[0], 1, R9)) {
                        emit_materialize_eflags(&e, &flags_mode);
                        em_ubfm32(&e, R12, R9, 0, 1);
                        uint32_t unaligned_br = e.pos;
                        em_cbnz32(&e, R12, 0);
                        em_add_x_uxtw(&e, R8, R_MEM, R9);
                        em_mov_reg(&e, 0, R7, rsrc);
                        uint32_t loop_pos = e.pos;
                        em_ldaxr32(&e, R10, R8);
                        em_add_reg(&e, 0, 0, R11, R10, R7, 0, 0);
                        em_stlxr32(&e, R12, R11, R8);
                        em_cbnz32(&e, R12, (int32_t)loop_pos - (int32_t)e.pos);
                        em_mov_reg(&e, 0, rsrc, R10);
                        if (flive) {
                            em_add_reg(&e, 0, 1, R_PF_RES, R10, R7, 0, 0);
                            flags_mode = FLAGS_ARM64_ADD;
                        }
                        uint32_t done_br = e.pos;
                        em_b(&e, 0);
                        /* Unaligned cold fallback -> interpreter at ieip */
                        uint32_t bail_lbl = e.pos;
                        e.buf[unaligned_br] = 0x35000000u | ((((uint32_t)(bail_lbl - unaligned_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                        em_mov_imm32(&e, R0, ieip);
                        em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                        uint32_t after_lbl = e.pos;
                        e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                        l_handled = 1;
                    }
                } else if (m == ZYDIS_MNEMONIC_CMPXCHG && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].size == 32u) {
                    int rsrc = map_gpr32(ops[1].reg.value);
                    if (rsrc >= 0 && emit_calc_ea(&e, &ops[0], 1, R9)) {
                        emit_materialize_eflags(&e, &flags_mode);
                        em_ubfm32(&e, R12, R9, 0, 1);
                        uint32_t unaligned_br = e.pos;
                        em_cbnz32(&e, R12, 0);
                        em_add_x_uxtw(&e, R8, R_MEM, R9);
                        em_mov_reg(&e, 0, R7, G_EAX); /* Save original EAX for exact CMP flags */
                        em_mov_reg(&e, 0, R6, rsrc);  /* Snapshot new value in case rsrc == G_EAX */
                        uint32_t loop_pos = e.pos;
                        em_ldaxr32(&e, R10, R8);
                        em_sub_reg(&e, 0, 1, RZR, R10, R7, 0, 0); /* CMP old, EAX_orig */
                        uint32_t fail_br = e.pos;
                        em_bcond(&e, CC_NE, 0);
                        em_stlxr32(&e, R12, R6, R8);
                        em_cbnz32(&e, R12, (int32_t)loop_pos - (int32_t)e.pos);
                        uint32_t ok_br = e.pos;
                        em_b(&e, 0);
                        /* Fail path: CLREX + EAX = old */
                        uint32_t fail_lbl = e.pos;
                        e.buf[fail_br] = 0x54000000u | ((((uint32_t)(fail_lbl - fail_br)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                        em_clrex(&e);
                        em_mov_reg(&e, 0, G_EAX, R10);
                        /* Merge: compute exact x86 CMP EAX_orig, old flags */
                        uint32_t merge_lbl = e.pos;
                        e.buf[ok_br] = 0x14000000u | (((uint32_t)(merge_lbl - ok_br)) & 0x03FFFFFFu);
                        if (flive) {
                            em_sub_reg(&e, 0, 1, R_PF_RES, R7, R10, 0, 0);
                            flags_mode = FLAGS_ARM64_CMP;
                        }
                        uint32_t done_br = e.pos;
                        em_b(&e, 0);
                        /* Unaligned cold fallback -> interpreter at ieip */
                        uint32_t bail_lbl = e.pos;
                        e.buf[unaligned_br] = 0x35000000u | ((((uint32_t)(bail_lbl - unaligned_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                        em_mov_imm32(&e, R0, ieip);
                        em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                        uint32_t after_lbl = e.pos;
                        e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                        l_handled = 1;
                    }
                } else if ((m == ZYDIS_MNEMONIC_INC || m == ZYDIS_MNEMONIC_DEC) && emit_calc_ea(&e, &ops[0], 1, R9)) {
                    emit_materialize_eflags(&e, &flags_mode);
                    em_ubfm32(&e, R12, R9, 0, 1);
                    uint32_t unaligned_br = e.pos;
                    em_cbnz32(&e, R12, 0);
                    em_add_x_uxtw(&e, R8, R_MEM, R9);
                    uint32_t loop_pos = e.pos;
                    em_ldaxr32(&e, R10, R8);
                    if (m == ZYDIS_MNEMONIC_INC) em_add_imm(&e, 0, 0, R11, R10, 1u, 0);
                    else                         em_sub_imm(&e, 0, 0, R11, R10, 1u, 0);
                    em_stlxr32(&e, R12, R11, R8);
                    em_cbnz32(&e, R12, (int32_t)loop_pos - (int32_t)e.pos);
                    if (flive) {
                        if (m == ZYDIS_MNEMONIC_INC) em_add_imm(&e, 0, 1, R_PF_RES, R10, 1u, 0);
                        else                         em_sub_imm(&e, 0, 1, R_PF_RES, R10, 1u, 0);
                        flags_mode = FLAGS_ARM64_INC;
                    }
                    uint32_t done_br = e.pos;
                    em_b(&e, 0);
                    uint32_t bail_lbl = e.pos;
                    e.buf[unaligned_br] = 0x35000000u | ((((uint32_t)(bail_lbl - unaligned_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                    em_mov_imm32(&e, R0, ieip);
                    em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                    uint32_t after_lbl = e.pos;
                    e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                    l_handled = 1;
                } else if (m == ZYDIS_MNEMONIC_XCHG && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].size == 32u) {
                    int rsrc = map_gpr32(ops[1].reg.value);
                    if (rsrc >= 0 && emit_calc_ea(&e, &ops[0], 1, R9)) {
                        emit_materialize_eflags(&e, &flags_mode);
                        em_ubfm32(&e, R12, R9, 0, 1);
                        uint32_t unaligned_br = e.pos;
                        em_cbnz32(&e, R12, 0);
                        em_add_x_uxtw(&e, R8, R_MEM, R9);
                        em_mov_reg(&e, 0, R7, rsrc);
                        uint32_t loop_pos = e.pos;
                        em_ldaxr32(&e, R10, R8);
                        em_stlxr32(&e, R12, R7, R8);
                        em_cbnz32(&e, R12, (int32_t)loop_pos - (int32_t)e.pos);
                        em_mov_reg(&e, 0, rsrc, R10);
                        uint32_t done_br = e.pos;
                        em_b(&e, 0);
                        uint32_t bail_lbl = e.pos;
                        e.buf[unaligned_br] = 0x35000000u | ((((uint32_t)(bail_lbl - unaligned_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                        em_mov_imm32(&e, R0, ieip);
                        em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                        uint32_t after_lbl = e.pos;
                        e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                        l_handled = 1;
                    }
                }
            }

            if (!l_handled || e.overflow) {
                e.pos      = l_save_pos;
                flags_mode = l_save_fmod;
                e.overflow = 0;
                fallthrough_eip = ieip;
                break;
            }
            emitted_insns++;
            fallthrough_eip = next_eip;
            if (e.pos + 96u >= e.cap) break;
            continue;
        }

        uint32_t save_pos  = e.pos;
        int      save_fmod = flags_mode;
        int      ok        = 1;

        int jcc = mnemonic_to_jcc(m);
        if (jcc >= 0) {
            uint32_t target = (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s);
            int acc = map_x86_cc_to_arm64(jcc, flags_mode);
            int is_last = (i + 1u == count);
            if (!is_last && side_exit_cnt < 8u) {
                /* Superblock forward Jcc side-exit: 1-cycle B.cond to deferred cold stub;
                 * hot fallthrough executes the very next instruction with ZERO taken branches! */
                if (acc >= 0) {
                    int tgt_needs = jit_target_needs_eflags(target, mem_base);
                    if (!tgt_needs) {
                        uint32_t target_w = jit_lut_lookup_word(target, epoch8);
                        if (target_w != 0u) {
                            int32_t rel_t = (int32_t)target_w - (int32_t)(block_base_w + e.pos);
                            if (rel_t >= -260000 && rel_t <= 260000) {
                                em_bcond(&e, acc, rel_t);
                                s_stat_chains++;
                                emitted_insns++;
                                fallthrough_eip = next_eip;
                                continue;
                            }
                        }
                    }
                    side_exits[side_exit_cnt].patch_pos  = e.pos;
                    side_exits[side_exit_cnt].target_va  = target;
                    side_exits[side_exit_cnt].flags_mode = flags_mode;
                    side_exits[side_exit_cnt].need_mat   = (uint8_t)(tgt_needs && flags_mode != FLAGS_IN_W14);
                    side_exits[side_exit_cnt].is_cbnz    = 0u;
                    side_exits[side_exit_cnt].cond       = (uint8_t)acc;
                    side_exit_cnt++;
                    em_bcond(&e, acc, 0);
                } else {
                    emit_eval_cc_to_reg(&e, jcc, &flags_mode, R12);
                    side_exits[side_exit_cnt].patch_pos  = e.pos;
                    side_exits[side_exit_cnt].target_va  = target;
                    side_exits[side_exit_cnt].flags_mode = FLAGS_IN_W14;
                    side_exits[side_exit_cnt].need_mat   = 0u;
                    side_exits[side_exit_cnt].is_cbnz    = 1u;
                    side_exits[side_exit_cnt].cond       = 0u;
                    side_exit_cnt++;
                    em_cbnz32(&e, R12, 0);
                }
                emitted_insns++;
                fallthrough_eip = next_eip;
                continue;
            }
            /* Terminating Jcc (backward loop backedge or final branch of superblock) */
            if (acc >= 0) {
                int tgt_needs = jit_target_needs_eflags(target, mem_base);
                int ft_needs  = jit_target_needs_eflags(next_eip, mem_base);
                if (!tgt_needs && !ft_needs) {
                    /* Check intra-superblock backward loop target first (1-cycle B.cond -N!) */
                    int32_t local_pos = -1;
                    for (uint32_t k = 0u; k <= i; ++k) {
                        if (blk[k].eip == target && blk_fmod[k] == FLAGS_IN_W14) {
                            local_pos = (int32_t)blk_pos[k];
                            break;
                        }
                    }
                    if (local_pos >= 0) {
                        em_bcond(&e, acc, local_pos - (int32_t)e.pos);
                        s_stat_chains++;
                        emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                        emitted_insns++;
                        terminated = 1;
                        break;
                    }
                    uint32_t target_w = (target == entry_eip) ? block_base_w
                                        : jit_lut_lookup_word(target, epoch8);
                    if (target_w != 0u) {
                        int32_t rel_t = (int32_t)target_w - (int32_t)(block_base_w + e.pos);
                        if (rel_t >= -260000 && rel_t <= 260000) {
                            em_bcond(&e, acc, rel_t);
                            s_stat_chains++;
                            emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                            emitted_insns++;
                            terminated = 1;
                            break;
                        }
                    }
                    uint32_t patch_idx = e.pos;
                    em_bcond(&e, acc ^ 1, 0);
                    emit_jump_to_va(&e, block_base_w, target, entry_eip, epoch8, 1, &bp_local);
                    int32_t rel = (int32_t)e.pos - (int32_t)patch_idx;
                    e.buf[patch_idx] = 0x54000000u | (((uint32_t)rel & 0x7FFFFu) << 5) | (uint32_t)((acc ^ 1) & 15);
                    emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                } else {
                    em_cset32(&e, R12, acc);
                    emit_materialize_eflags(&e, &flags_mode);
                    uint32_t patch_idx = e.pos;
                    em_cbz32(&e, R12, 0);
                    emit_jump_to_va(&e, block_base_w, target, entry_eip, epoch8, 1, &bp_local);
                    int32_t rel = (int32_t)e.pos - (int32_t)patch_idx;
                    e.buf[patch_idx] = 0x34000000u | (((uint32_t)rel & 0x7FFFFu) << 5) | (uint32_t)R12;
                    emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                }
            } else {
                emit_eval_cc_to_reg(&e, jcc, &flags_mode, R12);
                uint32_t patch_idx = e.pos;
                em_cbz32(&e, R12, 0);
                emit_jump_to_va(&e, block_base_w, target, entry_eip, epoch8, 1, &bp_local);
                int32_t rel = (int32_t)e.pos - (int32_t)patch_idx;
                e.buf[patch_idx] = 0x34000000u | (((uint32_t)rel & 0x7FFFFu) << 5) | (uint32_t)R12;
                emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
            }
            emitted_insns++;
            terminated = 1;
            break;
        }

        switch (m) {
            case ZYDIS_MNEMONIC_PAUSE:
                em_dmb_ish(&e);
                em_yield(&e);
                break;
            case ZYDIS_MNEMONIC_RDTSC:
                em_mrs_cntvct(&e, R10);
                em_mov_reg(&e, 0, G_EAX, R10);
                em_ubfm64(&e, G_EDX, R10, 32, 63);
                break;
            case ZYDIS_MNEMONIC_NOP:
            case ZYDIS_MNEMONIC_PREFETCHT0: case ZYDIS_MNEMONIC_PREFETCHT1:
            case ZYDIS_MNEMONIC_PREFETCHT2: case ZYDIS_MNEMONIC_PREFETCHNTA:
            case ZYDIS_MNEMONIC_PREFETCHW:
                break;

            case ZYDIS_MNEMONIC_CLC:
                emit_materialize_eflags(&e, &flags_mode);
                em_mov_imm32(&e, R10, ~X86_CF);
                em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                break;
            case ZYDIS_MNEMONIC_STC:
                emit_materialize_eflags(&e, &flags_mode);
                em_movz(&e, 0, R10, X86_CF, 0);
                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                break;
            case ZYDIS_MNEMONIC_CLD:
                emit_materialize_eflags(&e, &flags_mode);
                em_mov_imm32(&e, R10, ~X86_DF);
                em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                break;
            case ZYDIS_MNEMONIC_STD:
                emit_materialize_eflags(&e, &flags_mode);
                em_movz(&e, 0, R10, X86_DF, 0);
                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                break;
            case ZYDIS_MNEMONIC_LAHF:
                emit_materialize_eflags(&e, &flags_mode);
                em_movz(&e, 0, R11, 0x00D5u, 0);
                em_and_reg(&e, 0, 0, R10, R_EFLAGS, R11, 0, 0);
                em_movz(&e, 0, R11, 0x0002u, 0);
                em_orr_reg(&e, 0, R10, R10, R11, 0, 0);
                em_bfi32(&e, G_EAX, R10, 8, 8);
                break;
            case ZYDIS_MNEMONIC_SAHF:
                emit_materialize_eflags(&e, &flags_mode);
                em_ubfm32(&e, R10, G_EAX, 8, 15);
                em_movz(&e, 0, R11, 0x00D5u, 0);
                em_and_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                em_mov_imm32(&e, R11, ~0x00D5u);
                em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                em_movz(&e, 0, R11, 0x0002u, 0);
                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                break;

            /* ==================== Data Movement ==================== */
            case ZYDIS_MNEMONIC_MOV:
            case ZYDIS_MNEMONIC_MOVNTI: {
                uint32_t bits = ops[0].size;
                if (bits != 8u && bits != 16u && bits != 32u) { ok = 0; break; }
                /* Fast reg32 <- reg32 / mem32 directly into destination GPR! */
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0 && bits == 32u) {
                    ok = emit_read_op(&e, &ops[1], 32u, rd);
                } else {
                    ok = emit_read_op(&e, &ops[1], bits, R10) && emit_write_op(&e, &ops[0], bits, R10);
                }
                break;
            }
            case ZYDIS_MNEMONIC_MOVZX: {
                uint32_t sbits = ops[1].size, dbits = ops[0].size;
                if ((sbits != 8u && sbits != 16u) || (dbits != 16u && dbits != 32u)) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && dbits == 32u) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0) {
                    ok = emit_read_op(&e, &ops[1], sbits, rd);
                } else {
                    ok = emit_read_op(&e, &ops[1], sbits, R10) && emit_write_op(&e, &ops[0], dbits, R10);
                }
                break;
            }
            case ZYDIS_MNEMONIC_MOVSX: {
                uint32_t sbits = ops[1].size, dbits = ops[0].size;
                if ((sbits != 8u && sbits != 16u) || (dbits != 16u && dbits != 32u)) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && dbits == 32u) ? map_gpr32(ops[0].reg.value) : R10;
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    if (!emit_calc_ea(&e, &ops[1], 1, R9)) { ok = 0; break; }
                    if (sbits == 8u) em_ldrsb_reg(&e, rd, R_MEM, R9);
                    else             em_ldrsh_reg(&e, rd, R_MEM, R9);
                } else {
                    if (!emit_read_op(&e, &ops[1], sbits, rd)) { ok = 0; break; }
                    if (sbits == 8u) em_sbfm32(&e, rd, rd, 0, 7);
                    else             em_sbfm32(&e, rd, rd, 0, 15);
                }
                if (rd == R10) ok = emit_write_op(&e, &ops[0], dbits, R10);
                break;
            }
            case ZYDIS_MNEMONIC_LEA: {
                if (ops[0].size != 32u || ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER) { ok = 0; break; }
                int rd = map_gpr32(ops[0].reg.value);
                if (rd < 0) { ok = 0; break; }
                /* Compute EA into scratch R9 first to avoid clobbering index when rd == index! */
                ok = emit_calc_ea(&e, &ops[1], 0, R9);
                if (ok) em_mov_reg(&e, 0, rd, R9);
                break;
            }
            case ZYDIS_MNEMONIC_CDQ:
                em_asr32_imm(&e, G_EDX, G_EAX, 31);
                break;
            case ZYDIS_MNEMONIC_CWDE:
                em_sbfm32(&e, G_EAX, G_EAX, 0, 15);
                break;
            case ZYDIS_MNEMONIC_BSWAP: {
                int rd = map_gpr32(ops[0].reg.value);
                if (rd < 0) { ok = 0; break; }
                em_rev32(&e, rd, rd);
                break;
            }

            /* ==================== Stack ==================== */
            case ZYDIS_MNEMONIC_PUSH: {
                if (ops[0].size == 16u && ops[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) { ok = 0; break; }
                if (!emit_read_op(&e, &ops[0], 32u, R10)) { ok = 0; break; }
                em_sub_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                em_str32_reg(&e, R10, R_MEM, G_ESP);
                break;
            }
            case ZYDIS_MNEMONIC_POP: {
                if (ops[0].size != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0 && rd != G_ESP) {
                    em_ldr32_reg(&e, rd, R_MEM, G_ESP);
                    em_add_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                } else {
                    em_ldr32_reg(&e, R10, R_MEM, G_ESP);
                    em_add_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                    ok = emit_write_op(&e, &ops[0], 32u, R10);
                }
                break;
            }
            case ZYDIS_MNEMONIC_LEAVE:
                em_mov_reg(&e, 0, G_ESP, G_EBP);
                em_ldr32_reg(&e, G_EBP, R_MEM, G_ESP);
                em_add_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                break;

            /* ==================== Integer ALU ==================== */
            case ZYDIS_MNEMONIC_ADD: {
                uint32_t bits = ops[0].size;
                if (bits == 8u || bits == 16u) {
                    if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        if (bits == 8u) em_ldrb_reg(&e, R10, R_MEM, R9);
                        else            em_ldrh_reg(&e, R10, R_MEM, R9);
                    } else if (!emit_read_gpr(&e, ops[0].reg.value, R10)) { ok = 0; break; }
                    if (flive) {
                        int sh = (bits == 8u) ? 24 : 16;
                        em_lsl32_imm(&e, R10, R10, sh);
                        em_lsl32_imm(&e, R11, R11, sh);
                        em_add_reg(&e, 0, 1, R10, R10, R11, 0, 0);
                        em_lsr32_imm(&e, R10, R10, sh);
                        em_mov_reg(&e, 0, R_PF_RES, R10);
                        flags_mode = FLAGS_ARM64_ADD;
                    } else {
                        em_add_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                    }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (bits == 8u) em_strb_reg(&e, R10, R_MEM, R9);
                        else            em_strh_reg(&e, R10, R_MEM, R9);
                    } else ok = emit_write_gpr(&e, ops[0].reg.value, R10);
                    break;
                }
                if (bits != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0 && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    int32_t imm = (int32_t)ops[1].imm.value.s;
                    if (!flive && imm >= 0 && imm < 4096) {
                        em_add_imm(&e, 0, 0, rd, rd, (uint32_t)imm, 0);
                    } else if (!flive && imm < 0 && imm > -4096) {
                        em_sub_imm(&e, 0, 0, rd, rd, (uint32_t)(-imm), 0);
                    } else {
                        em_mov_imm32(&e, R11, (uint32_t)imm);
                        em_add_reg(&e, 0, flive ? 1 : 0, rd, rd, R11, 0, 0);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_ADD; }
                    }
                } else {
                    if (!emit_read_op(&e, &ops[1], 32u, R11)) { ok = 0; break; }
                    if (rd >= 0) {
                        em_add_reg(&e, 0, flive ? 1 : 0, rd, rd, R11, 0, 0);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_ADD; }
                    } else {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        em_ldr32_reg(&e, R10, R_MEM, R9);
                        em_add_reg(&e, 0, flive ? 1 : 0, R_PF_RES, R10, R11, 0, 0);
                        em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                        if (flive) flags_mode = FLAGS_ARM64_ADD;
                    }
                }
                break;
            }
            case ZYDIS_MNEMONIC_SUB: {
                uint32_t bits = ops[0].size;
                if (bits == 8u || bits == 16u) {
                    if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        if (bits == 8u) em_ldrb_reg(&e, R10, R_MEM, R9);
                        else            em_ldrh_reg(&e, R10, R_MEM, R9);
                    } else if (!emit_read_gpr(&e, ops[0].reg.value, R10)) { ok = 0; break; }
                    if (flive) {
                        int sh = (bits == 8u) ? 24 : 16;
                        em_lsl32_imm(&e, R10, R10, sh);
                        em_lsl32_imm(&e, R11, R11, sh);
                        em_sub_reg(&e, 0, 1, R10, R10, R11, 0, 0);
                        em_lsr32_imm(&e, R10, R10, sh);
                        em_mov_reg(&e, 0, R_PF_RES, R10);
                        flags_mode = FLAGS_ARM64_CMP;
                    } else {
                        em_sub_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                    }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (bits == 8u) em_strb_reg(&e, R10, R_MEM, R9);
                        else            em_strh_reg(&e, R10, R_MEM, R9);
                    } else ok = emit_write_gpr(&e, ops[0].reg.value, R10);
                    break;
                }
                if (bits != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0 && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    int32_t imm = (int32_t)ops[1].imm.value.s;
                    if (!flive && imm >= 0 && imm < 4096) {
                        em_sub_imm(&e, 0, 0, rd, rd, (uint32_t)imm, 0);
                    } else if (!flive && imm < 0 && imm > -4096) {
                        em_add_imm(&e, 0, 0, rd, rd, (uint32_t)(-imm), 0);
                    } else {
                        em_mov_imm32(&e, R11, (uint32_t)imm);
                        em_sub_reg(&e, 0, flive ? 1 : 0, rd, rd, R11, 0, 0);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_CMP; }
                    }
                } else {
                    if (!emit_read_op(&e, &ops[1], 32u, R11)) { ok = 0; break; }
                    if (rd >= 0) {
                        em_sub_reg(&e, 0, flive ? 1 : 0, rd, rd, R11, 0, 0);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_CMP; }
                    } else {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        em_ldr32_reg(&e, R10, R_MEM, R9);
                        em_sub_reg(&e, 0, flive ? 1 : 0, R_PF_RES, R10, R11, 0, 0);
                        em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                        if (flive) flags_mode = FLAGS_ARM64_CMP;
                    }
                }
                break;
            }
            case ZYDIS_MNEMONIC_CMP: {
                uint32_t bits = ops[0].size;
                if (bits != 8u && bits != 16u && bits != 32u) { ok = 0; break; }
                if (!flive) break;
                if (!emit_read_op(&e, &ops[0], bits, R10)) { ok = 0; break; }
                if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                if (bits == 8u) {
                    em_sub_reg(&e, 0, 0, R_PF_RES, R10, R11, 0, 0);
                    em_lsl32_imm(&e, R10, R10, 24);
                    em_lsl32_imm(&e, R11, R11, 24);
                    em_sub_reg(&e, 0, 1, RZR, R10, R11, 0, 0);
                } else if (bits == 16u) {
                    em_sub_reg(&e, 0, 0, R_PF_RES, R10, R11, 0, 0);
                    em_lsl32_imm(&e, R10, R10, 16);
                    em_lsl32_imm(&e, R11, R11, 16);
                    em_sub_reg(&e, 0, 1, RZR, R10, R11, 0, 0);
                } else {
                    em_sub_reg(&e, 0, 1, R_PF_RES, R10, R11, 0, 0);
                }
                flags_mode = FLAGS_ARM64_CMP;
                break;
            }
            case ZYDIS_MNEMONIC_TEST: {
                uint32_t bits = ops[0].size;
                if (bits != 8u && bits != 16u && bits != 32u) { ok = 0; break; }
                if (!flive) break;
                if (!emit_read_op(&e, &ops[0], bits, R10)) { ok = 0; break; }
                if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                if (bits == 8u) {
                    em_and_reg(&e, 0, 0, R_PF_RES, R10, R11, 0, 0);
                    em_lsl32_imm(&e, R10, R_PF_RES, 24);
                    em_and_reg(&e, 0, 1, RZR, R10, R10, 0, 0);
                } else if (bits == 16u) {
                    em_and_reg(&e, 0, 0, R_PF_RES, R10, R11, 0, 0);
                    em_lsl32_imm(&e, R10, R_PF_RES, 16);
                    em_and_reg(&e, 0, 1, RZR, R10, R10, 0, 0);
                } else {
                    em_and_reg(&e, 0, 1, R_PF_RES, R10, R11, 0, 0);
                }
                flags_mode = FLAGS_ARM64_LOGIC;
                break;
            }
            case ZYDIS_MNEMONIC_AND:
            case ZYDIS_MNEMONIC_OR:
            case ZYDIS_MNEMONIC_XOR: {
                uint32_t bits = ops[0].size;
                if (bits == 8u || bits == 16u) {
                    if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        if (bits == 8u) em_ldrb_reg(&e, R10, R_MEM, R9);
                        else            em_ldrh_reg(&e, R10, R_MEM, R9);
                    } else if (!emit_read_gpr(&e, ops[0].reg.value, R10)) { ok = 0; break; }
                    if (m == ZYDIS_MNEMONIC_AND)     em_and_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                    else if (m == ZYDIS_MNEMONIC_OR) em_orr_reg(&e, 0, R10, R10, R11, 0, 0);
                    else                             em_eor_reg(&e, 0, R10, R10, R11, 0, 0);
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (bits == 8u) em_strb_reg(&e, R10, R_MEM, R9);
                        else            em_strh_reg(&e, R10, R_MEM, R9);
                    } else ok = emit_write_gpr(&e, ops[0].reg.value, R10);
                    if (ok && flive) {
                        int sh = (bits == 8u) ? 24 : 16;
                        em_lsl32_imm(&e, R12, R10, sh);
                        em_and_reg(&e, 0, 1, RZR, R12, R12, 0, 0);
                        em_mov_reg(&e, 0, R_PF_RES, R10);
                        flags_mode = FLAGS_ARM64_LOGIC;
                    }
                    break;
                }
                if (bits != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                /* Fast idiom: XOR reg, reg -> movz reg, #0 */
                if (m == ZYDIS_MNEMONIC_XOR && rd >= 0 && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                    map_gpr32(ops[1].reg.value) == rd) {
                    em_movz(&e, 0, rd, 0, 0);
                    if (flive) {
                        em_movz(&e, 0, R_PF_RES, 0, 0);
                        em_and_reg(&e, 0, 1, RZR, R_PF_RES, R_PF_RES, 0, 0);
                        flags_mode = FLAGS_ARM64_LOGIC;
                    }
                    break;
                }
                if (!emit_read_op(&e, &ops[1], 32u, R11)) { ok = 0; break; }
                if (rd >= 0) {
                    if (m == ZYDIS_MNEMONIC_AND)      em_and_reg(&e, 0, flive ? 1 : 0, rd, rd, R11, 0, 0);
                    else if (m == ZYDIS_MNEMONIC_OR)  { em_orr_reg(&e, 0, rd, rd, R11, 0, 0); if (flive) em_and_reg(&e, 0, 1, RZR, rd, rd, 0, 0); }
                    else                              { em_eor_reg(&e, 0, rd, rd, R11, 0, 0); if (flive) em_and_reg(&e, 0, 1, RZR, rd, rd, 0, 0); }
                    if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_LOGIC; }
                } else {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                    if (m == ZYDIS_MNEMONIC_AND)      em_and_reg(&e, 0, flive ? 1 : 0, R_PF_RES, R10, R11, 0, 0);
                    else if (m == ZYDIS_MNEMONIC_OR)  { em_orr_reg(&e, 0, R_PF_RES, R10, R11, 0, 0); if (flive) em_and_reg(&e, 0, 1, RZR, R_PF_RES, R_PF_RES, 0, 0); }
                    else                              { em_eor_reg(&e, 0, R_PF_RES, R10, R11, 0, 0); if (flive) em_and_reg(&e, 0, 1, RZR, R_PF_RES, R_PF_RES, 0, 0); }
                    em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                    if (flive) flags_mode = FLAGS_ARM64_LOGIC;
                }
                break;
            }
            case ZYDIS_MNEMONIC_INC:
            case ZYDIS_MNEMONIC_DEC: {
                uint32_t bits = ops[0].size;
                if (bits == 8u || bits == 16u) {
                    if (flive && flags_mode != FLAGS_IN_W14) {
                        emit_materialize_eflags(&e, &flags_mode);
                    }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        if (bits == 8u) em_ldrb_reg(&e, R10, R_MEM, R9);
                        else            em_ldrh_reg(&e, R10, R_MEM, R9);
                    } else if (!emit_read_gpr(&e, ops[0].reg.value, R10)) { ok = 0; break; }
                    if (flive) {
                        int sh = (bits == 8u) ? 24 : 16;
                        em_lsl32_imm(&e, R11, R10, sh);
                        em_movz(&e, 0, R12, (bits == 8u) ? 0x0100u : 0x0001u, 1);
                        if (m == ZYDIS_MNEMONIC_INC) em_add_reg(&e, 0, 1, R11, R11, R12, 0, 0);
                        else                         em_sub_reg(&e, 0, 1, R11, R11, R12, 0, 0);
                        em_lsr32_imm(&e, R10, R11, sh);
                        em_mov_reg(&e, 0, R_PF_RES, R10);
                        flags_mode = FLAGS_ARM64_INC;
                    } else {
                        if (m == ZYDIS_MNEMONIC_INC) em_add_imm(&e, 0, 0, R10, R10, 1u, 0);
                        else                         em_sub_imm(&e, 0, 0, R10, R10, 1u, 0);
                    }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (bits == 8u) em_strb_reg(&e, R10, R_MEM, R9);
                        else            em_strh_reg(&e, R10, R_MEM, R9);
                    } else ok = emit_write_gpr(&e, ops[0].reg.value, R10);
                    break;
                }
                if (bits != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (flive && flags_mode != FLAGS_IN_W14) {
                    /* INC/DEC preserves CF: save old CF in w14 first! */
                    emit_materialize_eflags(&e, &flags_mode);
                }
                if (rd >= 0) {
                    if (m == ZYDIS_MNEMONIC_INC) em_add_imm(&e, 0, flive ? 1 : 0, rd, rd, 1u, 0);
                    else                         em_sub_imm(&e, 0, flive ? 1 : 0, rd, rd, 1u, 0);
                    if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_INC; }
                } else {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                    if (m == ZYDIS_MNEMONIC_INC) em_add_imm(&e, 0, flive ? 1 : 0, R_PF_RES, R10, 1u, 0);
                    else                         em_sub_imm(&e, 0, flive ? 1 : 0, R_PF_RES, R10, 1u, 0);
                    em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                    if (flive) flags_mode = FLAGS_ARM64_INC;
                }
                break;
            }
            case ZYDIS_MNEMONIC_NEG: {
                if (ops[0].size != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0) {
                    em_sub_reg(&e, 0, flive ? 1 : 0, rd, RZR, rd, 0, 0);
                    if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_CMP; }
                } else {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                    em_sub_reg(&e, 0, flive ? 1 : 0, R_PF_RES, RZR, R10, 0, 0);
                    em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                    if (flive) flags_mode = FLAGS_ARM64_CMP;
                }
                break;
            }
            case ZYDIS_MNEMONIC_NOT: {
                if (ops[0].size != 32u) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (rd >= 0) {
                    em_mvn_reg(&e, 0, rd, rd);
                } else {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                    em_mvn_reg(&e, 0, R10, R10);
                    em_str32_reg(&e, R10, R_MEM, R9);
                }
                break;
            }
            case ZYDIS_MNEMONIC_SBB:
            case ZYDIS_MNEMONIC_ADC: {
                uint32_t bits = ops[0].size;
                if (bits == 8u || bits == 16u) {
                    emit_materialize_eflags(&e, &flags_mode);
                    if (!emit_read_op(&e, &ops[1], bits, R11)) { ok = 0; break; }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                        if (bits == 8u) em_ldrb_reg(&e, R10, R_MEM, R9);
                        else            em_ldrh_reg(&e, R10, R_MEM, R9);
                    } else if (!emit_read_gpr(&e, ops[0].reg.value, R10)) { ok = 0; break; }
                    em_and_bit0_32(&e, R12, R_EFLAGS);
                    if (flive) {
                        int sh = (bits == 8u) ? 24 : 16;
                        em_lsl32_imm(&e, R10, R10, sh);
                        em_lsl32_imm(&e, R11, R11, sh);
                        em_sub_reg(&e, 0, 0, R7, RZR, R12, 0, 0);          /* 0 or 0xFFFFFFFF */
                        em_lsr32_imm(&e, R7, R7, 32 - sh);                 /* 0 or 0x00FFFFFF / 0x0000FFFF */
                        if (m == ZYDIS_MNEMONIC_SBB) {
                            em_orr_reg(&e, 0, R11, R11, R7, 0, 0);         /* (b<<sh) | mask if CF=1 */
                            em_sub_reg(&e, 0, 1, RZR, RZR, R12, 0, 0);     /* ARM64 C = !CF */
                            em_sbc32(&e, 1, R10, R10, R11);
                            flags_mode = FLAGS_ARM64_CMP;
                        } else {
                            em_orr_reg(&e, 0, R10, R10, R7, 0, 0);         /* (a<<sh) | mask if CF=1 */
                            em_sub_imm(&e, 0, 1, RZR, R12, 1u, 0);         /* ARM64 C = CF */
                            em_adc32(&e, 1, R10, R10, R11);
                            flags_mode = FLAGS_ARM64_ADD;
                        }
                        em_lsr32_imm(&e, R10, R10, sh);
                        em_mov_reg(&e, 0, R_PF_RES, R10);
                    } else {
                        if (m == ZYDIS_MNEMONIC_SBB) {
                            em_sub_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                            em_sub_reg(&e, 0, 0, R10, R10, R12, 0, 0);
                        } else {
                            em_add_reg(&e, 0, 0, R10, R10, R11, 0, 0);
                            em_add_reg(&e, 0, 0, R10, R10, R12, 0, 0);
                        }
                    }
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                        if (bits == 8u) em_strb_reg(&e, R10, R_MEM, R9);
                        else            em_strh_reg(&e, R10, R_MEM, R9);
                    } else ok = emit_write_gpr(&e, ops[0].reg.value, R10);
                    break;
                }
                if (bits != 32u) { ok = 0; break; }
                emit_materialize_eflags(&e, &flags_mode);
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                if (!emit_read_op(&e, &ops[1], 32u, R11)) { ok = 0; break; }
                if (rd >= 0) {
                    em_and_bit0_32(&e, R12, R_EFLAGS);
                    if (m == ZYDIS_MNEMONIC_SBB) {
                        em_sub_reg(&e, 0, 1, RZR, RZR, R12, 0, 0); /* ARM64 C = !x86_CF */
                        em_sbc32(&e, flive ? 1 : 0, rd, rd, R11);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_CMP; }
                    } else {
                        em_sub_imm(&e, 0, 1, RZR, R12, 1u, 0);     /* ARM64 C = x86_CF */
                        em_adc32(&e, flive ? 1 : 0, rd, rd, R11);
                        if (flive) { em_mov_reg(&e, 0, R_PF_RES, rd); flags_mode = FLAGS_ARM64_ADD; }
                    }
                } else {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                    em_and_bit0_32(&e, R12, R_EFLAGS);
                    if (m == ZYDIS_MNEMONIC_SBB) {
                        em_sub_reg(&e, 0, 1, RZR, RZR, R12, 0, 0);
                        em_sbc32(&e, flive ? 1 : 0, R_PF_RES, R10, R11);
                    } else {
                        em_sub_imm(&e, 0, 1, RZR, R12, 1u, 0);
                        em_adc32(&e, flive ? 1 : 0, R_PF_RES, R10, R11);
                    }
                    em_str32_reg(&e, R_PF_RES, R_MEM, R9);
                    if (flive) flags_mode = (m == ZYDIS_MNEMONIC_SBB) ? FLAGS_ARM64_CMP : FLAGS_ARM64_ADD;
                }
                break;
            }
            case ZYDIS_MNEMONIC_BT: {
                if (ops[0].size != 32u) { ok = 0; break; }
                if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int rs = map_gpr32(ops[0].reg.value);
                    if (rs < 0) { ok = 0; break; }
                    emit_materialize_eflags(&e, &flags_mode);
                    if (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                        int bit = (int)(ops[1].imm.value.u & 31u);
                        em_ubfm32(&e, R10, rs, bit, bit);
                    } else if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                        int ri = map_gpr32(ops[1].reg.value);
                        if (ri < 0) { ok = 0; break; }
                        em_shift32_var(&e, R10, rs, ri, 1); /* LSRV w10, rs, ri (uses ri & 31) */
                        em_and_bit0_32(&e, R10, R10);
                    } else {
                        ok = 0; break;
                    }
                    em_clear_bit0_32(&e, R_EFLAGS, R_EFLAGS);
                    em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    emit_materialize_eflags(&e, &flags_mode);
                    if (!emit_read_op(&e, &ops[0], 32u, R11)) { ok = 0; break; }
                    int bit = (int)(ops[1].imm.value.u & 31u);
                    em_ubfm32(&e, R10, R11, bit, bit);
                    em_clear_bit0_32(&e, R_EFLAGS, R_EFLAGS);
                    em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int ri = map_gpr32(ops[1].reg.value);
                    if (ri < 0 || !emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    emit_materialize_eflags(&e, &flags_mode);
                    /* Signed dword index: ea += ((int32_t)ri >> 5) * 4, bit = ri & 31 */
                    em_asr32_imm(&e, R11, ri, 5);
                    em_add_reg(&e, 0, 0, R9, R9, R11, 0, 2);
                    em_ldr32_reg(&e, R11, R_MEM, R9);
                    em_shift32_var(&e, R10, R11, ri, 1);
                    em_and_bit0_32(&e, R10, R10);
                    em_clear_bit0_32(&e, R_EFLAGS, R_EFLAGS);
                    em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                } else {
                    ok = 0;
                }
                break;
            }
            case ZYDIS_MNEMONIC_XCHG: {
                if (ops[0].size != 32u || ops[1].size != 32u) { ok = 0; break; }
                if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int r0 = map_gpr32(ops[0].reg.value);
                    int r1 = map_gpr32(ops[1].reg.value);
                    if (r0 < 0 || r1 < 0) { ok = 0; break; }
                    if (r0 != r1) {
                        em_mov_reg(&e, 0, R10, r0);
                        em_mov_reg(&e, 0, r0, r1);
                        em_mov_reg(&e, 0, r1, R10);
                    }
                } else {
                    /* XCHG m32, r32 or r32, m32 (implicitly atomic on x86!) */
                    const ZydisDecodedOperand* mop = (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) ? &ops[0] : &ops[1];
                    const ZydisDecodedOperand* rop = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? &ops[0] : &ops[1];
                    if (mop->type != ZYDIS_OPERAND_TYPE_MEMORY || rop->type != ZYDIS_OPERAND_TYPE_REGISTER) { ok = 0; break; }
                    int rsrc = map_gpr32(rop->reg.value);
                    if (rsrc < 0 || !emit_calc_ea(&e, mop, 1, R9)) { ok = 0; break; }
                    emit_materialize_eflags(&e, &flags_mode);
                    em_ubfm32(&e, R12, R9, 0, 1);
                    uint32_t unaligned_br = e.pos;
                    em_cbnz32(&e, R12, 0);
                    em_add_x_uxtw(&e, R8, R_MEM, R9);
                    em_mov_reg(&e, 0, R7, rsrc);
                    uint32_t loop_pos = e.pos;
                    em_ldaxr32(&e, R10, R8);
                    em_stlxr32(&e, R12, R7, R8);
                    em_cbnz32(&e, R12, (int32_t)loop_pos - (int32_t)e.pos);
                    em_mov_reg(&e, 0, rsrc, R10);
                    uint32_t done_br = e.pos;
                    em_b(&e, 0);
                    uint32_t bail_lbl = e.pos;
                    e.buf[unaligned_br] = 0x35000000u | ((((uint32_t)(bail_lbl - unaligned_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                    em_mov_imm32(&e, R0, ieip);
                    em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                    uint32_t after_lbl = e.pos;
                    e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                }
                break;
            }
            case ZYDIS_MNEMONIC_BSF:
            case ZYDIS_MNEMONIC_BSR: {
                if (ops[0].size != 32u || ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER) { ok = 0; break; }
                int rd = map_gpr32(ops[0].reg.value);
                if (rd < 0 || !emit_read_op(&e, &ops[1], 32u, R10)) { ok = 0; break; }
                if (flive) emit_materialize_eflags(&e, &flags_mode);
                if (m == ZYDIS_MNEMONIC_BSF) {
                    em_rbit32(&e, R11, R10);
                    em_clz32(&e, R11, R11);
                } else {
                    em_clz32(&e, R11, R10);
                    em_movz(&e, 0, R12, 31u, 0);
                    em_sub_reg(&e, 0, 0, R11, R12, R11, 0, 0);
                }
                em_sub_imm(&e, 0, 1, RZR, R10, 0u, 0); /* CMP src, #0 */
                em_csel32(&e, rd, rd, R11, CC_EQ);     /* x86 leaves rd unchanged if src == 0 */
                if (flive) {
                    em_cset32(&e, R12, CC_EQ);
                    em_bfi32(&e, R_EFLAGS, R12, 6, 1); /* ZF = (src == 0) */
                }
                flags_mode = FLAGS_IN_W14;
                break;
            }
            case ZYDIS_MNEMONIC_MOVSB:
            case ZYDIS_MNEMONIC_STOSB:
            case ZYDIS_MNEMONIC_STOSD:
            case ZYDIS_MNEMONIC_MOVSD: {
                /* String ops (REP and non-REP MOVSD/MOVSB/STOSD/STOSB) — SSE2 MOVSD has operand_count_visible >= 2 */
                if (m == ZYDIS_MNEMONIC_MOVSD && insn->operand_count_visible >= 2u) {
                    ok = emit_sse_insn(&e, insn, ops, &flags_mode, flive);
                    break;
                }
                if ((insn->attributes & (ZYDIS_ATTRIB_HAS_SEGMENT_FS | ZYDIS_ATTRIB_HAS_SEGMENT_GS)) != 0u) {
                    ok = 0;
                    break;
                }
                int has_rep = (insn->attributes & ZYDIS_ATTRIB_HAS_REP) != 0u;
                emit_materialize_eflags(&e, &flags_mode);
                /* If DF (bit 10) == 1, bail out cleanly to interpreter at ieip */
                uint32_t df_br = e.pos;
                em_tbnz32(&e, R_EFLAGS, 10, 0);
                uint32_t zero_br = 0u;
                if (has_rep) {
                    zero_br = e.pos;
                    em_cbz32(&e, G_ECX, 0);
                }
                uint32_t step = (m == ZYDIS_MNEMONIC_MOVSD || m == ZYDIS_MNEMONIC_STOSD) ? 4u : 1u;
                int is_movs = (m == ZYDIS_MNEMONIC_MOVSD || m == ZYDIS_MNEMONIC_MOVSB);
                uint32_t loop_pos = e.pos;
                if (is_movs) {
                    if (step == 4u) {
                        em_ldr32_reg(&e, R10, R_MEM, G_ESI);
                        em_str32_reg(&e, R10, R_MEM, G_EDI);
                    } else {
                        em_ldrb_reg(&e, R10, R_MEM, G_ESI);
                        em_strb_reg(&e, R10, R_MEM, G_EDI);
                    }
                    em_add_imm(&e, 0, 0, G_ESI, G_ESI, step, 0);
                } else {
                    if (step == 4u) em_str32_reg(&e, G_EAX, R_MEM, G_EDI);
                    else            em_strb_reg(&e, G_EAX, R_MEM, G_EDI);
                }
                em_add_imm(&e, 0, 0, G_EDI, G_EDI, step, 0);
                if (has_rep) {
                    em_sub_imm(&e, 0, 0, G_ECX, G_ECX, 1u, 0);
                    em_cbnz32(&e, G_ECX, (int32_t)loop_pos - (int32_t)e.pos);
                }
                uint32_t done_br = e.pos;
                em_b(&e, 0);
                /* DF != 0 fallback -> interpreter at ieip */
                uint32_t bail_lbl = e.pos;
                e.buf[df_br] = 0x37000000u | (10u << 19) | ((((uint32_t)(bail_lbl - df_br)) & 0x3FFFu) << 5) | (uint32_t)R_EFLAGS;
                em_mov_imm32(&e, R0, ieip);
                em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                uint32_t after_lbl = e.pos;
                if (has_rep) {
                    e.buf[zero_br] = 0x34000000u | ((((uint32_t)(after_lbl - zero_br)) & 0x7FFFFu) << 5) | (uint32_t)G_ECX;
                }
                e.buf[done_br] = 0x14000000u | (((uint32_t)(after_lbl - done_br)) & 0x03FFFFFFu);
                break;
            }
            case ZYDIS_MNEMONIC_SHL: case ZYDIS_MNEMONIC_SHR:
            case ZYDIS_MNEMONIC_SAR: case ZYDIS_MNEMONIC_ROR:
            case ZYDIS_MNEMONIC_ROL: {
                if (ops[0].size != 32u) { ok = 0; break; }
                if (flive && (m == ZYDIS_MNEMONIC_ROR || m == ZYDIS_MNEMONIC_ROL)) { ok = 0; break; }
                if (m == ZYDIS_MNEMONIC_ROL && ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) { ok = 0; break; }
                int rd = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) ? map_gpr32(ops[0].reg.value) : -1;
                int dst_r = (rd >= 0) ? rd : R10;
                if (rd < 0) {
                    if (!emit_calc_ea(&e, &ops[0], 1, R9)) { ok = 0; break; }
                    em_ldr32_reg(&e, R10, R_MEM, R9);
                }
                if (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    int n = (int)(ops[1].imm.value.u & 31u);
                    if (n == 0) {
                        /* Shift by 0: preserves value and ALL flags */
                        break;
                    }
                    if (flive) {
                        /* Capture exact x86 CF into R12 (and SHR ,1 OF source into R1) BEFORE shift */
                        if (m == ZYDIS_MNEMONIC_SHL) em_ubfm32(&e, R12, dst_r, 32 - n, 32 - n);
                        else                         em_ubfm32(&e, R12, dst_r, n - 1, n - 1);
                        if (m == ZYDIS_MNEMONIC_SHR && n == 1) em_lsr32_imm(&e, R1, dst_r, 31);
                    }
                    if (m == ZYDIS_MNEMONIC_SHL)      em_lsl32_imm(&e, dst_r, dst_r, n);
                    else if (m == ZYDIS_MNEMONIC_SHR) em_lsr32_imm(&e, dst_r, dst_r, n);
                    else if (m == ZYDIS_MNEMONIC_SAR) em_asr32_imm(&e, dst_r, dst_r, n);
                    else if (m == ZYDIS_MNEMONIC_ROL) em_ror32_imm(&e, dst_r, dst_r, 32 - n);
                    else                              em_ror32_imm(&e, dst_r, dst_r, n);
                    if (rd < 0) {
                        em_str32_reg(&e, R10, R_MEM, R9);
                    }
                    if (flive) {
                        /* Exact ZF/SF/PF via FLAGS_ARM64_LOGIC, then splice exact CF (R12) & OF (n==1) */
                        em_and_reg(&e, 0, 1, RZR, dst_r, dst_r, 0, 0);
                        em_mov_reg(&e, 0, R_PF_RES, dst_r);
                        flags_mode = FLAGS_ARM64_LOGIC;
                        emit_materialize_eflags(&e, &flags_mode); /* clobbers R10/R11; preserves R12/R1 */
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R12, 0, 0); /* CF */
                        if (n == 1) {
                            if (m == ZYDIS_MNEMONIC_SHL) {
                                em_lsr32_imm(&e, R1, R_PF_RES, 31);
                                em_eor_reg(&e, 0, R1, R1, R12, 0, 0);
                                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R1, 0, 11); /* OF = MSB(res) ^ CF */
                            } else if (m == ZYDIS_MNEMONIC_SHR) {
                                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R1, 0, 11); /* OF = MSB(old) */
                            }
                            /* SAR ,1: OF = 0 (already cleared by materialize) */
                        }
                    }
                } else {
                    int op2 = (m == ZYDIS_MNEMONIC_SHL) ? 0 : ((m == ZYDIS_MNEMONIC_SHR) ? 1 : ((m == ZYDIS_MNEMONIC_SAR) ? 2 : 3));
                    if (!flive) {
                        em_shift32_var(&e, dst_r, dst_r, G_ECX, op2);
                        if (rd < 0) em_str32_reg(&e, R10, R_MEM, R9);
                    } else {
                        /* Variable shift by CL with exact x86 flags (CL & 31 == 0 preserves ALL flags!) */
                        emit_materialize_eflags(&e, &flags_mode);
                        em_ubfm32(&e, R12, G_ECX, 0, 4); /* n = CL & 31 */
                        uint32_t z_br = e.pos; em_cbz32(&e, R12, 0);
                        if (m == ZYDIS_MNEMONIC_SHL) {
                            em_movz(&e, 0, R7, 32u, 0);
                            em_sub_reg(&e, 0, 0, R7, R7, R12, 0, 0);
                            em_shift32_var(&e, R6, dst_r, R7, 1);
                            em_and_bit0_32(&e, R6, R6);
                        } else {
                            em_sub_imm(&e, 0, 0, R7, R12, 1u, 0);
                            em_shift32_var(&e, R6, dst_r, R7, 1);
                            em_and_bit0_32(&e, R6, R6);
                            if (m == ZYDIS_MNEMONIC_SHR) em_lsr32_imm(&e, R1, dst_r, 31);
                        }
                        em_shift32_var(&e, dst_r, dst_r, R12, op2);
                        if (rd < 0) em_str32_reg(&e, R10, R_MEM, R9);
                        em_and_reg(&e, 0, 1, RZR, dst_r, dst_r, 0, 0);
                        em_mov_reg(&e, 0, R_PF_RES, dst_r);
                        flags_mode = FLAGS_ARM64_LOGIC;
                        emit_materialize_eflags(&e, &flags_mode); /* preserves R12, R6, R1 */
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R6, 0, 0); /* CF */
                        if (m == ZYDIS_MNEMONIC_SHL || m == ZYDIS_MNEMONIC_SHR) {
                            em_sub_imm(&e, 0, 1, RZR, R12, 1u, 0);
                            uint32_t not1_br = e.pos; em_bcond(&e, CC_NE, 0);
                            if (m == ZYDIS_MNEMONIC_SHL) {
                                em_lsr32_imm(&e, R1, R_PF_RES, 31);
                                em_eor_reg(&e, 0, R1, R1, R6, 0, 0);
                                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R1, 0, 11);
                            } else {
                                em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R1, 0, 11);
                            }
                            uint32_t not1_lbl = e.pos;
                            e.buf[not1_br] = 0x54000000u | ((((uint32_t)(not1_lbl - not1_br)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                        }
                        uint32_t z_lbl = e.pos;
                        e.buf[z_br] = 0x34000000u | ((((uint32_t)(z_lbl - z_br)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                    }
                }
                break;
            }
            case ZYDIS_MNEMONIC_IMUL: {
                if (ops[0].size != 32u) { ok = 0; break; }
                if (insn->operand_count_visible == 1u) {
                    if (!emit_read_op(&e, &ops[0], 32u, R10)) { ok = 0; break; }
                    em_smull(&e, R12, G_EAX, R10);
                    em_mov_reg(&e, 0, G_EAX, R12);
                    em_ubfm64(&e, G_EDX, R12, 32, 63);
                    if (flive) {
                        em_sxtw(&e, R1, R12);
                        emit_materialize_eflags(&e, &flags_mode);
                        em_sub_reg(&e, 1, 1, RZR, R12, R1, 0, 0);
                        em_cset32(&e, R10, CC_NE);
                        em_mov_imm32(&e, R11, ~0x0801u);
                        em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
                    }
                } else if (insn->operand_count_visible == 2u) {
                    int rd = map_gpr32(ops[0].reg.value);
                    if (rd < 0 || !emit_read_op(&e, &ops[1], 32u, R10)) { ok = 0; break; }
                    if (!flive) {
                        em_mul32(&e, rd, rd, R10);
                    } else {
                        em_smull(&e, R12, rd, R10);
                        em_mov_reg(&e, 0, rd, R12);
                        em_sxtw(&e, R1, R12);
                        emit_materialize_eflags(&e, &flags_mode);
                        em_sub_reg(&e, 1, 1, RZR, R12, R1, 0, 0);
                        em_cset32(&e, R10, CC_NE);
                        em_mov_imm32(&e, R11, ~0x0801u);
                        em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
                    }
                } else {
                    int rd = map_gpr32(ops[0].reg.value);
                    if (rd < 0 || !emit_read_op(&e, &ops[1], 32u, R10)) { ok = 0; break; }
                    em_mov_imm32(&e, R11, (uint32_t)(int32_t)ops[2].imm.value.s);
                    if (!flive) {
                        em_mul32(&e, rd, R10, R11);
                    } else {
                        em_smull(&e, R12, R10, R11);
                        em_mov_reg(&e, 0, rd, R12);
                        em_sxtw(&e, R1, R12);
                        emit_materialize_eflags(&e, &flags_mode);
                        em_sub_reg(&e, 1, 1, RZR, R12, R1, 0, 0);
                        em_cset32(&e, R10, CC_NE);
                        em_mov_imm32(&e, R11, ~0x0801u);
                        em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                        em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
                    }
                }
                break;
            }
            case ZYDIS_MNEMONIC_MUL: {
                if (ops[0].size != 32u) { ok = 0; break; }
                if (!emit_read_op(&e, &ops[0], 32u, R10)) { ok = 0; break; }
                em_umull(&e, R12, G_EAX, R10);
                em_mov_reg(&e, 0, G_EAX, R12);
                em_ubfm64(&e, G_EDX, R12, 32, 63);
                if (flive) {
                    emit_materialize_eflags(&e, &flags_mode);
                    em_sub_imm(&e, 0, 1, RZR, G_EDX, 0u, 0);
                    em_cset32(&e, R10, CC_NE);
                    em_mov_imm32(&e, R11, ~0x0801u);
                    em_and_reg(&e, 0, 0, R_EFLAGS, R_EFLAGS, R11, 0, 0);
                    em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 0);
                    em_orr_reg(&e, 0, R_EFLAGS, R_EFLAGS, R10, 0, 11);
                }
                break;
            }
            case ZYDIS_MNEMONIC_DIV:
            case ZYDIS_MNEMONIC_IDIV: {
                /* Native 64/32 ARM64 UDIV/SDIV + MSUB; #DE (div-by-0 / 32-bit overflow) bails cleanly to C! */
                if (ops[0].size != 32u) { ok = 0; break; }
                emit_materialize_eflags(&e, &flags_mode);
                if (!emit_read_op(&e, &ops[0], 32u, R10)) { ok = 0; break; }
                uint32_t div_zero_br = e.pos; em_cbz32(&e, R10, 0);
                uint32_t ovf_br = 0u;
                if (m == ZYDIS_MNEMONIC_DIV) {
                    /* Overflow iff EDX >= divisor (unsigned) */
                    em_sub_reg(&e, 0, 1, RZR, G_EDX, R10, 0, 0);
                    ovf_br = e.pos; em_bcond(&e, CC_HS, 0);
                    em_orr_reg(&e, 1, R11, G_EAX, G_EDX, 0, 32); /* x11 = (EDX << 32) | EAX */
                    em_udiv64(&e, R12, R11, R10);                /* x12 = quotient */
                    em_msub64(&e, R11, R12, R10, R11);           /* x11 = remainder */
                } else {
                    em_sxtw(&e, R7, R10);                        /* x7 = (int64_t)(int32_t)divisor */
                    em_orr_reg(&e, 1, R11, G_EAX, G_EDX, 0, 32); /* x11 = ((int64_t)EDX << 32) | EAX */
                    em_sdiv64(&e, R12, R11, R7);                 /* x12 = signed 64-bit quotient */
                    em_sxtw(&e, R9, R12);                        /* x9 = (int64_t)(int32_t)x12 */
                    em_sub_reg(&e, 1, 1, RZR, R12, R9, 0, 0);    /* check fits in int32 (catches INT64_MIN/-1 too!) */
                    ovf_br = e.pos; em_bcond(&e, CC_NE, 0);
                    em_msub64(&e, R11, R12, R7, R11);            /* x11 = signed remainder */
                }
                em_mov_reg(&e, 0, G_EAX, R12);
                em_mov_reg(&e, 0, G_EDX, R11);
                uint32_t div_done_br = e.pos; em_b(&e, 0);
                uint32_t div_bail_lbl = e.pos;
                e.buf[div_zero_br] = 0x34000000u | ((((uint32_t)(div_bail_lbl - div_zero_br)) & 0x7FFFFu) << 5) | (uint32_t)R10;
                e.buf[ovf_br]      = 0x54000000u | ((((uint32_t)(div_bail_lbl - ovf_br)) & 0x7FFFFu) << 5) |
                                     (uint32_t)((m == ZYDIS_MNEMONIC_DIV) ? CC_HS : CC_NE);
                em_mov_imm32(&e, R0, ieip);
                em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                uint32_t div_done_lbl = e.pos;
                e.buf[div_done_br] = 0x14000000u | (((uint32_t)(div_done_lbl - div_done_br)) & 0x03FFFFFFu);
                break;
            }

            /* ==================== Control Flow ==================== */
            case ZYDIS_MNEMONIC_JMP: {
                emit_materialize_eflags(&e, &flags_mode);
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    uint32_t target = (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s);
                    /* Direct JMP inside a PE32 DLL or patched TESV.exe function never targets AOT/bridge -> chain! */
                    if (jit_va_is_vm_local(target)) {
                        int32_t local_pos = -1;
                        for (uint32_t k = 0u; k <= i; ++k) {
                            if (blk[k].eip == target && blk_fmod[k] == FLAGS_IN_W14) {
                                local_pos = (int32_t)blk_pos[k];
                                break;
                            }
                        }
                        if (local_pos >= 0) {
                            em_b(&e, local_pos - (int32_t)e.pos);
                            s_stat_chains++;
                        } else {
                            emit_jump_to_va(&e, block_base_w, target, entry_eip, epoch8, 1, &bp_local);
                        }
                        emitted_insns++;
                        terminated = 1;
                        break;
                    }
                    /* Target outside DLL/patched-fn (unpatched AOT or Win32 bridge): exit to interpreter BEFORE JMP! */
                    ok = 0;
                    break;
                } else {
                    /* Skip compiling 1-insn MSVC IAT thunks (JMP [disp32]) -> let interpreter handle directly */
                    if (emitted_insns == 0u && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                        ops[0].mem.base == ZYDIS_REGISTER_NONE && ops[0].mem.index == ZYDIS_REGISTER_NONE) {
                        ok = 0;
                        break;
                    }
                    /* Indirect JMP (switch jump table OR indirect tail call):
                     * Probe 4-way s_jit_lut FIRST! */
                    if (!emit_read_op(&e, &ops[0], 32u, R0)) { ok = 0; break; }
                    uint32_t miss1 = 0u, miss2 = 0u;
                    emit_lut_probe_4way(&e, &miss1, &miss2);
                    em_br(&e, R11);
                    /* MISS! Exit to interpreter at JMP's own ieip */
                    uint32_t miss_lbl = e.pos;
                    e.buf[miss1] = 0x54000000u | ((((uint32_t)(miss_lbl - miss1)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                    e.buf[miss2] = 0x54000000u | ((((uint32_t)(miss_lbl - miss2)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                    em_mov_imm32(&e, R0, ieip);
                    em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                    emitted_insns++;
                    terminated = 1;
                    break;
                }
            }
            case ZYDIS_MNEMONIC_CALL: {
                emit_materialize_eflags(&e, &flags_mode);
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    uint32_t target = (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s);
                    /* Direct CALL inside a PE32 DLL or patched TESV.exe function never targets AOT/bridge -> chain!
                     * Uses hardware ARM64 BL + 16-entry circular shadow return stack on host SP so nested
                     * C++ calls up to 16 levels deep return with Cortex-A715 hardware RAS prediction! */
                    if (jit_va_is_vm_local(target)) {
                        em_mov_imm32(&e, R10, next_eip);
                        em_sub_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                        em_str32_reg(&e, R10, R_MEM, G_ESP);
                        /* Push {next_eip, ret_tramp_pc} onto 16-entry host shadow stack */
                        em_add_imm(&e, 1, 0, R9, RZR, 112u, 0);
                        em_add_reg(&e, 1, 0, R9, R9, R17, 0, 4);
                        uint32_t adr_idx = e.pos;
                        em_adr_words(&e, R12, 0);
                        em_stp64(&e, R10, R12, R9, 0);
                        em_add_imm(&e, 0, 0, R17, R17, 1u, 0);
                        em_and_imm_15(&e, R17, R17);
                        if (target == entry_eip) {
                            em_bl(&e, -(int32_t)e.pos);
                            s_stat_chains++;
                            uint32_t ret_tramp_pos = e.pos;
                            e.buf[adr_idx] = 0x10000000u | (((uint32_t)(ret_tramp_pos - adr_idx) & 0x7FFFFu) << 5) | (uint32_t)R12;
                            emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                        } else {
                            uint32_t target_w = jit_lut_lookup_word(target, epoch8);
                            if (target_w != 0u) {
                                em_bl(&e, (int32_t)target_w - (int32_t)(block_base_w + e.pos));
                                s_stat_chains++;
                                uint32_t ret_tramp_pos = e.pos;
                                e.buf[adr_idx] = 0x10000000u | (((uint32_t)(ret_tramp_pos - adr_idx) & 0x7FFFFu) << 5) | (uint32_t)R12;
                                emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                            } else {
                                /* ARMv8 CMODX-safe `BL cold_stub` -> patched atomically to `BL target_w`! */
                                uint32_t bl_idx = e.pos;
                                if (bp_local.count < 12u) {
                                    bp_local.items[bp_local.count].target_va = target;
                                    bp_local.items[bp_local.count].rel_pos   = bl_idx;
                                    bp_local.items[bp_local.count].is_bl     = 1u;
                                    bp_local.count++;
                                }
                                em_bl(&e, 0);
                                /* ret_trampoline: */
                                uint32_t ret_tramp_pos = e.pos;
                                e.buf[adr_idx] = 0x10000000u | (((uint32_t)(ret_tramp_pos - adr_idx) & 0x7FFFFu) << 5) | (uint32_t)R12;
                                emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                                /* cold_stub: */
                                uint32_t cold_lbl = e.pos;
                                e.buf[bl_idx] = 0x94000000u | ((uint32_t)(cold_lbl - bl_idx) & 0x03FFFFFFu);
                                em_mov_imm32(&e, R0, target);
                                em_b(&e, (int32_t)s_dispatch_stub_w - (int32_t)(block_base_w + e.pos));
                            }
                        }
                        emitted_insns++;
                        terminated = 1;
                        break;
                    }
                    /* Target outside DLL/patched-fn (unpatched AOT or Win32 bridge): exit to interpreter BEFORE CALL! */
                    ok = 0;
                    break;
                } else {
                    /* Inline Win32 IAT fast-path for CALL [disp32] (TlsGetValue / EnterCS / LeaveCS /
                     * GetCurrentThreadId / GetLastError / SetLastError / Interlocked*), guarded by 2-cycle IAT check! */
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[0].size == 32u &&
                        ops[0].mem.base == ZYDIS_REGISTER_NONE && ops[0].mem.index == ZYDIS_REGISTER_NONE &&
                        ops[0].mem.segment != ZYDIS_REGISTER_FS && ops[0].mem.segment != ZYDIS_REGISTER_GS) {
                        uint32_t iat_va = (uint32_t)ops[0].mem.disp.value;
                        if (iat_va >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(iat_va, 4u)) {
                            uint32_t target_va = *(const uint32_t*)(mem_base + (uintptr_t)iat_va);
                            recomp_func_t br = skyrecom_dispatcher_lookup_raw_bridge(target_va);
                            int inline_kind = 0;
                            if (br != NULL) {
                                if (br == s_fn_tls_get_value)     { inline_kind = 1; if (!s_va_tls_get_value) s_va_tls_get_value = target_va; }
                                else if (br == s_fn_enter_cs)      inline_kind = 2;
                                else if (br == s_fn_leave_cs)      inline_kind = 3;
                                else if (br == s_fn_get_cur_tid)   inline_kind = 4;
                                else if (br == s_fn_get_last_err)  inline_kind = 5;
                                else if (br == s_fn_set_last_err)  inline_kind = 6;
                                else if (br == s_fn_inter_inc)     inline_kind = 7;
                                else if (br == s_fn_inter_dec)     inline_kind = 8;
                                else if (br == s_fn_inter_xadd)    inline_kind = 9;
                                else if (br == s_fn_inter_cmpxchg) inline_kind = 10;
                                else if (br == s_fn_heap_alloc)    inline_kind = 11;
                                else if (br == s_fn_heap_free)     inline_kind = 12;
                                else if (br == s_fn_heap_realloc)  inline_kind = 13;
                                else if (br == s_fn_heap_size)     inline_kind = 14;
                                else if (br == s_fn_get_proc_heap) inline_kind = 15;
                            }
                            if (inline_kind != 0) {
                                /* Runtime guard: verify IAT slot still holds target_va */
                                em_mov_imm32(&e, R9, iat_va);
                                em_ldr32_reg(&e, R0, R_MEM, R9);
                                em_mov_imm32(&e, R12, target_va);
                                em_sub_reg(&e, 0, 1, RZR, R0, R12, 0, 0);
                                uint32_t hook_bail = e.pos; em_bcond(&e, CC_NE, 0);
                                uint32_t sp_bail = 0u;
                                int has_sp_bail = 0;
                                if (inline_kind == 1)      emit_inline_tls_get_value(&e, block_base_w, ieip);
                                else if (inline_kind == 2) emit_inline_enter_cs(&e, block_base_w, ieip);
                                else if (inline_kind == 3) emit_inline_leave_cs(&e, block_base_w, ieip);
                                else if (inline_kind == 4) emit_inline_get_cur_tid(&e, block_base_w, ieip);
                                else if (inline_kind == 5) emit_inline_get_last_err(&e, block_base_w, ieip);
                                else if (inline_kind == 6) emit_inline_set_last_err(&e, block_base_w, ieip);
                                else if (inline_kind <= 10) emit_inline_interlocked(&e, block_base_w, ieip, inline_kind - 7);
                                else if (inline_kind == 15) {
                                    /* GetProcessHeap(): constant SKYRECOM_PROCESS_HEAP_HANDLE (0x10000001) */
                                    em_mov_imm32(&e, G_EAX, SKYRECOM_PROCESS_HEAP_HANDLE);
                                } else {
                                    /* Zero-exit direct C-call via s_ccall_tramp_w (preserves 16-entry RAS stack!) */
                                    em_lsr32_imm(&e, R12, G_ESP, 16);
                                    sp_bail = e.pos; em_cbz32(&e, R12, 0);
                                    has_sp_bail = 1;
                                    em_add_x_uxtw(&e, R9, R_MEM, G_ESP);
                                    em_ldr_w_uoff(&e, R0, R9, 0u);
                                    em_ldr_w_uoff(&e, R1, R9, 4u);
                                    em_ldr_w_uoff(&e, R2, R9, 8u);
                                    uint32_t pop_n = 12u;
                                    uintptr_t fn_addr = 0u;
                                    if (inline_kind == 11)      fn_addr = (uintptr_t)&jit_ccall_heap_alloc;
                                    else if (inline_kind == 12) fn_addr = (uintptr_t)&jit_ccall_heap_free;
                                    else if (inline_kind == 13) {
                                        em_ldr_w_uoff(&e, R3, R9, 12u);
                                        pop_n = 16u;
                                        fn_addr = (uintptr_t)&jit_ccall_heap_realloc;
                                    } else {
                                        fn_addr = (uintptr_t)&jit_ccall_heap_size;
                                    }
                                    em_mov_imm64(&e, R8, (uint64_t)fn_addr);
                                    em_bl(&e, (int32_t)s_ccall_tramp_w - (int32_t)(block_base_w + e.pos));
                                    em_add_imm(&e, 0, 0, G_ESP, G_ESP, pop_n, 0);
                                }
                                emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                                uint32_t hb_lbl = e.pos;
                                e.buf[hook_bail] = 0x54000000u | ((((uint32_t)(hb_lbl - hook_bail)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                                if (has_sp_bail) {
                                    e.buf[sp_bail] = 0x34000000u | ((((uint32_t)(hb_lbl - sp_bail)) & 0x7FFFFu) << 5) | (uint32_t)R12;
                                }
                                em_mov_imm32(&e, R0, ieip);
                                em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                                emitted_insns++;
                                terminated = 1;
                                break;
                            }
                        }
                        if (emitted_insns == 0u) {
                            ok = 0;
                            break;
                        }
                    }
                    /* Indirect CALL (e.g. C++ vtable call or register-cached `call ebp` TlsGetValue!):
                     * Probe TlsGetValue VA fast-path (if register CALL) and 4-way s_jit_lut BEFORE pushing next_eip! */
                    if (!emit_read_op(&e, &ops[0], 32u, R0)) { ok = 0; break; }
                    uint32_t tls_hit_br = 0u;
                    int has_tls_check = (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && s_va_tls_get_value != 0u);
                    if (has_tls_check) {
                        em_mov_imm32(&e, R12, s_va_tls_get_value);
                        em_sub_reg(&e, 0, 1, RZR, R0, R12, 0, 0);
                        tls_hit_br = e.pos; em_bcond(&e, CC_EQ, 0);
                    }
                    uint32_t miss1 = 0u, miss2 = 0u;
                    emit_lut_probe_4way(&e, &miss1, &miss2);
                    /* HIT! Push next_eip + 16-entry shadow return stack, and BLR directly into compiled target! */
                    em_mov_imm32(&e, R10, next_eip);
                    em_sub_imm(&e, 0, 0, G_ESP, G_ESP, 4u, 0);
                    em_str32_reg(&e, R10, R_MEM, G_ESP);
                    em_add_imm(&e, 1, 0, R9, RZR, 112u, 0);
                    em_add_reg(&e, 1, 0, R9, R9, R17, 0, 4);
                    uint32_t iadr_idx = e.pos;
                    em_adr_words(&e, R12, 0);
                    em_stp64(&e, R10, R12, R9, 0);
                    em_add_imm(&e, 0, 0, R17, R17, 1u, 0);
                    em_and_imm_15(&e, R17, R17);
                    em_blr(&e, R11);
                    /* ret_trampoline: */
                    uint32_t iret_tramp_pos = e.pos;
                    e.buf[iadr_idx] = 0x10000000u | (((uint32_t)(iret_tramp_pos - iadr_idx) & 0x7FFFFu) << 5) | (uint32_t)R12;
                    emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                    if (has_tls_check) {
                        uint32_t th_lbl = e.pos;
                        e.buf[tls_hit_br] = 0x54000000u | ((((uint32_t)(th_lbl - tls_hit_br)) & 0x7FFFFu) << 5) | (uint32_t)CC_EQ;
                        emit_inline_tls_get_value(&e, block_base_w, ieip);
                        emit_jump_to_va(&e, block_base_w, next_eip, entry_eip, epoch8, 1, &bp_local);
                    }
                    /* MISS! Exit to interpreter at CALL's own ieip */
                    uint32_t miss_lbl = e.pos;
                    e.buf[miss1] = 0x54000000u | ((((uint32_t)(miss_lbl - miss1)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                    e.buf[miss2] = 0x54000000u | ((((uint32_t)(miss_lbl - miss2)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                    em_mov_imm32(&e, R0, ieip);
                    em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                    emitted_insns++;
                    terminated = 1;
                    break;
                }
            }
            case ZYDIS_MNEMONIC_RET: {
                emit_materialize_eflags(&e, &flags_mode);
                em_ldr32_reg(&e, R0, R_MEM, G_ESP);
                uint32_t pop_bytes = 4u;
                if (insn->operand_count_visible >= 1u && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    pop_bytes += (uint32_t)ops[0].imm.value.u;
                }
                if (pop_bytes < 4096u) {
                    em_add_imm(&e, 0, 0, G_ESP, G_ESP, pop_bytes, 0);
                } else {
                    em_mov_imm32(&e, R10, pop_bytes);
                    em_add_reg(&e, 0, 0, G_ESP, G_ESP, R10, 0, 0);
                }
                /* 16-entry hardware ARM64 BL/BLR+RET shadow return stack (0 LUT loads, hardware RAS up to 16 deep!) */
                em_sub_imm(&e, 0, 0, R12, R17, 1u, 0);
                em_and_imm_15(&e, R12, R12);
                em_add_imm(&e, 1, 0, R9, RZR, 112u, 0);
                em_add_reg(&e, 1, 0, R9, R9, R12, 0, 4);
                em_ldp64(&e, R10, R11, R9, 0);
                em_sub_reg(&e, 0, 1, RZR, R0, R10, 0, 0);
                uint32_t ras_miss = e.pos; em_bcond(&e, CC_NE, 0);
                em_mov_reg(&e, 0, R17, R12);
                em_mov_reg(&e, 1, R30, R11);
                em_ret(&e);
                uint32_t ras_miss_lbl = e.pos;
                e.buf[ras_miss] = 0x54000000u | ((((uint32_t)(ras_miss_lbl - ras_miss)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                /* Fallback: Per-RET inline 4-way LUT lookup + dedicated BR x11 */
                uint32_t rmiss1 = 0u, rmiss2 = 0u;
                emit_lut_probe_4way(&e, &rmiss1, &rmiss2);
                em_br(&e, R11);
                uint32_t rmiss_lbl = e.pos;
                e.buf[rmiss1] = 0x54000000u | ((((uint32_t)(rmiss_lbl - rmiss1)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                e.buf[rmiss2] = 0x54000000u | ((((uint32_t)(rmiss_lbl - rmiss2)) & 0x7FFFFu) << 5) | (uint32_t)CC_NE;
                em_b(&e, (int32_t)s_exit_stub_w - (int32_t)(block_base_w + e.pos));
                emitted_insns++;
                terminated = 1;
                break;
            }

            /* ==================== SETcc / CMOVcc / SSE ==================== */
            default: {
                int setcc = mnemonic_to_setcc(m);
                if (setcc >= 0) {
                    emit_eval_cc_to_reg(&e, setcc, &flags_mode, R12);
                    ok = emit_write_op(&e, &ops[0], 8u, R12);
                    break;
                }
                int cmov = mnemonic_to_cmovcc(m);
                if (cmov >= 0) {
                    if (ops[0].size != 32u || ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER) { ok = 0; break; }
                    int rd = map_gpr32(ops[0].reg.value);
                    if (rd < 0 || !emit_read_op(&e, &ops[1], 32u, R12)) { ok = 0; break; }
                    int acc = map_x86_cc_to_arm64(cmov, flags_mode);
                    if (acc >= 0) {
                        em_csel32(&e, rd, R12, rd, acc);
                    } else {
                        emit_eval_cc_to_reg(&e, cmov, &flags_mode, R11);
                        em_sub_imm(&e, 0, 1, RZR, R11, 0u, 0); /* cmp w11, #0 */
                        em_csel32(&e, rd, R12, rd, CC_NE);
                    }
                    break;
                }
                ok = emit_sse_insn(&e, insn, ops, &flags_mode, flive);
                if (!ok) {
                    ok = emit_x87_insn(&e, insn, ops, &flags_mode);
                }
                break;
            }
        }

        if (!ok || e.overflow) {
            /* Roll back partial emission of this instruction and terminate right before it */
            e.pos      = save_pos;
            flags_mode = save_fmod;
            e.overflow = 0;
            fallthrough_eip = ieip;
            break;
        }
        if (terminated) break;

        emitted_insns++;
        fallthrough_eip = next_eip;
        if (e.pos + 320u >= e.cap && flive) break; /* Leave generous room for epilogue + side-exit stubs */
    }

    if (emitted_insns == 0u) {
        return SKYRECOM_JIT_INTERP_ONLY;
    }

    if (!terminated) {
        emit_materialize_eflags(&e, &flags_mode);
        /* If stopped due to an unsupported instruction at fallthrough_eip (not block end),
         * exit cleanly to interpreter so it runs that instruction with zero extra LUT probe */
        int allow_disp = (fallthrough_eip == cur_eip && count == JIT_MAX_BLOCK_INSNS) ? 1 : 0;
        emit_jump_to_va(&e, block_base_w, fallthrough_eip, entry_eip, epoch8, allow_disp, &bp_local);
    }

    /* Emit deferred cold side-exit stubs for superblock forward Jcc branches */
    for (uint32_t si = 0u; si < side_exit_cnt; ++si) {
        uint32_t stub_pos = e.pos;
        uint32_t ppos = side_exits[si].patch_pos;
        int32_t rel = (int32_t)stub_pos - (int32_t)ppos;
        if (side_exits[si].is_cbnz) {
            e.buf[ppos] = 0x35000000u | (((uint32_t)rel & 0x7FFFFu) << 5) | (uint32_t)R12;
        } else {
            e.buf[ppos] = 0x54000000u | (((uint32_t)rel & 0x7FFFFu) << 5) | (uint32_t)(side_exits[si].cond & 15);
        }
        if (side_exits[si].need_mat) {
            int sm = side_exits[si].flags_mode;
            emit_materialize_eflags(&e, &sm);
        }
        emit_jump_to_va(&e, block_base_w, side_exits[si].target_va, entry_eip, epoch8, 1, &bp_local);
    }
    if (e.overflow || s_arena_words + e.pos >= s_arena_cap_words) {
        return NULL;
    }

    /* 4. Copy emitted ARM64 words to executable arena, flush I-cache, publish atomically in 4-way LUT,
     *    then register our pending backpatch sites & patch any existing callers waiting on entry_eip! */
    memcpy(s_rw_base + (size_t)block_base_w * 4u, tmp_words, (size_t)e.pos * 4u);
    jit_flush_icache(block_base_w, e.pos);
    s_arena_words = block_base_w + e.pos;

    jit_lut_insert_locked(entry_eip, block_base_w, epoch8);

    for (uint32_t bpi = 0u; bpi < bp_local.count; ++bpi) {
        uint32_t encoded_site = (block_base_w + bp_local.items[bpi].rel_pos) |
                                (bp_local.items[bpi].is_bl ? 0x80000000u : 0u);
        jit_bp_add_locked(bp_local.items[bpi].target_va, encoded_site, epoch8);
    }
    jit_bp_patch_target_locked(entry_eip, block_base_w, epoch8);

    s_stat_blocks++;
    s_stat_insns += emitted_insns;
    return (void*)(s_rx_base + (size_t)block_base_w * 4u);
}

/* ============================================================================
 * Public Lifecycle & Execution API (ARM64)
 * ============================================================================ */
int skyrecom_jit_init(void) {
    pthread_mutex_lock(&s_jit_mutex);
    if (s_jit_initialized) {
        pthread_mutex_unlock(&s_jit_mutex);
        return 0;
    }

    ZydisDecoderInit(&s_jit_decoder, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
    memset(s_jit_lut, 0, sizeof(s_jit_lut));
    s_jit_epoch = 1u;
    jit_bp_reset_locked(1u);

    /* Tier 1: Dual-mapped memfd_create (strict W^X: permanent RX + separate RW, zero mprotect) */
#if defined(__NR_memfd_create)
    int mfd = (int)syscall(__NR_memfd_create, "skyrecom_jit", 1u /* MFD_CLOEXEC */);
    if (mfd >= 0) {
        if (ftruncate(mfd, (off_t)JIT_ARENA_SIZE) == 0) {
            void* rx = mmap(NULL, JIT_ARENA_SIZE, PROT_READ | PROT_EXEC,  MAP_SHARED, mfd, 0);
            void* rw = mmap(NULL, JIT_ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
            if (rx != MAP_FAILED && rw != MAP_FAILED) {
                s_rx_base = (uint8_t*)rx;
                s_rw_base = (uint8_t*)rw;
                s_jit_alloc_mode = 1;
                s_jit_available  = 1;
            } else {
                if (rx != MAP_FAILED) munmap(rx, JIT_ARENA_SIZE);
                if (rw != MAP_FAILED) munmap(rw, JIT_ARENA_SIZE);
            }
        }
        close(mfd);
    }
#endif

    /* Tier 2: Anonymous private RWX mapping (standard Android untrusted_app execmem JIT path) */
    if (!s_jit_available) {
        void* rwx = mmap(NULL, JIT_ARENA_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (rwx != MAP_FAILED) {
            s_rx_base = (uint8_t*)rwx;
            s_rw_base = (uint8_t*)rwx;
            s_jit_alloc_mode = 2;
            s_jit_available  = 1;
        }
    }

    if (s_jit_available) {
        jit_emit_shared_stubs();
        fprintf(stderr, "[SKYRECOM:JIT] ARM64 Native Basic-Block JIT READY (mode=%d, arena=%u MiB, rx=%p)\n",
                s_jit_alloc_mode, JIT_ARENA_SIZE / (1024u * 1024u), (void*)s_rx_base);
    } else {
        fprintf(stderr, "[SKYRECOM:JIT] Executable JIT arena unavailable (errno=%d); running interpreter-only\n",
                errno);
    }
    fflush(stderr);

    s_jit_initialized = 1;
    pthread_mutex_unlock(&s_jit_mutex);
    return 0;
}

void skyrecom_jit_cleanup(void) {
    pthread_mutex_lock(&s_jit_mutex);
    if (s_jit_available) {
        if (s_rw_base && s_rw_base != s_rx_base) munmap(s_rw_base, JIT_ARENA_SIZE);
        if (s_rx_base) munmap(s_rx_base, JIT_ARENA_SIZE);
    }
    s_rx_base = NULL;
    s_rw_base = NULL;
    s_arena_words = 0u;
    s_jit_available = 0;
    s_jit_alloc_mode = 0;
    s_jit_initialized = 0;
    memset(s_jit_lut, 0, sizeof(s_jit_lut));
    pthread_mutex_unlock(&s_jit_mutex);
}

void skyrecom_jit_invalidate(void) {
    if (!s_jit_initialized) return;
    uint32_t next = __atomic_add_fetch(&s_jit_epoch, 1u, __ATOMIC_ACQ_REL);
    if ((next & 0xFFu) == 0u) {
        pthread_mutex_lock(&s_jit_mutex);
        memset(s_jit_lut, 0, sizeof(s_jit_lut));
        __atomic_add_fetch(&s_jit_epoch, 1u, __ATOMIC_ACQ_REL);
        pthread_mutex_unlock(&s_jit_mutex);
    }
}

void* skyrecom_jit_lookup_fast(uint32_t eip) {
    if (!s_jit_available) return NULL;
    uint32_t epoch8 = __atomic_load_n(&s_jit_epoch, __ATOMIC_ACQUIRE) & 0xFFu;
    uint32_t w = jit_lut_lookup_word(eip, epoch8);
    return w ? (void*)(s_rx_base + (size_t)w * 4u) : NULL;
}

void* skyrecom_jit_get_or_compile(uint32_t eip, uintptr_t mem_base) {
    if (!s_jit_available) return NULL;
    /* Only JIT code inside loaded PE32 DLLs or patched TESV.exe .text (never unpatched AOT/thunks!) */
    if (!skyrecom_pe_dll_is_exec_va(eip)) {
        if (eip < SKYRECOM_TEXT_BASE_VA || eip >= SKYRECOM_TEXT_END_VA) return NULL;
        if (!skyrecom_text_patch_is_fn_patched(eip)) return NULL;
    }
    void* fast = skyrecom_jit_lookup_fast(eip);
    if (fast) return fast;

    pthread_mutex_lock(&s_jit_mutex);
    void* res = jit_compile_block_locked(eip, mem_base);
    pthread_mutex_unlock(&s_jit_mutex);
    return res;
}

uint32_t skyrecom_jit_run_block(void* block_code,
                                SKYRECOM_CPU_CONTEXT* ctx,
                                uintptr_t mem_base,
                                uint32_t* io_eflags) {
#ifdef SKYRECOM_VM_PROF_ENABLED
    __atomic_fetch_add(&s_stat_entries, 1u, __ATOMIC_RELAXED);
#endif
    uint32_t epoch8 = __atomic_load_n(&s_jit_epoch, __ATOMIC_ACQUIRE) & 0xFFu;
    skyrecom_jit_enter_fn_t enter_fn = (skyrecom_jit_enter_fn_t)(s_rx_base + (size_t)s_enter_stub_w * 4u);
    return enter_fn(block_code, ctx, mem_base, io_eflags, s_jit_lut, epoch8, s_rx_base);
}

void skyrecom_jit_get_stats(skyrecom_jit_stats_t* out_stats) {
    if (!out_stats) return;
    out_stats->available       = s_jit_available;
    out_stats->alloc_mode      = s_jit_alloc_mode;
    out_stats->blocks_compiled = s_stat_blocks;
    out_stats->insns_compiled  = s_stat_insns;
    out_stats->jit_entries     = __atomic_load_n(&s_stat_entries, __ATOMIC_RELAXED);
    out_stats->direct_chains   = s_stat_chains;
    out_stats->bytes_used      = (uint64_t)s_arena_words * 4u;
    out_stats->bytes_capacity  = (uint64_t)s_arena_cap_words * 4u;
}

int skyrecom_jit_find_eip_for_pc(uintptr_t pc, uint32_t* out_block_eip, uint32_t* out_block_off_bytes) {
    if (out_block_eip) *out_block_eip = 0u;
    if (out_block_off_bytes) *out_block_off_bytes = 0u;
    if (!s_jit_available || !s_rx_base) return 0;
    uintptr_t base = (uintptr_t)s_rx_base;
    if (pc < base || pc >= base + (uintptr_t)JIT_ARENA_SIZE) return 0;
    uint32_t pc_w = (uint32_t)((pc - base) >> 2);
    uint32_t epoch8 = __atomic_load_n(&s_jit_epoch, __ATOMIC_ACQUIRE) & 0xFFu;
    uint32_t best_w = 0u;
    uint32_t best_eip = 0u;
    for (uint32_t i = 0u; i < JIT_LUT_SIZE; ++i) {
        uint64_t ent = __atomic_load_n(&s_jit_lut[i], __ATOMIC_RELAXED);
        if (ent == 0u) continue;
        if (((uint32_t)(ent >> 56) & 0xFFu) != epoch8) continue;
        uint32_t w = (uint32_t)((ent >> 32) & 0xFFFFFFu);
        if (w != 0u && w <= pc_w && w >= best_w) {
            best_w = w;
            best_eip = (uint32_t)ent;
        }
    }
    if (out_block_eip) *out_block_eip = best_eip;
    if (out_block_off_bytes) *out_block_off_bytes = (best_w > 0u) ? ((pc_w - best_w) * 4u) : (pc_w * 4u);
    return 1;
}

/* Lock-free, async-signal-safe per-context hardware fault handoff slots */
#define SKYRECOM_JIT_FAULT_SLOTS 32u
typedef struct {
    uintptr_t ctx_key;
    uint32_t  fault_eip;
    uint32_t  fault_va;
} skyrecom_jit_fault_slot_t;
static skyrecom_jit_fault_slot_t s_jit_fault_slots[SKYRECOM_JIT_FAULT_SLOTS];

uintptr_t skyrecom_jit_get_fault_exit_pc(uintptr_t pc) {
    if (!s_jit_available || !s_rx_base || s_exit_stub_w == 0u) return 0u;
    uintptr_t base = (uintptr_t)s_rx_base;
    /* Only redirect faults inside compiled block code (skip first 768 B of shared enter/exit/dispatch/ccall stubs) */
    if (pc < base + 768u || pc >= base + (uintptr_t)JIT_ARENA_SIZE) return 0u;
    return base + (uintptr_t)s_exit_stub_w * 4u;
}

void skyrecom_jit_record_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t fault_eip, uint32_t fault_va) {
    uintptr_t key = (uintptr_t)ctx;
    if (!key) return;
    /* Prefer updating an existing slot for this ctx, otherwise claim a free slot */
    for (uint32_t i = 0u; i < SKYRECOM_JIT_FAULT_SLOTS; ++i) {
        if (__atomic_load_n(&s_jit_fault_slots[i].ctx_key, __ATOMIC_ACQUIRE) == key) {
            s_jit_fault_slots[i].fault_eip = fault_eip;
            s_jit_fault_slots[i].fault_va  = fault_va;
            __atomic_thread_fence(__ATOMIC_RELEASE);
            return;
        }
    }
    for (uint32_t i = 0u; i < SKYRECOM_JIT_FAULT_SLOTS; ++i) {
        uintptr_t expected = 0u;
        if (__atomic_compare_exchange_n(&s_jit_fault_slots[i].ctx_key, &expected, key, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            s_jit_fault_slots[i].fault_eip = fault_eip;
            s_jit_fault_slots[i].fault_va  = fault_va;
            __atomic_thread_fence(__ATOMIC_RELEASE);
            return;
        }
    }
}

int skyrecom_jit_consume_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t* out_eip, uint32_t* out_va) {
    uintptr_t key = (uintptr_t)ctx;
    if (!key) return 0;
    for (uint32_t i = 0u; i < SKYRECOM_JIT_FAULT_SLOTS; ++i) {
        if (__atomic_load_n(&s_jit_fault_slots[i].ctx_key, __ATOMIC_ACQUIRE) == key) {
            if (out_eip) *out_eip = s_jit_fault_slots[i].fault_eip;
            if (out_va)  *out_va  = s_jit_fault_slots[i].fault_va;
            __atomic_store_n(&s_jit_fault_slots[i].ctx_key, 0u, __ATOMIC_RELEASE);
            return 1;
        }
    }
    return 0;
}

#else /* Non-ARM64 host (Windows x86_64 unit tests): clean no-op stubs */

int   skyrecom_jit_init(void) { return 0; }
void  skyrecom_jit_cleanup(void) {}
void  skyrecom_jit_invalidate(void) {}
void* skyrecom_jit_lookup_fast(uint32_t eip) { (void)eip; return NULL; }
void* skyrecom_jit_get_or_compile(uint32_t eip, uintptr_t mem_base) { (void)eip; (void)mem_base; return NULL; }
uint32_t skyrecom_jit_run_block(void* b, SKYRECOM_CPU_CONTEXT* c, uintptr_t m, uint32_t* f) {
    (void)b; (void)c; (void)m; (void)f; return 0u;
}
void  skyrecom_jit_get_stats(skyrecom_jit_stats_t* out_stats) {
    if (out_stats) memset(out_stats, 0, sizeof(*out_stats));
}
int   skyrecom_jit_find_eip_for_pc(uintptr_t pc, uint32_t* out_block_eip, uint32_t* out_block_off_bytes) {
    (void)pc;
    if (out_block_eip) *out_block_eip = 0u;
    if (out_block_off_bytes) *out_block_off_bytes = 0u;
    return 0;
}
uintptr_t skyrecom_jit_get_fault_exit_pc(uintptr_t pc) { (void)pc; return 0u; }
void      skyrecom_jit_record_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t e, uint32_t v) { (void)ctx; (void)e; (void)v; }
int       skyrecom_jit_consume_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t* e, uint32_t* v) { (void)ctx; (void)e; (void)v; return 0; }

#endif
