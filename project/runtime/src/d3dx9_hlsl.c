#include "skyrecom/d3dx9_hlsl.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Direct3D 9 Shader Bytecode Encoding Constants (Public D3D9 Specification)
 * ============================================================================ */

#define D3DSIO_MOV    1u
#define D3DSIO_ADD    2u
#define D3DSIO_MAD    4u
#define D3DSIO_MUL    5u
#define D3DSIO_RCP    6u
#define D3DSIO_DP3    8u
#define D3DSIO_DP4    9u
#define D3DSIO_LRP   18u
#define D3DSIO_DCL   31u
#define D3DSIO_TEXLD 66u
#define D3DSIO_DEF   81u
#define D3DSIO_END   0x0000FFFFu

#define D3DSPR_TEMP      0u
#define D3DSPR_INPUT     1u
#define D3DSPR_CONST     2u
#define D3DSPR_TEXTURE   3u
#define D3DSPR_RASTOUT   4u
#define D3DSPR_ATTROUT   5u
#define D3DSPR_TEXCRDOUT 6u
#define D3DSPR_OUTPUT    6u
#define D3DSPR_COLOROUT  8u
#define D3DSPR_SAMPLER  10u

#define D3DSPDM_SATURATE 0x00100000u
#define D3DSPSM_NEG      0x01000000u

#define D3DDECLUSAGE_POSITION 0u
#define D3DDECLUSAGE_TEXCOORD 5u
#define D3DDECLUSAGE_COLOR    10u

#define SWIZ_XYZW 0xE4u
#define SWIZ_XXXX 0x00u

static uint32_t reg_type_bits(uint32_t t) {
    return ((t & 7u) << 28) | (((t >> 3) & 3u) << 11);
}

static uint32_t enc_dst(uint32_t type, uint32_t num, uint32_t wmask, int sat) {
    return 0x80000000u | reg_type_bits(type) | (num & 0x7FFu) |
           ((wmask & 0xFu) << 16) | (sat ? D3DSPDM_SATURATE : 0u);
}

static uint32_t enc_src(uint32_t type, uint32_t num, uint32_t swiz, int neg) {
    return 0x80000000u | reg_type_bits(type) | (num & 0x7FFu) |
           ((swiz & 0xFFu) << 16) | (neg ? D3DSPSM_NEG : 0u);
}

static uint32_t f32_bits(float f) {
    uint32_t u = 0u;
    memcpy(&u, &f, 4u);
    return u;
}

/* ============================================================================
 * Lexer
 * ============================================================================ */

typedef enum {
    TK_EOF = 0,
    TK_IDENT,
    TK_NUMBER,
    TK_LPAREN, TK_RPAREN,
    TK_LBRACE, TK_RBRACE,
    TK_LBRACK, TK_RBRACK,
    TK_SEMI, TK_COMMA, TK_COLON, TK_DOT,
    TK_EQ, TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH,
    TK_PLUSEQ, TK_MINUSEQ, TK_STAREQ, TK_SLASHEQ,
    TK_PLUSPLUS, TK_MINUSMINUS,
    TK_LE, TK_LT, TK_GE, TK_GT
} tok_kind_t;

typedef struct {
    tok_kind_t kind;
    char       text[64];
    float      num;
} token_t;

#define MAX_TOKENS 4096

typedef struct {
    token_t toks[MAX_TOKENS];
    int     count;
    int     pos;
} lexer_t;

static int lex_source(const char* src, size_t len, lexer_t* lx, char* err, size_t err_cap) {
    lx->count = 0;
    lx->pos = 0;
    size_t i = 0;
    while (i < len) {
        char c = src[i];
        if (isspace((unsigned char)c)) { i++; continue; }
        /* Line comment // */
        if (c == '/' && i + 1 < len && src[i + 1] == '/') {
            i += 2;
            while (i < len && src[i] != '\n') i++;
            continue;
        }
        /* Block comment */
        if (c == '/' && i + 1 < len && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(src[i] == '*' && src[i + 1] == '/')) i++;
            i += 2;
            continue;
        }
        /* Preprocessor line #... (skip cleanly) */
        if (c == '#') {
            while (i < len && src[i] != '\n') i++;
            continue;
        }
        if (lx->count >= MAX_TOKENS - 1) {
            snprintf(err, err_cap, "HLSL shader exceeds max token budget (%d)", MAX_TOKENS);
            return -1;
        }
        token_t* tk = &lx->toks[lx->count++];
        memset(tk, 0, sizeof(*tk));

        if (isalpha((unsigned char)c) || c == '_') {
            size_t start = i;
            while (i < len && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
            size_t n = i - start;
            if (n >= sizeof(tk->text)) n = sizeof(tk->text) - 1;
            memcpy(tk->text, src + start, n);
            tk->text[n] = '\0';
            tk->kind = TK_IDENT;
            continue;
        }
        if (isdigit((unsigned char)c) || (c == '.' && i + 1 < len && isdigit((unsigned char)src[i + 1]))) {
            size_t start = i;
            while (i < len && (isdigit((unsigned char)src[i]) || src[i] == '.')) i++;
            if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                i++;
                if (i < len && (src[i] == '+' || src[i] == '-')) i++;
                while (i < len && isdigit((unsigned char)src[i])) i++;
            }
            if (i < len && (src[i] == 'f' || src[i] == 'F' || src[i] == 'h' || src[i] == 'H')) i++;
            size_t n = i - start;
            if (n >= sizeof(tk->text)) n = sizeof(tk->text) - 1;
            memcpy(tk->text, src + start, n);
            tk->text[n] = '\0';
            tk->num = strtof(tk->text, NULL);
            tk->kind = TK_NUMBER;
            continue;
        }
        if (i + 1 < len) {
            char n2 = src[i + 1];
            if (c == '+' && n2 == '=') { tk->kind = TK_PLUSEQ; i += 2; continue; }
            if (c == '-' && n2 == '=') { tk->kind = TK_MINUSEQ; i += 2; continue; }
            if (c == '*' && n2 == '=') { tk->kind = TK_STAREQ; i += 2; continue; }
            if (c == '/' && n2 == '=') { tk->kind = TK_SLASHEQ; i += 2; continue; }
            if (c == '+' && n2 == '+') { tk->kind = TK_PLUSPLUS; i += 2; continue; }
            if (c == '-' && n2 == '-') { tk->kind = TK_MINUSMINUS; i += 2; continue; }
            if (c == '<' && n2 == '=') { tk->kind = TK_LE; i += 2; continue; }
            if (c == '>' && n2 == '=') { tk->kind = TK_GE; i += 2; continue; }
        }
        i++;
        switch (c) {
            case '(': tk->kind = TK_LPAREN; break;
            case ')': tk->kind = TK_RPAREN; break;
            case '{': tk->kind = TK_LBRACE; break;
            case '}': tk->kind = TK_RBRACE; break;
            case '[': tk->kind = TK_LBRACK; break;
            case ']': tk->kind = TK_RBRACK; break;
            case ';': tk->kind = TK_SEMI; break;
            case ',': tk->kind = TK_COMMA; break;
            case ':': tk->kind = TK_COLON; break;
            case '.': tk->kind = TK_DOT; break;
            case '=': tk->kind = TK_EQ; break;
            case '+': tk->kind = TK_PLUS; break;
            case '-': tk->kind = TK_MINUS; break;
            case '*': tk->kind = TK_STAR; break;
            case '/': tk->kind = TK_SLASH; break;
            case '<': tk->kind = TK_LT; break;
            case '>': tk->kind = TK_GT; break;
            default:
                snprintf(err, err_cap, "Unexpected character '%c' in HLSL", c);
                return -1;
        }
    }
    lx->toks[lx->count].kind = TK_EOF;
    return 0;
}

/* ============================================================================
 * Compiler State, Symbol Table & Bytecode Emitter
 * ============================================================================ */

typedef enum {
    VT_FLOAT = 1,
    VT_FLOAT2 = 2,
    VT_FLOAT3 = 3,
    VT_FLOAT4 = 4,
    VT_FLOAT4X4 = 16,
    VT_SAMPLER = 32
} var_type_t;

typedef struct {
    char       name[64];
    var_type_t type;
    uint32_t   reg_type;
    uint32_t   reg_num;
    int        array_len;
    int        is_output;
    int        is_const_val;
    float      const_val[4];
} sym_t;

typedef struct {
    uint32_t reg_type;
    uint32_t reg_num;
    uint32_t swiz;
    int      neg;
    int      comps; /* 1..4 */
    int      is_mat4;
    int      is_sampler;
    int      is_const;
    float    cval[4];
} val_t;

#define MAX_SYMS     64
#define MAX_DEFS     64
#define MAX_CODE_DW  2048
#define MAX_DCL_DW   128

typedef struct {
    lexer_t  lx;
    int      is_vs;
    int      major_ver;
    int      minor_ver;

    sym_t    syms[MAX_SYMS];
    int      sym_count;

    uint32_t next_temp;
    uint32_t next_vs_in;
    uint32_t next_vs_out;
    uint32_t next_ps_in;

    /* Deferred literal constant definitions emitted right after DCLs */
    uint32_t def_base;
    float    defs[MAX_DEFS][4];
    int      def_count;

    uint32_t dcls[MAX_DCL_DW];
    int      dcl_len;

    uint32_t code[MAX_CODE_DW];
    int      code_len;

    char     err[256];
    int      failed;
} compiler_t;

static void set_err(compiler_t* c, const char* msg) {
    if (!c->failed) {
        c->failed = 1;
        snprintf(c->err, sizeof(c->err), "%s", msg);
    }
}

static token_t* peek(compiler_t* c, int off) {
    int idx = c->lx.pos + off;
    if (idx < 0 || idx >= c->lx.count) return &c->lx.toks[c->lx.count];
    return &c->lx.toks[idx];
}

static token_t* advance(compiler_t* c) {
    token_t* t = peek(c, 0);
    if (c->lx.pos < c->lx.count) c->lx.pos++;
    return t;
}

static int accept(compiler_t* c, tok_kind_t k) {
    if (peek(c, 0)->kind == k) { advance(c); return 1; }
    return 0;
}

static int expect(compiler_t* c, tok_kind_t k, const char* what) {
    if (accept(c, k)) return 1;
    char msg[160];
    snprintf(msg, sizeof(msg), "Expected %s near '%s'", what, peek(c, 0)->text);
    set_err(c, msg);
    return 0;
}

static int is_ident(const token_t* t, const char* s) {
    return t->kind == TK_IDENT && strcmp(t->text, s) == 0;
}

static int parse_type_keyword(const token_t* t, var_type_t* out) {
    if (t->kind != TK_IDENT) return 0;
    if (strcmp(t->text, "float") == 0 || strcmp(t->text, "half") == 0) { *out = VT_FLOAT; return 1; }
    if (strcmp(t->text, "float2") == 0 || strcmp(t->text, "half2") == 0) { *out = VT_FLOAT2; return 1; }
    if (strcmp(t->text, "float3") == 0 || strcmp(t->text, "half3") == 0) { *out = VT_FLOAT3; return 1; }
    if (strcmp(t->text, "float4") == 0 || strcmp(t->text, "half4") == 0) { *out = VT_FLOAT4; return 1; }
    if (strcmp(t->text, "float4x4") == 0) { *out = VT_FLOAT4X4; return 1; }
    if (strcmp(t->text, "sampler") == 0 || strcmp(t->text, "sampler2D") == 0) { *out = VT_SAMPLER; return 1; }
    return 0;
}

static sym_t* find_sym(compiler_t* c, const char* name) {
    for (int i = c->sym_count - 1; i >= 0; --i) {
        if (strcmp(c->syms[i].name, name) == 0) return &c->syms[i];
    }
    return NULL;
}

static sym_t* add_sym(compiler_t* c, const char* name, var_type_t type, uint32_t rtype, uint32_t rnum) {
    if (c->sym_count >= MAX_SYMS) { set_err(c, "Symbol table overflow"); return NULL; }
    sym_t* s = &c->syms[c->sym_count++];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    s->type = type;
    s->reg_type = rtype;
    s->reg_num = rnum;
    s->array_len = 1;
    return s;
}

static void emit_dcl_dw(compiler_t* c, uint32_t dw) {
    if (c->dcl_len < MAX_DCL_DW) c->dcls[c->dcl_len++] = dw;
}

static void emit_dw(compiler_t* c, uint32_t dw) {
    if (c->code_len < MAX_CODE_DW) c->code[c->code_len++] = dw;
    else set_err(c, "Shader instruction buffer overflow");
}

static void emit_op1(compiler_t* c, uint32_t op, uint32_t dst, uint32_t s0) {
    uint32_t len_bits = (c->major_ver >= 2) ? (2u << 24) : 0u;
    emit_dw(c, op | len_bits);
    emit_dw(c, dst);
    emit_dw(c, s0);
}

static void emit_op2(compiler_t* c, uint32_t op, uint32_t dst, uint32_t s0, uint32_t s1) {
    uint32_t len_bits = (c->major_ver >= 2) ? (3u << 24) : 0u;
    emit_dw(c, op | len_bits);
    emit_dw(c, dst);
    emit_dw(c, s0);
    emit_dw(c, s1);
}

static void emit_op3(compiler_t* c, uint32_t op, uint32_t dst, uint32_t s0, uint32_t s1, uint32_t s2) {
    uint32_t len_bits = (c->major_ver >= 2) ? (4u << 24) : 0u;
    emit_dw(c, op | len_bits);
    emit_dw(c, dst);
    emit_dw(c, s0);
    emit_dw(c, s1);
    emit_dw(c, s2);
}

static uint32_t alloc_const_vec4(compiler_t* c, float x, float y, float z, float w) {
    for (int i = 0; i < c->def_count; ++i) {
        if (c->defs[i][0] == x && c->defs[i][1] == y &&
            c->defs[i][2] == z && c->defs[i][3] == w) {
            return c->def_base + (uint32_t)i;
        }
    }
    if (c->def_count >= MAX_DEFS) {
        set_err(c, "Too many literal constants in HLSL shader");
        return c->def_base;
    }
    int idx = c->def_count++;
    c->defs[idx][0] = x;
    c->defs[idx][1] = y;
    c->defs[idx][2] = z;
    c->defs[idx][3] = w;
    return c->def_base + (uint32_t)idx;
}

static uint32_t alloc_temp(compiler_t* c) {
    if (c->next_temp >= 32u) {
        set_err(c, "Out of D3D9 temporary registers");
        return 31u;
    }
    return c->next_temp++;
}

static val_t materialize_const(compiler_t* c, val_t v) {
    if (!v.is_const) return v;
    uint32_t cn = alloc_const_vec4(c, v.cval[0], v.cval[1], v.cval[2], v.cval[3]);
    val_t r;
    memset(&r, 0, sizeof(r));
    r.reg_type = D3DSPR_CONST;
    r.reg_num = cn;
    r.swiz = (v.comps == 1) ? SWIZ_XXXX : SWIZ_XYZW;
    r.comps = v.comps;
    return r;
}

static int parse_swizzle_str(const char* s, uint32_t* out_swiz, uint32_t* out_wmask, int* out_comps) {
    int n = (int)strlen(s);
    if (n < 1 || n > 4) return 0;
    int ch[4] = {0, 0, 0, 0};
    uint32_t mask = 0u;
    for (int i = 0; i < n; ++i) {
        int idx = -1;
        switch (s[i]) {
            case 'x': case 'r': idx = 0; break;
            case 'y': case 'g': idx = 1; break;
            case 'z': case 'b': idx = 2; break;
            case 'w': case 'a': idx = 3; break;
            default: return 0;
        }
        ch[i] = idx;
        mask |= (1u << idx);
    }
    for (int i = n; i < 4; ++i) ch[i] = ch[n - 1];
    *out_swiz = (uint32_t)(ch[0] | (ch[1] << 2) | (ch[2] << 4) | (ch[3] << 6));
    if (out_wmask) *out_wmask = mask;
    if (out_comps) *out_comps = n;
    return 1;
}

static uint32_t compose_swizzle(uint32_t base_swiz, uint32_t sub_swiz) {
    uint32_t res = 0u;
    for (int i = 0; i < 4; ++i) {
        uint32_t lane = (sub_swiz >> (i * 2)) & 3u;
        uint32_t mapped = (base_swiz >> (lane * 2)) & 3u;
        res |= (mapped << (i * 2));
    }
    return res;
}

/* Re-order source swizzle so its channels align with a non-contiguous destination write mask (e.g. .ar, .rgb, .a) */
static uint32_t align_src_swiz_for_wmask(uint32_t src_swiz, uint32_t dst_wmask, int src_comps) {
    if (dst_wmask == 0xFu) return src_swiz;
    if (src_comps == 1) {
        uint32_t c0 = src_swiz & 3u;
        return c0 | (c0 << 2) | (c0 << 4) | (c0 << 6);
    }
    /* Map sequential source components (0, 1, ...) into each set bit of dst_wmask */
    uint32_t out = 0u;
    int sidx = 0;
    for (int bit = 0; bit < 4; ++bit) {
        uint32_t lane;
        if (dst_wmask & (1u << bit)) {
            int use = (sidx < src_comps) ? sidx : (src_comps - 1);
            lane = (src_swiz >> (use * 2)) & 3u;
            sidx++;
        } else {
            lane = (src_swiz >> (bit * 2)) & 3u;
        }
        out |= (lane << (bit * 2));
    }
    return out;
}

/* Parse semantic string into (usage, index) */
static int parse_semantic(const char* sem, uint32_t* out_usage, uint32_t* out_idx) {
    if (strncmp(sem, "POSITION", 8) == 0) {
        *out_usage = D3DDECLUSAGE_POSITION;
        *out_idx = sem[8] ? (uint32_t)atoi(sem + 8) : 0u;
        return 1;
    }
    if (strncmp(sem, "COLOR", 5) == 0) {
        *out_usage = D3DDECLUSAGE_COLOR;
        *out_idx = sem[5] ? (uint32_t)atoi(sem + 5) : 0u;
        return 1;
    }
    if (strncmp(sem, "TEXCOORD", 8) == 0) {
        *out_usage = D3DDECLUSAGE_TEXCOORD;
        *out_idx = sem[8] ? (uint32_t)atoi(sem + 8) : 0u;
        return 1;
    }
    return 0;
}

static void emit_dcl_usage(compiler_t* c, uint32_t usage, uint32_t idx, uint32_t reg_type, uint32_t reg_num) {
    uint32_t len_bits = (c->major_ver >= 2) ? (2u << 24) : 0u;
    emit_dcl_dw(c, D3DSIO_DCL | len_bits);
    emit_dcl_dw(c, 0x80000000u | (usage & 0x1Fu) | ((idx & 0xFu) << 16));
    emit_dcl_dw(c, enc_dst(reg_type, reg_num, 0xFu, 0));
}

static void emit_dcl_plain(compiler_t* c, uint32_t reg_type, uint32_t reg_num, uint32_t wmask) {
    uint32_t len_bits = (c->major_ver >= 2) ? (2u << 24) : 0u;
    emit_dcl_dw(c, D3DSIO_DCL | len_bits);
    emit_dcl_dw(c, 0x80000000u);
    emit_dcl_dw(c, enc_dst(reg_type, reg_num, wmask, 0));
}

static void emit_dcl_sampler2d(compiler_t* c, uint32_t s_idx) {
    uint32_t len_bits = (c->major_ver >= 2) ? (2u << 24) : 0u;
    emit_dcl_dw(c, D3DSIO_DCL | len_bits);
    emit_dcl_dw(c, 0x80000000u | (2u << 27) /* D3DSTT_2D */);
    emit_dcl_dw(c, enc_dst(D3DSPR_SAMPLER, s_idx, 0xFu, 0));
}

/* ============================================================================
 * Expression Parser
 * ============================================================================ */

static val_t parse_expr(compiler_t* c);

static val_t parse_primary(compiler_t* c) {
    val_t v;
    memset(&v, 0, sizeof(v));
    if (c->failed) return v;

    token_t* t = peek(c, 0);

    /* Parenthesized expression OR C-style cast like (float)expr */
    if (t->kind == TK_LPAREN) {
        var_type_t cast_ty;
        if (parse_type_keyword(peek(c, 1), &cast_ty) && peek(c, 2)->kind == TK_RPAREN) {
            advance(c); advance(c); advance(c);
            v = parse_primary(c);
            if (cast_ty == VT_FLOAT && v.comps > 1) {
                v.comps = 1;
                uint32_t c0 = v.swiz & 3u;
                v.swiz = c0 | (c0 << 2) | (c0 << 4) | (c0 << 6);
            }
            return v;
        }
        advance(c);
        v = parse_expr(c);
        expect(c, TK_RPAREN, "')'");
        return v;
    }

    if (t->kind == TK_NUMBER) {
        advance(c);
        v.is_const = 1;
        v.comps = 1;
        v.cval[0] = v.cval[1] = v.cval[2] = v.cval[3] = t->num;
        v.swiz = SWIZ_XXXX;
        return v;
    }

    if (t->kind == TK_IDENT) {
        char name[64];
        snprintf(name, sizeof(name), "%s", t->text);
        advance(c);

        /* Function / intrinsic / vector constructor call */
        if (accept(c, TK_LPAREN)) {
            val_t args[4];
            int nargs = 0;
            if (peek(c, 0)->kind != TK_RPAREN) {
                do {
                    if (nargs < 4) args[nargs++] = parse_expr(c);
                    else (void)parse_expr(c);
                } while (accept(c, TK_COMMA) && !c->failed);
            }
            expect(c, TK_RPAREN, "')'");
            if (c->failed) return v;

            /* Vector constructors: float2, float3, float4 */
            if (strcmp(name, "float2") == 0 || strcmp(name, "float3") == 0 || strcmp(name, "float4") == 0) {
                int target_n = name[5] - '0';
                /* Constant fold if all args are const */
                int all_const = 1;
                for (int i = 0; i < nargs; ++i) if (!args[i].is_const) all_const = 0;
                if (all_const) {
                    v.is_const = 1;
                    v.comps = target_n;
                    v.swiz = SWIZ_XYZW;
                    int dst_ch = 0;
                    for (int i = 0; i < nargs && dst_ch < target_n; ++i) {
                        for (int k = 0; k < args[i].comps && dst_ch < target_n; ++k) {
                            v.cval[dst_ch++] = args[i].cval[k];
                        }
                    }
                    while (dst_ch < 4) v.cval[dst_ch++] = (nargs == 1 ? args[0].cval[0] : 0.0f);
                    return v;
                }
                uint32_t tmp = alloc_temp(c);
                int dst_ch = 0;
                for (int i = 0; i < nargs && dst_ch < target_n; ++i) {
                    val_t a = materialize_const(c, args[i]);
                    int take = (nargs == 1 && a.comps == 1) ? target_n : a.comps;
                    if (dst_ch + take > target_n) take = target_n - dst_ch;
                    uint32_t wmask = 0u;
                    for (int k = 0; k < take; ++k) wmask |= (1u << (dst_ch + k));
                    uint32_t sw = align_src_swiz_for_wmask(a.swiz, wmask, a.comps);
                    emit_op1(c, D3DSIO_MOV, enc_dst(D3DSPR_TEMP, tmp, wmask, 0),
                             enc_src(a.reg_type, a.reg_num, sw, a.neg));
                    dst_ch += take;
                }
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XYZW;
                v.comps = target_n;
                return v;
            }

            if (strcmp(name, "tex2D") == 0 && nargs == 2) {
                val_t uv = materialize_const(c, args[1]);
                uint32_t tmp = alloc_temp(c);
                emit_op2(c, D3DSIO_TEXLD,
                         enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                         enc_src(uv.reg_type, uv.reg_num, uv.swiz, uv.neg),
                         enc_src(D3DSPR_SAMPLER, args[0].reg_num, SWIZ_XYZW, 0));
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XYZW;
                v.comps = 4;
                return v;
            }

            if (strcmp(name, "mul") == 0 && nargs == 2) {
                val_t lhs = materialize_const(c, args[0]);
                val_t rhs = materialize_const(c, args[1]);
                uint32_t tmp = alloc_temp(c);
                if (rhs.is_mat4) {
                    for (uint32_t row = 0; row < 4u; ++row) {
                        emit_op2(c, D3DSIO_DP4,
                                 enc_dst(D3DSPR_TEMP, tmp, 1u << row, 0),
                                 enc_src(lhs.reg_type, lhs.reg_num, lhs.swiz, lhs.neg),
                                 enc_src(rhs.reg_type, rhs.reg_num + row, SWIZ_XYZW, 0));
                    }
                } else if (lhs.is_mat4) {
                    for (uint32_t row = 0; row < 4u; ++row) {
                        emit_op2(c, D3DSIO_DP4,
                                 enc_dst(D3DSPR_TEMP, tmp, 1u << row, 0),
                                 enc_src(lhs.reg_type, lhs.reg_num + row, SWIZ_XYZW, 0),
                                 enc_src(rhs.reg_type, rhs.reg_num, rhs.swiz, rhs.neg));
                    }
                } else {
                    emit_op2(c, D3DSIO_MUL,
                             enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                             enc_src(lhs.reg_type, lhs.reg_num, lhs.swiz, lhs.neg),
                             enc_src(rhs.reg_type, rhs.reg_num, rhs.swiz, rhs.neg));
                }
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XYZW;
                v.comps = 4;
                return v;
            }

            if (strcmp(name, "dot") == 0 && nargs == 2) {
                val_t a = materialize_const(c, args[0]);
                val_t b = materialize_const(c, args[1]);
                uint32_t tmp = alloc_temp(c);
                uint32_t op = (a.comps == 3 || b.comps == 3) ? D3DSIO_DP3 : D3DSIO_DP4;
                emit_op2(c, op,
                         enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                         enc_src(a.reg_type, a.reg_num, a.swiz, a.neg),
                         enc_src(b.reg_type, b.reg_num, b.swiz, b.neg));
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XXXX;
                v.comps = 1;
                return v;
            }

            if (strcmp(name, "lerp") == 0 && nargs == 3) {
                /* HLSL lerp(a, b, s) == a + s*(b - a) == D3D9 lrp dst, s, b, a */
                val_t a = materialize_const(c, args[0]);
                val_t b = materialize_const(c, args[1]);
                val_t s = materialize_const(c, args[2]);
                uint32_t tmp = alloc_temp(c);
                emit_op3(c, D3DSIO_LRP,
                         enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                         enc_src(s.reg_type, s.reg_num, s.swiz, s.neg),
                         enc_src(b.reg_type, b.reg_num, b.swiz, b.neg),
                         enc_src(a.reg_type, a.reg_num, a.swiz, a.neg));
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XYZW;
                v.comps = (b.comps > a.comps) ? b.comps : a.comps;
                if (v.comps == 0) v.comps = 4;
                return v;
            }

            if (strcmp(name, "saturate") == 0 && nargs == 1) {
                val_t a = materialize_const(c, args[0]);
                uint32_t tmp = alloc_temp(c);
                emit_op1(c, D3DSIO_MOV,
                         enc_dst(D3DSPR_TEMP, tmp, 0xFu, 1 /* sat */),
                         enc_src(a.reg_type, a.reg_num, a.swiz, a.neg));
                v.reg_type = D3DSPR_TEMP;
                v.reg_num = tmp;
                v.swiz = SWIZ_XYZW;
                v.comps = a.comps ? a.comps : 4;
                return v;
            }

            char msg[128];
            snprintf(msg, sizeof(msg), "Unsupported HLSL intrinsic/call '%s'", name);
            set_err(c, msg);
            return v;
        }

        /* Variable lookup */
        sym_t* s = find_sym(c, name);
        if (!s) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Undeclared HLSL identifier '%s'", name);
            set_err(c, msg);
            return v;
        }
        uint32_t rnum = s->reg_num;
        if (accept(c, TK_LBRACK)) {
            val_t idxv = parse_expr(c);
            expect(c, TK_RBRACK, "']'");
            int idx_i = idxv.is_const ? (int)idxv.cval[0] : 0;
            if (idx_i >= 0 && idx_i < s->array_len) rnum += (uint32_t)idx_i;
        }
        if (s->is_const_val) {
            v.is_const = 1;
            memcpy(v.cval, s->const_val, sizeof(v.cval));
            v.comps = (int)s->type;
            v.swiz = (v.comps == 1) ? SWIZ_XXXX : SWIZ_XYZW;
            return v;
        }
        v.reg_type = s->reg_type;
        v.reg_num = rnum;
        v.swiz = (s->type == VT_FLOAT) ? SWIZ_XXXX : SWIZ_XYZW;
        v.comps = (s->type == VT_FLOAT4X4 || s->type == VT_SAMPLER) ? 4 : (int)s->type;
        v.is_mat4 = (s->type == VT_FLOAT4X4);
        v.is_sampler = (s->type == VT_SAMPLER);
        return v;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "Unexpected token '%s' in expression", t->text);
    set_err(c, msg);
    return v;
}

static val_t parse_postfix(compiler_t* c) {
    val_t v = parse_primary(c);
    while (!c->failed && accept(c, TK_DOT)) {
        token_t* swt = peek(c, 0);
        if (swt->kind != TK_IDENT) {
            set_err(c, "Expected swizzle after '.'");
            return v;
        }
        uint32_t sub = 0u;
        int comps = 0;
        if (!parse_swizzle_str(swt->text, &sub, NULL, &comps)) {
            set_err(c, "Invalid vector swizzle");
            return v;
        }
        advance(c);
        if (v.is_const) {
            float nc[4];
            for (int i = 0; i < 4; ++i) {
                uint32_t lane = (sub >> (i * 2)) & 3u;
                nc[i] = v.cval[lane];
            }
            memcpy(v.cval, nc, sizeof(nc));
            v.comps = comps;
            v.swiz = (comps == 1) ? SWIZ_XXXX : SWIZ_XYZW;
        } else {
            v.swiz = compose_swizzle(v.swiz, sub);
            v.comps = comps;
        }
    }
    return v;
}

static val_t parse_unary(compiler_t* c) {
    if (accept(c, TK_MINUS)) {
        val_t v = parse_unary(c);
        if (v.is_const) {
            for (int i = 0; i < 4; ++i) v.cval[i] = -v.cval[i];
        } else {
            v.neg = !v.neg;
        }
        return v;
    }
    if (accept(c, TK_PLUS)) {
        return parse_unary(c);
    }
    return parse_postfix(c);
}

static val_t parse_mul(compiler_t* c) {
    val_t lhs = parse_unary(c);
    while (!c->failed && (peek(c, 0)->kind == TK_STAR || peek(c, 0)->kind == TK_SLASH)) {
        tok_kind_t op = advance(c)->kind;
        val_t rhs = parse_unary(c);
        if (lhs.is_const && rhs.is_const) {
            for (int i = 0; i < 4; ++i) {
                lhs.cval[i] = (op == TK_STAR) ? (lhs.cval[i] * rhs.cval[i])
                                              : (rhs.cval[i] != 0.0f ? lhs.cval[i] / rhs.cval[i] : 0.0f);
            }
            if (rhs.comps > lhs.comps) lhs.comps = rhs.comps;
            continue;
        }
        lhs = materialize_const(c, lhs);
        rhs = materialize_const(c, rhs);
        uint32_t tmp = alloc_temp(c);
        if (op == TK_STAR) {
            emit_op2(c, D3DSIO_MUL,
                     enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                     enc_src(lhs.reg_type, lhs.reg_num, lhs.swiz, lhs.neg),
                     enc_src(rhs.reg_type, rhs.reg_num, rhs.swiz, rhs.neg));
        } else {
            uint32_t inv = alloc_temp(c);
            emit_op1(c, D3DSIO_RCP,
                     enc_dst(D3DSPR_TEMP, inv, 0xFu, 0),
                     enc_src(rhs.reg_type, rhs.reg_num, rhs.swiz & 3u ? rhs.swiz : SWIZ_XXXX, rhs.neg));
            emit_op2(c, D3DSIO_MUL,
                     enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                     enc_src(lhs.reg_type, lhs.reg_num, lhs.swiz, lhs.neg),
                     enc_src(D3DSPR_TEMP, inv, SWIZ_XYZW, 0));
        }
        val_t r;
        memset(&r, 0, sizeof(r));
        r.reg_type = D3DSPR_TEMP;
        r.reg_num = tmp;
        r.swiz = (lhs.comps == 1 && rhs.comps == 1) ? SWIZ_XXXX : SWIZ_XYZW;
        r.comps = (lhs.comps > rhs.comps) ? lhs.comps : rhs.comps;
        lhs = r;
    }
    return lhs;
}

static val_t parse_expr(compiler_t* c) {
    val_t lhs = parse_mul(c);
    while (!c->failed && (peek(c, 0)->kind == TK_PLUS || peek(c, 0)->kind == TK_MINUS)) {
        tok_kind_t op = advance(c)->kind;
        val_t rhs = parse_mul(c);
        if (lhs.is_const && rhs.is_const) {
            for (int i = 0; i < 4; ++i) {
                lhs.cval[i] = (op == TK_PLUS) ? (lhs.cval[i] + rhs.cval[i]) : (lhs.cval[i] - rhs.cval[i]);
            }
            if (rhs.comps > lhs.comps) lhs.comps = rhs.comps;
            continue;
        }
        lhs = materialize_const(c, lhs);
        rhs = materialize_const(c, rhs);
        int rhs_neg = (op == TK_MINUS) ? !rhs.neg : rhs.neg;
        uint32_t tmp = alloc_temp(c);
        emit_op2(c, D3DSIO_ADD,
                 enc_dst(D3DSPR_TEMP, tmp, 0xFu, 0),
                 enc_src(lhs.reg_type, lhs.reg_num, lhs.swiz, lhs.neg),
                 enc_src(rhs.reg_type, rhs.reg_num, rhs.swiz, rhs_neg));
        val_t r;
        memset(&r, 0, sizeof(r));
        r.reg_type = D3DSPR_TEMP;
        r.reg_num = tmp;
        r.swiz = (lhs.comps == 1 && rhs.comps == 1) ? SWIZ_XXXX : SWIZ_XYZW;
        r.comps = (lhs.comps > rhs.comps) ? lhs.comps : rhs.comps;
        lhs = r;
    }
    return lhs;
}

/* ============================================================================
 * Statement Parser (including static-bound for-loop unrolling for Scaleform blur)
 * ============================================================================ */

static void parse_stmt(compiler_t* c);

static void emit_assign(compiler_t* c, sym_t* dst, uint32_t wmask, uint32_t dst_read_swiz, tok_kind_t op, val_t rhs) {
    if (dst->is_const_val && op == TK_EQ && rhs.is_const) {
        int sidx = 0;
        for (int b = 0; b < 4; ++b) {
            if (wmask & (1u << b)) {
                dst->const_val[b] = rhs.cval[rhs.comps == 1 ? 0 : sidx++];
            }
        }
        return;
    }
    /* Promote const_val local to temp register if assigned a runtime expression */
    if (dst->is_const_val) {
        uint32_t cn = alloc_const_vec4(c, dst->const_val[0], dst->const_val[1], dst->const_val[2], dst->const_val[3]);
        dst->reg_type = D3DSPR_TEMP;
        dst->reg_num = alloc_temp(c);
        dst->is_const_val = 0;
        emit_op1(c, D3DSIO_MOV, enc_dst(D3DSPR_TEMP, dst->reg_num, 0xFu, 0),
                 enc_src(D3DSPR_CONST, cn, SWIZ_XYZW, 0));
    }

    rhs = materialize_const(c, rhs);
    uint32_t rswiz = align_src_swiz_for_wmask(rhs.swiz, wmask, rhs.comps);

    /* D3D9 restriction: oPos/oC0/oT* cannot be read as source; all locals live in TEMP */
    if (op == TK_EQ) {
        emit_op1(c, D3DSIO_MOV,
                 enc_dst(dst->reg_type, dst->reg_num, wmask, 0),
                 enc_src(rhs.reg_type, rhs.reg_num, rswiz, rhs.neg));
    } else if (op == TK_PLUSEQ || op == TK_MINUSEQ) {
        int neg = (op == TK_MINUSEQ) ? !rhs.neg : rhs.neg;
        emit_op2(c, D3DSIO_ADD,
                 enc_dst(dst->reg_type, dst->reg_num, wmask, 0),
                 enc_src(dst->reg_type, dst->reg_num, dst_read_swiz, 0),
                 enc_src(rhs.reg_type, rhs.reg_num, rswiz, neg));
    } else if (op == TK_STAREQ) {
        emit_op2(c, D3DSIO_MUL,
                 enc_dst(dst->reg_type, dst->reg_num, wmask, 0),
                 enc_src(dst->reg_type, dst->reg_num, dst_read_swiz, 0),
                 enc_src(rhs.reg_type, rhs.reg_num, rswiz, rhs.neg));
    } else {
        set_err(c, "Unsupported compound assignment operator");
    }
}

static void parse_for_stmt(compiler_t* c) {
    /* Supports Scaleform blur unrolled loops: for (i.x = -fsize.x; i.x <= fsize.x; i.x++) <stmt> */
    if (!expect(c, TK_LPAREN, "'('")) return;
    token_t* var_tok = advance(c);
    if (var_tok->kind != TK_IDENT) { set_err(c, "Expected loop variable"); return; }
    sym_t* lv = find_sym(c, var_tok->text);
    if (!lv) { set_err(c, "Undeclared loop variable"); return; }
    int comp = 0;
    if (accept(c, TK_DOT)) {
        token_t* ft = advance(c);
        if (ft->text[0] == 'y' || ft->text[0] == 'g') comp = 1;
        else if (ft->text[0] == 'z' || ft->text[0] == 'b') comp = 2;
        else if (ft->text[0] == 'w' || ft->text[0] == 'a') comp = 3;
    }
    if (!expect(c, TK_EQ, "'='")) return;
    val_t init_v = parse_expr(c);
    if (!expect(c, TK_SEMI, "';'")) return;

    /* Condition: var[.c] <=|< bound */
    advance(c); /* var */
    if (accept(c, TK_DOT)) advance(c);
    tok_kind_t cmp_op = advance(c)->kind;
    val_t end_v = parse_expr(c);
    if (!expect(c, TK_SEMI, "';'")) return;

    /* Step: var[.c]++ or -- */
    advance(c);
    if (accept(c, TK_DOT)) advance(c);
    tok_kind_t step_op = advance(c)->kind;
    if (!expect(c, TK_RPAREN, "')'")) return;

    if (!init_v.is_const || !end_v.is_const) {
        set_err(c, "Non-constant loop bounds in HLSL for-loop");
        return;
    }
    float start_f = init_v.cval[0];
    float end_f   = end_v.cval[0];
    float step_f  = (step_op == TK_MINUSMINUS) ? -1.0f : 1.0f;

    int body_pos = c->lx.pos;
    int end_body_pos = body_pos;
    int iters = 0;

    /* Ensure loop variable is tracked as compile-time constant during unrolling */
    int saved_is_const = lv->is_const_val;
    lv->is_const_val = 1;
    for (float cur = start_f;
         (cmp_op == TK_LE ? (cur <= end_f + 1e-4f) :
          cmp_op == TK_LT ? (cur <  end_f - 1e-4f) :
          cmp_op == TK_GE ? (cur >= end_f - 1e-4f) : (cur > end_f + 1e-4f));
         cur += step_f) {
        if (++iters > 64) { set_err(c, "HLSL loop unroll limit exceeded"); break; }
        lv->const_val[comp] = cur;
        c->lx.pos = body_pos;
        uint32_t saved_temp = c->next_temp;
        parse_stmt(c);
        c->next_temp = saved_temp;
        end_body_pos = c->lx.pos;
        if (c->failed) break;
    }
    lv->is_const_val = saved_is_const;
    if (iters == 0) {
        /* Skip loop body without emitting */
        int depth = 0;
        if (peek(c, 0)->kind == TK_LBRACE) {
            do {
                tok_kind_t k = advance(c)->kind;
                if (k == TK_LBRACE) depth++;
                else if (k == TK_RBRACE) depth--;
            } while (depth > 0 && peek(c, 0)->kind != TK_EOF);
        } else {
            while (peek(c, 0)->kind != TK_SEMI && peek(c, 0)->kind != TK_EOF) advance(c);
            accept(c, TK_SEMI);
        }
    } else {
        c->lx.pos = end_body_pos;
    }
}

static void parse_stmt(compiler_t* c) {
    if (c->failed) return;
    if (accept(c, TK_SEMI)) return;
    if (accept(c, TK_LBRACE)) {
        while (!c->failed && peek(c, 0)->kind != TK_RBRACE && peek(c, 0)->kind != TK_EOF) {
            parse_stmt(c);
        }
        expect(c, TK_RBRACE, "'}'");
        return;
    }
    if (is_ident(peek(c, 0), "for")) {
        advance(c);
        parse_for_stmt(c);
        return;
    }
    /* Local variable declaration: [const|static] float[2|3|4] name [= expr]; */
    int is_const_decl = 0;
    while (is_ident(peek(c, 0), "const") || is_ident(peek(c, 0), "static")) {
        is_const_decl = 1;
        advance(c);
    }
    var_type_t ty;
    if (parse_type_keyword(peek(c, 0), &ty)) {
        advance(c);
        token_t* nm = advance(c);
        if (nm->kind != TK_IDENT) { set_err(c, "Expected local variable name"); return; }
        sym_t* s = add_sym(c, nm->text, ty, D3DSPR_TEMP, 0u);
        if (!s) return;
        if (accept(c, TK_EQ)) {
            val_t init = parse_expr(c);
            if (is_const_decl && init.is_const) {
                s->is_const_val = 1;
                memcpy(s->const_val, init.cval, sizeof(s->const_val));
            } else if (init.is_const && strcmp(nm->text, "i") == 0) {
                /* Track unrolled loop index vector 'i' as compile-time constant */
                s->is_const_val = 1;
                memcpy(s->const_val, init.cval, sizeof(s->const_val));
            } else {
                s->reg_num = alloc_temp(c);
                emit_assign(c, s, 0xFu, SWIZ_XYZW, TK_EQ, init);
            }
        } else {
            s->reg_num = alloc_temp(c);
        }
        expect(c, TK_SEMI, "';'");
        return;
    }

    /* Assignment statement: ident[.swiz] (=|+=|-=|*=) expr; */
    token_t* nm = advance(c);
    if (nm->kind != TK_IDENT) { set_err(c, "Expected statement"); return; }
    sym_t* dst = find_sym(c, nm->text);
    if (!dst) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Undeclared LHS '%s'", nm->text);
        set_err(c, msg);
        return;
    }
    uint32_t wmask = 0xFu;
    uint32_t dst_swiz = SWIZ_XYZW;
    if (accept(c, TK_DOT)) {
        token_t* sw = advance(c);
        int comps = 0;
        if (!parse_swizzle_str(sw->text, &dst_swiz, &wmask, &comps)) {
            set_err(c, "Invalid LHS write mask");
            return;
        }
        /* For compound ops (+=, *=) on e.g. color.ar, read the same lanes aligned to dst mask */
        dst_swiz = SWIZ_XYZW;
    }
    tok_kind_t op = advance(c)->kind;
    if (op != TK_EQ && op != TK_PLUSEQ && op != TK_MINUSEQ && op != TK_STAREQ) {
        set_err(c, "Expected assignment operator");
        return;
    }
    uint32_t saved_temp = c->next_temp;
    val_t rhs = parse_expr(c);
    emit_assign(c, dst, wmask, dst_swiz, op, rhs);
    c->next_temp = saved_temp;
    expect(c, TK_SEMI, "';'");
}

/* ============================================================================
 * Top-Level Program Parser & Bytecode Assembler
 * ============================================================================ */

static int parse_program(compiler_t* c, const char* entry_point) {
    int found_entry = 0;
    while (!c->failed && peek(c, 0)->kind != TK_EOF) {
        int is_static_const = 0;
        while (is_ident(peek(c, 0), "uniform") || is_ident(peek(c, 0), "static") || is_ident(peek(c, 0), "const")) {
            if (is_ident(peek(c, 0), "static") || is_ident(peek(c, 0), "const")) is_static_const = 1;
            advance(c);
        }

        /* Entry point: void main(...) { ... } */
        if (is_ident(peek(c, 0), "void")) {
            advance(c);
            token_t* fn = advance(c);
            if (fn->kind != TK_IDENT) { set_err(c, "Expected function name"); return -1; }
            if (entry_point && *entry_point && strcmp(fn->text, entry_point) != 0) {
                set_err(c, "Entry point name mismatch");
                return -1;
            }
            found_entry = 1;
            if (!expect(c, TK_LPAREN, "'('")) return -1;

            /* Track inputs that get modified locally in PS/VS (e.g. color = color * cxmul) by copying into a temp */
            sym_t* rw_inputs[16];
            uint32_t rw_src_rtype[16];
            uint32_t rw_src_rnum[16];
            int rw_count = 0;

            if (peek(c, 0)->kind != TK_RPAREN) {
                do {
                    int is_out = 0;
                    if (is_ident(peek(c, 0), "out")) { is_out = 1; advance(c); }
                    else if (is_ident(peek(c, 0), "in")) { advance(c); }
                    var_type_t pty;
                    if (!parse_type_keyword(peek(c, 0), &pty)) {
                        set_err(c, "Expected parameter type in main()");
                        return -1;
                    }
                    advance(c);
                    token_t* pnm = advance(c);
                    if (pnm->kind != TK_IDENT) { set_err(c, "Expected parameter name"); return -1; }
                    if (!expect(c, TK_COLON, "':'")) return -1;
                    token_t* sem = advance(c);
                    uint32_t usage = 0u, uidx = 0u;
                    if (!parse_semantic(sem->text, &usage, &uidx)) {
                        char msg[128];
                        snprintf(msg, sizeof(msg), "Unsupported semantic '%s'", sem->text);
                        set_err(c, msg);
                        return -1;
                    }

                    if (c->is_vs) {
                        if (!is_out) {
                            uint32_t vin = c->next_vs_in++;
                            emit_dcl_usage(c, usage, uidx, D3DSPR_INPUT, vin);
                            add_sym(c, pnm->text, pty, D3DSPR_INPUT, vin);
                        } else {
                            uint32_t rt, rn;
                            if (c->major_ver >= 3) {
                                rt = D3DSPR_OUTPUT;
                                rn = c->next_vs_out++;
                                emit_dcl_usage(c, usage, uidx, rt, rn);
                            } else {
                                if (usage == D3DDECLUSAGE_POSITION) { rt = D3DSPR_RASTOUT; rn = 0u; }
                                else if (usage == D3DDECLUSAGE_COLOR) { rt = D3DSPR_ATTROUT; rn = uidx; }
                                else { rt = D3DSPR_TEXCRDOUT; rn = uidx; }
                            }
                            sym_t* os = add_sym(c, pnm->text, pty, rt, rn);
                            if (os) os->is_output = 1;
                        }
                    } else {
                        /* Pixel shader */
                        if (!is_out) {
                            uint32_t rt, rn;
                            if (c->major_ver >= 3) {
                                rt = D3DSPR_INPUT;
                                rn = c->next_ps_in++;
                                emit_dcl_usage(c, usage, uidx, rt, rn);
                            } else {
                                if (usage == D3DDECLUSAGE_COLOR) {
                                    rt = D3DSPR_INPUT;
                                    rn = uidx;
                                    emit_dcl_plain(c, rt, rn, 0xFu);
                                } else {
                                    rt = D3DSPR_TEXTURE;
                                    rn = uidx;
                                    emit_dcl_plain(c, rt, rn, (pty == VT_FLOAT2) ? 0x3u : 0xFu);
                                }
                            }
                            /* Copy PS COLOR inputs to writable temp so `color = color * cxmul` works cleanly! */
                            if (usage == D3DDECLUSAGE_COLOR && rw_count < 16) {
                                uint32_t tr = alloc_temp(c);
                                sym_t* s = add_sym(c, pnm->text, pty, D3DSPR_TEMP, tr);
                                rw_inputs[rw_count] = s;
                                rw_src_rtype[rw_count] = rt;
                                rw_src_rnum[rw_count] = rn;
                                rw_count++;
                            } else {
                                add_sym(c, pnm->text, pty, rt, rn);
                            }
                        } else {
                            /* PS COLOR output -> oC0; use writable temp shadow so ocolor can be read back (e.g. ocolor.rgb = ocolor * ocolor.a) */
                            uint32_t tr = alloc_temp(c);
                            sym_t* os = add_sym(c, pnm->text, pty, D3DSPR_TEMP, tr);
                            if (os) os->is_output = 1;
                        }
                    }
                } while (accept(c, TK_COMMA) && !c->failed);
            }
            if (!expect(c, TK_RPAREN, "')'")) return -1;

            /* Prologue: copy PS writable input shadows from v0/v1 */
            for (int i = 0; i < rw_count; ++i) {
                emit_op1(c, D3DSIO_MOV,
                         enc_dst(D3DSPR_TEMP, rw_inputs[i]->reg_num, 0xFu, 0),
                         enc_src(rw_src_rtype[i], rw_src_rnum[i], SWIZ_XYZW, 0));
            }

            parse_stmt(c);
            if (c->failed) return -1;

            /* Epilogue: copy PS shadow ocolor temp -> oC0 */
            if (!c->is_vs) {
                for (int i = 0; i < c->sym_count; ++i) {
                    if (c->syms[i].is_output) {
                        emit_op1(c, D3DSIO_MOV,
                                 enc_dst(D3DSPR_COLOROUT, 0u, 0xFu, 0),
                                 enc_src(D3DSPR_TEMP, c->syms[i].reg_num, SWIZ_XYZW, 0));
                    }
                }
            }
            continue;
        }

        /* Global declaration: float4x4 mvp : register(c0); or static const float2 fsize = float2(3,0); */
        var_type_t gty;
        if (!parse_type_keyword(peek(c, 0), &gty)) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Unexpected top-level token '%s'", peek(c, 0)->text);
            set_err(c, msg);
            return -1;
        }
        advance(c);
        token_t* gnm = advance(c);
        if (gnm->kind != TK_IDENT) { set_err(c, "Expected global variable name"); return -1; }
        int arr_len = 1;
        if (accept(c, TK_LBRACK)) {
            val_t av = parse_expr(c);
            if (av.is_const && av.cval[0] >= 1.0f) arr_len = (int)av.cval[0];
            expect(c, TK_RBRACK, "']'");
        }

        if (accept(c, TK_EQ)) {
            val_t iv = parse_expr(c);
            sym_t* s = add_sym(c, gnm->text, gty, D3DSPR_CONST, 0u);
            if (s && (is_static_const || iv.is_const)) {
                s->is_const_val = 1;
                memcpy(s->const_val, iv.cval, sizeof(s->const_val));
            }
            expect(c, TK_SEMI, "';'");
            continue;
        }

        uint32_t rtype = (gty == VT_SAMPLER) ? D3DSPR_SAMPLER : D3DSPR_CONST;
        uint32_t rnum = 0u;
        if (accept(c, TK_COLON)) {
            if (!is_ident(peek(c, 0), "register")) { set_err(c, "Expected register(...)"); return -1; }
            advance(c);
            expect(c, TK_LPAREN, "'('");
            token_t* rt = advance(c);
            if (rt->kind != TK_IDENT || (rt->text[0] != 'c' && rt->text[0] != 's')) {
                set_err(c, "Expected cN or sN in register()");
                return -1;
            }
            rtype = (rt->text[0] == 's') ? D3DSPR_SAMPLER : D3DSPR_CONST;
            rnum = (uint32_t)atoi(rt->text + 1);
            expect(c, TK_RPAREN, "')'");
        }
        sym_t* gs = add_sym(c, gnm->text, gty, rtype, rnum);
        if (gs) gs->array_len = arr_len;
        if (rtype == D3DSPR_SAMPLER) {
            emit_dcl_sampler2d(c, rnum);
        } else {
            uint32_t end_c = rnum + (uint32_t)((gty == VT_FLOAT4X4 ? 4 : 1) * arr_len);
            if (end_c > c->def_base) c->def_base = end_c;
        }
        expect(c, TK_SEMI, "';'");
    }
    if (!found_entry) {
        set_err(c, "HLSL entry point not found");
        return -1;
    }
    return c->failed ? -1 : 0;
}

int skyrecom_d3dx9_compile_hlsl(const char* src,
                                size_t src_len,
                                const char* entry_point,
                                const char* profile,
                                uint32_t** out_bytecode,
                                size_t* out_byte_size,
                                char* err_buf,
                                size_t err_cap) {
    if (out_bytecode) *out_bytecode = NULL;
    if (out_byte_size) *out_byte_size = 0u;
    if (err_buf && err_cap) err_buf[0] = '\0';

    if (!src || src_len == 0u || !profile || !out_bytecode || !out_byte_size) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Invalid arguments to D3DXCompileShader");
        return -1;
    }

    int is_vs = 0, maj = 2, min = 0;
    if (strncmp(profile, "vs_", 3) == 0) is_vs = 1;
    else if (strncmp(profile, "ps_", 3) == 0) is_vs = 0;
    else {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Unsupported shader profile '%s'", profile);
        return -1;
    }
    if (strlen(profile) >= 6 && isdigit((unsigned char)profile[3]) && profile[4] == '_' && isdigit((unsigned char)profile[5])) {
        maj = profile[3] - '0';
        min = profile[5] - '0';
    }
    /* Promote ps_1_x to ps_2_0 because D3D9 SM2.0 is universally supported by MALVYR 9 and accepts texld/lrp/def */
    if (!is_vs && maj < 2) { maj = 2; min = 0; }
    if (is_vs && maj < 2) { maj = 2; min = 0; }

    compiler_t* c = (compiler_t*)calloc(1, sizeof(compiler_t));
    if (!c) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Out of memory");
        return -1;
    }
    c->is_vs = is_vs;
    c->major_ver = maj;
    c->minor_ver = min;
    c->def_base = is_vs ? 32u : 16u;

    if (lex_source(src, src_len, &c->lx, c->err, sizeof(c->err)) != 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "%s", c->err);
        free(c);
        return -1;
    }
    if (parse_program(c, entry_point ? entry_point : "main") != 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "%s", c->err);
        free(c);
        return -1;
    }

    /* Assemble final token stream: [version] + [dcls] + [defs] + [code] + [END] */
    int total_dw = 1 + c->dcl_len + (c->def_count * 6) + c->code_len + 1;
    uint32_t* out = (uint32_t*)malloc((size_t)total_dw * sizeof(uint32_t));
    if (!out) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Out of memory allocating bytecode");
        free(c);
        return -1;
    }
    int k = 0;
    uint32_t ver_prefix = is_vs ? 0xFFFE0000u : 0xFFFF0000u;
    out[k++] = ver_prefix | ((uint32_t)maj << 8) | (uint32_t)min;

    /* Emit DEF tokens first (required before DCL or immediately after version in D3D9 SM2.0+) */
    for (int i = 0; i < c->def_count; ++i) {
        out[k++] = D3DSIO_DEF | (5u << 24);
        out[k++] = enc_dst(D3DSPR_CONST, c->def_base + (uint32_t)i, 0xFu, 0);
        out[k++] = f32_bits(c->defs[i][0]);
        out[k++] = f32_bits(c->defs[i][1]);
        out[k++] = f32_bits(c->defs[i][2]);
        out[k++] = f32_bits(c->defs[i][3]);
    }
    for (int i = 0; i < c->dcl_len; ++i) out[k++] = c->dcls[i];
    for (int i = 0; i < c->code_len; ++i) out[k++] = c->code[i];
    out[k++] = D3DSIO_END;

    *out_bytecode = out;
    *out_byte_size = (size_t)k * sizeof(uint32_t);
    free(c);
    return 0;
}
