// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Extended GNU inline assembly: LEA addressing modes (#6802) and multi-instruction integer templates (#6803).
// Shared parser, validator, and register allocator used by both -O0 lowering and B1 (opt/b1_asm.c).
#pragma once

#define BUSTER_WF_AEXT_MAX_OPS 16u
#define BUSTER_WF_AEXT_MAX_INSNS 16u

#define BUSTER_WF_AEXT_CLOB_CC 1u
#define BUSTER_WF_AEXT_CLOB_MEM 2u

#define BUSTER_WF_AEXT_SET_REG 1u
#define BUSTER_WF_AEXT_SET_MEM 2u
#define BUSTER_WF_AEXT_SET_IMM 4u
#define BUSTER_WF_AEXT_SET_IMMI 8u
#define BUSTER_WF_AEXT_SET_IMMJ 16u
#define BUSTER_WF_AEXT_SET_IMMK 32u
#define BUSTER_WF_AEXT_SET_IMMN 64u
#define BUSTER_WF_AEXT_SET_IMME 128u
#define BUSTER_WF_AEXT_SET_ANY_IMM \
    (BUSTER_WF_AEXT_SET_IMM | BUSTER_WF_AEXT_SET_IMMI | BUSTER_WF_AEXT_SET_IMMJ | BUSTER_WF_AEXT_SET_IMMK | BUSTER_WF_AEXT_SET_IMMN | BUSTER_WF_AEXT_SET_IMME)

#define BUSTER_WF_AEXT_ALL_REGS UINT16_C(0xFFCF) // RAX..R15 minus RSP(4) and RBP(5)
#define BUSTER_WF_AEXT_Q_REGS UINT16_C(0x000F)   // RAX, RCX, RDX, RBX
#define BUSTER_WF_AEXT_R_REGS UINT16_C(0x00CF)   // RAX, RCX, RDX, RBX, RSI, RDI
#define BUSTER_WF_AEXT_CALLEE_REGS UINT16_C(0xF008) // RBX, R12, R13, R14, R15
#define BUSTER_WF_AEXT_NO_REG 0xFFu
#define BUSTER_WF_AEXT_NO_WIDTH 0xFFu

enum WfAsmExtOpKind
{
    WF_AEXT_KIND_NONE = 0,
    WF_AEXT_KIND_REG = 1,
    WF_AEXT_KIND_MEM = 2,
    WF_AEXT_KIND_IMM = 3,
    WF_AEXT_KIND_FLAG = 4,
};

enum WfAsmExtInsnOp
{
    WF_AEXT_OP_NONE = 0,
    WF_AEXT_OP_LEA = 1,
};

enum WfAsmExtArgKind
{
    WF_AEXT_ARG_NONE = 0,
    WF_AEXT_ARG_REG = 1,
    WF_AEXT_ARG_MEM = 2,
    WF_AEXT_ARG_IMM = 3,
    WF_AEXT_ARG_LEA_ADDR = 4,
};

typedef struct WfAsmExtOperand WfAsmExtOperand;
struct WfAsmExtOperand
{
    uint32_t set;
    uint32_t tie;
    uint32_t raw_ty;
    uint32_t ty;
    uint32_t cls;
    int64_t const_val;
    uint32_t const_ty;
    uint16_t reg_mask;
    uint8_t fixed_reg;
    uint8_t kind;
    uint8_t phys_reg;
    uint8_t flag_cc;
    bool early;
    bool tied;
    bool has_tie_in;
    bool has_const;
    bool is_lval;
    bool reg_var;
    bool written;
    bool read_used;
};

typedef struct WfAsmExtArg WfAsmExtArg;
struct WfAsmExtArg
{
    uint8_t kind;
    uint8_t op_idx;
    uint8_t width; // 0=8b, 1=16b, 2=32b, 3=64b
    char mod;
    uint8_t base_op;
    uint8_t index_op;
    uint8_t scale_log2;
    uint8_t addr_width; // 2=32b, 3=64b
    bool has_base;
    bool has_index;
    bool has_disp;
    int64_t imm;
};

typedef struct WfAsmExtInsn WfAsmExtInsn;
struct WfAsmExtInsn
{
    uint8_t op;
    uint8_t width;
    uint8_t src_width;
    WfAsmExtArg src;
    WfAsmExtArg src2;
    WfAsmExtArg dst;
};

typedef struct WfAsmExtPlan WfAsmExtPlan;
struct WfAsmExtPlan
{
    uint32_t n_outs;
    uint32_t n_ops;
    uint32_t n_insns;
    uint32_t clob_flags;
    uint16_t clob_mask;
    uint16_t used_callee_mask;
    WfAsmExtOperand op[BUSTER_WF_AEXT_MAX_OPS];
    WfAsmExtInsn insn[BUSTER_WF_AEXT_MAX_INSNS];
};

// Maps an x86-64 clobber string to a GP register bit, CC/memory flag, or false if unsupported/invalid.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_clobber_one_cold(const char* name, uint16_t* clob_mask, uint32_t* clob_flags)
{
    bool ok = true;
    if (strcmp(name, "cc") == 0 || strcmp(name, "flags") == 0)
    {
        *clob_flags |= BUSTER_WF_AEXT_CLOB_CC;
    }
    else if (strcmp(name, "memory") == 0)
    {
        *clob_flags |= BUSTER_WF_AEXT_CLOB_MEM;
    }
    else
    {
        const char* s = name[0] == '%' ? name + 1 : name;
        uint8_t reg = BUSTER_WF_AEXT_NO_REG;
        if (strcmp(s, "rax") == 0 || strcmp(s, "eax") == 0 || strcmp(s, "ax") == 0 || strcmp(s, "al") == 0 || strcmp(s, "ah") == 0)
        {
            reg = WF_REG_RAX;
        }
        else if (strcmp(s, "rcx") == 0 || strcmp(s, "ecx") == 0 || strcmp(s, "cx") == 0 || strcmp(s, "cl") == 0 || strcmp(s, "ch") == 0)
        {
            reg = WF_REG_RCX;
        }
        else if (strcmp(s, "rdx") == 0 || strcmp(s, "edx") == 0 || strcmp(s, "dx") == 0 || strcmp(s, "dl") == 0 || strcmp(s, "dh") == 0)
        {
            reg = WF_REG_RDX;
        }
        else if (strcmp(s, "rbx") == 0 || strcmp(s, "ebx") == 0 || strcmp(s, "bx") == 0 || strcmp(s, "bl") == 0 || strcmp(s, "bh") == 0)
        {
            reg = WF_REG_RBX;
        }
        else if (strcmp(s, "rsi") == 0 || strcmp(s, "esi") == 0 || strcmp(s, "si") == 0 || strcmp(s, "sil") == 0)
        {
            reg = WF_REG_RSI;
        }
        else if (strcmp(s, "rdi") == 0 || strcmp(s, "edi") == 0 || strcmp(s, "di") == 0 || strcmp(s, "dil") == 0)
        {
            reg = WF_REG_RDI;
        }
        else if (s[0] == 'r' && s[1] >= '8' && s[1] <= '9')
        {
            const uint8_t r = (uint8_t)(s[1] - '0');
            if (s[2] == 0 || ((s[2] == 'd' || s[2] == 'w' || s[2] == 'b') && s[3] == 0))
            {
                reg = r;
            }
        }
        else if (s[0] == 'r' && s[1] == '1' && s[2] >= '0' && s[2] <= '5')
        {
            const uint8_t r = (uint8_t)(10u + (uint32_t)(s[2] - '0'));
            if (s[3] == 0 || ((s[3] == 'd' || s[3] == 'w' || s[3] == 'b') && s[4] == 0))
            {
                reg = r;
            }
        }
        ok = reg != BUSTER_WF_AEXT_NO_REG;
        if (ok)
        {
            *clob_mask |= (uint16_t)(1u << reg);
        }
    }
    return ok;
}

// Parses and validates the clobber token range [clob_s, clob_e) from an asm statement.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_clobbers_cold(WfEngine* eng, const uint8_t* kinds, uint32_t clob_s, uint32_t clob_e, uint16_t* out_mask, uint32_t* out_flags)
{
    uint16_t mask = 0u;
    uint32_t flags = 0u;
    bool ok = true;
    uint32_t q = clob_s;
    bool want_str = true;
    while (ok && q < clob_e)
    {
        if (want_str && kinds[q] == WF_TOK_STR)
        {
            uint8_t cbuf[32];
            const uint32_t clen = wf_unescape_adj_str_cold(eng, &q, clob_e, cbuf, sizeof(cbuf) - 1u);
            cbuf[clen] = 0u;
            ok = clen > 0u && clen < sizeof(cbuf) - 1u && wf_asm_ext_clobber_one_cold((const char*)cbuf, &mask, &flags);
            want_str = false;
        }
        else if (!want_str && kinds[q] == WF_TOK_COMMA)
        {
            q += 1u;
            want_str = true;
            ok = q < clob_e;
        }
        else
        {
            ok = false;
        }
    }
    if (ok)
    {
        *out_mask = mask;
        *out_flags = flags;
    }
    return ok;
}

// Evaluates an operand expression as a compile-time integer constant if possible, restoring any failure state.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_const_cold(WfEngine* eng, const WfAsmOp* op, int64_t* out_val, uint32_t* out_ty)
{
    const WfFailure was = wf_failure_now(eng);
    const WfConst c = wf_const_expr_cold(eng, op->expr_s, op->expr_e);
    const bool ok = eng->failed == was.failed && wf_const_is_integer(&c) && wf_facts_accepted(c.facts) == WF_ANSWER_YES &&
                    (c.integer == (__int128)(int64_t)c.integer || (c.integer >= 0 && c.integer == (__int128)(uint64_t)c.integer));
    wf_failure_take_back(eng, was);
    if (ok)
    {
        *out_val = (int64_t)(uint64_t)c.integer;
        *out_ty = c.type.word;
    }
    return ok;
}

// Checks whether integer constant CVAL of type CTY satisfies immediate constraint SET and fits signed 32-bit if SIGNED32.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_imm_fits_cold(uint32_t set, int64_t cval, uint32_t cty, bool signed32, int64_t* out_imm)
{
    const uint32_t csz = wf_ty_size_log2(wf_ty_strip_bitfield(cty));
    const int64_t s = csz == 0u ? (int64_t)(int8_t)(uint8_t)cval
                                : (csz == 1u ? (int64_t)(int16_t)(uint16_t)cval
                                             : (csz == 2u ? (int64_t)(int32_t)(uint32_t)cval : cval));
    const bool fits_s32 = s >= (int64_t)INT32_MIN && s <= (int64_t)INT32_MAX;
    bool fits_constr = false;
    if ((set & BUSTER_WF_AEXT_SET_IMM) != 0u)
    {
        fits_constr = true;
    }
    if ((set & BUSTER_WF_AEXT_SET_IMME) != 0u && fits_s32)
    {
        fits_constr = true;
    }
    if ((set & BUSTER_WF_AEXT_SET_IMMI) != 0u && s >= 0 && s <= 31)
    {
        fits_constr = true;
    }
    if ((set & BUSTER_WF_AEXT_SET_IMMJ) != 0u && s >= 0 && s <= 63)
    {
        fits_constr = true;
    }
    if ((set & BUSTER_WF_AEXT_SET_IMMK) != 0u && s >= -128 && s <= 127)
    {
        fits_constr = true;
    }
    if ((set & BUSTER_WF_AEXT_SET_IMMN) != 0u && s >= 0 && s <= 255)
    {
        fits_constr = true;
    }
    const bool ok = fits_constr && (!signed32 || fits_s32);
    if (ok)
    {
        *out_imm = s;
    }
    return ok;
}

// Parses a single operand constraint string into OUT.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_constr_cold(const WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, const WfAsmOp* op, WfAsmExtOperand* out)
{
    const char* c = op->constr;
    bool ok = strlen(c) + 1u < sizeof(op->constr) && op->expr_s < op->expr_e;
    out->tie = BUSTER_WF_ASM_NO_TIE;
    out->fixed_reg = BUSTER_WF_AEXT_NO_REG;
    out->phys_reg = BUSTER_WF_AEXT_NO_REG;
    if (ok && op->is_out)
    {
        ok = *c == '=' || *c == '+';
        c += ok ? 1 : 0;
        while (ok && *c == '&')
        {
            out->early = true;
            c += 1;
        }
        ok = ok && *c != 0;
        while (ok && *c != 0)
        {
            switch (*c)
            {
                case '&': out->early = true; break;
                case 'r':
                case 'q':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= BUSTER_WF_AEXT_ALL_REGS;
                    break;
                case 'Q':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= BUSTER_WF_AEXT_Q_REGS;
                    break;
                case 'R':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= BUSTER_WF_AEXT_R_REGS;
                    break;
                case 'a':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RAX);
                    break;
                case 'b':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RBX);
                    break;
                case 'c':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RCX);
                    break;
                case 'd':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RDX);
                    break;
                case 'S':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RSI);
                    break;
                case 'D':
                    out->set |= BUSTER_WF_AEXT_SET_REG;
                    out->reg_mask |= (uint16_t)(1u << WF_REG_RDI);
                    break;
                case 'm':
                case 'o': out->set |= BUSTER_WF_AEXT_SET_MEM; break;
                case 'g':
                    out->set |= BUSTER_WF_AEXT_SET_REG | BUSTER_WF_AEXT_SET_MEM;
                    out->reg_mask |= BUSTER_WF_AEXT_ALL_REGS;
                    break;
                default: ok = false; break;
            }
            c += 1;
        }
        ok = ok && out->set != 0u;
    }
    else if (ok)
    {
        if (*c >= '0' && *c <= '9')
        {
            uint32_t n = 0u;
            while (*c >= '0' && *c <= '9')
            {
                n = n < 100u ? n * 10u + (uint32_t)(*c - '0') : 100u;
                c += 1;
            }
            ok = *c == 0 && n < n_outs;
            out->tie = n;
            out->tied = ok;
        }
        else if (*c == '[')
        {
            const size_t len = strlen(c + 1);
            ok = len > 1u && c[len] == ']';
            uint32_t n = 0u;
            bool found = false;
            while (ok && !found && n < n_outs)
            {
                const uint32_t nid = ops[n].name_id;
                const uint8_t* const name = nid != 0u ? wf_ident_ptr(eng, nid) : NULL;
                found = name != NULL && eng->ident_str_len[nid] == len - 1u && memcmp(name, c + 1, len - 1u) == 0;
                n += found ? 0u : 1u;
            }
            ok = found;
            out->tie = n;
            out->tied = ok;
        }
        else
        {
            ok = *c != 0;
            while (ok && *c != 0)
            {
                switch (*c)
                {
                    case 'r':
                    case 'q':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= BUSTER_WF_AEXT_ALL_REGS;
                        break;
                    case 'Q':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= BUSTER_WF_AEXT_Q_REGS;
                        break;
                    case 'R':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= BUSTER_WF_AEXT_R_REGS;
                        break;
                    case 'a':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RAX);
                        break;
                    case 'b':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RBX);
                        break;
                    case 'c':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RCX);
                        break;
                    case 'd':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RDX);
                        break;
                    case 'S':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RSI);
                        break;
                    case 'D':
                        out->set |= BUSTER_WF_AEXT_SET_REG;
                        out->reg_mask |= (uint16_t)(1u << WF_REG_RDI);
                        break;
                    case 'm':
                    case 'o': out->set |= BUSTER_WF_AEXT_SET_MEM; break;
                    case 'i':
                    case 'n': out->set |= BUSTER_WF_AEXT_SET_IMM; break;
                    case 'I': out->set |= BUSTER_WF_AEXT_SET_IMMI; break;
                    case 'J': out->set |= BUSTER_WF_AEXT_SET_IMMJ; break;
                    case 'K': out->set |= BUSTER_WF_AEXT_SET_IMMK; break;
                    case 'N': out->set |= BUSTER_WF_AEXT_SET_IMMN; break;
                    case 'e': out->set |= BUSTER_WF_AEXT_SET_IMME; break;
                    case 'g':
                        out->set |= BUSTER_WF_AEXT_SET_REG | BUSTER_WF_AEXT_SET_MEM | BUSTER_WF_AEXT_SET_IMM;
                        out->reg_mask |= BUSTER_WF_AEXT_ALL_REGS;
                        break;
                    default: ok = false; break;
                }
                c += 1;
            }
            ok = ok && out->set != 0u;
        }
    }
    if (ok && out->reg_mask != 0u && (out->reg_mask & (uint16_t)(out->reg_mask - 1u)) == 0u && (out->set & BUSTER_WF_AEXT_SET_MEM) == 0u)
    {
        out->fixed_reg = (uint8_t)__builtin_ctz((unsigned)out->reg_mask);
    }
    return ok;
}

static inline void wf_asm_ext_skip_hws(const char** sp, const char* end)
{
    const char* s = *sp;
    while (s < end && (*s == ' ' || *s == '\t'))
    {
        s += 1;
    }
    *sp = s;
}

// Parses an operand reference `%[mod]N` or `%[mod][name]` with optional modifier b/w/k/q/c.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_opref_cold(const WfEngine* eng, const WfAsmOp* ops, uint32_t n_ops, const char** sp, const char* end, uint8_t* out_idx, char* out_mod)
{
    const char* s = *sp;
    bool ok = s + 1 < end && s[0] == '%' && s[1] != '%';
    char mod = 0;
    uint32_t idx = 0u;
    if (ok)
    {
        s += 1;
        if (s < end && (*s == 'b' || *s == 'w' || *s == 'k' || *s == 'q' || *s == 'c'))
        {
            mod = *s;
            s += 1;
        }
        if (s < end && *s >= '0' && *s <= '9')
        {
            while (s < end && *s >= '0' && *s <= '9')
            {
                idx = idx < 100u ? idx * 10u + (uint32_t)(*s - '0') : 100u;
                s += 1;
            }
            ok = idx < n_ops;
        }
        else if (s < end && *s == '[')
        {
            const char* const name_s = s + 1;
            const char* e = name_s;
            while (e < end && *e != ']')
            {
                e += 1;
            }
            const size_t len = (size_t)(e - name_s);
            bool found = false;
            if (e < end && *e == ']' && len > 0u)
            {
                for (uint32_t i = 0u; !found && i < n_ops; i += 1u)
                {
                    const uint32_t nid = ops[i].name_id;
                    const uint8_t* const ptr = nid != 0u ? wf_ident_ptr(eng, nid) : NULL;
                    if (ptr != NULL && eng->ident_str_len[nid] == len && memcmp(ptr, name_s, len) == 0)
                    {
                        idx = i;
                        found = true;
                    }
                }
            }
            s = (e < end && *e == ']') ? e + 1 : e;
            ok = found;
        }
        else
        {
            ok = false;
        }
    }
    if (ok)
    {
        *sp = s;
        *out_idx = (uint8_t)idx;
        *out_mod = mod;
    }
    return ok;
}

// Parses a signed integer literal (decimal, 0x, 0b, 0-octal) stopping at delimiter characters.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_int_cold(const char** sp, const char* end, bool* out_neg, uint64_t* out_mag)
{
    const char* s = *sp;
    bool neg = false;
    uint64_t mag = 0u;
    uint32_t digits = 0u;
    bool ok = s < end;
    if (ok && *s == '-')
    {
        neg = true;
        s += 1;
    }
    else if (ok && *s == '+')
    {
        s += 1;
    }
    uint64_t base = 10u;
    if (ok && s + 1 < end && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
    {
        base = 16u;
        s += 2;
    }
    else if (ok && s + 1 < end && s[0] == '0' && (s[1] == 'b' || s[1] == 'B'))
    {
        base = 2u;
        s += 2;
    }
    else if (ok && s + 1 < end && s[0] == '0' && s[1] >= '0' && s[1] <= '9')
    {
        base = 8u;
        s += 1;
    }
    while (ok && s < end && *s != ' ' && *s != '\t' && *s != ',' && *s != '(' && *s != ')')
    {
        uint64_t d = 99u;
        if (*s >= '0' && *s <= '9')
        {
            d = (uint64_t)(*s - '0');
        }
        else if (*s >= 'a' && *s <= 'f')
        {
            d = (uint64_t)(*s - 'a') + 10u;
        }
        else if (*s >= 'A' && *s <= 'F')
        {
            d = (uint64_t)(*s - 'A') + 10u;
        }
        ok = d < base && mag <= (UINT64_MAX - d) / base;
        mag = ok ? mag * base + d : mag;
        digits += 1u;
        s += 1;
    }
    ok = ok && digits > 0u;
    if (ok)
    {
        *sp = s;
        *out_neg = neg;
        *out_mag = mag;
    }
    return ok;
}

// Effective register width (0..3) of an operand of C class CLS with modifier MOD; NO_WIDTH if invalid or reads undefined upper bits.
BUSTER_WF_PRESERVE_COLD
static uint8_t wf_asm_ext_reg_width_cold(uint32_t cls, char mod, bool allow_q_on_32)
{
    uint8_t w = BUSTER_WF_AEXT_NO_WIDTH;
    if (mod == 0)
    {
        w = cls <= 3u ? (uint8_t)cls : BUSTER_WF_AEXT_NO_WIDTH;
    }
    else if (mod == 'b')
    {
        w = cls <= 3u ? 0u : BUSTER_WF_AEXT_NO_WIDTH;
    }
    else if (mod == 'w')
    {
        w = (cls >= 1u && cls <= 3u) ? 1u : BUSTER_WF_AEXT_NO_WIDTH;
    }
    else if (mod == 'k')
    {
        w = (cls >= 2u && cls <= 3u) ? 2u : BUSTER_WF_AEXT_NO_WIDTH;
    }
    else if (mod == 'q')
    {
        w = (cls == 3u || (allow_q_on_32 && cls == 2u)) ? 3u : BUSTER_WF_AEXT_NO_WIDTH;
    }
    return w;
}

// Canonical register-slot index for operand IDX (maps tied inputs to their output's index).
static inline uint8_t wf_asm_ext_canon_op(const WfAsmExtPlan* plan, uint8_t idx)
{
    return plan->op[idx].tied ? (uint8_t)plan->op[idx].tie : idx;
}

// Parses the source operand of a LEA instruction: `[disp](base, index, scale)`, bare `disp`, or `"m"` memory operand `%N`/`%[name]`.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_lea_src_cold(WfEngine* eng, const WfAsmOp* ops, WfAsmExtPlan* plan, const char** sp, const char* end, uint8_t dst_w, WfAsmExtArg* out)
{
    const char* s = *sp;
    wf_asm_ext_skip_hws(&s, end);
    memset(out, 0, sizeof(*out));
    bool ok = s < end;
    bool has_disp = false;
    int64_t disp = 0;

    // Case 1: bare `%[m]` or `%N` (without parens) -> memory operand, OR `%c[d](...)` / `%c[d]` displacement.
    if (ok && *s == '%')
    {
        const char* saved = s;
        uint8_t idx = 0u;
        char mod = 0;
        ok = wf_asm_ext_parse_opref_cold(eng, ops, plan->n_ops, &s, end, &idx, &mod);
        if (ok && mod == 'c')
        {
            const WfAsmExtOperand* const op = &plan->op[idx];
            ok = idx >= plan->n_outs && !op->tied && (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u && op->has_const &&
                 wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, true, &disp);
            if (ok)
            {
                plan->op[idx].kind = WF_AEXT_KIND_IMM;
                plan->op[idx].read_used = true;
                has_disp = true;
            }
        }
        else if (ok)
        {
            // Must be a memory operand (`"m"`/`"o"`), never a bare register operand!
            wf_asm_ext_skip_hws(&s, end);
            const WfAsmExtOperand* const op = &plan->op[idx];
            ok = (s < end && *s == ',') && mod == 0 && op->set == BUSTER_WF_AEXT_SET_MEM && op->is_lval;
            if (ok)
            {
                plan->op[idx].kind = WF_AEXT_KIND_MEM;
                plan->op[idx].read_used = true;
                out->kind = WF_AEXT_ARG_MEM;
                out->op_idx = idx;
                out->width = dst_w;
                *sp = s;
            }
            else
            {
                s = saved;
                ok = false;
            }
        }
    }
    else if (ok && *s != '(')
    {
        // Optional integer literal displacement (signed 32-bit).
        bool neg = false;
        uint64_t mag = 0u;
        ok = wf_asm_ext_parse_int_cold(&s, end, &neg, &mag);
        if (ok)
        {
            ok = neg ? mag <= UINT64_C(0x80000000) : mag <= UINT64_C(0x7fffffff);
            disp = neg ? (int64_t)(0u - mag) : (int64_t)mag;
            has_disp = ok;
        }
    }

    if (ok && out->kind != WF_AEXT_ARG_MEM)
    {
        wf_asm_ext_skip_hws(&s, end);
        out->kind = WF_AEXT_ARG_LEA_ADDR;
        out->imm = disp;
        out->has_disp = has_disp;
        out->addr_width = 3u;
        if (s < end && *s == '(')
        {
            s += 1;
            wf_asm_ext_skip_hws(&s, end);
            uint8_t base_w = BUSTER_WF_AEXT_NO_WIDTH;
            uint8_t index_w = BUSTER_WF_AEXT_NO_WIDTH;
            const bool allow_q_on_32 = dst_w <= 2u;
            if (s < end && *s != ',' && *s != ')')
            {
                uint8_t bidx = 0u;
                char bmod = 0;
                ok = wf_asm_ext_parse_opref_cold(eng, ops, plan->n_ops, &s, end, &bidx, &bmod);
                if (ok)
                {
                    const WfAsmExtOperand* const bop = &plan->op[bidx];
                    const uint8_t bcanon = wf_asm_ext_canon_op(plan, bidx);
                    const bool b_defined = bcanon >= plan->n_outs || ops[bcanon].is_rw || plan->op[bcanon].has_tie_in || plan->op[bcanon].written;
                    base_w = wf_asm_ext_reg_width_cold(bop->cls, bmod, allow_q_on_32);
                    ok = b_defined && (base_w == 2u || base_w == 3u) && (bop->tied || (bop->set & BUSTER_WF_AEXT_SET_REG) != 0u);
                    if (ok)
                    {
                        if (!bop->tied)
                        {
                            plan->op[bidx].kind = WF_AEXT_KIND_REG;
                        }
                        plan->op[bidx].read_used = true;
                        out->has_base = true;
                        out->base_op = bcanon;
                    }
                }
                wf_asm_ext_skip_hws(&s, end);
            }
            if (ok && s < end && *s == ',')
            {
                s += 1;
                wf_asm_ext_skip_hws(&s, end);
                uint8_t iidx = 0u;
                char imod = 0;
                ok = wf_asm_ext_parse_opref_cold(eng, ops, plan->n_ops, &s, end, &iidx, &imod);
                if (ok)
                {
                    const WfAsmExtOperand* const iop = &plan->op[iidx];
                    const uint8_t icanon = wf_asm_ext_canon_op(plan, iidx);
                    const bool i_defined = icanon >= plan->n_outs || ops[icanon].is_rw || plan->op[icanon].has_tie_in || plan->op[icanon].written;
                    index_w = wf_asm_ext_reg_width_cold(iop->cls, imod, allow_q_on_32);
                    ok = i_defined && (index_w == 2u || index_w == 3u) && (iop->tied || (iop->set & BUSTER_WF_AEXT_SET_REG) != 0u);
                    if (ok)
                    {
                        if (!iop->tied)
                        {
                            plan->op[iidx].kind = WF_AEXT_KIND_REG;
                        }
                        plan->op[iidx].read_used = true;
                        out->has_index = true;
                        out->index_op = icanon;
                    }
                }
                wf_asm_ext_skip_hws(&s, end);
                if (ok && s < end && *s == ',')
                {
                    s += 1;
                    wf_asm_ext_skip_hws(&s, end);
                    bool sneg = false;
                    uint64_t smag = 0u;
                    ok = wf_asm_ext_parse_int_cold(&s, end, &sneg, &smag) && !sneg && (smag == 1u || smag == 2u || smag == 4u || smag == 8u);
                    if (ok)
                    {
                        out->scale_log2 = smag == 1u ? 0u : (smag == 2u ? 1u : (smag == 4u ? 2u : 3u));
                    }
                    wf_asm_ext_skip_hws(&s, end);
                }
            }
            ok = ok && s < end && *s == ')' && (out->has_base || out->has_index);
            if (ok)
            {
                s += 1;
                if (out->has_base && out->has_index)
                {
                    ok = base_w == index_w;
                    out->addr_width = base_w;
                }
                else
                {
                    out->addr_width = out->has_base ? base_w : index_w;
                }
            }
        }
        else
        {
            // Bare displacement (no parens): must have had a displacement!
            ok = has_disp;
        }
        if (ok)
        {
            *sp = s;
        }
    }
    return ok;
}

// Parses a single LEA instruction from [stmt_s, stmt_e) into INSN.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_lea_insn_cold(WfEngine* eng, const WfAsmOp* ops, WfAsmExtPlan* plan, const char* stmt_s, const char* stmt_e, WfAsmExtInsn* insn)
{
    memset(insn, 0, sizeof(*insn));
    const char* s = stmt_s;
    wf_asm_ext_skip_hws(&s, stmt_e);
    char m[8];
    uint32_t mlen = 0u;
    while (s < stmt_e && *s != ' ' && *s != '\t' && mlen < sizeof(m) - 1u)
    {
        const char ch = *s;
        m[mlen++] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + ('a' - 'A')) : ch;
        s += 1;
    }
    m[mlen] = 0;
    uint8_t suffix_w = BUSTER_WF_AEXT_NO_WIDTH;
    bool ok = s < stmt_e && (*s == ' ' || *s == '\t');
    if (ok)
    {
        if (strcmp(m, "lea") == 0)
        {
            suffix_w = BUSTER_WF_AEXT_NO_WIDTH;
        }
        else if (strcmp(m, "leaw") == 0)
        {
            suffix_w = 1u;
        }
        else if (strcmp(m, "leal") == 0)
        {
            suffix_w = 2u;
        }
        else if (strcmp(m, "leaq") == 0)
        {
            suffix_w = 3u;
        }
        else
        {
            ok = false;
        }
    }
    // Locate top-level comma separating source and destination (outside parentheses).
    const char* comma = NULL;
    if (ok)
    {
        wf_asm_ext_skip_hws(&s, stmt_e);
        int32_t depth = 0;
        for (const char* p = s; p < stmt_e; p += 1)
        {
            if (*p == '(')
            {
                depth += 1;
            }
            else if (*p == ')')
            {
                depth -= 1;
            }
            else if (*p == ',' && depth == 0)
            {
                if (comma != NULL)
                {
                    ok = false;
                    break;
                }
                comma = p;
            }
        }
        ok = ok && depth == 0 && comma != NULL;
    }
    // Parse destination first so we know dst_w for address-operand %q validation.
    uint8_t dst_idx = 0u;
    char dst_mod = 0;
    uint8_t dst_w = BUSTER_WF_AEXT_NO_WIDTH;
    if (ok)
    {
        const char* ds = comma + 1;
        wf_asm_ext_skip_hws(&ds, stmt_e);
        ok = wf_asm_ext_parse_opref_cold(eng, ops, plan->n_ops, &ds, stmt_e, &dst_idx, &dst_mod);
        wf_asm_ext_skip_hws(&ds, stmt_e);
        ok = ok && ds == stmt_e && dst_mod != 'c' && dst_mod != 'b';
        if (ok)
        {
            const uint8_t canon_dst = wf_asm_ext_canon_op(plan, dst_idx);
            const WfAsmExtOperand* const dop = &plan->op[canon_dst];
            dst_w = wf_asm_ext_reg_width_cold(plan->op[dst_idx].cls, dst_mod, false);
            ok = canon_dst < plan->n_outs && (dop->set & BUSTER_WF_AEXT_SET_REG) != 0u && (dst_w >= 1u && dst_w <= 3u) &&
                 (suffix_w == BUSTER_WF_AEXT_NO_WIDTH || dst_w == suffix_w);
            if (ok)
            {
                plan->op[canon_dst].kind = WF_AEXT_KIND_REG;
                plan->op[canon_dst].written = true;
                insn->op = WF_AEXT_OP_LEA;
                insn->width = dst_w;
                insn->dst.kind = WF_AEXT_ARG_REG;
                insn->dst.op_idx = canon_dst;
                insn->dst.width = dst_w;
                insn->dst.mod = dst_mod;
            }
        }
    }
    // Parse source addressing mode or memory operand up to COMMA.
    if (ok)
    {
        const char* ss = s;
        ok = wf_asm_ext_parse_lea_src_cold(eng, ops, plan, &ss, comma + 1, dst_w, &insn->src);
        wf_asm_ext_skip_hws(&ss, stmt_e);
        ok = ok && ss == comma;
    }
    return ok;
}

// Allocates physical GP registers for all operands in PLAN, enforcing clobbers, fixed registers, ties, and strict early-clobber non-aliasing.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_alloc_regs_cold(WfAsmExtPlan* plan, const WfAsmOp* ops)
{
    static const uint8_t order[14] = {
        WF_REG_RAX, WF_REG_RCX, WF_REG_RDX, WF_REG_RSI, WF_REG_RDI, WF_REG_R8, WF_REG_R9,
        WF_REG_R10, WF_REG_R11, WF_REG_RBX, WF_REG_R12, WF_REG_R13, WF_REG_R14, WF_REG_R15,
    };
    const uint16_t avail = (uint16_t)(BUSTER_WF_AEXT_ALL_REGS & (uint16_t)~plan->clob_mask);
    uint16_t out_used = 0u;
    uint16_t in_used = 0u;
    uint16_t all_used = 0u;
    bool ok = true;

    // 1. Validate fixed registers against clobbers and pairwise conflicts.
    for (uint32_t i = 0u; ok && i < plan->n_ops; i += 1u)
    {
        WfAsmExtOperand* const op = &plan->op[i];
        if (op->kind != WF_AEXT_KIND_REG || op->tied)
        {
            continue;
        }
        if (op->fixed_reg != BUSTER_WF_AEXT_NO_REG)
        {
            const uint16_t bit = (uint16_t)(1u << op->fixed_reg);
            ok = (avail & bit) != 0u;
            if (ok && i < plan->n_outs)
            {
                ok = (out_used & bit) == 0u;
                out_used |= bit;
            }
            else if (ok)
            {
                ok = (in_used & bit) == 0u;
                in_used |= bit;
            }
            op->phys_reg = op->fixed_reg;
            all_used |= bit;
        }
    }
    // Check fixed-register overlap between outputs and untied inputs.
    for (uint32_t i = 0u; ok && i < plan->n_outs; i += 1u)
    {
        const WfAsmExtOperand* const out = &plan->op[i];
        if (out->kind != WF_AEXT_KIND_REG || out->fixed_reg == BUSTER_WF_AEXT_NO_REG)
        {
            continue;
        }
        for (uint32_t j = plan->n_outs; ok && j < plan->n_ops; j += 1u)
        {
            const WfAsmExtOperand* const in = &plan->op[j];
            if (in->kind == WF_AEXT_KIND_REG && !in->tied && in->fixed_reg == out->fixed_reg)
            {
                // Early-clobber, read-write, or already-tied outputs can never share a fixed register with an untied input.
                ok = !out->early && !ops[i].is_rw && !out->has_tie_in && plan->n_insns == 1u;
            }
        }
    }

    // 2. Assign non-fixed register operands and memory address registers in most-constrained-first passes:
    // pass 0: mask popcount <= 4 ("Q"), pass 1: mask popcount <= 6 ("R"), pass 2: general regs and memory addresses.
    for (uint32_t pass = 0u; ok && pass < 3u; pass += 1u)
    {
        for (uint32_t i = 0u; ok && i < plan->n_ops; i += 1u)
        {
            WfAsmExtOperand* const op = &plan->op[i];
            if (op->phys_reg != BUSTER_WF_AEXT_NO_REG || op->tied || (op->kind != WF_AEXT_KIND_REG && op->kind != WF_AEXT_KIND_MEM))
            {
                continue;
            }
            const uint16_t mask = op->kind == WF_AEXT_KIND_MEM ? BUSTER_WF_AEXT_ALL_REGS : op->reg_mask;
            const uint32_t pc = (uint32_t)__builtin_popcount((unsigned)mask);
            const bool in_pass = pass == 0u ? pc <= 4u : (pass == 1u ? pc <= 6u : true);
            if (!in_pass)
            {
                continue;
            }
            const uint16_t cand = (uint16_t)(avail & mask & (uint16_t)~all_used);
            uint8_t picked = BUSTER_WF_AEXT_NO_REG;
            for (uint32_t k = 0u; k < 14u && picked == BUSTER_WF_AEXT_NO_REG; k += 1u)
            {
                if ((cand & (uint16_t)(1u << order[k])) != 0u)
                {
                    picked = order[k];
                }
            }
            // For a single-instruction non-early output, fall back to reusing a compatible untied input register only if no fresh reg remains.
            if (picked == BUSTER_WF_AEXT_NO_REG && i < plan->n_outs && op->kind == WF_AEXT_KIND_REG && !op->early && !ops[i].is_rw && !op->has_tie_in &&
                plan->n_insns == 1u)
            {
                const uint16_t reuse = (uint16_t)(avail & mask & (uint16_t)~out_used);
                for (uint32_t k = 0u; k < 14u && picked == BUSTER_WF_AEXT_NO_REG; k += 1u)
                {
                    if ((reuse & (uint16_t)(1u << order[k])) != 0u)
                    {
                        picked = order[k];
                    }
                }
            }
            ok = picked != BUSTER_WF_AEXT_NO_REG;
            if (ok)
            {
                op->phys_reg = picked;
                const uint16_t bit = (uint16_t)(1u << picked);
                all_used |= bit;
                if (i < plan->n_outs)
                {
                    out_used |= bit;
                }
                else
                {
                    in_used |= bit;
                }
            }
        }
    }

    // 3. Propagate tied inputs and verify strict post-conditions.
    for (uint32_t j = plan->n_outs; ok && j < plan->n_ops; j += 1u)
    {
        if (plan->op[j].tied)
        {
            plan->op[j].phys_reg = plan->op[plan->op[j].tie].phys_reg;
            plan->op[j].kind = plan->op[plan->op[j].tie].kind;
        }
    }
    for (uint32_t i = 0u; ok && i < plan->n_outs; i += 1u)
    {
        const WfAsmExtOperand* const out = &plan->op[i];
        if (out->kind != WF_AEXT_KIND_REG && out->kind != WF_AEXT_KIND_MEM)
        {
            continue;
        }
        for (uint32_t k = i + 1u; ok && k < plan->n_outs; k += 1u)
        {
            if (plan->op[k].kind == WF_AEXT_KIND_REG || plan->op[k].kind == WF_AEXT_KIND_MEM)
            {
                ok = out->phys_reg != plan->op[k].phys_reg;
            }
        }
        if (ok && out->early)
        {
            for (uint32_t j = plan->n_outs; ok && j < plan->n_ops; j += 1u)
            {
                const WfAsmExtOperand* const in = &plan->op[j];
                if (!in->tied && (in->kind == WF_AEXT_KIND_REG || in->kind == WF_AEXT_KIND_MEM))
                {
                    ok = out->phys_reg != in->phys_reg;
                }
            }
        }
    }
    plan->used_callee_mask = (uint16_t)(all_used & BUSTER_WF_AEXT_CALLEE_REGS);
    return ok;
}

// Parses and validates an extended asm statement into PLAN (shared by -O0 and B1).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_cold(WfEngine* eng, const char* tmpl_raw, uint32_t tlen, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, uint16_t clob_mask,
                                  uint32_t clob_flags, WfAsmExtPlan* plan)
{
    memset(plan, 0, sizeof(*plan));
    plan->n_outs = n_outs;
    plan->n_ops = n_ops;
    plan->clob_mask = clob_mask;
    plan->clob_flags = clob_flags;
    bool ok = n_outs > 0u && n_ops <= BUSTER_WF_AEXT_MAX_OPS && tlen > 0u;

    // 1. Reject duplicate symbolic operand names.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        for (uint32_t j = i + 1u; ok && ops[i].name_id != 0u && j < n_ops; j += 1u)
        {
            ok = ops[j].name_id != ops[i].name_id;
        }
    }

    // 2. Parse constraints and infer operand types.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        WfAsmExtOperand* const op = &plan->op[i];
        ok = wf_asm_ext_parse_constr_cold(eng, ops, n_outs, &ops[i], op);
        if (ok)
        {
            uint8_t kind = 0u;
            const uint32_t id = wf_empty_asm_ident_cold(eng, &ops[i], &kind);
            op->reg_var = id != 0u && wf_local_asm_reg_cold(eng, id) != 0u;
            const WfExprInfo x = wf_infer_expr_type_cold(eng, ops[i].expr_s, ops[i].expr_e, NULL);
            const bool is_fn = x.category == WF_CAT_FUNCTION;
            op->raw_ty = is_fn ? wf_type_value(eng, x.type).word : x.type.word;
            op->is_lval = x.category == WF_CAT_LVALUE;
            uint32_t ty = wf_ty_unatomic(eng, op->raw_ty);
            if ((ty & BUSTER_WF_TY_ARRAY) != 0u && !ops[i].is_out && op->set != BUSTER_WF_AEXT_SET_MEM)
            {
                ty = wf_ty_decay_array(eng, ty);
            }
            op->ty = ty;
            op->cls = wf_asm_type_class(wf_ty_strip_bitfield(ty));
            ok = !op->reg_var && !wf_ty_is_bitfield(op->raw_ty);
            if (ok && ops[i].is_out)
            {
                const bool writable = op->is_lval && (wf_type_own_quals(eng, x.type.code) & BUSTER_WF_TYPE_CONST) == 0u;
                ok = writable && (op->raw_ty & BUSTER_WF_TY_ARRAY) == 0u && op->cls <= 3u;
            }
            else if (ok)
            {
                if (op->set == BUSTER_WF_AEXT_SET_MEM)
                {
                    ok = op->is_lval && !is_fn;
                }
                else
                {
                    ok = op->cls <= 3u;
                }
                if (ok && !op->tied && (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u)
                {
                    op->has_const = wf_asm_ext_const_cold(eng, &ops[i], &op->const_val, &op->const_ty);
                }
            }
        }
    }

    // 3. Validate ties (inputs tied to outputs).
    for (uint32_t j = n_outs; ok && j < n_ops; j += 1u)
    {
        if (plan->op[j].tied)
        {
            const uint32_t oidx = plan->op[j].tie;
            WfAsmExtOperand* const out = &plan->op[oidx];
            ok = oidx < n_outs && !ops[oidx].is_rw && !out->has_tie_in && (out->set & BUSTER_WF_AEXT_SET_REG) != 0u && plan->op[j].cls <= out->cls;
            if (ok)
            {
                out->has_tie_in = true;
                out->tie = j;
            }
        }
    }

    // 4. Split raw template by ';' and '\n' into instructions; Commit 1 (#6802) accepts 1-instruction LEA.
    const char* p = tmpl_raw;
    const char* const tend = tmpl_raw + tlen;
    while (ok && p < tend)
    {
        while (p < tend && (*p == ' ' || *p == '\t' || *p == ';' || *p == '\n' || *p == '\r'))
        {
            p += 1;
        }
        if (p >= tend)
        {
            break;
        }
        const char* const stmt_s = p;
        while (p < tend && *p != ';' && *p != '\n' && *p != '\r')
        {
            p += 1;
        }
        const char* stmt_e = p;
        while (stmt_e > stmt_s && (stmt_e[-1] == ' ' || stmt_e[-1] == '\t'))
        {
            stmt_e -= 1;
        }
        ok = plan->n_insns == 0u && wf_asm_ext_parse_lea_insn_cold(eng, ops, plan, stmt_s, stmt_e, &plan->insn[0]);
        if (ok)
        {
            plan->n_insns = 1u;
        }
    }
    ok = ok && plan->n_insns == 1u;

    // 5. Ensure all outputs are written and classify any unreferenced operands; then allocate registers.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        WfAsmExtOperand* const op = &plan->op[i];
        if (i < n_outs)
        {
            ok = op->written && op->kind == WF_AEXT_KIND_REG;
        }
        else if (!op->tied && op->kind == WF_AEXT_KIND_NONE)
        {
            // An unreferenced input must still satisfy its constraint (e.g. constant for "i", lvalue for "m").
            if ((op->set & BUSTER_WF_AEXT_SET_REG) != 0u)
            {
                op->kind = WF_AEXT_KIND_REG;
            }
            else if ((op->set & BUSTER_WF_AEXT_SET_MEM) != 0u)
            {
                ok = op->is_lval;
                op->kind = WF_AEXT_KIND_MEM;
            }
            else
            {
                int64_t dummy = 0;
                ok = op->has_const && wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, false, &dummy);
                op->kind = WF_AEXT_KIND_IMM;
            }
        }
    }
    if (ok)
    {
        ok = wf_asm_ext_alloc_regs_cold(plan, ops);
    }
    return ok;
}

// Appends a ModRM + optional SIB + displacement for addressing mode [base + index*scale + disp] or [reg].
BUSTER_WF_PRESERVE_COLD
static void wf_asm_ext_encode_mem_cold(uint8_t* buf, uint32_t* len, uint8_t reg_field, bool has_base, uint8_t base, bool has_index, uint8_t index,
                                       uint8_t scale_log2, int32_t disp)
{
    uint32_t n = *len;
    const uint8_t r3 = (uint8_t)((reg_field & 7u) << 3);
    if (!has_base && !has_index)
    {
        // Absolute disp32 in 64-bit mode: ModRM(00, reg, 4) + SIB(00, 4, 5) + disp32.
        buf[n++] = (uint8_t)(r3 | 4u);
        buf[n++] = 0x25u;
        memcpy(buf + n, &disp, 4u);
        n += 4u;
    }
    else if (!has_base && has_index)
    {
        // disp32(,index,scale): ModRM(00, reg, 4) + SIB(scale, index&7, 5) + disp32.
        buf[n++] = (uint8_t)(r3 | 4u);
        buf[n++] = (uint8_t)((scale_log2 << 6) | ((index & 7u) << 3) | 5u);
        memcpy(buf + n, &disp, 4u);
        n += 4u;
    }
    else
    {
        const uint8_t b3 = base & 7u;
        uint8_t mod = 2u;
        if (disp == 0 && b3 != 5u)
        {
            mod = 0u;
        }
        else if (disp >= -128 && disp <= 127)
        {
            mod = 1u;
        }
        if (has_index)
        {
            buf[n++] = (uint8_t)((mod << 6) | r3 | 4u);
            buf[n++] = (uint8_t)((scale_log2 << 6) | ((index & 7u) << 3) | b3);
        }
        else if (b3 == 4u)
        {
            buf[n++] = (uint8_t)((mod << 6) | r3 | 4u);
            buf[n++] = 0x24u;
        }
        else
        {
            buf[n++] = (uint8_t)((mod << 6) | r3 | b3);
        }
        if (mod == 1u)
        {
            buf[n++] = (uint8_t)(int8_t)disp;
        }
        else if (mod == 2u)
        {
            memcpy(buf + n, &disp, 4u);
            n += 4u;
        }
    }
    *len = n;
}

// Emits an x86-64 LEA instruction for INSN using allocated physical registers in PLAN.
BUSTER_WF_PRESERVE_COLD
static void wf_asm_ext_emit_lea_cold(WfEngine* eng, const WfAsmExtPlan* plan, const WfAsmExtInsn* insn)
{
    uint8_t buf[16];
    uint32_t n = 0u;
    const uint8_t dst = plan->op[insn->dst.op_idx].phys_reg;
    const uint8_t dst_w = insn->width;
    bool has_base = false;
    bool has_index = false;
    uint8_t base = 0u;
    uint8_t index = 0u;
    uint8_t scale = 0u;
    int32_t disp = 0;
    uint8_t addr_w = 3u;

    if (insn->src.kind == WF_AEXT_ARG_MEM)
    {
        has_base = true;
        base = plan->op[insn->src.op_idx].phys_reg;
    }
    else
    {
        has_base = insn->src.has_base;
        has_index = insn->src.has_index;
        base = has_base ? plan->op[insn->src.base_op].phys_reg : 0u;
        index = has_index ? plan->op[insn->src.index_op].phys_reg : 0u;
        scale = insn->src.scale_log2;
        disp = (int32_t)insn->src.imm;
        addr_w = insn->src.addr_width;
    }
    if (addr_w == 2u)
    {
        buf[n++] = 0x67u;
    }
    if (dst_w == 1u)
    {
        buf[n++] = 0x66u;
    }
    uint8_t rex = 0x40u;
    if (dst_w == 3u)
    {
        rex |= 0x08u;
    }
    if ((dst & 8u) != 0u)
    {
        rex |= 0x04u;
    }
    if (has_index && (index & 8u) != 0u)
    {
        rex |= 0x02u;
    }
    if (has_base && (base & 8u) != 0u)
    {
        rex |= 0x01u;
    }
    if (rex != 0x40u)
    {
        buf[n++] = rex;
    }
    buf[n++] = 0x8Du;
    wf_asm_ext_encode_mem_cold(buf, &n, dst, has_base, base, has_index, index, scale, disp);
    wf_emit_raw_cold(eng, buf, n);
}

// Lowers a validated extended asm statement at -O0. Preserves all callee-saved / live local registers via frame slots.
BUSTER_WF_PRESERVE_COLD
static bool wf_lower_ext_asm_cold(WfEngine* eng, const char* tmpl_raw, uint32_t tlen, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, uint32_t clob_s,
                                  uint32_t clob_e)
{
    uint16_t clob_mask = 0u;
    uint32_t clob_flags = 0u;
    WfAsmExtPlan plan;
    bool ok = wf_asm_ext_parse_clobbers_cold(eng, eng->tile->kind, clob_s, clob_e, &clob_mask, &clob_flags) &&
              wf_asm_ext_parse_cold(eng, tmpl_raw, tlen, ops, n_outs, n_ops, clob_mask, clob_flags, &plan);

    WfVal place[BUSTER_WF_AEXT_MAX_OPS] = { 0 };
    int32_t addr_slot[BUSTER_WF_AEXT_MAX_OPS] = { 0 };
    int32_t val_slot[BUSTER_WF_AEXT_MAX_OPS] = { 0 };
    WfAsmObject mem_obj[BUSTER_WF_AEXT_MAX_OPS];
    int32_t cs_slot[16] = { 0 };
    memset(mem_obj, 0, sizeof(mem_obj));

    if (ok)
    {
        // 1. Evaluate outputs' lvalues in order; load +r inputs.
        for (uint32_t i = 0u; ok && i < n_outs; i += 1u)
        {
            uint8_t kind = 0u;
            const uint32_t id = wf_empty_asm_ident_cold(eng, &ops[i], &kind);
            const WfVal lv = wf_lower_expr_slice_ex(eng, ops[i].expr_s, ops[i].expr_e, WF_REG_RAX, BUSTER_WF_LIVE_PLACE);
            ok = wf_val_is_lval(lv) || (id != 0u && wf_bind_is_local_reg(eng->binds[id]));
            place[i] = lv;
            if (ok && wf_val_is_lval(lv) && !wf_val_is_stack(lv))
            {
                addr_slot[i] = wf_frame_sub(eng, 8u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_val_reg(lv), WF_REG_RBP, 0u, 0u, addr_slot[i]));
            }
            if (ok && ops[i].is_rw && plan.op[i].kind == WF_AEXT_KIND_REG)
            {
                wf_emit_load_lval(eng, lv, WF_REG_RAX);
                if (plan.op[i].cls < 3u)
                {
                    const uint32_t op_zx = plan.op[i].cls == 0u ? WF_MOP_MOVZX8_RR : (plan.op[i].cls == 1u ? WF_MOP_MOVZX16_RR : WF_MOP_MOV_RR);
                    wf_emit_mop_fast(eng, wf_mop_pack(op_zx, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                }
                val_slot[i] = wf_frame_sub(eng, 8u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, val_slot[i]));
            }
        }

        // 2. Evaluate inputs in order: register values or memory addresses into frame slots.
        for (uint32_t j = n_outs; ok && j < n_ops; j += 1u)
        {
            const WfAsmExtOperand* const op = &plan.op[j];
            if (op->kind == WF_AEXT_KIND_IMM)
            {
                continue;
            }
            if (op->kind == WF_AEXT_KIND_MEM)
            {
                mem_obj[j] = wf_asm_load_mem_addr_cold(eng, ops[j].expr_s, ops[j].expr_e, WF_REG_R11);
                val_slot[j] = wf_frame_sub(eng, 8u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, val_slot[j]));
            }
            else if (op->kind == WF_AEXT_KIND_REG)
            {
                const WfVal iv = wf_lower_expr_slice_ex(eng, ops[j].expr_s, ops[j].expr_e, WF_REG_RAX, 0u);
                wf_emit_load_lval(eng, iv, WF_REG_RAX);
                if (op->cls < 3u)
                {
                    const uint32_t op_zx = op->cls == 0u ? WF_MOP_MOVZX8_RR : (op->cls == 1u ? WF_MOP_MOVZX16_RR : WF_MOP_MOV_RR);
                    wf_emit_mop_fast(eng, wf_mop_pack(op_zx, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                }
                const uint32_t target = op->tied ? op->tie : j;
                val_slot[target] = wf_frame_sub(eng, 8u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, val_slot[target]));
            }
        }

        // 3. Save any callee-saved registers used by the asm into frame slots (keeps live -O0 locals and .eh_frame intact).
        if (ok)
        {
            for (uint8_t r = 0u; r < 16u; r += 1u)
            {
                if ((plan.used_callee_mask & (uint16_t)(1u << r)) != 0u)
                {
                    cs_slot[r] = wf_frame_sub(eng, 8u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, r, WF_REG_RBP, 0u, 0u, cs_slot[r]));
                }
            }

            // 4. Load all active input values (including +r / tied outputs) and memory addresses into their allocated registers.
            for (uint32_t i = 0u; i < n_ops; i += 1u)
            {
                if (plan.op[i].tied || val_slot[i] == 0)
                {
                    continue;
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, plan.op[i].phys_reg, WF_REG_RBP, 0u, 0u, val_slot[i]));
            }

            // 5. Emit the template instruction(s).
            for (uint32_t k = 0u; k < plan.n_insns; k += 1u)
            {
                if (plan.insn[k].op == WF_AEXT_OP_LEA)
                {
                    wf_asm_ext_emit_lea_cold(eng, &plan, &plan.insn[k]);
                }
            }

            // 6. Capture output register values into frame slots.
            int32_t out_slot[BUSTER_WF_AEXT_MAX_OPS] = { 0 };
            for (uint32_t i = 0u; i < n_outs; i += 1u)
            {
                if (plan.op[i].kind == WF_AEXT_KIND_REG)
                {
                    out_slot[i] = wf_frame_sub(eng, 8u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, plan.op[i].phys_reg, WF_REG_RBP, 0u, 0u, out_slot[i]));
                }
            }

            // 7. Restore callee-saved registers before writing C lvalues.
            for (uint8_t r = 0u; r < 16u; r += 1u)
            {
                if (cs_slot[r] != 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, r, WF_REG_RBP, 0u, 0u, cs_slot[r]));
                }
            }

            // 8. Reload any register-held memory objects and store outputs to their C lvalues in order.
            for (uint32_t j = n_outs; j < n_ops; j += 1u)
            {
                if (plan.op[j].kind == WF_AEXT_KIND_MEM)
                {
                    wf_asm_reload_object_cold(eng, mem_obj[j]);
                }
            }
            for (uint32_t i = 0u; i < n_outs; i += 1u)
            {
                if (plan.op[i].kind == WF_AEXT_KIND_REG)
                {
                    WfVal dst_place = place[i];
                    if (addr_slot[i] != 0)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, addr_slot[i]));
                        dst_place = (dst_place & ~UINT64_C(15)) | (uint64_t)WF_REG_R8;
                    }
                    const WfVal value = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, plan.op[i].ty, out_slot[i]);
                    (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, dst_place, value, WF_REG_RAX);
                }
            }
        }
    }
    return ok;
}
