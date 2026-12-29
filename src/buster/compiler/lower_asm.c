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
    WF_AEXT_OP_MOV = 2,
    WF_AEXT_OP_MOVZX = 3,
    WF_AEXT_OP_MOVSX = 4,
    WF_AEXT_OP_ADD = 5,
    WF_AEXT_OP_SUB = 6,
    WF_AEXT_OP_AND = 7,
    WF_AEXT_OP_OR = 8,
    WF_AEXT_OP_XOR = 9,
    WF_AEXT_OP_NEG = 10,
    WF_AEXT_OP_NOT = 11,
    WF_AEXT_OP_INC = 12,
    WF_AEXT_OP_DEC = 13,
    WF_AEXT_OP_SHL = 14,
    WF_AEXT_OP_SHR = 15,
    WF_AEXT_OP_SAR = 16,
    WF_AEXT_OP_IMUL = 17,
};

enum WfAsmExtArgKind
{
    WF_AEXT_ARG_NONE = 0,
    WF_AEXT_ARG_REG = 1,
    WF_AEXT_ARG_MEM = 2,
    WF_AEXT_ARG_IMM = 3,
    WF_AEXT_ARG_LEA_ADDR = 4,
    WF_AEXT_ARG_CL = 5,
};

typedef struct WfAsmExtFlagRow WfAsmExtFlagRow;
struct WfAsmExtFlagRow
{
    const char* name;
    uint8_t cc;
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
    uint8_t defined_bits;
    uint8_t first_write_insn;
    uint8_t last_read_insn;
    bool early;
    bool tied;
    bool has_tie_in;
    bool has_const;
    bool is_lval;
    bool reg_var;
    bool written;
    bool read_used;
    bool is_flag;
    bool is_volatile;
    bool is_atomic;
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
    bool is_movabs;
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
    bool has_flag_out;
    WfAsmExtOperand op[BUSTER_WF_AEXT_MAX_OPS];
    WfAsmExtInsn insn[BUSTER_WF_AEXT_MAX_INSNS];
};

// Matches the 28 GCC 16 / Clang 23 `=@cc<cond>` flag output names (excluding `pe`/`po`).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_flag_cc_cold(const char* constr, uint8_t* out_cc)
{
    static const WfAsmExtFlagRow rows[] = {
        { "o", 0x0u },  { "no", 0x1u },  { "b", 0x2u },   { "c", 0x2u },   { "nae", 0x2u }, { "ae", 0x3u },  { "nb", 0x3u },
        { "nc", 0x3u }, { "e", 0x4u },   { "z", 0x4u },   { "ne", 0x5u },  { "nz", 0x5u },  { "be", 0x6u },  { "na", 0x6u },
        { "a", 0x7u },  { "nbe", 0x7u }, { "s", 0x8u },   { "ns", 0x9u },  { "p", 0xAu },   { "np", 0xBu },  { "l", 0xCu },
        { "nge", 0xCu }, { "ge", 0xDu }, { "nl", 0xDu },  { "le", 0xEu },  { "ng", 0xEu },  { "g", 0xFu },   { "nle", 0xFu },
    };
    bool found = false;
    uint8_t cc = 0u;
    if (constr[0] == '=' && constr[1] == '@' && constr[2] == 'c' && constr[3] == 'c')
    {
        const char* const cond = constr + 4;
        const uint32_t count = (uint32_t)(sizeof(rows) / sizeof(rows[0]));
        for (uint32_t i = 0u; !found && i < count; i += 1u)
        {
            if (strcmp(cond, rows[i].name) == 0)
            {
                cc = rows[i].cc;
                found = true;
            }
        }
    }
    *out_cc = cc;
    return found;
}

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

// Checks whether integer constant CVAL of type CTY satisfies immediate constraint SET and fits the instruction immediate range.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_imm_fits_cold(uint32_t set, int64_t cval, uint32_t cty, uint8_t width, bool allow_imm64, bool is_shift, int64_t* out_imm)
{
    const uint32_t csz = wf_ty_size_log2(wf_ty_strip_bitfield(cty));
    const int64_t s = csz == 0u ? (int64_t)(int8_t)(uint8_t)cval
                                : (csz == 1u ? (int64_t)(int16_t)(uint16_t)cval
                                             : (csz == 2u ? (int64_t)(int32_t)(uint32_t)cval : cval));
    const bool fits_s32 = s >= (int64_t)INT32_MIN && s <= (int64_t)INT32_MAX;
    bool fits_insn = false;
    if (is_shift)
    {
        fits_insn = s >= 0 && s <= 255;
    }
    else if (width == 3u)
    {
        fits_insn = allow_imm64 || fits_s32;
    }
    else if (width == 2u)
    {
        fits_insn = s >= (int64_t)INT32_MIN && s <= (int64_t)UINT32_MAX;
    }
    else if (width == 1u)
    {
        fits_insn = s >= (int64_t)INT16_MIN && s <= (int64_t)UINT16_MAX;
    }
    else
    {
        fits_insn = s >= (int64_t)INT8_MIN && s <= (int64_t)UINT8_MAX;
    }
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
    const bool ok = fits_constr && fits_insn;
    if (ok)
    {
        *out_imm = s;
    }
    return ok;
}

// Checks whether a parsed integer literal (NEG, MAG) fits the immediate range for WIDTH / ALLOW_IMM64 / IS_SHIFT.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_lit_fits_cold(bool neg, uint64_t mag, uint8_t width, bool allow_imm64, bool is_shift, int64_t* out_imm)
{
    bool ok = false;
    int64_t val = 0;
    if (is_shift)
    {
        ok = !neg && mag <= 255u;
        val = (int64_t)mag;
    }
    else if (width == 3u)
    {
        if (allow_imm64)
        {
            ok = !neg || mag <= UINT64_C(0x8000000000000000);
            val = neg ? (int64_t)(0u - mag) : (int64_t)mag;
        }
        else
        {
            ok = neg ? mag <= UINT64_C(0x80000000) : mag <= UINT64_C(0x7fffffff);
            val = neg ? (int64_t)(0u - mag) : (int64_t)mag;
        }
    }
    else if (width == 2u)
    {
        ok = neg ? mag <= UINT64_C(0x80000000) : mag <= UINT64_C(0xffffffff);
        val = (int64_t)(int32_t)(neg ? (uint32_t)(0u - mag) : (uint32_t)mag);
    }
    else if (width == 1u)
    {
        ok = neg ? mag <= UINT64_C(0x8000) : mag <= UINT64_C(0xffff);
        val = (int64_t)(int16_t)(neg ? (uint16_t)(0u - mag) : (uint16_t)mag);
    }
    else
    {
        ok = neg ? mag <= UINT64_C(0x80) : mag <= UINT64_C(0xff);
        val = (int64_t)(int8_t)(neg ? (uint8_t)(0u - mag) : (uint8_t)mag);
    }
    if (ok)
    {
        *out_imm = val;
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
    out->first_write_insn = 0xFFu;
    out->last_read_insn = 0u;
    if (ok && op->is_out)
    {
        if (wf_asm_ext_flag_cc_cold(c, &out->flag_cc))
        {
            out->is_flag = true;
            out->kind = WF_AEXT_KIND_FLAG;
        }
        else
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

// Commits operand IDX to kind WANT_KIND, checking consistency with earlier uses.
static inline bool wf_asm_ext_commit_kind(WfAsmExtOperand* op, uint8_t want_kind)
{
    const bool ok = op->kind == WF_AEXT_KIND_NONE || op->kind == want_kind;
    if (ok)
    {
        op->kind = want_kind;
    }
    return ok;
}

// Records a read of operand IDX at instruction ordinal INSN_IDX and width W.
static inline bool wf_asm_ext_note_read(WfAsmExtPlan* plan, uint8_t idx, uint8_t insn_idx, uint8_t w)
{
    const uint8_t canon = wf_asm_ext_canon_op(plan, idx);
    WfAsmExtOperand* const cop = &plan->op[canon];
    const uint8_t need_bits = (uint8_t)(8u << w);
    const bool ok = cop->defined_bits >= need_bits;
    if (ok)
    {
        plan->op[idx].read_used = true;
        if (insn_idx > plan->op[idx].last_read_insn)
        {
            plan->op[idx].last_read_insn = insn_idx;
        }
    }
    return ok;
}

// Records a write to output operand CANON at instruction ordinal INSN_IDX and width W.
static inline void wf_asm_ext_note_write(WfAsmExtPlan* plan, uint8_t canon, uint8_t insn_idx, uint8_t w)
{
    WfAsmExtOperand* const cop = &plan->op[canon];
    cop->written = true;
    if (cop->first_write_insn == 0xFFu)
    {
        cop->first_write_insn = insn_idx;
    }
    if (w >= 2u)
    {
        cop->defined_bits = 64u;
    }
    else
    {
        const uint8_t wbits = (uint8_t)(8u << w);
        if (cop->defined_bits < wbits)
        {
            cop->defined_bits = wbits;
        }
    }
}

// Parses the source operand of a LEA instruction: `[disp](base, index, scale)`, bare `disp`, or `"m"` memory operand `%N`/`%[name]`.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_lea_src_cold(WfEngine* eng, const WfAsmOp* ops, WfAsmExtPlan* plan, uint8_t insn_idx, const char** sp, const char* end,
                                          uint8_t dst_w, WfAsmExtArg* out)
{
    const char* s = *sp;
    wf_asm_ext_skip_hws(&s, end);
    memset(out, 0, sizeof(*out));
    bool ok = s < end;
    bool has_disp = false;
    int64_t disp = 0;

    if (ok && *s == '%')
    {
        const char* saved = s;
        uint8_t idx = 0u;
        char mod = 0;
        ok = wf_asm_ext_parse_opref_cold(eng, ops, plan->n_ops, &s, end, &idx, &mod);
        if (ok && mod == 'c')
        {
            WfAsmExtOperand* const op = &plan->op[idx];
            ok = idx >= plan->n_outs && !op->tied && (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u && op->has_const &&
                 wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, 3u, false, false, &disp) &&
                 wf_asm_ext_commit_kind(op, WF_AEXT_KIND_IMM);
            if (ok)
            {
                op->read_used = true;
                has_disp = true;
            }
        }
        else if (ok)
        {
            wf_asm_ext_skip_hws(&s, end);
            WfAsmExtOperand* const op = &plan->op[idx];
            ok = (s < end && *s == ',') && mod == 0 && (op->set & BUSTER_WF_AEXT_SET_MEM) != 0u && (op->set & BUSTER_WF_AEXT_SET_REG) == 0u && op->is_lval &&
                 wf_asm_ext_commit_kind(op, WF_AEXT_KIND_MEM);
            if (ok)
            {
                op->read_used = true;
                if (insn_idx > op->last_read_insn)
                {
                    op->last_read_insn = insn_idx;
                }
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
        bool neg = false;
        uint64_t mag = 0u;
        ok = wf_asm_ext_parse_int_cold(&s, end, &neg, &mag) && wf_asm_ext_lit_fits_cold(neg, mag, 3u, false, false, &disp);
        has_disp = ok;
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
                    base_w = wf_asm_ext_reg_width_cold(bop->cls, bmod, allow_q_on_32);
                    ok = (base_w == 2u || base_w == 3u) && (bop->tied || (bop->set & BUSTER_WF_AEXT_SET_REG) != 0u) &&
                         wf_asm_ext_note_read(plan, bidx, insn_idx, (allow_q_on_32 && bop->cls == 2u && bmod == 'q') ? 2u : base_w) &&
                         (bop->tied || wf_asm_ext_commit_kind(&plan->op[bidx], WF_AEXT_KIND_REG));
                    if (ok)
                    {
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
                    index_w = wf_asm_ext_reg_width_cold(iop->cls, imod, allow_q_on_32);
                    ok = (index_w == 2u || index_w == 3u) && (iop->tied || (iop->set & BUSTER_WF_AEXT_SET_REG) != 0u) &&
                         wf_asm_ext_note_read(plan, iidx, insn_idx, (allow_q_on_32 && iop->cls == 2u && imod == 'q') ? 2u : index_w) &&
                         (iop->tied || wf_asm_ext_commit_kind(&plan->op[iidx], WF_AEXT_KIND_REG));
                    if (ok)
                    {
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
            ok = has_disp;
        }
        if (ok)
        {
            *sp = s;
        }
    }
    return ok;
}

// Decodes an AT&T integer instruction mnemonic M into opcode OP, size suffix SUFFIX_W, and optional MOVZX/MOVSX SRC_W.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_decode_mnemonic_cold(const char* m, uint8_t* out_op, uint8_t* out_w, uint8_t* out_src_w, bool* out_movabs)
{
    uint8_t op = WF_AEXT_OP_NONE;
    uint8_t w = BUSTER_WF_AEXT_NO_WIDTH;
    uint8_t sw = BUSTER_WF_AEXT_NO_WIDTH;
    bool movabs = false;
    bool ok = true;
    const size_t len = strlen(m);
    if (strcmp(m, "movzbl") == 0)
    {
        op = WF_AEXT_OP_MOVZX;
        sw = 0u;
        w = 2u;
    }
    else if (strcmp(m, "movzbq") == 0)
    {
        op = WF_AEXT_OP_MOVZX;
        sw = 0u;
        w = 3u;
    }
    else if (strcmp(m, "movzwl") == 0)
    {
        op = WF_AEXT_OP_MOVZX;
        sw = 1u;
        w = 2u;
    }
    else if (strcmp(m, "movzwq") == 0)
    {
        op = WF_AEXT_OP_MOVZX;
        sw = 1u;
        w = 3u;
    }
    else if (strcmp(m, "movsbl") == 0)
    {
        op = WF_AEXT_OP_MOVSX;
        sw = 0u;
        w = 2u;
    }
    else if (strcmp(m, "movsbq") == 0)
    {
        op = WF_AEXT_OP_MOVSX;
        sw = 0u;
        w = 3u;
    }
    else if (strcmp(m, "movswl") == 0)
    {
        op = WF_AEXT_OP_MOVSX;
        sw = 1u;
        w = 2u;
    }
    else if (strcmp(m, "movswq") == 0)
    {
        op = WF_AEXT_OP_MOVSX;
        sw = 1u;
        w = 3u;
    }
    else if (strcmp(m, "movslq") == 0)
    {
        op = WF_AEXT_OP_MOVSX;
        sw = 2u;
        w = 3u;
    }
    else if (strcmp(m, "movabs") == 0 || strcmp(m, "movabsq") == 0)
    {
        op = WF_AEXT_OP_MOV;
        w = 3u;
        movabs = true;
    }
    else if (len >= 2u && len <= 5u)
    {
        char base[6];
        memcpy(base, m, len + 1u);
        const char last = base[len - 1u];
        // Try exact base first (`or` ends with 'r', `sub` ends with 'b', `shl`/`sal` end with 'l', `imul` ends with 'l'!).
        if (strcmp(base, "lea") == 0)
        {
            op = WF_AEXT_OP_LEA;
        }
        else if (strcmp(base, "mov") == 0)
        {
            op = WF_AEXT_OP_MOV;
        }
        else if (strcmp(base, "add") == 0)
        {
            op = WF_AEXT_OP_ADD;
        }
        else if (strcmp(base, "sub") == 0)
        {
            op = WF_AEXT_OP_SUB;
        }
        else if (strcmp(base, "and") == 0)
        {
            op = WF_AEXT_OP_AND;
        }
        else if (strcmp(base, "or") == 0)
        {
            op = WF_AEXT_OP_OR;
        }
        else if (strcmp(base, "xor") == 0)
        {
            op = WF_AEXT_OP_XOR;
        }
        else if (strcmp(base, "neg") == 0)
        {
            op = WF_AEXT_OP_NEG;
        }
        else if (strcmp(base, "not") == 0)
        {
            op = WF_AEXT_OP_NOT;
        }
        else if (strcmp(base, "inc") == 0)
        {
            op = WF_AEXT_OP_INC;
        }
        else if (strcmp(base, "dec") == 0)
        {
            op = WF_AEXT_OP_DEC;
        }
        else if (strcmp(base, "shl") == 0 || strcmp(base, "sal") == 0)
        {
            op = WF_AEXT_OP_SHL;
        }
        else if (strcmp(base, "shr") == 0)
        {
            op = WF_AEXT_OP_SHR;
        }
        else if (strcmp(base, "sar") == 0)
        {
            op = WF_AEXT_OP_SAR;
        }
        else if (strcmp(base, "imul") == 0)
        {
            op = WF_AEXT_OP_IMUL;
        }
        else if (len >= 3u && (last == 'b' || last == 'w' || last == 'l' || last == 'q'))
        {
            w = last == 'b' ? 0u : (last == 'w' ? 1u : (last == 'l' ? 2u : 3u));
            base[len - 1u] = 0;
            if (strcmp(base, "lea") == 0 && w >= 1u)
            {
                op = WF_AEXT_OP_LEA;
            }
            else if (strcmp(base, "mov") == 0)
            {
                op = WF_AEXT_OP_MOV;
            }
            else if (strcmp(base, "add") == 0)
            {
                op = WF_AEXT_OP_ADD;
            }
            else if (strcmp(base, "sub") == 0)
            {
                op = WF_AEXT_OP_SUB;
            }
            else if (strcmp(base, "and") == 0)
            {
                op = WF_AEXT_OP_AND;
            }
            else if (strcmp(base, "or") == 0)
            {
                op = WF_AEXT_OP_OR;
            }
            else if (strcmp(base, "xor") == 0)
            {
                op = WF_AEXT_OP_XOR;
            }
            else if (strcmp(base, "neg") == 0)
            {
                op = WF_AEXT_OP_NEG;
            }
            else if (strcmp(base, "not") == 0)
            {
                op = WF_AEXT_OP_NOT;
            }
            else if (strcmp(base, "inc") == 0)
            {
                op = WF_AEXT_OP_INC;
            }
            else if (strcmp(base, "dec") == 0)
            {
                op = WF_AEXT_OP_DEC;
            }
            else if (strcmp(base, "shl") == 0 || strcmp(base, "sal") == 0)
            {
                op = WF_AEXT_OP_SHL;
            }
            else if (strcmp(base, "shr") == 0)
            {
                op = WF_AEXT_OP_SHR;
            }
            else if (strcmp(base, "sar") == 0)
            {
                op = WF_AEXT_OP_SAR;
            }
            else if (strcmp(base, "imul") == 0 && w >= 1u)
            {
                op = WF_AEXT_OP_IMUL;
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
    }
    else
    {
        ok = false;
    }
    *out_op = op;
    *out_w = w;
    *out_src_w = sw;
    *out_movabs = movabs;
    return ok && op != WF_AEXT_OP_NONE;
}

// Parses a general non-LEA operand token slice [tok_s, tok_e) into RAW_ARG (reg, mem, imm, or %%cl).
typedef struct WfAsmExtParsedArg WfAsmExtParsedArg;
struct WfAsmExtParsedArg
{
    bool is_lit_imm;
    bool lit_neg;
    uint64_t lit_mag;
    bool is_cl;
    bool is_opref;
    bool has_dollar;
    uint8_t op_idx;
    char mod;
};

BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_raw_arg_cold(const WfEngine* eng, const WfAsmOp* ops, uint32_t n_ops, const char* tok_s, const char* tok_e,
                                          WfAsmExtParsedArg* out)
{
    memset(out, 0, sizeof(*out));
    const char* s = tok_s;
    wf_asm_ext_skip_hws(&s, tok_e);
    const char* e = tok_e;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
    {
        e -= 1;
    }
    bool ok = s < e;
    if (ok && s[0] == '$' && s + 1 < e && s[1] == '%')
    {
        s += 1;
        out->has_dollar = true;
        out->is_opref = true;
        ok = wf_asm_ext_parse_opref_cold(eng, ops, n_ops, &s, e, &out->op_idx, &out->mod) && s == e && out->mod == 'c';
    }
    else if (ok && s[0] == '$')
    {
        s += 1;
        out->is_lit_imm = true;
        ok = wf_asm_ext_parse_int_cold(&s, e, &out->lit_neg, &out->lit_mag) && s == e;
    }
    else if (ok && s + 3 < e && s[0] == '%' && s[1] == '%' && (s[2] == 'c' || s[2] == 'C') && (s[3] == 'l' || s[3] == 'L') && s + 4 == e)
    {
        out->is_cl = true;
    }
    else if (ok && s[0] == '%')
    {
        out->is_opref = true;
        ok = wf_asm_ext_parse_opref_cold(eng, ops, n_ops, &s, e, &out->op_idx, &out->mod) && s == e && out->mod != 'c';
    }
    else
    {
        ok = false;
    }
    return ok;
}

// Resolves a destination operand P (must be a writable output register or memory operand, never an untied input).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_resolve_dst_cold(WfAsmExtPlan* plan, const WfAsmExtParsedArg* p, bool allow_mem, uint8_t suffix_w, WfAsmExtArg* out_dst,
                                        uint8_t* out_w)
{
    memset(out_dst, 0, sizeof(*out_dst));
    bool ok = p->is_opref && !p->has_dollar;
    uint8_t w = suffix_w;
    if (ok)
    {
        const uint8_t canon = wf_asm_ext_canon_op(plan, p->op_idx);
        WfAsmExtOperand* const cop = &plan->op[canon];
        ok = canon < plan->n_outs && !cop->is_flag;
        if (ok)
        {
            const bool is_mem = (cop->set & BUSTER_WF_AEXT_SET_REG) == 0u && (cop->set & BUSTER_WF_AEXT_SET_MEM) != 0u;
            if (is_mem)
            {
                ok = allow_mem && cop->is_lval && p->mod == 0 && wf_asm_ext_commit_kind(cop, WF_AEXT_KIND_MEM);
                if (ok)
                {
                    out_dst->kind = WF_AEXT_ARG_MEM;
                    out_dst->op_idx = canon;
                    out_dst->width = w;
                }
            }
            else
            {
                const uint8_t rw = wf_asm_ext_reg_width_cold(plan->op[p->op_idx].cls, p->mod, false);
                ok = rw != BUSTER_WF_AEXT_NO_WIDTH && (w == BUSTER_WF_AEXT_NO_WIDTH || w == rw) && wf_asm_ext_commit_kind(cop, WF_AEXT_KIND_REG);
                if (ok)
                {
                    w = rw;
                    out_dst->kind = WF_AEXT_ARG_REG;
                    out_dst->op_idx = canon;
                    out_dst->width = rw;
                    out_dst->mod = p->mod;
                }
            }
        }
    }
    *out_w = w;
    return ok;
}

// Resolves a source operand P against target width WANT_W (may refine *WANT_W if unsuffixed and dst was memory).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_resolve_src_cold(WfAsmExtPlan* plan, uint8_t insn_idx, const WfAsmExtParsedArg* p, bool allow_mem, bool allow_imm,
                                        bool allow_imm64, bool is_shift, bool is_self_zero, uint8_t* want_w, WfAsmExtArg* out_src)
{
    memset(out_src, 0, sizeof(*out_src));
    bool ok = true;
    if (p->is_lit_imm)
    {
        ok = allow_imm && *want_w != BUSTER_WF_AEXT_NO_WIDTH && wf_asm_ext_lit_fits_cold(p->lit_neg, p->lit_mag, *want_w, allow_imm64, is_shift, &out_src->imm);
        out_src->kind = WF_AEXT_ARG_IMM;
        out_src->width = *want_w;
    }
    else if (p->is_cl)
    {
        // `%%cl` requires a `"c"` fixed-register input operand in the asm statement.
        uint32_t c_idx = BUSTER_WF_ASM_NO_TIE;
        for (uint32_t j = plan->n_outs; j < plan->n_ops && c_idx == BUSTER_WF_ASM_NO_TIE; j += 1u)
        {
            if (!plan->op[j].tied && plan->op[j].fixed_reg == WF_REG_RCX)
            {
                c_idx = j;
            }
        }
        ok = is_shift && c_idx != BUSTER_WF_ASM_NO_TIE && wf_asm_ext_commit_kind(&plan->op[c_idx], WF_AEXT_KIND_REG) &&
             wf_asm_ext_note_read(plan, (uint8_t)c_idx, insn_idx, 0u);
        out_src->kind = WF_AEXT_ARG_CL;
        out_src->op_idx = (uint8_t)c_idx;
        out_src->width = 0u;
    }
    else if (p->is_opref)
    {
        const uint8_t idx = p->op_idx;
        const uint8_t canon = wf_asm_ext_canon_op(plan, idx);
        WfAsmExtOperand* const op = &plan->op[idx];
        ok = !op->is_flag;
        if (ok && p->has_dollar)
        {
            ok = allow_imm && *want_w != BUSTER_WF_AEXT_NO_WIDTH && idx >= plan->n_outs && !op->tied && (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u &&
                 op->has_const && wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, *want_w, allow_imm64, is_shift, &out_src->imm) &&
                 wf_asm_ext_commit_kind(op, WF_AEXT_KIND_IMM);
            if (ok)
            {
                op->read_used = true;
                out_src->kind = WF_AEXT_ARG_IMM;
                out_src->op_idx = idx;
                out_src->width = *want_w;
            }
        }
        else if (ok)
        {
            const bool can_imm = allow_imm && *want_w != BUSTER_WF_AEXT_NO_WIDTH && p->mod == 0 && idx >= plan->n_outs && !op->tied &&
                                 (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u && op->has_const &&
                                 (op->kind == WF_AEXT_KIND_NONE || op->kind == WF_AEXT_KIND_IMM);
            int64_t cimm = 0;
            if (can_imm && wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, *want_w, allow_imm64, is_shift, &cimm))
            {
                op->kind = WF_AEXT_KIND_IMM;
                op->read_used = true;
                out_src->kind = WF_AEXT_ARG_IMM;
                out_src->op_idx = idx;
                out_src->imm = cimm;
                out_src->width = *want_w;
            }
            else if (!op->tied && (op->set & BUSTER_WF_AEXT_SET_REG) == 0u && (op->set & BUSTER_WF_AEXT_SET_MEM) != 0u)
            {
                ok = allow_mem && !is_shift && op->is_lval && p->mod == 0 && *want_w != BUSTER_WF_AEXT_NO_WIDTH && *want_w <= op->cls &&
                     wf_asm_ext_commit_kind(op, WF_AEXT_KIND_MEM);
                if (ok)
                {
                    op->read_used = true;
                    if (insn_idx > op->last_read_insn)
                    {
                        op->last_read_insn = insn_idx;
                    }
                    out_src->kind = WF_AEXT_ARG_MEM;
                    out_src->op_idx = canon;
                    out_src->width = *want_w;
                }
            }
            else
            {
                const uint8_t rw = wf_asm_ext_reg_width_cold(op->cls, p->mod, false);
                if (is_shift)
                {
                    // Variable shift count register must be `%cl` (fixed `c` constraint) at 8-bit width.
                    ok = rw == 0u && !op->tied && op->fixed_reg == WF_REG_RCX && wf_asm_ext_commit_kind(op, WF_AEXT_KIND_REG) &&
                         wf_asm_ext_note_read(plan, idx, insn_idx, 0u);
                    out_src->kind = WF_AEXT_ARG_CL;
                    out_src->op_idx = idx;
                    out_src->width = 0u;
                }
                else
                {
                    ok = rw != BUSTER_WF_AEXT_NO_WIDTH && (*want_w == BUSTER_WF_AEXT_NO_WIDTH || *want_w == rw) &&
                         (op->tied || (op->set & BUSTER_WF_AEXT_SET_REG) != 0u) &&
                         (op->tied || wf_asm_ext_commit_kind(op, WF_AEXT_KIND_REG)) &&
                         (is_self_zero || wf_asm_ext_note_read(plan, idx, insn_idx, rw));
                    if (ok)
                    {
                        *want_w = rw;
                        out_src->kind = WF_AEXT_ARG_REG;
                        out_src->op_idx = canon;
                        out_src->width = rw;
                        out_src->mod = p->mod;
                    }
                }
            }
        }
    }
    else
    {
        ok = false;
    }
    return ok;
}

// Parses a single instruction statement [stmt_s, stmt_e) at ordinal INSN_IDX into INSN.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ext_parse_insn_cold(WfEngine* eng, const WfAsmOp* ops, WfAsmExtPlan* plan, uint8_t insn_idx, const char* stmt_s, const char* stmt_e,
                                       WfAsmExtInsn* insn)
{
    memset(insn, 0, sizeof(*insn));
    const char* s = stmt_s;
    wf_asm_ext_skip_hws(&s, stmt_e);
    char m[12];
    uint32_t mlen = 0u;
    while (s < stmt_e && *s != ' ' && *s != '\t' && mlen < sizeof(m) - 1u)
    {
        const char ch = *s;
        m[mlen++] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + ('a' - 'A')) : ch;
        s += 1;
    }
    m[mlen] = 0;
    uint8_t op = WF_AEXT_OP_NONE;
    uint8_t suffix_w = BUSTER_WF_AEXT_NO_WIDTH;
    uint8_t src_w = BUSTER_WF_AEXT_NO_WIDTH;
    bool is_movabs = false;
    bool ok = s < stmt_e && (*s == ' ' || *s == '\t') && wf_asm_ext_decode_mnemonic_cold(m, &op, &suffix_w, &src_w, &is_movabs);

    // Split argument list by top-level commas (outside parentheses).
    const char* arg_s[3] = { NULL, NULL, NULL };
    const char* arg_e[3] = { NULL, NULL, NULL };
    uint32_t n_args = 0u;
    if (ok)
    {
        wf_asm_ext_skip_hws(&s, stmt_e);
        int32_t depth = 0;
        const char* cur = s;
        for (const char* p = s; ok && p <= stmt_e; p += 1)
        {
            if (p < stmt_e && *p == '(')
            {
                depth += 1;
            }
            else if (p < stmt_e && *p == ')')
            {
                depth -= 1;
                ok = depth >= 0;
            }
            else if (p == stmt_e || (*p == ',' && depth == 0))
            {
                ok = n_args < 3u;
                if (ok)
                {
                    arg_s[n_args] = cur;
                    arg_e[n_args] = p;
                    n_args += 1u;
                    cur = p + 1;
                }
            }
        }
        ok = ok && depth == 0;
    }

    if (ok && op == WF_AEXT_OP_LEA)
    {
        WfAsmExtParsedArg pdst;
        uint8_t dst_w = suffix_w;
        ok = n_args == 2u && wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &pdst) &&
             wf_asm_ext_resolve_dst_cold(plan, &pdst, false, suffix_w, &insn->dst, &dst_w) && dst_w >= 1u && dst_w <= 3u;
        if (ok)
        {
            const char* ss = arg_s[0];
            ok = wf_asm_ext_parse_lea_src_cold(eng, ops, plan, insn_idx, &ss, arg_e[0] + 1, dst_w, &insn->src);
            wf_asm_ext_skip_hws(&ss, arg_e[0]);
            ok = ok && ss == arg_e[0];
        }
        if (ok)
        {
            insn->op = WF_AEXT_OP_LEA;
            insn->width = dst_w;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, dst_w);
        }
    }
    else if (ok && (op == WF_AEXT_OP_NEG || op == WF_AEXT_OP_NOT || op == WF_AEXT_OP_INC || op == WF_AEXT_OP_DEC))
    {
        WfAsmExtParsedArg pdst;
        uint8_t w = suffix_w;
        ok = n_args == 1u && wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &pdst) &&
             wf_asm_ext_resolve_dst_cold(plan, &pdst, true, suffix_w, &insn->dst, &w) && w != BUSTER_WF_AEXT_NO_WIDTH;
        if (ok)
        {
            if (insn->dst.kind == WF_AEXT_ARG_MEM)
            {
                ok = w <= plan->op[insn->dst.op_idx].cls;
                insn->dst.width = w;
            }
            else
            {
                ok = wf_asm_ext_note_read(plan, pdst.op_idx, insn_idx, w);
            }
        }
        if (ok)
        {
            insn->op = op;
            insn->width = w;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, w);
        }
    }
    else if (ok && (op == WF_AEXT_OP_SHL || op == WF_AEXT_OP_SHR || op == WF_AEXT_OP_SAR))
    {
        WfAsmExtParsedArg psrc;
        WfAsmExtParsedArg pdst;
        uint8_t w = suffix_w;
        ok = (n_args == 1u || n_args == 2u);
        if (ok && n_args == 1u)
        {
            ok = wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &pdst) &&
                 wf_asm_ext_resolve_dst_cold(plan, &pdst, true, suffix_w, &insn->dst, &w) && w != BUSTER_WF_AEXT_NO_WIDTH;
            insn->src.kind = WF_AEXT_ARG_IMM;
            insn->src.imm = 1;
            insn->src.width = w;
        }
        else if (ok)
        {
            ok = wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &psrc) &&
                 wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &pdst) &&
                 wf_asm_ext_resolve_dst_cold(plan, &pdst, true, suffix_w, &insn->dst, &w) && w != BUSTER_WF_AEXT_NO_WIDTH &&
                 wf_asm_ext_resolve_src_cold(plan, insn_idx, &psrc, false, true, false, true, false, &w, &insn->src);
        }
        if (ok)
        {
            if (insn->dst.kind == WF_AEXT_ARG_MEM)
            {
                ok = w <= plan->op[insn->dst.op_idx].cls;
                insn->dst.width = w;
            }
            else
            {
                ok = wf_asm_ext_note_read(plan, pdst.op_idx, insn_idx, w);
            }
        }
        if (ok)
        {
            insn->op = op;
            insn->width = w;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, w);
        }
    }
    else if (ok && (op == WF_AEXT_OP_MOVZX || op == WF_AEXT_OP_MOVSX))
    {
        WfAsmExtParsedArg psrc;
        WfAsmExtParsedArg pdst;
        uint8_t dst_w = suffix_w;
        uint8_t sw = src_w;
        ok = n_args == 2u && wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &psrc) &&
             wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &pdst) &&
             wf_asm_ext_resolve_dst_cold(plan, &pdst, false, dst_w, &insn->dst, &dst_w) &&
             wf_asm_ext_resolve_src_cold(plan, insn_idx, &psrc, true, false, false, false, false, &sw, &insn->src);
        if (ok)
        {
            insn->op = op;
            insn->width = dst_w;
            insn->src_width = src_w;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, dst_w);
        }
    }
    else if (ok && op == WF_AEXT_OP_IMUL)
    {
        WfAsmExtParsedArg p0, p1, p2;
        uint8_t w = suffix_w;
        if (n_args == 2u)
        {
            ok = wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &p0) &&
                 wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &p1) &&
                 wf_asm_ext_resolve_dst_cold(plan, &p1, false, suffix_w, &insn->dst, &w) && w >= 1u && w <= 3u &&
                 wf_asm_ext_note_read(plan, p1.op_idx, insn_idx, w) &&
                 wf_asm_ext_resolve_src_cold(plan, insn_idx, &p0, true, true, false, false, false, &w, &insn->src);
            if (ok && insn->src.kind == WF_AEXT_ARG_IMM)
            {
                insn->src2 = insn->dst;
            }
        }
        else if (n_args == 3u)
        {
            ok = wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &p0) &&
                 wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &p1) &&
                 wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[2], arg_e[2], &p2) &&
                 wf_asm_ext_resolve_dst_cold(plan, &p2, false, suffix_w, &insn->dst, &w) && w >= 1u && w <= 3u &&
                 wf_asm_ext_resolve_src_cold(plan, insn_idx, &p0, false, true, false, false, false, &w, &insn->src) &&
                 insn->src.kind == WF_AEXT_ARG_IMM &&
                 wf_asm_ext_resolve_src_cold(plan, insn_idx, &p1, true, false, false, false, false, &w, &insn->src2);
        }
        else
        {
            ok = false;
        }
        if (ok)
        {
            insn->op = WF_AEXT_OP_IMUL;
            insn->width = w;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, w);
        }
    }
    else if (ok)
    {
        // 2-operand MOV or ALU (ADD, SUB, AND, OR, XOR).
        WfAsmExtParsedArg psrc;
        WfAsmExtParsedArg pdst;
        uint8_t w = suffix_w;
        ok = n_args == 2u && wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[0], arg_e[0], &psrc) &&
             wf_asm_ext_parse_raw_arg_cold(eng, ops, plan->n_ops, arg_s[1], arg_e[1], &pdst) &&
             wf_asm_ext_resolve_dst_cold(plan, &pdst, !is_movabs, suffix_w, &insn->dst, &w);
        if (ok)
        {
            const bool allow_src_mem = insn->dst.kind != WF_AEXT_ARG_MEM && !is_movabs;
            const bool allow_imm64 = op == WF_AEXT_OP_MOV && insn->dst.kind == WF_AEXT_ARG_REG;
            const bool self_zero = (op == WF_AEXT_OP_XOR || op == WF_AEXT_OP_SUB) && insn->dst.kind == WF_AEXT_ARG_REG && psrc.is_opref && !psrc.has_dollar &&
                                   wf_asm_ext_canon_op(plan, psrc.op_idx) == insn->dst.op_idx;
            ok = wf_asm_ext_resolve_src_cold(plan, insn_idx, &psrc, allow_src_mem, true, allow_imm64, false, self_zero, &w, &insn->src) &&
                 w != BUSTER_WF_AEXT_NO_WIDTH;
            if (ok && is_movabs)
            {
                ok = insn->src.kind == WF_AEXT_ARG_IMM && insn->dst.kind == WF_AEXT_ARG_REG && w == 3u;
            }
            if (ok && insn->dst.kind == WF_AEXT_ARG_MEM)
            {
                // Imm->mem requires an explicit suffix (clang rejects `mov $7, (%rdi)`).
                ok = w <= plan->op[insn->dst.op_idx].cls && (insn->src.kind != WF_AEXT_ARG_IMM || suffix_w != BUSTER_WF_AEXT_NO_WIDTH);
                insn->dst.width = w;
            }
            else if (ok && op != WF_AEXT_OP_MOV && !self_zero)
            {
                ok = wf_asm_ext_note_read(plan, pdst.op_idx, insn_idx, w);
            }
        }
        if (ok)
        {
            insn->op = op;
            insn->width = w;
            insn->is_movabs = is_movabs;
            wf_asm_ext_note_write(plan, insn->dst.op_idx, insn_idx, w);
        }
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
                // A non-early output may share a fixed register with an untied input only if the input is never read after the output's first write.
                const bool safe_order = !in->read_used || (out->first_write_insn != 0xFFu && in->last_read_insn <= out->first_write_insn);
                ok = !out->early && !ops[i].is_rw && !out->has_tie_in && safe_order;
            }
        }
    }

    // 2. Assign non-fixed register operands and memory address registers in most-constrained-first passes.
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

// Parses and validates an extended asm statement into PLAN (shared by -O0 and B1):
// accepts 1-instruction LEA (#6802) and 2..16-instruction integer sequences (#6803).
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
            op->is_volatile = (wf_type_own_quals(eng, x.type.code) & BUSTER_WF_TYPE_VOLATILE) != 0u;
            op->is_atomic = (wf_ty_is_atomic(op->raw_ty) && !wf_ty_is_bitfield(op->raw_ty)) || wf_ty_is_atomic_pointer(op->raw_ty);
            uint32_t ty = wf_ty_unatomic(eng, op->raw_ty);
            if ((ty & BUSTER_WF_TY_ARRAY) != 0u && !ops[i].is_out && op->set != BUSTER_WF_AEXT_SET_MEM)
            {
                ty = wf_ty_decay_array(eng, ty);
            }
            op->ty = ty;
            op->cls = wf_asm_type_class(wf_ty_strip_bitfield(ty));
            ok = !op->reg_var;
            if (ok && ops[i].is_out)
            {
                const bool writable = op->is_lval && (wf_type_own_quals(eng, x.type.code) & BUSTER_WF_TYPE_CONST) == 0u;
                ok = writable && (op->raw_ty & BUSTER_WF_TY_ARRAY) == 0u;
                if (ok && op->is_flag)
                {
                    ok = (ty & BUSTER_WF_TY_PTR_MASK) == 0u && op->cls <= 3u;
                    plan->has_flag_out = true;
                }
                else if (ok)
                {
                    ok = !wf_ty_is_bitfield(op->raw_ty) && op->cls <= 3u;
                    op->defined_bits = ops[i].is_rw ? (uint8_t)(8u << op->cls) : 0u;
                }
            }
            else if (ok)
            {
                ok = !wf_ty_is_bitfield(op->raw_ty);
                if (ok && op->set == BUSTER_WF_AEXT_SET_MEM)
                {
                    ok = op->is_lval && !is_fn;
                }
                else if (ok)
                {
                    ok = op->cls <= 3u;
                }
                if (ok && !op->tied && (op->set & BUSTER_WF_AEXT_SET_ANY_IMM) != 0u)
                {
                    op->has_const = wf_asm_ext_const_cold(eng, &ops[i], &op->const_val, &op->const_ty);
                }
                op->defined_bits = (op->cls <= 3u) ? (uint8_t)(8u << op->cls) : 0u;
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
            ok = oidx < n_outs && !out->is_flag && !ops[oidx].is_rw && !out->has_tie_in && (out->set & BUSTER_WF_AEXT_SET_REG) != 0u &&
                 plan->op[j].cls <= out->cls;
            if (ok)
            {
                out->has_tie_in = true;
                out->tie = j;
                out->defined_bits = (uint8_t)(8u << out->cls);
            }
        }
    }

    // 4. Split raw template by ';' and '\n' into instructions (preserving '\n' so space-only separation is rejected).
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
        ok = plan->n_insns < BUSTER_WF_AEXT_MAX_INSNS &&
             wf_asm_ext_parse_insn_cold(eng, ops, plan, (uint8_t)plan->n_insns, stmt_s, stmt_e, &plan->insn[plan->n_insns]);
        if (ok)
        {
            plan->n_insns += 1u;
        }
    }
    // Accept 1-instruction LEA (#6802) or multi-instruction integer sequences (#6803); leave 1-insn add/sub to #6801.
    ok = ok && (plan->n_insns >= 2u || (plan->n_insns == 1u && plan->insn[0].op == WF_AEXT_OP_LEA));

    // 5. If any flag output `=@cc<cond>` is present, the last instruction must set all arithmetic flags.
    if (ok && plan->has_flag_out)
    {
        const uint8_t last_op = plan->insn[plan->n_insns - 1u].op;
        ok = last_op == WF_AEXT_OP_ADD || last_op == WF_AEXT_OP_SUB || last_op == WF_AEXT_OP_AND || last_op == WF_AEXT_OP_OR || last_op == WF_AEXT_OP_XOR ||
             last_op == WF_AEXT_OP_NEG;
    }

    // 6. Verify all outputs are written with full defined width, classify unreferenced inputs, and allocate registers.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        WfAsmExtOperand* const op = &plan->op[i];
        if (i < n_outs)
        {
            if (!op->is_flag)
            {
                ok = op->written && (op->kind == WF_AEXT_KIND_REG || op->kind == WF_AEXT_KIND_MEM);
                if (ok && op->kind == WF_AEXT_KIND_REG)
                {
                    ok = op->defined_bits >= (uint8_t)(8u << op->cls);
                }
            }
        }
        else if (!op->tied && op->kind == WF_AEXT_KIND_NONE)
        {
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
                ok = op->has_const && wf_asm_ext_imm_fits_cold(op->set, op->const_val, op->const_ty, 3u, true, false, &dummy);
                op->kind = WF_AEXT_KIND_IMM;
            }
        }
        // Refuse _Atomic memory operands so -O0 and B1 never silently diverge from C11 atomic ordering.
        if (ok && op->kind == WF_AEXT_KIND_MEM)
        {
            ok = !op->is_atomic;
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
        buf[n++] = (uint8_t)(r3 | 4u);
        buf[n++] = 0x25u;
        memcpy(buf + n, &disp, 4u);
        n += 4u;
    }
    else if (!has_base && has_index)
    {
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

// Emits a general x86-64 ModRM instruction (with optional 0x66, REX, 2-byte opcode, SIB, and immediate).
BUSTER_WF_PRESERVE_COLD
static void wf_asm_ext_emit_rm_cold(WfEngine* eng, uint8_t op1, uint8_t op2, bool has_op2, uint8_t w, uint8_t reg_field, bool rm_is_mem, uint8_t rm_reg,
                                    int64_t imm, uint32_t imm_bytes, bool rex_reg8, bool rex_rm8)
{
    uint8_t buf[16];
    uint32_t n = 0u;
    if (w == 1u)
    {
        buf[n++] = 0x66u;
    }
    uint8_t rex = 0x40u;
    if (w == 3u)
    {
        rex |= 0x08u;
    }
    if ((reg_field & 8u) != 0u)
    {
        rex |= 0x04u;
    }
    if ((rm_reg & 8u) != 0u)
    {
        rex |= 0x01u;
    }
    const bool need_rex = rex != 0x40u || (rex_reg8 && reg_field >= 4u) || (rex_rm8 && !rm_is_mem && rm_reg >= 4u);
    if (need_rex)
    {
        buf[n++] = rex;
    }
    buf[n++] = op1;
    if (has_op2)
    {
        buf[n++] = op2;
    }
    if (rm_is_mem)
    {
        wf_asm_ext_encode_mem_cold(buf, &n, reg_field, true, rm_reg, false, 0u, 0u, 0);
    }
    else
    {
        buf[n++] = (uint8_t)(0xC0u | ((reg_field & 7u) << 3) | (rm_reg & 7u));
    }
    if (imm_bytes > 0u)
    {
        memcpy(buf + n, &imm, imm_bytes);
        n += imm_bytes;
    }
    wf_emit_raw_cold(eng, buf, n);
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

// Emits one validated extended asm instruction INSN at -O0 using allocated physical registers in PLAN.
BUSTER_WF_PRESERVE_COLD
static void wf_asm_ext_emit_insn_cold(WfEngine* eng, const WfAsmExtPlan* plan, const WfAsmExtInsn* insn)
{
    const uint8_t op = insn->op;
    const uint8_t w = insn->width;
    const bool dst_mem = insn->dst.kind == WF_AEXT_ARG_MEM;
    const uint8_t dst_r = plan->op[insn->dst.op_idx].phys_reg;

    if (op == WF_AEXT_OP_LEA)
    {
        wf_asm_ext_emit_lea_cold(eng, plan, insn);
    }
    else if (op == WF_AEXT_OP_MOV)
    {
        if (insn->src.kind == WF_AEXT_ARG_IMM)
        {
            const int64_t imm = insn->src.imm;
            if (!dst_mem && w == 3u && (insn->is_movabs || imm < (int64_t)INT32_MIN || imm > (int64_t)INT32_MAX))
            {
                uint8_t buf[10];
                buf[0] = (uint8_t)(0x48u | ((dst_r >> 3) & 1u));
                buf[1] = (uint8_t)(0xB8u + (dst_r & 7u));
                memcpy(buf + 2, &imm, 8u);
                wf_emit_raw_cold(eng, buf, 10u);
            }
            else
            {
                const uint32_t ib = w == 0u ? 1u : (w == 1u ? 2u : 4u);
                wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xC6u : 0xC7u, 0u, false, w, 0u, dst_mem, dst_r, imm, ib, false, w == 0u);
            }
        }
        else if (insn->src.kind == WF_AEXT_ARG_MEM)
        {
            const uint8_t src_r = plan->op[insn->src.op_idx].phys_reg;
            wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0x8Au : 0x8Bu, 0u, false, w, dst_r, true, src_r, 0, 0u, w == 0u, false);
        }
        else
        {
            const uint8_t src_r = plan->op[insn->src.op_idx].phys_reg;
            wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0x88u : 0x89u, 0u, false, w, src_r, dst_mem, dst_r, 0, 0u, w == 0u, w == 0u);
        }
    }
    else if (op == WF_AEXT_OP_MOVZX || op == WF_AEXT_OP_MOVSX)
    {
        const bool src_mem = insn->src.kind == WF_AEXT_ARG_MEM;
        const uint8_t src_r = plan->op[insn->src.op_idx].phys_reg;
        if (op == WF_AEXT_OP_MOVSX && insn->src_width == 2u)
        {
            wf_asm_ext_emit_rm_cold(eng, 0x63u, 0u, false, 3u, dst_r, src_mem, src_r, 0, 0u, false, false);
        }
        else
        {
            // 32-bit movzbl/movzwl zero-extends all 64 bits on x86-64 and saves the REX.W byte.
            const uint8_t op2 = op == WF_AEXT_OP_MOVZX ? (insn->src_width == 0u ? 0xB6u : 0xB7u) : (insn->src_width == 0u ? 0xBEu : 0xBFu);
            const uint8_t enc_w = op == WF_AEXT_OP_MOVZX ? 2u : w;
            wf_asm_ext_emit_rm_cold(eng, 0x0Fu, op2, true, enc_w, dst_r, src_mem, src_r, 0, 0u, false, insn->src_width == 0u);
        }
    }
    else if (op == WF_AEXT_OP_ADD || op == WF_AEXT_OP_SUB || op == WF_AEXT_OP_AND || op == WF_AEXT_OP_OR || op == WF_AEXT_OP_XOR)
    {
        const uint8_t alu = op == WF_AEXT_OP_ADD ? 0u : (op == WF_AEXT_OP_OR ? 1u : (op == WF_AEXT_OP_AND ? 4u : (op == WF_AEXT_OP_SUB ? 5u : 6u)));
        if (insn->src.kind == WF_AEXT_ARG_IMM)
        {
            const int64_t imm = insn->src.imm;
            if (w == 0u)
            {
                wf_asm_ext_emit_rm_cold(eng, 0x80u, 0u, false, 0u, alu, dst_mem, dst_r, imm, 1u, false, true);
            }
            else if (imm >= -128 && imm <= 127)
            {
                wf_asm_ext_emit_rm_cold(eng, 0x83u, 0u, false, w, alu, dst_mem, dst_r, imm, 1u, false, false);
            }
            else
            {
                wf_asm_ext_emit_rm_cold(eng, 0x81u, 0u, false, w, alu, dst_mem, dst_r, imm, w == 1u ? 2u : 4u, false, false);
            }
        }
        else if (insn->src.kind == WF_AEXT_ARG_MEM)
        {
            const uint8_t src_r = plan->op[insn->src.op_idx].phys_reg;
            const uint8_t opc = (uint8_t)((alu << 3) | (w == 0u ? 2u : 3u));
            wf_asm_ext_emit_rm_cold(eng, opc, 0u, false, w, dst_r, true, src_r, 0, 0u, w == 0u, false);
        }
        else
        {
            const uint8_t src_r = plan->op[insn->src.op_idx].phys_reg;
            const uint8_t opc = (uint8_t)((alu << 3) | (w == 0u ? 0u : 1u));
            wf_asm_ext_emit_rm_cold(eng, opc, 0u, false, w, src_r, dst_mem, dst_r, 0, 0u, w == 0u, w == 0u);
        }
    }
    else if (op == WF_AEXT_OP_NEG || op == WF_AEXT_OP_NOT)
    {
        wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xF6u : 0xF7u, 0u, false, w, op == WF_AEXT_OP_NOT ? 2u : 3u, dst_mem, dst_r, 0, 0u, false, w == 0u);
    }
    else if (op == WF_AEXT_OP_INC || op == WF_AEXT_OP_DEC)
    {
        wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xFEu : 0xFFu, 0u, false, w, op == WF_AEXT_OP_INC ? 0u : 1u, dst_mem, dst_r, 0, 0u, false, w == 0u);
    }
    else if (op == WF_AEXT_OP_SHL || op == WF_AEXT_OP_SHR || op == WF_AEXT_OP_SAR)
    {
        const uint8_t ext = op == WF_AEXT_OP_SHL ? 4u : (op == WF_AEXT_OP_SHR ? 5u : 7u);
        if (insn->src.kind == WF_AEXT_ARG_CL)
        {
            wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xD2u : 0xD3u, 0u, false, w, ext, dst_mem, dst_r, 0, 0u, false, w == 0u);
        }
        else if (insn->src.imm == 1)
        {
            wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xD0u : 0xD1u, 0u, false, w, ext, dst_mem, dst_r, 0, 0u, false, w == 0u);
        }
        else
        {
            wf_asm_ext_emit_rm_cold(eng, w == 0u ? 0xC0u : 0xC1u, 0u, false, w, ext, dst_mem, dst_r, insn->src.imm, 1u, false, w == 0u);
        }
    }
    else if (op == WF_AEXT_OP_IMUL)
    {
        if (insn->src.kind == WF_AEXT_ARG_IMM)
        {
            const bool s2_mem = insn->src2.kind == WF_AEXT_ARG_MEM;
            const uint8_t s2_r = plan->op[insn->src2.op_idx].phys_reg;
            const int64_t imm = insn->src.imm;
            if (imm >= -128 && imm <= 127)
            {
                wf_asm_ext_emit_rm_cold(eng, 0x6Bu, 0u, false, w, dst_r, s2_mem, s2_r, imm, 1u, false, false);
            }
            else
            {
                wf_asm_ext_emit_rm_cold(eng, 0x69u, 0u, false, w, dst_r, s2_mem, s2_r, imm, w == 1u ? 2u : 4u, false, false);
            }
        }
        else
        {
            const bool s_mem = insn->src.kind == WF_AEXT_ARG_MEM;
            const uint8_t s_r = plan->op[insn->src.op_idx].phys_reg;
            wf_asm_ext_emit_rm_cold(eng, 0x0Fu, 0xAFu, true, w, dst_r, s_mem, s_r, 0, 0u, false, false);
        }
    }
}

// Loads a memory operand's address into a frame slot, deduplicating register-held local spills across operands.
BUSTER_WF_PRESERVE_COLD
static void wf_asm_ext_load_mem_slot_cold(WfEngine* eng, const WfAsmOp* op, WfAsmObject* mem_obj, bool* mem_reload, uint32_t idx, int32_t* val_slot)
{
    const WfVal lv = wf_lower_expr_slice_ex(eng, op->expr_s, op->expr_e, WF_REG_R11, 0u);
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lv));
    mem_obj[idx].ty = lty;
    mem_obj[idx].slot = 0;
    mem_obj[idx].reg = 0u;
    mem_reload[idx] = false;
    if (wf_val_is_lval(lv))
    {
        const uint8_t breg = wf_val_is_stack(lv) ? WF_REG_RBP : wf_val_reg(lv);
        const int32_t disp = wf_val_disp(lv);
        if (disp != 0 || breg != WF_REG_R11)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R11, breg, 0u, 0u, disp));
        }
    }
    else
    {
        const uint8_t lreg = wf_val_reg(lv);
        int32_t slot = 0;
        for (uint32_t k = 0u; k < idx && slot == 0; k += 1u)
        {
            if (mem_obj[k].slot != 0 && mem_obj[k].reg == lreg)
            {
                slot = mem_obj[k].slot;
            }
        }
        if (slot == 0)
        {
            eng->fn_next_slot -= 8;
            slot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, lreg, WF_REG_RBP, 0u, 0u, slot));
            mem_reload[idx] = true;
        }
        mem_obj[idx].slot = slot;
        mem_obj[idx].reg = lreg;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot));
    }
    val_slot[idx] = wf_frame_sub(eng, 8u);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, val_slot[idx]));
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
    bool mem_reload[BUSTER_WF_AEXT_MAX_OPS] = { false };
    int32_t cs_slot[16] = { 0 };
    memset(mem_obj, 0, sizeof(mem_obj));

    if (ok)
    {
        // 1. Evaluate outputs' lvalues in order; load +r inputs and =m/+m addresses.
        for (uint32_t i = 0u; ok && i < n_outs; i += 1u)
        {
            if (plan.op[i].kind == WF_AEXT_KIND_MEM)
            {
                wf_asm_ext_load_mem_slot_cold(eng, &ops[i], mem_obj, mem_reload, i, val_slot);
                continue;
            }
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
                wf_asm_ext_load_mem_slot_cold(eng, &ops[j], mem_obj, mem_reload, j, val_slot);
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

        // 3. Save any callee-saved registers used by the asm into frame slots.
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

            // 4. Load all active inputs (+r, tied, untied reg, mem addresses) into their allocated physical registers.
            for (uint32_t i = 0u; i < n_ops; i += 1u)
            {
                if (plan.op[i].tied || val_slot[i] == 0)
                {
                    continue;
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, plan.op[i].phys_reg, WF_REG_RBP, 0u, 0u, val_slot[i]));
            }

            // 5. Emit every instruction of the template in order.
            for (uint32_t k = 0u; k < plan.n_insns; k += 1u)
            {
                wf_asm_ext_emit_insn_cold(eng, &plan, &plan.insn[k]);
            }

            // 6. Capture register outputs (mov preserves EFLAGS), then capture any `=@cc<cond>` flag outputs.
            int32_t out_slot[BUSTER_WF_AEXT_MAX_OPS] = { 0 };
            for (uint32_t i = 0u; i < n_outs; i += 1u)
            {
                if (plan.op[i].kind == WF_AEXT_KIND_REG)
                {
                    out_slot[i] = wf_frame_sub(eng, 8u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, plan.op[i].phys_reg, WF_REG_RBP, 0u, 0u, out_slot[i]));
                }
            }
            for (uint32_t i = 0u; i < n_outs; i += 1u)
            {
                if (plan.op[i].is_flag)
                {
                    const uint8_t setcc[6] = { 0x0Fu, (uint8_t)(0x90u + plan.op[i].flag_cc), 0xC0u, 0x0Fu, 0xB6u, 0xC0u };
                    wf_emit_raw_cold(eng, setcc, 6u);
                    out_slot[i] = wf_frame_sub(eng, 8u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot[i]));
                }
            }

            // 7. Restore callee-saved registers before reloading locals or storing C lvalues.
            for (uint8_t r = 0u; r < 16u; r += 1u)
            {
                if (cs_slot[r] != 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, r, WF_REG_RBP, 0u, 0u, cs_slot[r]));
                }
            }

            // 8. Reload any register-held memory objects and assign outputs to their C lvalues in order.
            for (uint32_t i = 0u; i < n_ops; i += 1u)
            {
                if (mem_reload[i])
                {
                    wf_asm_reload_object_cold(eng, mem_obj[i]);
                }
            }
            for (uint32_t i = 0u; i < n_outs; i += 1u)
            {
                if (plan.op[i].kind == WF_AEXT_KIND_REG || plan.op[i].is_flag)
                {
                    WfVal dst_place = place[i];
                    if (addr_slot[i] != 0)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, addr_slot[i]));
                        dst_place = (dst_place & ~UINT64_C(15)) | (uint64_t)WF_REG_R8;
                    }
                    uint32_t val_ty = plan.op[i].is_flag ? wf_ty_scalar(2u, true) : plan.op[i].ty;
                    if (!plan.op[i].is_flag && wf_ty_is_bool(val_ty))
                    {
                        val_ty = wf_ty_scalar(0u, true);
                        dst_place &= ~((uint64_t)BUSTER_WF_TY_PUNSIGNED << 8);
                    }
                    const WfVal value = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, val_ty, out_slot[i]);
                    (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, dst_place, value, WF_REG_RAX);
                }
            }
        }
    }
    return ok;
}
