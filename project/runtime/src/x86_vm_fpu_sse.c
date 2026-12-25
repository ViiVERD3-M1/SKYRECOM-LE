#include "x86_vm_internal.h"
#include <float.h>

/* ============================================================================
 * x87 FPU Helpers (operates directly on SKYRECOM_CPU_CONTEXT::st[8] & fp_top)
 * ============================================================================ */
static inline int st_idx(const x86_vm_state_t* s, int rel) {
    return (s->ctx->fp_top + rel) & 7;
}
static inline double fpu_get(const x86_vm_state_t* s, int rel) {
    return s->ctx->st[st_idx(s, rel)];
}
static inline void fpu_set(x86_vm_state_t* s, int rel, double v) {
    s->ctx->st[st_idx(s, rel)] = v;
}
static inline void fpu_push(x86_vm_state_t* s, double v) {
    s->ctx->fp_top = (s->ctx->fp_top - 1) & 7;
    s->ctx->st[s->ctx->fp_top] = v;
}
static inline double fpu_pop(x86_vm_state_t* s) {
    double v = s->ctx->st[s->ctx->fp_top & 7];
    s->ctx->fp_top = (s->ctx->fp_top + 1) & 7;
    return v;
}
static inline int reg_to_st(ZydisRegister r) {
    return (r >= ZYDIS_REGISTER_ST0 && r <= ZYDIS_REGISTER_ST7) ? (int)(r - ZYDIS_REGISTER_ST0) : 0;
}
static inline int reg_to_xmm(ZydisRegister r) {
    return (r >= ZYDIS_REGISTER_XMM0 && r <= ZYDIS_REGISTER_XMM7) ? (int)(r - ZYDIS_REGISTER_XMM0) : 0;
}
static inline int is_mm_reg(ZydisRegister r) {
    return (r >= ZYDIS_REGISTER_MM0 && r <= ZYDIS_REGISTER_MM7);
}
static inline int reg_to_mm(ZydisRegister r) {
    return is_mm_reg(r) ? (int)(r - ZYDIS_REGISTER_MM0) : 0;
}

static double fpu_read_mem_fp(x86_vm_state_t* s, const ZydisDecodedOperand* op) {
    uint32_t ea = vm_calc_ea(s, op, 1);
    if (op->size == 32u) {
        uint32_t u = vm_rd32(s, ea);
        float f; memcpy(&f, &u, 4);
        return (double)f;
    }
    if (op->size == 64u) {
        uint64_t u = vm_rd64(s, ea);
        double d; memcpy(&d, &u, 8);
        return d;
    }
    /* 80-bit extended float -> IEEE754 double approximation */
    uint64_t mant = vm_rd64(s, ea);
    uint16_t exp_s = vm_rd16(s, ea + 8u);
    int sign = (exp_s & 0x8000u) != 0u;
    int exp  = (int)(exp_s & 0x7FFFu);
    if (exp == 0 && mant == 0u) return sign ? -0.0 : 0.0;
    if (exp == 0x7FFF) {
        if ((mant & 0x7FFFFFFFFFFFFFFFull) == 0u) return sign ? -INFINITY : INFINITY;
        return NAN;
    }
    double val = ldexp((double)mant, exp - 16383 - 63);
    return sign ? -val : val;
}

static void fpu_write_mem_fp(x86_vm_state_t* s, const ZydisDecodedOperand* op, double v) {
    uint32_t ea = vm_calc_ea(s, op, 1);
    if (op->size == 32u) {
        float f = (float)v;
        uint32_t u; memcpy(&u, &f, 4);
        vm_wr32(s, ea, u);
    } else if (op->size == 64u) {
        uint64_t u; memcpy(&u, &v, 8);
        vm_wr64(s, ea, u);
    } else {
        /* 80-bit extended float write */
        uint64_t dbits; memcpy(&dbits, &v, 8);
        uint16_t sign = (uint16_t)((dbits >> 48) & 0x8000u);
        int dexp = (int)((dbits >> 52) & 0x7FFu);
        uint64_t dmant = dbits & 0x000FFFFFFFFFFFFFull;
        uint16_t eexp = 0u;
        uint64_t emant = 0u;
        if (dexp == 0x7FF) {
            eexp = 0x7FFFu;
            emant = dmant ? (0xC000000000000000ull | (dmant << 11)) : 0x8000000000000000ull;
        } else if (dexp != 0) {
            eexp = (uint16_t)(dexp - 1023 + 16383);
            emant = 0x8000000000000000ull | (dmant << 11);
        }
        vm_wr64(s, ea, emant);
        vm_wr16(s, ea + 8u, (uint16_t)(sign | eexp));
    }
}

static double fpu_read_mem_int(x86_vm_state_t* s, const ZydisDecodedOperand* op) {
    uint32_t ea = vm_calc_ea(s, op, 1);
    if (op->size == 16u) return (double)(int16_t)vm_rd16(s, ea);
    if (op->size == 32u) return (double)(int32_t)vm_rd32(s, ea);
    return (double)(int64_t)vm_rd64(s, ea);
}

static int32_t x86_cvt_f32_to_i32(float v, int truncate) {
    if (isnan(v) || v < -2147483648.0f || v >= 2147483648.0f) return (int32_t)0x80000000u;
    return truncate ? (int32_t)truncf(v) : (int32_t)nearbyintf(v);
}

static int32_t x86_cvt_f64_to_i32(double v, int truncate) {
    if (isnan(v)) return (int32_t)0x80000000u;
    double r = truncate ? trunc(v) : nearbyint(v);
    if (r < -2147483648.0 || r >= 2147483648.0) return (int32_t)0x80000000u;
    return (int32_t)r;
}

static int64_t fpu_round_to_int(double v, uint16_t cw, int truncate) {
    if (isnan(v) || isinf(v)) return (int64_t)0x8000000000000000ull;
    if (truncate) return (int64_t)trunc(v);
    uint16_t rc = (cw >> 10) & 3u;
    if (rc == 1u) return (int64_t)floor(v);
    if (rc == 2u) return (int64_t)ceil(v);
    if (rc == 3u) return (int64_t)trunc(v);
    return (int64_t)nearbyint(v);
}

static void fpu_write_mem_int(x86_vm_state_t* s, const ZydisDecodedOperand* op, double v, int truncate) {
    uint32_t ea = vm_calc_ea(s, op, 1);
    int bad = isnan(v) || isinf(v);
    int64_t iv = fpu_round_to_int(v, s->ctx->fpu_cw, truncate);
    if (op->size == 16u) {
        int16_t r16 = (bad || iv < -32768 || iv > 32767) ? (int16_t)0x8000u : (int16_t)iv;
        vm_wr16(s, ea, (uint16_t)r16);
    } else if (op->size == 32u) {
        int32_t r32 = (bad || iv < -2147483648LL || iv > 2147483647LL) ? (int32_t)0x80000000u : (int32_t)iv;
        vm_wr32(s, ea, (uint32_t)r32);
    } else {
        vm_wr64(s, ea, (uint64_t)iv);
    }
}

static void fpu_set_cmp_sw(x86_vm_state_t* s, double a, double b) {
    s->ctx->fpu_sw &= (uint16_t)~(FPU_C0 | FPU_C2 | FPU_C3);
    if (isnan(a) || isnan(b)) s->ctx->fpu_sw |= (FPU_C0 | FPU_C2 | FPU_C3);
    else if (a < b)           s->ctx->fpu_sw |= FPU_C0;
    else if (a == b)          s->ctx->fpu_sw |= FPU_C3;
}

static void fpu_set_cmp_eflags(x86_vm_state_t* s, double a, double b) {
    s->eflags &= ~(X86_ZF | X86_PF | X86_CF | X86_OF | X86_SF | X86_AF);
    if (isnan(a) || isnan(b)) s->eflags |= (X86_ZF | X86_PF | X86_CF);
    else if (a < b)           s->eflags |= X86_CF;
    else if (a == b)          s->eflags |= X86_ZF;
}

/* ============================================================================
 * XMM / MMX Helpers (Unified 64-bit MM0..MM7 + 128-bit XMM0..XMM7)
 * ============================================================================ */
static void xmm_read_op(x86_vm_state_t* s, const ZydisDecodedOperand* op, SKYRECOM_XMM_REG* out) {
    memset(out, 0, sizeof(*out));
    if (op->type == ZYDIS_OPERAND_TYPE_REGISTER) {
        if (is_mm_reg(op->reg.value)) {
            out->u64[0] = s->ctx->mm[reg_to_mm(op->reg.value)];
        } else {
            *out = s->ctx->xmm[reg_to_xmm(op->reg.value)];
        }
    } else if (op->type == ZYDIS_OPERAND_TYPE_MEMORY) {
        uint32_t ea = vm_calc_ea(s, op, 1);
        if (op->size == 128u)     vm_rd128(s, ea, out);
        else if (op->size == 64u) out->u64[0] = vm_rd64(s, ea);
        else if (op->size == 32u) out->u32[0] = vm_rd32(s, ea);
        if (op->mem.base != ZYDIS_REGISTER_ESP) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
        }
    }
}

static inline void vec_write_reg(x86_vm_state_t* s, ZydisRegister r, const SKYRECOM_XMM_REG* val) {
    if (is_mm_reg(r)) {
        s->ctx->mm[reg_to_mm(r)] = val->u64[0];
    } else {
        s->ctx->xmm[reg_to_xmm(r)] = *val;
    }
}

static int sse_cmp_f32(float a, float b, uint8_t imm) {
    int unord = isnan(a) || isnan(b);
    switch (imm & 7u) {
        case 0: return !unord && (a == b);
        case 1: return !unord && (a < b);
        case 2: return !unord && (a <= b);
        case 3: return unord;
        case 4: return unord || (a != b);
        case 5: return unord || !(a < b);
        case 6: return unord || !(a <= b);
        case 7: return !unord;
    }
    return 0;
}

static int sse_cmp_f64(double a, double b, uint8_t imm) {
    int unord = isnan(a) || isnan(b);
    switch (imm & 7u) {
        case 0: return !unord && (a == b);
        case 1: return !unord && (a < b);
        case 2: return !unord && (a <= b);
        case 3: return unord;
        case 4: return unord || (a != b);
        case 5: return unord || !(a < b);
        case 6: return unord || !(a <= b);
        case 7: return !unord;
    }
    return 0;
}

static inline int8_t sat_s8(int32_t v)   { return (v > 127) ? 127 : ((v < -128) ? -128 : (int8_t)v); }
static inline uint8_t sat_u8(int32_t v)  { return (v > 255) ? 255 : ((v < 0) ? 0 : (uint8_t)v); }
static inline int16_t sat_s16(int32_t v) { return (v > 32767) ? 32767 : ((v < -32768) ? -32768 : (int16_t)v); }
static inline uint16_t sat_u16(int32_t v){ return (v > 65535) ? 65535 : ((v < 0) ? 0 : (uint16_t)v); }

static double sse_round_f64(double v, uint8_t imm, uint32_t mxcsr) {
    uint8_t mode = (imm & 4u) ? (uint8_t)((mxcsr >> 13) & 3u) : (imm & 3u);
    if (mode == 1u) return floor(v);
    if (mode == 2u) return ceil(v);
    if (mode == 3u) return trunc(v);
    return nearbyint(v);
}

/* ============================================================================
 * Main FPU / MMX / SSE Execution Entry Point
 * ============================================================================ */
int x86_vm_exec_fpu_sse(x86_vm_state_t* s, const ZydisDecodedInstruction* insn,
                        const ZydisDecodedOperand* ops) {
    SKYRECOM_XMM_REG a, b, r;
    const ZydisMnemonic m = insn->mnemonic;

    switch (m) {
        /* ==================== x87 FPU ==================== */
        case ZYDIS_MNEMONIC_FLD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) fpu_push(s, fpu_get(s, reg_to_st(ops[0].reg.value)));
            else fpu_push(s, fpu_read_mem_fp(s, &ops[0]));
            return 1;
        case ZYDIS_MNEMONIC_FILD:  fpu_push(s, fpu_read_mem_int(s, &ops[0])); return 1;
        case ZYDIS_MNEMONIC_FLDZ:  fpu_push(s, 0.0); return 1;
        case ZYDIS_MNEMONIC_FLD1:  fpu_push(s, 1.0); return 1;
        case ZYDIS_MNEMONIC_FLDPI: fpu_push(s, 3.14159265358979323846); return 1;
        case ZYDIS_MNEMONIC_FLDL2E: fpu_push(s, 1.44269504088896340736); return 1;
        case ZYDIS_MNEMONIC_FLDL2T: fpu_push(s, 3.32192809488736234787); return 1;
        case ZYDIS_MNEMONIC_FLDLG2: fpu_push(s, 0.30102999566398119521); return 1;
        case ZYDIS_MNEMONIC_FLDLN2: fpu_push(s, 0.69314718055994530942); return 1;
        case ZYDIS_MNEMONIC_FST:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) fpu_set(s, reg_to_st(ops[0].reg.value), fpu_get(s, 0));
            else fpu_write_mem_fp(s, &ops[0], fpu_get(s, 0));
            return 1;
        case ZYDIS_MNEMONIC_FSTP:
        case ZYDIS_MNEMONIC_FSTPNCE:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                double v = fpu_get(s, 0);
                fpu_set(s, reg_to_st(ops[0].reg.value), v);
                fpu_pop(s);
            } else {
                fpu_write_mem_fp(s, &ops[0], fpu_pop(s));
            }
            return 1;
        case ZYDIS_MNEMONIC_FIST:   fpu_write_mem_int(s, &ops[0], fpu_get(s, 0), 0); return 1;
        case ZYDIS_MNEMONIC_FISTP:  fpu_write_mem_int(s, &ops[0], fpu_pop(s), 0); return 1;
        case ZYDIS_MNEMONIC_FISTTP: fpu_write_mem_int(s, &ops[0], fpu_pop(s), 1); return 1;
        case ZYDIS_MNEMONIC_FXCH: {
            int i = (insn->operand_count_visible >= 1 && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER)
                    ? reg_to_st(ops[0].reg.value) : 1;
            double t = fpu_get(s, 0);
            fpu_set(s, 0, fpu_get(s, i));
            fpu_set(s, i, t);
            return 1;
        }
        case ZYDIS_MNEMONIC_FADD:
        case ZYDIS_MNEMONIC_FADDP: {
            int pop = (m == ZYDIS_MNEMONIC_FADDP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_get(s, 0) + fpu_read_mem_fp(s, &ops[0]));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, dst) + fpu_get(s, src));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FIADD: fpu_set(s, 0, fpu_get(s, 0) + fpu_read_mem_int(s, &ops[0])); return 1;
        case ZYDIS_MNEMONIC_FSUB:
        case ZYDIS_MNEMONIC_FSUBP: {
            int pop = (m == ZYDIS_MNEMONIC_FSUBP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_get(s, 0) - fpu_read_mem_fp(s, &ops[0]));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, dst) - fpu_get(s, src));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FSUBR:
        case ZYDIS_MNEMONIC_FSUBRP: {
            int pop = (m == ZYDIS_MNEMONIC_FSUBRP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_read_mem_fp(s, &ops[0]) - fpu_get(s, 0));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, src) - fpu_get(s, dst));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FISUB:  fpu_set(s, 0, fpu_get(s, 0) - fpu_read_mem_int(s, &ops[0])); return 1;
        case ZYDIS_MNEMONIC_FISUBR: fpu_set(s, 0, fpu_read_mem_int(s, &ops[0]) - fpu_get(s, 0)); return 1;
        case ZYDIS_MNEMONIC_FMUL:
        case ZYDIS_MNEMONIC_FMULP: {
            int pop = (m == ZYDIS_MNEMONIC_FMULP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_get(s, 0) * fpu_read_mem_fp(s, &ops[0]));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, dst) * fpu_get(s, src));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FIMUL: fpu_set(s, 0, fpu_get(s, 0) * fpu_read_mem_int(s, &ops[0])); return 1;
        case ZYDIS_MNEMONIC_FDIV:
        case ZYDIS_MNEMONIC_FDIVP: {
            int pop = (m == ZYDIS_MNEMONIC_FDIVP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_get(s, 0) / fpu_read_mem_fp(s, &ops[0]));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, dst) / fpu_get(s, src));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FDIVR:
        case ZYDIS_MNEMONIC_FDIVRP: {
            int pop = (m == ZYDIS_MNEMONIC_FDIVRP);
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                fpu_set(s, 0, fpu_read_mem_fp(s, &ops[0]) / fpu_get(s, 0));
            } else {
                int dst = reg_to_st(ops[0].reg.value);
                int src = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : 0;
                fpu_set(s, dst, fpu_get(s, src) / fpu_get(s, dst));
                if (pop) fpu_pop(s);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FIDIV:  fpu_set(s, 0, fpu_get(s, 0) / fpu_read_mem_int(s, &ops[0])); return 1;
        case ZYDIS_MNEMONIC_FIDIVR: fpu_set(s, 0, fpu_read_mem_int(s, &ops[0]) / fpu_get(s, 0)); return 1;
        case ZYDIS_MNEMONIC_FCHS:   fpu_set(s, 0, -fpu_get(s, 0)); return 1;
        case ZYDIS_MNEMONIC_FABS:   fpu_set(s, 0, fabs(fpu_get(s, 0))); return 1;
        case ZYDIS_MNEMONIC_FSQRT:  fpu_set(s, 0, sqrt(fpu_get(s, 0))); return 1;
        case ZYDIS_MNEMONIC_FRNDINT: fpu_set(s, 0, (double)fpu_round_to_int(fpu_get(s, 0), s->ctx->fpu_cw, 0)); return 1;
        case ZYDIS_MNEMONIC_FSCALE: fpu_set(s, 0, ldexp(fpu_get(s, 0), (int)trunc(fpu_get(s, 1)))); return 1;
        case ZYDIS_MNEMONIC_FPREM:
        case ZYDIS_MNEMONIC_FPREM1:
            fpu_set(s, 0, (m == ZYDIS_MNEMONIC_FPREM1) ? remainder(fpu_get(s, 0), fpu_get(s, 1))
                                                       : fmod(fpu_get(s, 0), fpu_get(s, 1)));
            s->ctx->fpu_sw &= (uint16_t)~FPU_C2;
            return 1;
        case ZYDIS_MNEMONIC_FSIN:   fpu_set(s, 0, sin(fpu_get(s, 0))); s->ctx->fpu_sw &= (uint16_t)~FPU_C2; return 1;
        case ZYDIS_MNEMONIC_FCOS:   fpu_set(s, 0, cos(fpu_get(s, 0))); s->ctx->fpu_sw &= (uint16_t)~FPU_C2; return 1;
        case ZYDIS_MNEMONIC_FSINCOS: {
            double v = fpu_get(s, 0);
            fpu_set(s, 0, sin(v));
            fpu_push(s, cos(v));
            s->ctx->fpu_sw &= (uint16_t)~FPU_C2;
            return 1;
        }
        case ZYDIS_MNEMONIC_FPTAN:
            fpu_set(s, 0, tan(fpu_get(s, 0)));
            fpu_push(s, 1.0);
            s->ctx->fpu_sw &= (uint16_t)~FPU_C2;
            return 1;
        case ZYDIS_MNEMONIC_FPATAN: {
            double x = fpu_pop(s);
            fpu_set(s, 0, atan2(fpu_get(s, 0), x));
            return 1;
        }
        case ZYDIS_MNEMONIC_F2XM1:   fpu_set(s, 0, exp2(fpu_get(s, 0)) - 1.0); return 1;
        case ZYDIS_MNEMONIC_FYL2X:   { double x = fpu_pop(s); fpu_set(s, 0, fpu_get(s, 0) * log2(x)); return 1; }
        case ZYDIS_MNEMONIC_FYL2XP1: { double x = fpu_pop(s); fpu_set(s, 0, fpu_get(s, 0) * log2(x + 1.0)); return 1; }
        case ZYDIS_MNEMONIC_FCOM:
        case ZYDIS_MNEMONIC_FCOMP:
        case ZYDIS_MNEMONIC_FUCOM:
        case ZYDIS_MNEMONIC_FUCOMP: {
            /* Zydis emits operand_count_visible==2 (ops[0]=ST0 implicit, ops[1]=ST(i) explicit)
             * for FUCOMP ST(i) (DD E8+i), whereas FCOM/FCOMP/FUCOM emit operand_count_visible==1
             * (ops[0]=ST(i)). Using ops[1] when visible>=2 ensures ST(0) is compared against ST(i)
             * instead of ST(0) vs ST(0) (which broke BipedAnim::UpdateWeightData 0x0047079E!). */
            double rhs;
            if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                rhs = fpu_read_mem_fp(s, &ops[0]);
            } else if (insn->operand_count_visible >= 2) {
                rhs = fpu_get(s, reg_to_st(ops[1].reg.value));
            } else if (insn->operand_count_visible == 1) {
                rhs = fpu_get(s, reg_to_st(ops[0].reg.value));
            } else {
                rhs = fpu_get(s, 1);
            }
            fpu_set_cmp_sw(s, fpu_get(s, 0), rhs);
            if (m == ZYDIS_MNEMONIC_FCOMP || m == ZYDIS_MNEMONIC_FUCOMP) fpu_pop(s);
            return 1;
        }
        case ZYDIS_MNEMONIC_FCOMPP:
        case ZYDIS_MNEMONIC_FUCOMPP:
            fpu_set_cmp_sw(s, fpu_get(s, 0), fpu_get(s, 1));
            fpu_pop(s); fpu_pop(s);
            return 1;
        case ZYDIS_MNEMONIC_FICOM:
        case ZYDIS_MNEMONIC_FICOMP:
            fpu_set_cmp_sw(s, fpu_get(s, 0), fpu_read_mem_int(s, &ops[0]));
            if (m == ZYDIS_MNEMONIC_FICOMP) fpu_pop(s);
            return 1;
        case ZYDIS_MNEMONIC_FTST: fpu_set_cmp_sw(s, fpu_get(s, 0), 0.0); return 1;
        case ZYDIS_MNEMONIC_FXAM: {
            double v = fpu_get(s, 0);
            s->ctx->fpu_sw &= (uint16_t)~(FPU_C0 | FPU_C1 | FPU_C2 | FPU_C3);
            if (signbit(v)) s->ctx->fpu_sw |= FPU_C1;
            if (isnan(v))       s->ctx->fpu_sw |= FPU_C0;
            else if (isinf(v))  s->ctx->fpu_sw |= (FPU_C0 | FPU_C2);
            else if (v == 0.0)  s->ctx->fpu_sw |= FPU_C3;
            else                s->ctx->fpu_sw |= FPU_C2; /* Normal finite */
            return 1;
        }
        case ZYDIS_MNEMONIC_FXTRACT: {
            double v = fpu_get(s, 0);
            int exp = 0;
            double sig = frexp(v, &exp);
            if (v != 0.0 && isfinite(v)) {
                sig *= 2.0;
                exp -= 1;
                fpu_set(s, 0, (double)exp);
                fpu_push(s, sig);
            } else {
                fpu_set(s, 0, v == 0.0 ? -INFINITY : v);
                fpu_push(s, v);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FNSTENV: {
            uint32_t ea = vm_calc_ea(s, &ops[0], 1);
            uint16_t sw = (uint16_t)((s->ctx->fpu_sw & ~0x3800u) | ((uint16_t)(s->ctx->fp_top & 7) << 11));
            vm_wr32(s, ea + 0u,  (uint32_t)s->ctx->fpu_cw);
            vm_wr32(s, ea + 4u,  (uint32_t)sw);
            vm_wr32(s, ea + 8u,  0x0000FFFFu);
            vm_wr32(s, ea + 12u, 0u);
            vm_wr32(s, ea + 16u, 0u);
            vm_wr32(s, ea + 20u, 0u);
            vm_wr32(s, ea + 24u, 0u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FLDENV: {
            uint32_t ea = vm_calc_ea(s, &ops[0], 1);
            s->ctx->fpu_cw = (uint16_t)vm_rd32(s, ea + 0u);
            s->ctx->fpu_sw      = (uint16_t)vm_rd32(s, ea + 4u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FXSAVE: {
            uint32_t ea = vm_calc_ea(s, &ops[0], 1);
            void* p = vm_ptr(s, ea);
            if (p) {
                memset(p, 0, 512u);
                vm_wr16(s, ea + 0u, s->ctx->fpu_cw);
                vm_wr16(s, ea + 2u, s->ctx->fpu_sw);
                vm_wr32(s, ea + 24u, s->ctx->mxcsr);
                vm_wr32(s, ea + 28u, 0x0000FFFFu);
                for (int i = 0; i < 8; ++i) vm_wr128(s, ea + 160u + (uint32_t)i * 16u, &s->ctx->xmm[i]);
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_FXRSTOR: {
            uint32_t ea = vm_calc_ea(s, &ops[0], 1);
            s->ctx->fpu_cw = vm_rd16(s, ea + 0u);
            s->ctx->fpu_sw      = vm_rd16(s, ea + 2u);
            s->ctx->mxcsr  = vm_rd32(s, ea + 24u);
            for (int i = 0; i < 8; ++i) vm_rd128(s, ea + 160u + (uint32_t)i * 16u, &s->ctx->xmm[i]);
            return 1;
        }
        case ZYDIS_MNEMONIC_XGETBV: {
            /* Report x87 + SSE enabled (0x3) */
            SKYRECOM_REG_EAX(s->ctx) = 0x3u;
            SKYRECOM_REG_EDX(s->ctx) = 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_FCOMI:
        case ZYDIS_MNEMONIC_FCOMIP:
        case ZYDIS_MNEMONIC_FUCOMI:
        case ZYDIS_MNEMONIC_FUCOMIP: {
            int rhs_i = (insn->operand_count_visible >= 2) ? reg_to_st(ops[1].reg.value) : reg_to_st(ops[0].reg.value);
            fpu_set_cmp_eflags(s, fpu_get(s, 0), fpu_get(s, rhs_i));
            if (m == ZYDIS_MNEMONIC_FCOMIP || m == ZYDIS_MNEMONIC_FUCOMIP) fpu_pop(s);
            return 1;
        }
        case ZYDIS_MNEMONIC_FCMOVB:   if (s->eflags & X86_CF) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVE:   if (s->eflags & X86_ZF) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVBE:  if (s->eflags & (X86_CF | X86_ZF)) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVU:   if (s->eflags & X86_PF) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVNB:  if (!(s->eflags & X86_CF)) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVNE:  if (!(s->eflags & X86_ZF)) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVNBE: if (!(s->eflags & (X86_CF | X86_ZF))) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FCMOVNU:  if (!(s->eflags & X86_PF)) fpu_set(s, 0, fpu_get(s, reg_to_st(ops[1].reg.value))); return 1;
        case ZYDIS_MNEMONIC_FNSTSW: {
            uint16_t sw = (uint16_t)((s->ctx->fpu_sw & ~0x3800u) | ((uint16_t)(s->ctx->fp_top & 7) << 11));
            vm_write_op(s, &ops[0], sw, 16u);
            return 1;
        }
        case ZYDIS_MNEMONIC_FNSTCW:  vm_write_op(s, &ops[0], s->ctx->fpu_cw, 16u); return 1;
        case ZYDIS_MNEMONIC_FLDCW:   s->ctx->fpu_cw = (uint16_t)vm_read_op(s, &ops[0], 16u); return 1;
        case ZYDIS_MNEMONIC_FNINIT:  s->ctx->fpu_cw = 0x037Fu; s->ctx->fpu_sw = 0u; s->ctx->fp_top = 0; return 1;
        case ZYDIS_MNEMONIC_FNCLEX:  s->ctx->fpu_sw &= 0x7F00u; return 1;
        case ZYDIS_MNEMONIC_FDECSTP: s->ctx->fp_top = (s->ctx->fp_top - 1) & 7; return 1;
        case ZYDIS_MNEMONIC_FINCSTP: s->ctx->fp_top = (s->ctx->fp_top + 1) & 7; return 1;
        case ZYDIS_MNEMONIC_FFREEP:  fpu_pop(s); return 1;
        case ZYDIS_MNEMONIC_FFREE:
        case ZYDIS_MNEMONIC_FNOP:
        case ZYDIS_MNEMONIC_FWAIT:
        case ZYDIS_MNEMONIC_EMMS:
            return 1;

        /* ==================== SSE / SSE2 / SSE3 / SSSE3 / SSE4.1 ==================== */
        case ZYDIS_MNEMONIC_STMXCSR: vm_write_op(s, &ops[0], s->ctx->mxcsr, 32u); return 1;
        case ZYDIS_MNEMONIC_LDMXCSR: s->ctx->mxcsr = vm_read_op(s, &ops[0], 32u); return 1;

        case ZYDIS_MNEMONIC_MOVAPS:
        case ZYDIS_MNEMONIC_MOVUPS:
        case ZYDIS_MNEMONIC_MOVAPD:
        case ZYDIS_MNEMONIC_MOVUPD:
        case ZYDIS_MNEMONIC_MOVDQA:
        case ZYDIS_MNEMONIC_MOVDQU:
        case ZYDIS_MNEMONIC_LDDQU:
        case ZYDIS_MNEMONIC_MOVNTPS:
        case ZYDIS_MNEMONIC_MOVNTPD:
        case ZYDIS_MNEMONIC_MOVNTDQ:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                xmm_read_op(s, &ops[1], &s->ctx->xmm[reg_to_xmm(ops[0].reg.value)]);
            } else {
                vm_wr128(s, vm_calc_ea(s, &ops[0], 1), &s->ctx->xmm[reg_to_xmm(ops[1].reg.value)]);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVSS:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int d = reg_to_xmm(ops[0].reg.value);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    memset(&s->ctx->xmm[d], 0, 16);
                    s->ctx->xmm[d].u32[0] = vm_rd32(s, vm_calc_ea(s, &ops[1], 1));
                } else {
                    s->ctx->xmm[d].u32[0] = s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u32[0];
                }
            } else {
                vm_wr32(s, vm_calc_ea(s, &ops[0], 1), s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u32[0]);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVSD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                int d = reg_to_xmm(ops[0].reg.value);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    s->ctx->xmm[d].u64[0] = vm_rd64(s, vm_calc_ea(s, &ops[1], 1));
                    s->ctx->xmm[d].u64[1] = 0u;
                } else {
                    s->ctx->xmm[d].u64[0] = s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0];
                }
            } else {
                vm_wr64(s, vm_calc_ea(s, &ops[0], 1), s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0]);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_XMM0) {
                int d = reg_to_xmm(ops[0].reg.value);
                memset(&s->ctx->xmm[d], 0, 16);
                s->ctx->xmm[d].u32[0] = vm_read_op(s, &ops[1], 32u);
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] = (uint64_t)vm_read_op(s, &ops[1], 32u);
            } else if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].reg.value >= ZYDIS_REGISTER_XMM0) {
                vm_write_op(s, &ops[0], s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u32[0], 32u);
            } else {
                vm_write_op(s, &ops[0], (uint32_t)s->ctx->mm[reg_to_mm(ops[1].reg.value)], 32u);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVQ:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_XMM0) {
                int d = reg_to_xmm(ops[0].reg.value);
                uint64_t v = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? vm_rd64(s, vm_calc_ea(s, &ops[1], 1))
                           : ((ops[1].reg.value >= ZYDIS_REGISTER_XMM0) ? s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0]
                              : s->ctx->mm[reg_to_mm(ops[1].reg.value)]);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].mem.base != ZYDIS_REGISTER_ESP) {
                    __atomic_thread_fence(__ATOMIC_ACQUIRE);
                }
                s->ctx->xmm[d].u64[0] = v;
                s->ctx->xmm[d].u64[1] = 0u;
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && is_mm_reg(ops[0].reg.value)) {
                uint64_t v = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? vm_rd64(s, vm_calc_ea(s, &ops[1], 1))
                           : ((ops[1].reg.value >= ZYDIS_REGISTER_XMM0) ? s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0]
                              : s->ctx->mm[reg_to_mm(ops[1].reg.value)]);
                if (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[1].mem.base != ZYDIS_REGISTER_ESP) {
                    __atomic_thread_fence(__ATOMIC_ACQUIRE);
                }
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] = v;
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                uint64_t v = (ops[1].reg.value >= ZYDIS_REGISTER_XMM0)
                             ? s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0]
                             : s->ctx->mm[reg_to_mm(ops[1].reg.value)];
                if (ops[0].mem.base != ZYDIS_REGISTER_ESP) {
                    __atomic_thread_fence(__ATOMIC_RELEASE);
                }
                vm_wr64(s, vm_calc_ea(s, &ops[0], 1), v);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVLPS:
        case ZYDIS_MNEMONIC_MOVLPD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].u64[0] = vm_rd64(s, vm_calc_ea(s, &ops[1], 1));
            } else {
                vm_wr64(s, vm_calc_ea(s, &ops[0], 1), s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0]);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVHPS:
        case ZYDIS_MNEMONIC_MOVHPD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].u64[1] = vm_rd64(s, vm_calc_ea(s, &ops[1], 1));
            } else {
                vm_wr64(s, vm_calc_ea(s, &ops[0], 1), s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[1]);
            }
            return 1;

        case ZYDIS_MNEMONIC_MOVHLPS:
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].u64[0] = s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[1];
            return 1;
        case ZYDIS_MNEMONIC_MOVLHPS:
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].u64[1] = s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u64[0];
            return 1;
        case ZYDIS_MNEMONIC_MOVDDUP: {
            xmm_read_op(s, &ops[1], &b);
            int d = reg_to_xmm(ops[0].reg.value);
            s->ctx->xmm[d].u64[0] = b.u64[0];
            s->ctx->xmm[d].u64[1] = b.u64[0];
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVSLDUP: {
            xmm_read_op(s, &ops[1], &b);
            int d = reg_to_xmm(ops[0].reg.value);
            s->ctx->xmm[d].u32[0] = b.u32[0]; s->ctx->xmm[d].u32[1] = b.u32[0];
            s->ctx->xmm[d].u32[2] = b.u32[2]; s->ctx->xmm[d].u32[3] = b.u32[2];
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVSHDUP: {
            xmm_read_op(s, &ops[1], &b);
            int d = reg_to_xmm(ops[0].reg.value);
            s->ctx->xmm[d].u32[0] = b.u32[1]; s->ctx->xmm[d].u32[1] = b.u32[1];
            s->ctx->xmm[d].u32[2] = b.u32[3]; s->ctx->xmm[d].u32[3] = b.u32[3];
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVMSKPS: {
            const SKYRECOM_XMM_REG* x = &s->ctx->xmm[reg_to_xmm(ops[1].reg.value)];
            uint32_t mask = ((x->u32[0] >> 31) & 1u) | (((x->u32[1] >> 31) & 1u) << 1) |
                            (((x->u32[2] >> 31) & 1u) << 2) | (((x->u32[3] >> 31) & 1u) << 3);
            vm_write_reg(s, ops[0].reg.value, mask);
            return 1;
        }
        case ZYDIS_MNEMONIC_MOVMSKPD: {
            const SKYRECOM_XMM_REG* x = &s->ctx->xmm[reg_to_xmm(ops[1].reg.value)];
            uint32_t mask = (uint32_t)(((x->u64[0] >> 63) & 1u) | (((x->u64[1] >> 63) & 1u) << 1));
            vm_write_reg(s, ops[0].reg.value, mask);
            return 1;
        }
        case ZYDIS_MNEMONIC_PMOVMSKB: {
            uint32_t mask = 0u;
            if (is_mm_reg(ops[1].reg.value)) {
                xmm_read_op(s, &ops[1], &b);
                for (int i = 0; i < 8; ++i) if (b.u8[i] & 0x80u) mask |= (1u << i);
            } else {
                const SKYRECOM_XMM_REG* x = &s->ctx->xmm[reg_to_xmm(ops[1].reg.value)];
                for (int i = 0; i < 16; ++i) if (x->u8[i] & 0x80u) mask |= (1u << i);
            }
            vm_write_reg(s, ops[0].reg.value, mask);
            return 1;
        }

        /* Scalar/Packed Floating-Point Arithmetic */
        case ZYDIS_MNEMONIC_ADDSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] += b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_SUBSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] -= b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_MULSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] *= b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_DIVSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] /= b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_SQRTSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] = sqrtf(b.f32[0]); return 1; }
        case ZYDIS_MNEMONIC_RSQRTSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] = 1.0f / sqrtf(b.f32[0]); return 1; }
        case ZYDIS_MNEMONIC_RCPSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f32[0] = 1.0f / b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_MINSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); float x = s->ctx->xmm[d].f32[0]; s->ctx->xmm[d].f32[0] = (x < b.f32[0]) ? x : b.f32[0]; return 1; }
        case ZYDIS_MNEMONIC_MAXSS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); float x = s->ctx->xmm[d].f32[0]; s->ctx->xmm[d].f32[0] = (x > b.f32[0]) ? x : b.f32[0]; return 1; }

        case ZYDIS_MNEMONIC_ADDSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f64[0] += b.f64[0]; return 1; }
        case ZYDIS_MNEMONIC_SUBSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f64[0] -= b.f64[0]; return 1; }
        case ZYDIS_MNEMONIC_MULSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f64[0] *= b.f64[0]; return 1; }
        case ZYDIS_MNEMONIC_DIVSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f64[0] /= b.f64[0]; return 1; }
        case ZYDIS_MNEMONIC_SQRTSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); s->ctx->xmm[d].f64[0] = sqrt(b.f64[0]); return 1; }
        case ZYDIS_MNEMONIC_MINSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); double x = s->ctx->xmm[d].f64[0]; s->ctx->xmm[d].f64[0] = (x < b.f64[0]) ? x : b.f64[0]; return 1; }
        case ZYDIS_MNEMONIC_MAXSD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); double x = s->ctx->xmm[d].f64[0]; s->ctx->xmm[d].f64[0] = (x > b.f64[0]) ? x : b.f64[0]; return 1; }

        case ZYDIS_MNEMONIC_ADDPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] += b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_SUBPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] -= b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_MULPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] *= b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_DIVPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] /= b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_SQRTPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = sqrtf(b.f32[i]); return 1; }
        case ZYDIS_MNEMONIC_RSQRTPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = 1.0f / sqrtf(b.f32[i]); return 1; }
        case ZYDIS_MNEMONIC_RCPPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = 1.0f / b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_MINPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = (s->ctx->xmm[d].f32[i] < b.f32[i]) ? s->ctx->xmm[d].f32[i] : b.f32[i]; return 1; }
        case ZYDIS_MNEMONIC_MAXPS: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = (s->ctx->xmm[d].f32[i] > b.f32[i]) ? s->ctx->xmm[d].f32[i] : b.f32[i]; return 1; }

        case ZYDIS_MNEMONIC_ADDPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] += b.f64[i]; return 1; }
        case ZYDIS_MNEMONIC_SUBPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] -= b.f64[i]; return 1; }
        case ZYDIS_MNEMONIC_MULPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] *= b.f64[i]; return 1; }
        case ZYDIS_MNEMONIC_DIVPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] /= b.f64[i]; return 1; }
        case ZYDIS_MNEMONIC_SQRTPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] = sqrt(b.f64[i]); return 1; }
        case ZYDIS_MNEMONIC_MINPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] = (s->ctx->xmm[d].f64[i] < b.f64[i]) ? s->ctx->xmm[d].f64[i] : b.f64[i]; return 1; }
        case ZYDIS_MNEMONIC_MAXPD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] = (s->ctx->xmm[d].f64[i] > b.f64[i]) ? s->ctx->xmm[d].f64[i] : b.f64[i]; return 1; }

        case ZYDIS_MNEMONIC_HADDPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.f32[0] = a.f32[0] + a.f32[1]; r.f32[1] = a.f32[2] + a.f32[3];
            r.f32[2] = b.f32[0] + b.f32[1]; r.f32[3] = b.f32[2] + b.f32[3];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_HSUBPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.f32[0] = a.f32[0] - a.f32[1]; r.f32[1] = a.f32[2] - a.f32[3];
            r.f32[2] = b.f32[0] - b.f32[1]; r.f32[3] = b.f32[2] - b.f32[3];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_HADDPD: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.f64[0] = a.f64[0] + a.f64[1]; r.f64[1] = b.f64[0] + b.f64[1];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_DPPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            float sum = 0.0f;
            for (int i = 0; i < 4; ++i) if (imm & (1u << (4 + i))) sum += a.f32[i] * b.f32[i];
            for (int i = 0; i < 4; ++i) r.f32[i] = (imm & (1u << i)) ? sum : 0.0f;
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_ROUNDSS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].f32[0] = (float)sse_round_f64((double)b.f32[0], (uint8_t)ops[2].imm.value.u, s->ctx->mxcsr);
            return 1;
        }
        case ZYDIS_MNEMONIC_ROUNDSD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].f64[0] = sse_round_f64(b.f64[0], (uint8_t)ops[2].imm.value.u, s->ctx->mxcsr);
            return 1;
        }
        case ZYDIS_MNEMONIC_ROUNDPS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = (float)sse_round_f64((double)b.f32[i], (uint8_t)ops[2].imm.value.u, s->ctx->mxcsr);
            return 1;
        }
        case ZYDIS_MNEMONIC_ROUNDPD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 2; ++i) s->ctx->xmm[d].f64[i] = sse_round_f64(b.f64[i], (uint8_t)ops[2].imm.value.u, s->ctx->mxcsr);
            return 1;
        }

        /* Bitwise & Comparisons */
        case ZYDIS_MNEMONIC_ANDPS:
        case ZYDIS_MNEMONIC_ANDPD:
        case ZYDIS_MNEMONIC_PAND: {
            if (ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                uint64_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? vm_rd64(s, vm_calc_ea(s, &ops[1], 1)) : s->ctx->mm[reg_to_mm(ops[1].reg.value)];
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] &= rhs; return 1;
            }
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u64[0] &= b.u64[0]; s->ctx->xmm[d].u64[1] &= b.u64[1]; return 1;
        }
        case ZYDIS_MNEMONIC_ANDNPS:
        case ZYDIS_MNEMONIC_ANDNPD:
        case ZYDIS_MNEMONIC_PANDN: {
            if (is_mm_reg(ops[0].reg.value)) {
                xmm_read_op(s, &ops[1], &b);
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] = (~s->ctx->mm[reg_to_mm(ops[0].reg.value)]) & b.u64[0];
                return 1;
            }
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u64[0] = (~s->ctx->xmm[d].u64[0]) & b.u64[0];
            s->ctx->xmm[d].u64[1] = (~s->ctx->xmm[d].u64[1]) & b.u64[1]; return 1;
        }
        case ZYDIS_MNEMONIC_ORPS:
        case ZYDIS_MNEMONIC_ORPD:
        case ZYDIS_MNEMONIC_POR: {
            if (ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                uint64_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? vm_rd64(s, vm_calc_ea(s, &ops[1], 1)) : s->ctx->mm[reg_to_mm(ops[1].reg.value)];
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] |= rhs; return 1;
            }
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u64[0] |= b.u64[0]; s->ctx->xmm[d].u64[1] |= b.u64[1]; return 1;
        }
        case ZYDIS_MNEMONIC_XORPS:
        case ZYDIS_MNEMONIC_XORPD:
        case ZYDIS_MNEMONIC_PXOR: {
            if (ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                uint64_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? vm_rd64(s, vm_calc_ea(s, &ops[1], 1)) : s->ctx->mm[reg_to_mm(ops[1].reg.value)];
                s->ctx->mm[reg_to_mm(ops[0].reg.value)] ^= rhs; return 1;
            }
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u64[0] ^= b.u64[0]; s->ctx->xmm[d].u64[1] ^= b.u64[1]; return 1;
        }
        case ZYDIS_MNEMONIC_COMISS:
        case ZYDIS_MNEMONIC_UCOMISS: {
            float x = s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f32[0];
            xmm_read_op(s, &ops[1], &b);
            fpu_set_cmp_eflags(s, (double)x, (double)b.f32[0]);
            return 1;
        }
        case ZYDIS_MNEMONIC_COMISD:
        case ZYDIS_MNEMONIC_UCOMISD: {
            double x = s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f64[0];
            xmm_read_op(s, &ops[1], &b);
            fpu_set_cmp_eflags(s, x, b.f64[0]);
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPSS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u32[0] = sse_cmp_f32(s->ctx->xmm[d].f32[0], b.f32[0], (uint8_t)ops[2].imm.value.u) ? 0xFFFFFFFFu : 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPSD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].u64[0] = sse_cmp_f64(s->ctx->xmm[d].f64[0], b.f64[0], (uint8_t)ops[2].imm.value.u) ? 0xFFFFFFFFFFFFFFFFull : 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPPS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 4; ++i)
                s->ctx->xmm[d].u32[i] = sse_cmp_f32(s->ctx->xmm[d].f32[i], b.f32[i], (uint8_t)ops[2].imm.value.u) ? 0xFFFFFFFFu : 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_CMPPD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 2; ++i)
                s->ctx->xmm[d].u64[i] = sse_cmp_f64(s->ctx->xmm[d].f64[i], b.f64[i], (uint8_t)ops[2].imm.value.u) ? 0xFFFFFFFFFFFFFFFFull : 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_PTEST: {
            a = s->ctx->xmm[reg_to_xmm(ops[0].reg.value)]; xmm_read_op(s, &ops[1], &b);
            s->eflags &= ~(X86_ZF | X86_CF | X86_OF | X86_SF | X86_AF | X86_PF);
            if (((a.u64[0] & b.u64[0]) | (a.u64[1] & b.u64[1])) == 0u) s->eflags |= X86_ZF;
            if (((~a.u64[0] & b.u64[0]) | (~a.u64[1] & b.u64[1])) == 0u) s->eflags |= X86_CF;
            return 1;
        }

        /* Conversions */
        case ZYDIS_MNEMONIC_CVTSI2SS:
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f32[0] = (float)(int32_t)vm_read_op(s, &ops[1], 32u); return 1;
        case ZYDIS_MNEMONIC_CVTSI2SD:
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f64[0] = (double)(int32_t)vm_read_op(s, &ops[1], 32u); return 1;
        case ZYDIS_MNEMONIC_CVTSS2SI:
        case ZYDIS_MNEMONIC_CVTTSS2SI: {
            xmm_read_op(s, &ops[1], &b);
            int32_t iv = x86_cvt_f32_to_i32(b.f32[0], m == ZYDIS_MNEMONIC_CVTTSS2SI);
            vm_write_reg(s, ops[0].reg.value, (uint32_t)iv); return 1;
        }
        case ZYDIS_MNEMONIC_CVTSD2SI:
        case ZYDIS_MNEMONIC_CVTTSD2SI: {
            xmm_read_op(s, &ops[1], &b);
            int32_t iv = x86_cvt_f64_to_i32(b.f64[0], m == ZYDIS_MNEMONIC_CVTTSD2SI);
            vm_write_reg(s, ops[0].reg.value, (uint32_t)iv); return 1;
        }
        case ZYDIS_MNEMONIC_CVTSS2SD: {
            xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f64[0] = (double)b.f32[0]; return 1;
        }
        case ZYDIS_MNEMONIC_CVTSD2SS: {
            xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].f32[0] = (float)b.f64[0]; return 1;
        }
        case ZYDIS_MNEMONIC_CVTDQ2PS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 4; ++i) s->ctx->xmm[d].f32[i] = (float)b.i32[i]; return 1;
        }
        case ZYDIS_MNEMONIC_CVTPS2DQ:
        case ZYDIS_MNEMONIC_CVTTPS2DQ: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            int tr = (m == ZYDIS_MNEMONIC_CVTTPS2DQ);
            for (int i = 0; i < 4; ++i)
                s->ctx->xmm[d].i32[i] = x86_cvt_f32_to_i32(b.f32[i], tr);
            return 1;
        }
        case ZYDIS_MNEMONIC_CVTDQ2PD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].f64[0] = (double)b.i32[0]; s->ctx->xmm[d].f64[1] = (double)b.i32[1]; return 1;
        }
        case ZYDIS_MNEMONIC_CVTPD2DQ:
        case ZYDIS_MNEMONIC_CVTTPD2DQ: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            int tr = (m == ZYDIS_MNEMONIC_CVTTPD2DQ);
            s->ctx->xmm[d].i32[0] = x86_cvt_f64_to_i32(b.f64[0], tr);
            s->ctx->xmm[d].i32[1] = x86_cvt_f64_to_i32(b.f64[1], tr);
            s->ctx->xmm[d].u64[1] = 0u; return 1;
        }
        case ZYDIS_MNEMONIC_CVTPS2PD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].f64[0] = (double)b.f32[0]; s->ctx->xmm[d].f64[1] = (double)b.f32[1]; return 1;
        }
        case ZYDIS_MNEMONIC_CVTPD2PS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            s->ctx->xmm[d].f32[0] = (float)b.f64[0]; s->ctx->xmm[d].f32[1] = (float)b.f64[1];
            s->ctx->xmm[d].u64[1] = 0u; return 1;
        }

        /* Shuffles, Unpacks & Blends */
        case ZYDIS_MNEMONIC_SHUFPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            r.u32[0] = a.u32[(imm >> 0) & 3u]; r.u32[1] = a.u32[(imm >> 2) & 3u];
            r.u32[2] = b.u32[(imm >> 4) & 3u]; r.u32[3] = b.u32[(imm >> 6) & 3u];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_SHUFPD: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            r.u64[0] = a.u64[(imm >> 0) & 1u]; r.u64[1] = b.u64[(imm >> 1) & 1u];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKLPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.u32[0] = a.u32[0]; r.u32[1] = b.u32[0]; r.u32[2] = a.u32[1]; r.u32[3] = b.u32[1];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKHPS: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.u32[0] = a.u32[2]; r.u32[1] = b.u32[2]; r.u32[2] = a.u32[3]; r.u32[3] = b.u32[3];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKLPD:
        case ZYDIS_MNEMONIC_PUNPCKLQDQ: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.u64[0] = a.u64[0]; r.u64[1] = b.u64[0];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_UNPCKHPD:
        case ZYDIS_MNEMONIC_PUNPCKHQDQ: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            r.u64[0] = a.u64[1]; r.u64[1] = b.u64[1];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKLBW: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 8; ++i) { r.u8[2*i] = a.u8[i]; r.u8[2*i+1] = b.u8[i]; }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKHBW: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 4; ++i) { r.u8[2*i] = a.u8[4+i]; r.u8[2*i+1] = b.u8[4+i]; }
            } else {
                for (int i = 0; i < 8; ++i) { r.u8[2*i] = a.u8[8+i]; r.u8[2*i+1] = b.u8[8+i]; }
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKLWD: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 4; ++i) { r.u16[2*i] = a.u16[i]; r.u16[2*i+1] = b.u16[i]; }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKHWD: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 2; ++i) { r.u16[2*i] = a.u16[2+i]; r.u16[2*i+1] = b.u16[2+i]; }
            } else {
                for (int i = 0; i < 4; ++i) { r.u16[2*i] = a.u16[4+i]; r.u16[2*i+1] = b.u16[4+i]; }
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKLDQ: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            r.u32[0] = a.u32[0]; r.u32[1] = b.u32[0]; r.u32[2] = a.u32[1]; r.u32[3] = b.u32[1];
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PUNPCKHDQ: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                r.u32[0] = a.u32[1]; r.u32[1] = b.u32[1];
            } else {
                r.u32[0] = a.u32[2]; r.u32[1] = b.u32[2]; r.u32[2] = a.u32[3]; r.u32[3] = b.u32[3];
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFW: {
            xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            memset(&r, 0, sizeof(r));
            for (int i = 0; i < 4; ++i) r.u16[i] = b.u16[(imm >> (2*i)) & 3u];
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFD: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            for (int i = 0; i < 4; ++i) r.u32[i] = b.u32[(imm >> (2*i)) & 3u];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFLW: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            r = b;
            for (int i = 0; i < 4; ++i) r.u16[i] = b.u16[(imm >> (2*i)) & 3u];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFHW: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            r = b;
            for (int i = 0; i < 4; ++i) r.u16[4+i] = b.u16[4 + ((imm >> (2*i)) & 3u)];
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PSHUFB: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 8; ++i) r.u8[i] = (b.u8[i] & 0x80u) ? 0u : a.u8[b.u8[i] & 0x07u];
            } else {
                for (int i = 0; i < 16; ++i) r.u8[i] = (b.u8[i] & 0x80u) ? 0u : a.u8[b.u8[i] & 0x0Fu];
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PALIGNR: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            uint8_t sh = (uint8_t)ops[2].imm.value.u;
            memset(&r, 0, 16);
            if (is_mm_reg(ops[0].reg.value)) {
                uint8_t tmp[16]; memcpy(tmp, b.u8, 8); memcpy(tmp + 8, a.u8, 8);
                for (int i = 0; i < 8; ++i) if ((int)sh + i < 16) r.u8[i] = tmp[sh + i];
            } else {
                uint8_t tmp[32]; memcpy(tmp, b.u8, 16); memcpy(tmp + 16, a.u8, 16);
                for (int i = 0; i < 16; ++i) if ((int)sh + i < 32) r.u8[i] = tmp[sh + i];
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_BLENDPS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            for (int i = 0; i < 4; ++i) if (imm & (1u << i)) s->ctx->xmm[d].u32[i] = b.u32[i];
            return 1;
        }
        case ZYDIS_MNEMONIC_BLENDVPS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            const SKYRECOM_XMM_REG* msk = &s->ctx->xmm[0];
            for (int i = 0; i < 4; ++i) if (msk->u32[i] & 0x80000000u) s->ctx->xmm[d].u32[i] = b.u32[i];
            return 1;
        }
        case ZYDIS_MNEMONIC_PBLENDVB: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            const SKYRECOM_XMM_REG* msk = &s->ctx->xmm[0];
            for (int i = 0; i < 16; ++i) if (msk->u8[i] & 0x80u) s->ctx->xmm[d].u8[i] = b.u8[i];
            return 1;
        }
        case ZYDIS_MNEMONIC_PBLENDW: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            for (int i = 0; i < 8; ++i) if (imm & (1u << i)) s->ctx->xmm[d].u16[i] = b.u16[i];
            return 1;
        }

        /* Packed Integer Arithmetic / Compare / Shift / Pack / Insert / Extract (MMX 64-bit + SSE2 128-bit) */
        case ZYDIS_MNEMONIC_PADDB:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  += b.u8[i];  vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDW:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] += b.u16[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDD:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) a.u32[i] += b.u32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDQ:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2;  ++i) a.u64[i] += b.u64[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDSB:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = (uint8_t)sat_s8((int8_t)a.u8[i] + (int8_t)b.u8[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDSW:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.i16[i] = sat_s16((int32_t)a.i16[i] + b.i16[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDUSB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = sat_u8((int32_t)a.u8[i] + b.u8[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PADDUSW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] = sat_u16((int32_t)a.u16[i] + b.u16[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }

        case ZYDIS_MNEMONIC_PSUBB:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  -= b.u8[i];  vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBW:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] -= b.u16[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBD:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) a.u32[i] -= b.u32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBQ:   { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2;  ++i) a.u64[i] -= b.u64[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBSB:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = (uint8_t)sat_s8((int8_t)a.u8[i] - (int8_t)b.u8[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBSW:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.i16[i] = sat_s16((int32_t)a.i16[i] - b.i16[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBUSB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = sat_u8((int32_t)a.u8[i] - b.u8[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PSUBUSW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] = sat_u16((int32_t)a.u16[i] - b.u16[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }

        case ZYDIS_MNEMONIC_PMULLW:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8; ++i) a.i16[i] = (int16_t)(a.i16[i] * b.i16[i]); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMULHW:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8; ++i) a.i16[i] = (int16_t)(((int32_t)a.i16[i] * b.i16[i]) >> 16); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMULHUW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8; ++i) a.u16[i] = (uint16_t)(((uint32_t)a.u16[i] * b.u16[i]) >> 16); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMULLD:  { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) a.u32[i] *= b.u32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMULUDQ: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); r.u64[0] = (uint64_t)a.u32[0] * b.u32[0]; r.u64[1] = (uint64_t)a.u32[2] * b.u32[2]; vec_write_reg(s, ops[0].reg.value, &r); return 1; }
        case ZYDIS_MNEMONIC_PMADDWD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) r.i32[i] = (int32_t)a.i16[2*i]*b.i16[2*i] + (int32_t)a.i16[2*i+1]*b.i16[2*i+1]; vec_write_reg(s, ops[0].reg.value, &r); return 1; }
        case ZYDIS_MNEMONIC_PSADBW: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            uint32_t s0 = 0u, s1 = 0u;
            for (int i = 0; i < 8; ++i) {
                int df0 = (int)a.u8[i]     - (int)b.u8[i];
                int df1 = (int)a.u8[i + 8] - (int)b.u8[i + 8];
                s0 += (uint32_t)(df0 < 0 ? -df0 : df0);
                s1 += (uint32_t)(df1 < 0 ? -df1 : df1);
            }
            memset(&r, 0, sizeof(r));
            r.u16[0] = (uint16_t)s0;
            r.u16[4] = (uint16_t)s1;
            vec_write_reg(s, ops[0].reg.value, &r);
            return 1;
        }

        case ZYDIS_MNEMONIC_PCMPEQB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = (a.u8[i]  == b.u8[i])  ? 0xFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPEQW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] = (a.u16[i] == b.u16[i]) ? 0xFFFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPEQD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) a.u32[i] = (a.u32[i] == b.u32[i]) ? 0xFFFFFFFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPEQQ: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2;  ++i) a.u64[i] = (a.u64[i] == b.u64[i]) ? 0xFFFFFFFFFFFFFFFFull : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPGTB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = ((int8_t)a.u8[i]  > (int8_t)b.u8[i])  ? 0xFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPGTW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] = (a.i16[i] > b.i16[i]) ? 0xFFFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PCMPGTD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) a.u32[i] = (a.i32[i] > b.i32[i]) ? 0xFFFFFFFFu : 0u; vec_write_reg(s, ops[0].reg.value, &a); return 1; }

        case ZYDIS_MNEMONIC_PMINUB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) if (b.u8[i]  < a.u8[i])  a.u8[i]  = b.u8[i];  vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMAXUB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) if (b.u8[i]  > a.u8[i])  a.u8[i]  = b.u8[i];  vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMINSW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) if (b.i16[i] < a.i16[i]) a.i16[i] = b.i16[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMAXSW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) if (b.i16[i] > a.i16[i]) a.i16[i] = b.i16[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMINSD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) if (b.i32[i] < a.i32[i]) a.i32[i] = b.i32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMAXSD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) if (b.i32[i] > a.i32[i]) a.i32[i] = b.i32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMINUD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) if (b.u32[i] < a.u32[i]) a.u32[i] = b.u32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PMAXUD: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) if (b.u32[i] > a.u32[i]) a.u32[i] = b.u32[i]; vec_write_reg(s, ops[0].reg.value, &a); return 1; }

        case ZYDIS_MNEMONIC_PSLLW:
        case ZYDIS_MNEMONIC_PSRLW:
        case ZYDIS_MNEMONIC_PSRAW: {
            xmm_read_op(s, &ops[0], &a);
            uint64_t cnt = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) ? ops[1].imm.value.u
                         : (xmm_read_op(s, &ops[1], &b), b.u64[0]);
            for (int i = 0; i < 8; ++i) {
                if (m == ZYDIS_MNEMONIC_PSLLW)      a.u16[i] = (cnt >= 16u) ? 0u : (uint16_t)(a.u16[i] << cnt);
                else if (m == ZYDIS_MNEMONIC_PSRLW) a.u16[i] = (cnt >= 16u) ? 0u : (uint16_t)(a.u16[i] >> cnt);
                else                                a.i16[i] = (cnt >= 16u) ? (a.i16[i] < 0 ? -1 : 0) : (int16_t)(a.i16[i] >> cnt);
            }
            vec_write_reg(s, ops[0].reg.value, &a);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSLLD:
        case ZYDIS_MNEMONIC_PSRLD:
        case ZYDIS_MNEMONIC_PSRAD: {
            xmm_read_op(s, &ops[0], &a);
            uint64_t cnt = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) ? ops[1].imm.value.u
                         : (xmm_read_op(s, &ops[1], &b), b.u64[0]);
            for (int i = 0; i < 4; ++i) {
                if (m == ZYDIS_MNEMONIC_PSLLD)      a.u32[i] = (cnt >= 32u) ? 0u : (a.u32[i] << cnt);
                else if (m == ZYDIS_MNEMONIC_PSRLD) a.u32[i] = (cnt >= 32u) ? 0u : (a.u32[i] >> cnt);
                else                                a.i32[i] = (cnt >= 32u) ? (a.i32[i] < 0 ? -1 : 0) : (a.i32[i] >> cnt);
            }
            vec_write_reg(s, ops[0].reg.value, &a);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSLLQ:
        case ZYDIS_MNEMONIC_PSRLQ: {
            xmm_read_op(s, &ops[0], &a);
            uint64_t cnt = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) ? ops[1].imm.value.u
                         : (xmm_read_op(s, &ops[1], &b), b.u64[0]);
            for (int i = 0; i < 2; ++i) {
                if (m == ZYDIS_MNEMONIC_PSLLQ) a.u64[i] = (cnt >= 64u) ? 0u : (a.u64[i] << cnt);
                else                           a.u64[i] = (cnt >= 64u) ? 0u : (a.u64[i] >> cnt);
            }
            vec_write_reg(s, ops[0].reg.value, &a);
            return 1;
        }
        case ZYDIS_MNEMONIC_PSLLDQ: {
            int d = reg_to_xmm(ops[0].reg.value); uint8_t sh = (uint8_t)ops[1].imm.value.u;
            a = s->ctx->xmm[d]; memset(&r, 0, 16);
            if (sh < 16u) memcpy(r.u8 + sh, a.u8, 16u - sh);
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PSRLDQ: {
            int d = reg_to_xmm(ops[0].reg.value); uint8_t sh = (uint8_t)ops[1].imm.value.u;
            a = s->ctx->xmm[d]; memset(&r, 0, 16);
            if (sh < 16u) memcpy(r.u8, a.u8 + sh, 16u - sh);
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PACKSSWB: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 4; ++i) { r.u8[i] = (uint8_t)sat_s8(a.i16[i]); r.u8[4+i] = (uint8_t)sat_s8(b.i16[i]); }
            } else {
                for (int i = 0; i < 8; ++i) { r.u8[i] = (uint8_t)sat_s8(a.i16[i]); r.u8[8+i] = (uint8_t)sat_s8(b.i16[i]); }
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PACKUSWB: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 4; ++i) { r.u8[i] = sat_u8(a.i16[i]); r.u8[4+i] = sat_u8(b.i16[i]); }
            } else {
                for (int i = 0; i < 8; ++i) { r.u8[i] = sat_u8(a.i16[i]); r.u8[8+i] = sat_u8(b.i16[i]); }
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PACKSSDW: {
            xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b);
            if (is_mm_reg(ops[0].reg.value)) {
                for (int i = 0; i < 2; ++i) { r.i16[i] = sat_s16(a.i32[i]); r.i16[2+i] = sat_s16(b.i32[i]); }
            } else {
                for (int i = 0; i < 4; ++i) { r.i16[i] = sat_s16(a.i32[i]); r.i16[4+i] = sat_s16(b.i32[i]); }
            }
            vec_write_reg(s, ops[0].reg.value, &r); return 1;
        }
        case ZYDIS_MNEMONIC_PACKUSDW: {
            int d = reg_to_xmm(ops[0].reg.value); a = s->ctx->xmm[d]; xmm_read_op(s, &ops[1], &b);
            for (int i = 0; i < 4; ++i) { r.u16[i] = sat_u16(a.i32[i]); r.u16[4+i] = sat_u16(b.i32[i]); }
            s->ctx->xmm[d] = r; return 1;
        }
        case ZYDIS_MNEMONIC_PINSRB: { int d = reg_to_xmm(ops[0].reg.value); s->ctx->xmm[d].u8[ops[2].imm.value.u & 15u] = (uint8_t)vm_read_op(s, &ops[1], 8u); return 1; }
        case ZYDIS_MNEMONIC_PINSRW: {
            uint16_t v = (uint16_t)vm_read_op(s, &ops[1], 16u);
            if (is_mm_reg(ops[0].reg.value)) {
                xmm_read_op(s, &ops[0], &a);
                a.u16[ops[2].imm.value.u & 3u] = v;
                vec_write_reg(s, ops[0].reg.value, &a);
            } else {
                s->ctx->xmm[reg_to_xmm(ops[0].reg.value)].u16[ops[2].imm.value.u & 7u] = v;
            }
            return 1;
        }
        case ZYDIS_MNEMONIC_PINSRD: { int d = reg_to_xmm(ops[0].reg.value); s->ctx->xmm[d].u32[ops[2].imm.value.u & 3u] = vm_read_op(s, &ops[1], 32u); return 1; }
        case ZYDIS_MNEMONIC_PEXTRB: { vm_write_op(s, &ops[0], s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u8[ops[2].imm.value.u & 15u], ops[0].size); return 1; }
        case ZYDIS_MNEMONIC_PEXTRW: {
            uint16_t v = 0u;
            if (is_mm_reg(ops[1].reg.value)) {
                xmm_read_op(s, &ops[1], &b);
                v = b.u16[ops[2].imm.value.u & 3u];
            } else {
                v = s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u16[ops[2].imm.value.u & 7u];
            }
            vm_write_op(s, &ops[0], v, ops[0].size);
            return 1;
        }
        case ZYDIS_MNEMONIC_PEXTRD:
        case ZYDIS_MNEMONIC_EXTRACTPS: { vm_write_op(s, &ops[0], s->ctx->xmm[reg_to_xmm(ops[1].reg.value)].u32[ops[2].imm.value.u & 3u], 32u); return 1; }
        case ZYDIS_MNEMONIC_INSERTPS: {
            int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b);
            uint8_t imm = (uint8_t)ops[2].imm.value.u;
            uint32_t tmp = (ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) ? b.u32[0] : b.u32[(imm >> 6) & 3u];
            s->ctx->xmm[d].u32[(imm >> 4) & 3u] = tmp;
            for (int i = 0; i < 4; ++i) if (imm & (1u << i)) s->ctx->xmm[d].u32[i] = 0u;
            return 1;
        }
        case ZYDIS_MNEMONIC_PMOVSXBW: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8; ++i) r.i16[i] = (int16_t)(int8_t)b.u8[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVZXBW: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8; ++i) r.u16[i] = b.u8[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVSXBD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) r.i32[i] = (int32_t)(int8_t)b.u8[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVZXBD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) r.u32[i] = b.u8[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVSXWD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) r.i32[i] = (int32_t)b.i16[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVZXWD: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4; ++i) r.u32[i] = b.u16[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVSXDQ: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) r.u64[i] = (uint64_t)(int64_t)b.i32[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PMOVZXDQ: { int d = reg_to_xmm(ops[0].reg.value); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 2; ++i) r.u64[i] = (uint64_t)b.u32[i]; s->ctx->xmm[d] = r; return 1; }
        case ZYDIS_MNEMONIC_PABSB: { xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) { int8_t v = (int8_t)b.u8[i]; r.u8[i] = (uint8_t)(v < 0 ? -v : v); } vec_write_reg(s, ops[0].reg.value, &r); return 1; }
        case ZYDIS_MNEMONIC_PABSW: { xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) { int16_t v = b.i16[i]; r.u16[i] = (uint16_t)(v < 0 ? -v : v); } vec_write_reg(s, ops[0].reg.value, &r); return 1; }
        case ZYDIS_MNEMONIC_PABSD: { xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 4;  ++i) { int32_t v = b.i32[i]; r.u32[i] = (uint32_t)(v < 0 ? -v : v); } vec_write_reg(s, ops[0].reg.value, &r); return 1; }
        case ZYDIS_MNEMONIC_PAVGB: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 16; ++i) a.u8[i]  = (uint8_t)((a.u8[i]  + b.u8[i]  + 1u) >> 1); vec_write_reg(s, ops[0].reg.value, &a); return 1; }
        case ZYDIS_MNEMONIC_PAVGW: { xmm_read_op(s, &ops[0], &a); xmm_read_op(s, &ops[1], &b); for (int i = 0; i < 8;  ++i) a.u16[i] = (uint16_t)((a.u16[i] + b.u16[i] + 1u) >> 1); vec_write_reg(s, ops[0].reg.value, &a); return 1; }

        default:
            return 0; /* Not handled here */
    }
}
