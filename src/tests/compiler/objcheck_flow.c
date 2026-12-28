// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_objcheck's flow and unwinding rules (#5837); tests/compiler/objcheck.c includes it and has the rules' list.
//
// oc_flow follows each function from its entry, one basic block at a time, until no block's entry state changes. A state
// (OcState) has a value for each general register and for each stack slot that holds something a rule asks about: a
// callee-saved register's value at entry, the return address, or a stack pointer. Values only lose precision where paths
// meet, so it ends. Two paths that meet with the stack pointer at two known distances break stack-join.
//
// .eh_frame is read once, and its rows are proven against the state at every reachable instruction, with no fallback.

enum OcValKind
{
    OC_VAL_ANY,   // unknown, but for its remainder by 16 when mod is below 16
    OC_VAL_CONST, // off
    OC_VAL_ENTRY, // what register id held at the function's entry, plus off
    OC_VAL_ALIGN, // what the masking instruction id left, which is a multiple of 16, plus off
    OC_VAL_RET,   // the return address
};

// Registers by their number in an encoding: rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8 to r15.
#define BUSTER_OC_RAX 0u
#define BUSTER_OC_RCX 1u
#define BUSTER_OC_RDX 2u
#define BUSTER_OC_RBX 3u
#define BUSTER_OC_RSP 4u
#define BUSTER_OC_RBP 5u
#define BUSTER_OC_RSI 6u
#define BUSTER_OC_RDI 7u
#define BUSTER_OC_R11 11u
#define BUSTER_OC_NONE 255u
#define BUSTER_OC_CALLEE_SAVED 0xF028u // rbx, rbp, r12 to r15
#define BUSTER_OC_NO_MOD 16u

typedef struct OcVal OcVal;
struct OcVal
{
    int64_t off;
    uint32_t id;
    uint8_t kind;
    uint8_t mod;
    uint16_t pad;
};

typedef struct OcSlot OcSlot;
struct OcSlot
{
    OcVal at; // OC_VAL_ENTRY of rsp, or OC_VAL_ALIGN
    OcVal val;
};

typedef struct OcState OcState;
struct OcState
{
    OcVal reg[16];
    OcSlot slot[BUSTER_OC_SLOTS];
    uint32_t slots;
};

typedef struct OcOperand OcOperand;
struct OcOperand
{
    char kind; // 'r' a general register, 'v' another one, 'm' memory, 'i' a constant, 'l' a branch's target
    uint8_t reg;
    uint8_t base;
    uint8_t index;
    uint8_t scale;
    uint8_t width; // of a register
    bool other_segment;
    bool rip;
    int64_t value; // a constant or a displacement
};

enum OcRegRule
{
    OC_REG_SAME = 0,       // unchanged in the register itself (DW_CFA_same_value / initial)
    OC_REG_UNDEFINED = 1,  // DW_CFA_undefined: caller value unavailable
    OC_REG_OFFSET = 2,     // saved in memory at CFA + reg_off
    OC_REG_REGISTER = 3,   // saved in another register src_reg (DW_CFA_register)
    OC_REG_EXPRESSION = 4, // saved in memory at address computed by DWARF expr (DW_CFA_expression)
    OC_REG_VAL_OFFSET = 5, // value itself is CFA + reg_off (DW_CFA_val_offset[_sf])
    OC_REG_VAL_EXPR = 6,   // value itself is computed by DWARF expr (DW_CFA_val_expression)
};

// One row of a function's unwinding program: from .text address FROM on, the caller's stack pointer (the CFA) is REG + OFF
// or what the expression says, and each register 0..15 and 16 (return address) has an explicit DWARF CFI rule.
typedef struct OcRow OcRow;
struct OcRow
{
    uint64_t from;
    int64_t off;
    uint32_t reg;
    uint32_t expr; // in .eh_frame, when expr_bytes isn't 0
    uint32_t expr_bytes;
    uint8_t rule[17];
    uint8_t src_reg[17];
    int64_t reg_off[17];
    uint32_t reg_expr[17];
    uint32_t reg_expr_bytes[17];
};

typedef struct OcFde OcFde;
struct OcFde
{
    uint64_t start;
    uint64_t end;
    uint32_t row_first;
    uint32_t row_end;
    const char* unread; // why its program can't be read, or NULL
};

typedef struct OcFlow OcFlow;
struct OcFlow
{
    const WfObjFunc* f;
    const OcFde* fde;
    OcState** at; // by instruction of the function, the state a branch brings there
    bool* leader;
    WfCorpusVec work; // uint32_t
    bool leaf;
    const char* fallback;
};

typedef struct OcUnwind OcUnwind;
struct OcUnwind
{
    WfCorpusVec fdes; // by start
    WfCorpusVec rows;
};

// ---------------------------------------------------------------------------
// Values
// ---------------------------------------------------------------------------

static OcVal oc_any(uint32_t mod)
{
    return (OcVal){ .kind = OC_VAL_ANY, .mod = (uint8_t)mod };
}

static OcVal oc_val(enum OcValKind kind, uint32_t id, int64_t off)
{
    return (OcVal){ .kind = (uint8_t)kind, .id = id, .off = off, .mod = BUSTER_OC_NO_MOD };
}

// The remainder by 16. At a function's entry the stack pointer is 8 past a multiple of it.
static uint32_t oc_mod(OcVal v)
{
    uint32_t mod = v.mod;
    if (v.kind == OC_VAL_CONST || v.kind == OC_VAL_ALIGN)
    {
        mod = (uint32_t)v.off & 15u;
    }
    else if (v.kind == OC_VAL_ENTRY && v.id == BUSTER_OC_RSP)
    {
        mod = (uint32_t)((uint64_t)v.off + 8u) & 15u;
    }
    return mod;
}

static bool oc_is_stack(OcVal v)
{
    return v.kind == OC_VAL_ALIGN || (v.kind == OC_VAL_ENTRY && v.id == BUSTER_OC_RSP);
}

static bool oc_same_base(OcVal a, OcVal b)
{
    return a.kind == b.kind && a.id == b.id;
}

static bool oc_same(OcVal a, OcVal b)
{
    return oc_same_base(a, b) && a.off == b.off && a.mod == b.mod;
}

static OcVal oc_plus(OcVal v, int64_t n)
{
    if (v.kind == OC_VAL_ANY || v.kind == OC_VAL_RET)
    {
        v = oc_any(v.mod < 16u ? (uint32_t)((uint64_t)v.mod + (uint64_t)n) & 15u : BUSTER_OC_NO_MOD);
    }
    else
    {
        v.off = (int64_t)((uint64_t)v.off + (uint64_t)n);
    }
    return v;
}

static OcVal oc_add(OcVal a, OcVal b)
{
    const uint32_t ma = oc_mod(a);
    const uint32_t mb = oc_mod(b);
    return b.kind == OC_VAL_CONST   ? oc_plus(a, b.off)
           : a.kind == OC_VAL_CONST ? oc_plus(b, a.off)
                                    : oc_any(ma < 16u && mb < 16u ? (ma + mb) & 15u : BUSTER_OC_NO_MOD);
}

static OcVal oc_sub(OcVal a, OcVal b)
{
    const uint32_t ma = oc_mod(a);
    const uint32_t mb = oc_mod(b);
    return b.kind == OC_VAL_CONST                          ? oc_plus(a, (int64_t)(0u - (uint64_t)b.off))
           : a.kind != OC_VAL_ANY && oc_same_base(a, b) ? oc_val(OC_VAL_CONST, 0u, (int64_t)((uint64_t)a.off - (uint64_t)b.off))
                                                           : oc_any(ma < 16u && mb < 16u ? (ma - mb) & 15u : BUSTER_OC_NO_MOD);
}

// The low 32 bits of V, zero-extended.
static OcVal oc_low(OcVal v)
{
    return v.kind == OC_VAL_CONST ? oc_val(OC_VAL_CONST, 0u, (int64_t)(uint32_t)v.off) : oc_any(oc_mod(v));
}

static OcVal oc_join(OcVal a, OcVal b)
{
    const uint32_t mod = oc_mod(a);
    return oc_same(a, b) ? a : oc_any(mod == oc_mod(b) ? mod : BUSTER_OC_NO_MOD);
}

static const OcVal* oc_find_slot(const OcState* s, OcVal at)
{
    const OcVal* found = NULL;
    for (uint32_t i = 0u; i < s->slots; i += 1u)
    {
        found = oc_same_base(s->slot[i].at, at) && s->slot[i].at.off == at.off ? &s->slot[i].val : found;
    }
    return found;
}

// Forgets the slots of AT's base that share a byte with [AT, AT + BYTES).
static void oc_kill_slots(OcState* s, OcVal at, int64_t bytes)
{
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < s->slots; i += 1u)
    {
        const OcSlot slot = s->slot[i];
        const bool dead = oc_same_base(slot.at, at) && slot.at.off < at.off + bytes && at.off < slot.at.off + 8;
        s->slot[kept] = slot;
        kept += dead ? 0u : 1u;
    }
    s->slots = kept;
}

// ---------------------------------------------------------------------------
// Operands
// ---------------------------------------------------------------------------

static uint8_t oc_reg_number(const char* name, uint8_t* width)
{
    static const char* const names[4][8] = {
        { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi" },
        { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" },
        { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" },
        { "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil" },
    };
    static const char* const high[4] = { "ah", "ch", "dh", "bh" };
    uint8_t found = BUSTER_OC_NONE;
    for (uint32_t w = 0u; w < 4u; w += 1u)
    {
        for (uint32_t r = 0u; r < 8u; r += 1u)
        {
            if (strcmp(name, names[w][r]) == 0 || (w == 3u && r < 4u && strcmp(name, high[r]) == 0))
            {
                found = (uint8_t)r;
                *width = (uint8_t)(8u >> w);
            }
        }
    }
    if (found == BUSTER_OC_NONE && name[0] == 'r' && name[1] >= '0' && name[1] <= '9')
    {
        char* end = NULL;
        found = (uint8_t)strtoul(name + 1, &end, 10);
        *width = *end == 'd' ? 4u : *end == 'w' ? 2u : *end == 'b' ? 1u : 8u;
    }
    return found;
}

static uint8_t oc_vector_width(const char* name)
{
    return strncmp(name, "xmm", 3u) == 0 ? 16u : strncmp(name, "ymm", 3u) == 0 ? 32u : strncmp(name, "zmm", 3u) == 0 ? 64u : 8u;
}

// Reads one operand of AT&T syntax, without its spaces: %REG, $CONST, *OPERAND, or [%SEG:][DISP][(BASE,INDEX,SCALE)].
static OcOperand oc_operand(char* text)
{
    OcOperand o = {
        .reg = BUSTER_OC_NONE,
        .base = BUSTER_OC_NONE,
        .index = BUSTER_OC_NONE,
        .scale = 1u,
    };
    text += text[0] == '*' ? 1 : 0;
    char* const mask = strchr(text, '{'); // {%k1}{z}
    if (mask != NULL && mask != text)
    {
        *mask = '\0';
    }
    char* const colon = strchr(text, ':');
    uint8_t width = 0u;
    if (colon != NULL)
    {
        o.other_segment = strncmp(text, "%fs", 3u) == 0 || strncmp(text, "%gs", 3u) == 0;
        text = colon + 1;
    }
    char* const paren = strchr(text, '(');
    if (text[0] == '%')
    {
        o.reg = oc_reg_number(text + 1, &o.width);
        o.kind = o.reg != BUSTER_OC_NONE ? 'r' : 'v';
        o.width = o.reg != BUSTER_OC_NONE ? o.width : oc_vector_width(text + 1);
    }
    else if (text[0] == '$')
    {
        o.kind = 'i';
        o.value = text[1] == '-' ? (int64_t)(0u - strtoull(text + 2, NULL, 16)) : (int64_t)strtoull(text + 1, NULL, 16);
    }
    else
    {
        o.kind = 'm';
        o.value = text[0] == '-' ? (int64_t)(0u - strtoull(text + 1, NULL, 16)) : (int64_t)strtoull(text, NULL, 16);
        char* const inside = paren != NULL ? paren + 1 : NULL;
        char* const close = inside != NULL ? strchr(inside, ')') : NULL;
        if (close != NULL)
        {
            *close = '\0';
            char* const comma = strchr(inside, ',');
            if (comma != NULL)
            {
                *comma = '\0';
                char* const second = strchr(comma + 1, ',');
                if (second != NULL)
                {
                    *second = '\0';
                    o.scale = (uint8_t)strtoul(second + 1, NULL, 10);
                }
                // An index that is no general register, a vector's, still makes the address unknown.
                o.index = comma[1] == '%' ? oc_reg_number(comma + 2, &width) : BUSTER_OC_NONE;
                o.index = o.index == BUSTER_OC_NONE && comma[1] == '%' ? BUSTER_OC_NONE - 1u : o.index;
            }
            o.rip = strcmp(inside, "%rip") == 0 || strcmp(inside, "%eip") == 0;
            o.base = inside[0] == '%' && !o.rip ? oc_reg_number(inside + 1, &width) : BUSTER_OC_NONE;
        }
    }
    return o;
}

// Splits IN's operands. More than BUSTER_OC_OPERANDS, which only AVX-512 forms have, lose their first ones.
static uint32_t oc_operands(const WfObjInsn* in, OcOperand out[BUSTER_OC_OPERANDS])
{
    char buf[256];
    uint32_t count = 0u;
    snprintf(buf, sizeof(buf), "%s", in->operands);
    char* start = buf;
    uint32_t depth = 0u;
    bool more = buf[0] != '\0';
    for (char* p = buf; more; p += 1)
    {
        depth += *p == '(' ? 1u : 0u;
        depth -= *p == ')' && depth != 0u ? 1u : 0u;
        more = *p != '\0';
        if (!more || (*p == ',' && depth == 0u))
        {
            *p = '\0';
            start += strspn(start, " ");
            if (count == BUSTER_OC_OPERANDS)
            {
                memmove(out, out + 1, (BUSTER_OC_OPERANDS - 1u) * sizeof(out[0]));
                count -= 1u;
            }
            out[count] = oc_operand(start);
            count += 1u;
            start = p + 1;
        }
    }
    return count;
}

static OcVal oc_address(const OcState* s, const OcOperand* o)
{
    OcVal v = o->rip || o->other_segment ? oc_any(BUSTER_OC_NO_MOD) : o->base != BUSTER_OC_NONE ? s->reg[o->base] : oc_val(OC_VAL_CONST, 0u, 0);
    if (o->index != BUSTER_OC_NONE)
    {
        const OcVal i = o->index < 16u ? s->reg[o->index] : oc_any(BUSTER_OC_NO_MOD);
        const uint32_t mod = oc_mod(i);
        v = oc_add(v, i.kind == OC_VAL_CONST ? oc_val(OC_VAL_CONST, 0u, (int64_t)((uint64_t)i.off * o->scale)) : oc_any(mod < 16u ? (mod * o->scale) & 15u : BUSTER_OC_NO_MOD));
    }
    return oc_plus(v, o->value);
}

// ---------------------------------------------------------------------------
// One instruction
// ---------------------------------------------------------------------------

static bool oc_starts(const char* text, const char* prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static bool oc_starts_any(const char* text, const char* const* prefixes)
{
    bool found = false;
    for (; *prefixes != NULL && !found; prefixes += 1)
    {
        found = oc_starts(text, *prefixes);
    }
    return found;
}

// Whether the instruction leaves its last operand as it was.
static bool oc_only_reads(const char* m, uint32_t operands)
{
    static const char* const readers[] = {
        "test", "ucomi", "comi", "vucomi", "vcomi", "ptest", "vptest", "vtest", "push", "nop", "prefetch", "call", "jmp", "ldmxcsr", "vldmxcsr", "fld", "fild",
        "fadd", "fsub", "fmul", "fdiv", "fiadd", "fisub", "fimul", "fidiv", "fcom", "fucom", "ficom", "clflush", "clwb", "out", "scas", "xrstor", "fxrstor", "frstor", NULL,
    };
    static const char* const one[] = { "mul", "imul", "div", "idiv", NULL };
    const bool bit_test = m[0] == 'b' && m[1] == 't' && (m[2] == '\0' || m[2] == 'w' || m[2] == 'l' || m[2] == 'q');
    return oc_starts_any(m, readers) || bit_test || (oc_starts(m, "cmp") && !oc_starts(m, "cmpxchg")) || (operands == 1u && oc_starts_any(m, one));
}

// The general registers that the instruction writes without naming them.
static uint32_t oc_implicit_writes(const char* m, uint32_t operands)
{
    static const struct
    {
        const char* prefix;
        uint32_t writes;
    } rows[] = {
        { "cltd", 1u << BUSTER_OC_RDX },
        { "cqto", 1u << BUSTER_OC_RDX },
        { "cwtd", 1u << BUSTER_OC_RDX },
        { "cltq", 1u << BUSTER_OC_RAX },
        { "cwtl", 1u << BUSTER_OC_RAX },
        { "cbtw", 1u << BUSTER_OC_RAX },
        { "cpuid", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RBX) | (1u << BUSTER_OC_RCX) | (1u << BUSTER_OC_RDX) },
        { "rdtsc", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RCX) | (1u << BUSTER_OC_RDX) },
        { "rdpmc", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RDX) },
        { "xgetbv", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RDX) },
        { "syscall", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RCX) | (1u << BUSTER_OC_R11) },
        { "cmpxchg", (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RDX) },
        { "lahf", 1u << BUSTER_OC_RAX },
        { "xlat", 1u << BUSTER_OC_RAX },
        { "pcmpestri", 1u << BUSTER_OC_RCX },
        { "pcmpistri", 1u << BUSTER_OC_RCX },
        { "vpcmpestri", 1u << BUSTER_OC_RCX },
        { "vpcmpistri", 1u << BUSTER_OC_RCX },
        { "loop", 1u << BUSTER_OC_RCX },
    };
    static const char* const wide[] = { "mul", "imul", "div", "idiv", NULL };
    uint32_t writes = operands == 1u && oc_starts_any(m, wide) ? (1u << BUSTER_OC_RAX) | (1u << BUSTER_OC_RDX) : 0u;
    for (uint32_t i = 0u; i < sizeof(rows) / sizeof(rows[0]); i += 1u)
    {
        writes |= oc_starts(m, rows[i].prefix) ? rows[i].writes : 0u;
    }
    return writes;
}

static bool oc_is_string(const WfObjInsn* in)
{
    return strstr(in->operands, "%es:(%rdi)") != NULL || oc_starts(in->mnemonic, "lods") || oc_starts(in->mnemonic, "outs");
}

// How many bytes the instruction writes to its last operand, which is in memory.
static uint32_t oc_store_bytes(const char* m, const OcOperand* from)
{
    static const char* const four[] = { "movss", "vmovss", "movd", "vmovd", "fsts", "fstps", "fistl", "fistpl", "stmxcsr", "vstmxcsr", "extractps", "vextractps", NULL };
    static const char* const eight[] = { "movsd", "vmovsd", "movq", "vmovq", "movl", "vmovl", "movh", "vmovh", "fstl", "fstpl", "fistpll", "fisttpll", NULL };
    const size_t len = strlen(m);
    const char last = len != 0u ? m[len - 1u] : '\0';
    uint32_t bytes = last == 'b' ? 1u : last == 'w' ? 2u : last == 'l' ? 4u : 8u;
    if (oc_starts(m, "set"))
    {
        bytes = 1u;
    }
    else if (oc_starts(m, "fnstcw") || oc_starts(m, "fnstsw") || strcmp(m, "fistps") == 0 || strcmp(m, "fists") == 0)
    {
        bytes = 2u;
    }
    else if (oc_starts(m, "fstpt"))
    {
        bytes = 10u;
    }
    else if (oc_starts(m, "cmpxchg16b"))
    {
        bytes = 16u;
    }
    else if (from != NULL && from->kind == 'r' && !oc_starts(m, "sh") && !oc_starts(m, "sa") && !oc_starts(m, "ro"))
    {
        bytes = from->width;
    }
    else if (m[0] == 'f' || (from != NULL && from->kind == 'v'))
    {
        const bool narrow = strcmp(m, "fistpll") != 0 && oc_starts_any(m, four);
        bytes = narrow ? 4u : oc_starts_any(m, eight) ? 8u : from != NULL ? from->width : 8u;
    }
    return bytes;
}

static void oc_flow_fallback(OcFlow* w, const char* reason)
{
    w->fallback = w->fallback == NULL ? reason : w->fallback;
}

// An access of BYTES at V, which must be in the frame if it is known to be on the stack. A function that calls nothing may
// also use the 128 bytes under its stack pointer.
static void oc_access(Oc* c, const OcFlow* w, const OcState* s, const WfObjInsn* in, OcVal v, uint32_t bytes, bool store)
{
    const OcVal sp = s->reg[BUSTER_OC_RSP];
    if (oc_is_stack(v) && oc_same_base(v, sp) && v.off < sp.off - (w->leaf ? BUSTER_OC_RED_ZONE : 0))
    {
        oc_fail(c, OC_RULE_FRAME_BOUNDS, w->f->name, in->addr, "%s %s is %lld bytes below the stack pointer", in->mnemonic, in->operands, (long long)(sp.off - v.off));
    }
    if (store && oc_is_stack(v) && v.kind == OC_VAL_ENTRY && v.off < 8 && v.off + (int64_t)bytes > 0)
    {
        oc_fail(c, OC_RULE_RETURN_ADDRESS, w->f->name, in->addr, "%s %s writes over the return address", in->mnemonic, in->operands);
    }
}

// A store of V, which is kept if a rule may ask for it.
static void oc_store(Oc* c, OcFlow* w, OcState* s, const WfObjInsn* in, OcVal at, uint32_t bytes, OcVal v)
{
    oc_access(c, w, s, in, at, bytes, true);
    if (oc_is_stack(at))
    {
        const bool saved = v.kind == OC_VAL_ENTRY && v.id < 16u && ((BUSTER_OC_CALLEE_SAVED >> v.id) & 1u) != 0u && v.off == 0;
        const bool stack = oc_is_stack(v) && (oc_same(v, s->reg[BUSTER_OC_RSP]) || oc_same(v, s->reg[BUSTER_OC_RBP]));
        // A stack pointer below an array of variable length, of which only the remainder is known.
        const bool below = v.kind == OC_VAL_ANY && v.mod < 16u && oc_same(v, s->reg[BUSTER_OC_RSP]);
        oc_kill_slots(s, at, (int64_t)bytes);
        if (bytes == 8u && (saved || stack || below || v.kind == OC_VAL_RET))
        {
            if (s->slots < BUSTER_OC_SLOTS)
            {
                s->slot[s->slots] = (OcSlot){ .at = at, .val = v };
                s->slots += 1u;
            }
            else if (!below)
            {
                oc_flow_fallback(w, "it saves too many stack pointers and registers");
            }
        }
    }
}

static OcVal oc_load(Oc* c, const OcFlow* w, const OcState* s, const WfObjInsn* in, OcVal at, uint32_t bytes)
{
    oc_access(c, w, s, in, at, bytes, false);
    const OcVal* const slot = oc_is_stack(at) && bytes == 8u ? oc_find_slot(s, at) : NULL;
    return slot != NULL ? *slot : oc_any(BUSTER_OC_NO_MOD);
}

static void oc_push(Oc* c, OcFlow* w, OcState* s, const WfObjInsn* in, OcVal v)
{
    s->reg[BUSTER_OC_RSP] = oc_plus(s->reg[BUSTER_OC_RSP], -8);
    oc_store(c, w, s, in, s->reg[BUSTER_OC_RSP], 8u, v);
}

static OcVal oc_pop(Oc* c, const OcFlow* w, OcState* s, const WfObjInsn* in)
{
    const OcVal v = oc_load(c, w, s, in, s->reg[BUSTER_OC_RSP], 8u);
    s->reg[BUSTER_OC_RSP] = oc_plus(s->reg[BUSTER_OC_RSP], 8);
    return v;
}

// V masked by the constant MASK. Clearing low bits moves the stack pointer by an amount that depends on the caller, unless
// it is the alignment that the ABI already gives; ID names what is left.
static OcVal oc_and(OcState* s, OcVal v, int64_t mask, uint32_t id)
{
    const uint64_t low = 0u - (uint64_t)mask;
    const bool clears = mask < 0 && (low & (low - 1u)) == 0u && low >= 16u;
    OcVal result = oc_any(clears || (mask >= 0 && (mask & 15) == 0) ? 0u : BUSTER_OC_NO_MOD);
    if (clears && oc_is_stack(v) && low == 16u)
    {
        result = oc_plus(v, -(int64_t)oc_mod(v));
    }
    else if (clears && oc_is_stack(v))
    {
        // What an earlier pass through the same instruction left is another address.
        for (uint32_t r = 0u; r < 16u; r += 1u)
        {
            s->reg[r] = s->reg[r].kind == OC_VAL_ALIGN && s->reg[r].id == id ? oc_any(oc_mod(s->reg[r])) : s->reg[r];
        }
        uint32_t kept = 0u;
        for (uint32_t i = 0u; i < s->slots; i += 1u)
        {
            const OcSlot slot = s->slot[i];
            const bool stale = (slot.at.kind == OC_VAL_ALIGN && slot.at.id == id) || (slot.val.kind == OC_VAL_ALIGN && slot.val.id == id);
            s->slot[kept] = slot;
            kept += stale ? 0u : 1u;
        }
        s->slots = kept;
        result = oc_val(OC_VAL_ALIGN, id, 0);
    }
    return result;
}

// What an instruction with a general register as its last operand leaves there.
static OcVal oc_result(OcState* s, const WfObjInsn* in, const OcOperand* ops, uint32_t n, uint32_t id, OcVal loaded)
{
    const char* const m = in->mnemonic;
    const OcOperand* const to = &ops[n - 1u];
    const OcVal old = s->reg[to->reg];
    const bool two = n == 2u;
    const OcVal from = n < 2u ? oc_any(BUSTER_OC_NO_MOD) : ops[0].kind == 'i' ? oc_val(OC_VAL_CONST, 0u, ops[0].value) : ops[0].kind == 'r' ? s->reg[ops[0].reg] : loaded;
    const bool same = two && ops[0].kind == 'r' && ops[0].reg == to->reg && ops[0].width == to->width;
    const bool plain = m[0] == 'm' && (strcmp(m, "movq") == 0 || strcmp(m, "movl") == 0 || strcmp(m, "movabsq") == 0 || strcmp(m, "movslq") == 0);
    OcVal v = oc_any(BUSTER_OC_NO_MOD);
    if (two && plain)
    {
        v = strcmp(m, "movslq") == 0 ? oc_any(oc_mod(from)) : from;
    }
    else if (two && oc_starts(m, "lea"))
    {
        v = oc_address(s, &ops[0]);
    }
    else if (two && (oc_starts(m, "xor") || oc_starts(m, "sub")) && same)
    {
        v = oc_val(OC_VAL_CONST, 0u, 0);
    }
    else if (two && (strcmp(m, "addq") == 0 || strcmp(m, "addl") == 0))
    {
        v = oc_add(old, from);
    }
    else if (two && (strcmp(m, "subq") == 0 || strcmp(m, "subl") == 0))
    {
        v = oc_sub(old, from);
    }
    else if (two && (strcmp(m, "andq") == 0 || strcmp(m, "andl") == 0) && from.kind == OC_VAL_CONST)
    {
        v = to->width == 8u ? oc_and(s, old, from.off, id) : oc_any((from.off & 15) == 0 ? 0u : BUSTER_OC_NO_MOD);
    }
    else if (two && oc_starts(m, "shl") && ops[0].kind == 'i' && ops[0].value >= 4)
    {
        v = oc_any(0u);
    }
    else if (n == 1u && oc_starts(m, "neg"))
    {
        v = oc_sub(oc_val(OC_VAL_CONST, 0u, 0), old);
    }
    else if (n == 1u && (oc_starts(m, "inc") || oc_starts(m, "dec")))
    {
        v = oc_plus(old, m[0] == 'i' ? 1 : -1);
    }
    return to->width == 8u ? v : to->width == 4u ? oc_low(v) : oc_any(BUSTER_OC_NO_MOD);
}

// Follows any instruction but a branch, a call or a return. ID is its index in the object.
static void oc_step(Oc* c, OcFlow* w, OcState* s, uint32_t id)
{
    const WfObjInsn* const in = &oc_insns(c)[id];
    const char* const m = in->mnemonic;
    OcOperand ops[BUSTER_OC_OPERANDS];
    const uint32_t n = oc_operands(in, ops);
    static const char* const stack[] = { "pushq", "pushw", "pushf", "popq", "popw", "popf", NULL };
    // `lock orl $0, -64(%rsp)`, a fence, writes back what it read, wherever that is.
    const bool fence = n == 2u && ops[0].kind == 'i' && ops[0].value == 0 && ops[1].kind == 'm' && (oc_starts(m, "or") || oc_starts(m, "add"));
    const bool lea = fence || (oc_starts(m, "lea") && strcmp(m, "leave") != 0); // an address that is not accessed
    const bool reads = oc_only_reads(m, n);
    if (oc_starts_any(m, stack))
    {
        const bool flags = strcmp(m, "pushfq") == 0 || strcmp(m, "popfq") == 0;
        if ((!flags && n != 1u) || m[strlen(m) - 1u] != 'q')
        {
            oc_flow_fallback(w, "it pushes or pops other than 8 bytes");
        }
        else if (m[1] == 'u')
        {
            const OcVal v = flags ? oc_any(BUSTER_OC_NO_MOD) : ops[0].kind == 'r' ? s->reg[ops[0].reg] : ops[0].kind == 'm' ? oc_load(c, w, s, in, oc_address(s, &ops[0]), 8u) : oc_any(BUSTER_OC_NO_MOD);
            oc_push(c, w, s, in, v);
        }
        else
        {
            const OcVal v = oc_pop(c, w, s, in);
            if (!flags && ops[0].kind == 'r')
            {
                s->reg[ops[0].reg] = v;
            }
            else if (!flags && ops[0].kind == 'm')
            {
                oc_store(c, w, s, in, oc_address(s, &ops[0]), 8u, v);
            }
        }
    }
    else if (strcmp(m, "leave") == 0)
    {
        s->reg[BUSTER_OC_RSP] = s->reg[BUSTER_OC_RBP];
        s->reg[BUSTER_OC_RBP] = oc_pop(c, w, s, in);
    }
    else if (oc_starts(m, "enter"))
    {
        oc_flow_fallback(w, "it has an enter instruction");
    }
    else if (oc_is_string(in))
    {
        const bool stores = oc_starts(m, "movs") || oc_starts(m, "stos") || oc_starts(m, "ins");
        if (stores)
        {
            oc_store(c, w, s, in, s->reg[BUSTER_OC_RDI], 1u, oc_any(BUSTER_OC_NO_MOD));
        }
        s->reg[BUSTER_OC_RDI] = oc_any(BUSTER_OC_NO_MOD);
        s->reg[BUSTER_OC_RSI] = oc_any(BUSTER_OC_NO_MOD);
        s->reg[BUSTER_OC_RCX] = oc_any(BUSTER_OC_NO_MOD);
        s->reg[BUSTER_OC_RAX] = oc_starts(m, "lods") ? oc_any(BUSTER_OC_NO_MOD) : s->reg[BUSTER_OC_RAX];
    }
    else if (n != 0u && !oc_starts(m, "nop"))
    {
        OcVal loaded = oc_any(BUSTER_OC_NO_MOD);
        const OcOperand* const to = &ops[n - 1u];
        const OcVal source = n == 2u && ops[0].kind == 'r' ? s->reg[ops[0].reg] : oc_any(BUSTER_OC_NO_MOD);
        for (uint32_t i = 0u; i < n && !lea; i += 1u)
        {
            if (ops[i].kind == 'm' && (i + 1u < n || reads))
            {
                loaded = oc_load(c, w, s, in, oc_address(s, &ops[i]), strcmp(m, "movq") == 0 ? 8u : 1u);
            }
        }
        if (to->kind == 'm' && !reads && !lea)
        {
            const bool whole = strcmp(m, "movq") == 0 && n == 2u && ops[0].kind == 'r';
            oc_store(c, w, s, in, oc_address(s, to), oc_store_bytes(m, n > 1u ? &ops[0] : NULL), whole ? source : oc_any(BUSTER_OC_NO_MOD));
        }
        const OcVal result = to->kind == 'r' && !reads ? oc_result(s, in, ops, n, id, loaded) : oc_any(BUSTER_OC_NO_MOD);
        const OcVal old = to->kind == 'r' ? s->reg[to->reg] : oc_any(BUSTER_OC_NO_MOD);
        const bool swap = strcmp(m, "xchgq") == 0 && n == 2u && ops[0].kind == 'r' && to->kind == 'r';
        // xchg and xadd also write their first operand, and mulx the one before its last.
        if (swap)
        {
            s->reg[ops[0].reg] = old;
        }
        else if ((oc_starts(m, "xchg") || oc_starts(m, "xadd")) && n == 2u && ops[0].kind == 'r')
        {
            s->reg[ops[0].reg] = oc_any(BUSTER_OC_NO_MOD);
        }
        if (oc_starts(m, "mulx") && ops[n - 2u].kind == 'r')
        {
            s->reg[ops[n - 2u].reg] = oc_any(BUSTER_OC_NO_MOD);
        }
        if (to->kind == 'r' && !reads)
        {
            s->reg[to->reg] = swap ? source : result;
        }
    }
    const uint32_t implicit = oc_implicit_writes(m, n);
    for (uint32_t r = 0u; r < 16u; r += 1u)
    {
        s->reg[r] = ((implicit >> r) & 1u) != 0u ? oc_any(BUSTER_OC_NO_MOD) : s->reg[r];
    }
}

// ---------------------------------------------------------------------------
// .eh_frame
// ---------------------------------------------------------------------------

typedef struct OcReader OcReader;
struct OcReader
{
    const uint8_t* data; // .eh_frame
    uint32_t at;
    uint32_t end;
    bool bad;
};

static uint64_t oc_read(OcReader* r, uint32_t bytes)
{
    uint64_t v = 0u;
    if (bytes > r->end - r->at)
    {
        r->bad = true;
        r->at = r->end;
    }
    else
    {
        memcpy(&v, r->data + r->at, bytes);
        r->at += bytes;
    }
    return v;
}

static uint64_t oc_leb(OcReader* r, bool is_signed)
{
    uint64_t v = 0u;
    uint32_t shift = 0u;
    uint64_t byte = 0x80u;
    while ((byte & 0x80u) != 0u && !r->bad && shift < 64u)
    {
        byte = oc_read(r, 1u);
        v |= (byte & 0x7Fu) << shift;
        shift += 7u;
    }
    if ((byte & 0x80u) != 0u)
    {
        r->bad = true;
    }
    return is_signed && shift < 64u && (byte & 0x40u) != 0u ? v | (UINT64_MAX << shift) : v;
}

// DWARF numbers rdx, rcx, rsi, rdi, rbp and rsp in another order than the encodings; 16 is the return address.
static uint32_t oc_dwarf_reg(uint64_t reg)
{
    static const uint8_t low[8] = { BUSTER_OC_RAX, BUSTER_OC_RDX, BUSTER_OC_RCX, BUSTER_OC_RBX, BUSTER_OC_RSI, BUSTER_OC_RDI, BUSTER_OC_RBP, BUSTER_OC_RSP };
    return reg < 8u ? low[reg] : reg <= 16u ? (uint32_t)reg : BUSTER_OC_NONE;
}

typedef struct OcCie OcCie;
struct OcCie
{
    uint32_t program;
    uint32_t end;
    uint64_t code_align;
    int64_t data_align;
    bool augmented;
    const char* unread;
};

static OcCie oc_cie(const uint8_t* data, uint32_t bytes, uint32_t at)
{
    OcCie cie = {
        .unread = "its unwinding entry has a common part that this tool can't read",
    };
    OcReader r = {
        .data = data,
        .at = at,
        .end = bytes,
    };
    const uint64_t length = oc_read(&r, 4u);
    if (!r.bad && length < 0xFFFFFFF0u && length <= bytes - r.at)
    {
        r.end = r.at + (uint32_t)length;
        const uint64_t id = oc_read(&r, 4u);
        const uint64_t version = oc_read(&r, 1u);
        const char* const augmentation = (const char*)data + r.at;
        while (!r.bad && oc_read(&r, 1u) != 0u)
        {
        }
        cie.code_align = oc_leb(&r, false);
        cie.data_align = (int64_t)oc_leb(&r, true);
        const uint64_t ra = version == 1u ? oc_read(&r, 1u) : oc_leb(&r, false);
        const uint64_t extra = !r.bad && augmentation[0] == 'z' ? oc_leb(&r, false) : 0u;
        const uint64_t encoding = extra == 1u ? oc_read(&r, 1u) : 0u;
        // "zR" with a distance of 4 bytes, DW_EH_PE_pcrel | DW_EH_PE_sdata4.
        if (!r.bad && id == 0u && (version == 1u || version == 3u) && strcmp(augmentation, "zR") == 0 && encoding == 0x1Bu && ra == 16u)
        {
            cie.program = r.at;
            cie.end = r.end;
            cie.augmented = true;
            cie.unread = NULL;
        }
    }
    return cie;
}

static void oc_row_set_off(OcRow* row, uint64_t reg, enum OcRegRule kind, int64_t at)
{
    const uint32_t r = oc_dwarf_reg(reg);
    if (r != BUSTER_OC_NONE)
    {
        row->rule[r] = (uint8_t)kind;
        row->reg_off[r] = at;
        row->reg_expr[r] = 0u;
        row->reg_expr_bytes[r] = 0u;
    }
}

static void oc_row_restore(OcRow* row, const OcRow* initial, uint64_t reg)
{
    const uint32_t r = oc_dwarf_reg(reg);
    if (r != BUSTER_OC_NONE)
    {
        row->rule[r] = initial->rule[r];
        row->src_reg[r] = initial->src_reg[r];
        row->reg_off[r] = initial->reg_off[r];
        row->reg_expr[r] = initial->reg_expr[r];
        row->reg_expr_bytes[r] = initial->reg_expr_bytes[r];
    }
}

// Runs the program at [AT, END) on ROW. A new row starts where the program advances; ROWS, if any, gets the one before.
// Returns why it can't be read, or NULL.
static const char* oc_program(const uint8_t* data, uint32_t at, uint32_t end, const OcCie* cie, OcRow* row, WfCorpusVec* rows)
{
    const char* unread = NULL;
    const OcRow initial = *row;
    OcRow stack[8];
    uint32_t depth = 0u;
    OcReader r = {
        .data = data,
        .at = at,
        .end = end,
    };
    while (r.at < r.end && unread == NULL)
    {
        const uint32_t op = (uint32_t)oc_read(&r, 1u);
        uint64_t advance = 0u;
        if (op >> 6 == 1u)
        {
            advance = op & 0x3Fu;
        }
        else if (op >> 6 == 2u)
        {
            oc_row_set_off(row, op & 0x3Fu, OC_REG_OFFSET, (int64_t)(oc_leb(&r, false) * (uint64_t)cie->data_align));
        }
        else if (op >> 6 == 3u)
        {
            oc_row_restore(row, &initial, op & 0x3Fu);
        }
        else if (op >= 0x02u && op <= 0x04u) // DW_CFA_advance_loc1, 2 and 4
        {
            advance = oc_read(&r, 1u << (op - 2u));
        }
        else if (op == 0x05u) // DW_CFA_offset_extended
        {
            const uint64_t reg = oc_leb(&r, false);
            oc_row_set_off(row, reg, OC_REG_OFFSET, (int64_t)(oc_leb(&r, false) * (uint64_t)cie->data_align));
        }
        else if (op == 0x06u) // DW_CFA_restore_extended
        {
            oc_row_restore(row, &initial, oc_leb(&r, false));
        }
        else if (op == 0x07u || op == 0x08u) // DW_CFA_undefined, DW_CFA_same_value
        {
            const uint32_t reg = oc_dwarf_reg(oc_leb(&r, false));
            if (reg != BUSTER_OC_NONE)
            {
                row->rule[reg] = (uint8_t)(op == 0x07u ? OC_REG_UNDEFINED : OC_REG_SAME);
                row->reg_expr[reg] = 0u;
                row->reg_expr_bytes[reg] = 0u;
            }
        }
        else if (op == 0x09u) // DW_CFA_register
        {
            const uint32_t reg = oc_dwarf_reg(oc_leb(&r, false));
            const uint32_t src = oc_dwarf_reg(oc_leb(&r, false));
            if (reg != BUSTER_OC_NONE)
            {
                if (src < 16u)
                {
                    row->rule[reg] = (uint8_t)OC_REG_REGISTER;
                    row->src_reg[reg] = (uint8_t)src;
                    row->reg_expr[reg] = 0u;
                    row->reg_expr_bytes[reg] = 0u;
                }
                else
                {
                    unread = "DW_CFA_register names an unsupported register";
                }
            }
        }
        else if (op == 0x0Au) // DW_CFA_remember_state
        {
            if (depth < 8u)
            {
                stack[depth] = *row;
                depth += 1u;
            }
            else
            {
                unread = "DW_CFA_remember_state exceeded stack depth";
            }
        }
        else if (op == 0x0Bu) // DW_CFA_restore_state
        {
            if (depth != 0u)
            {
                const uint64_t from = row->from;
                depth -= 1u;
                *row = stack[depth];
                row->from = from;
            }
            else
            {
                unread = "DW_CFA_restore_state on an empty state stack";
            }
        }
        else if (op == 0x0Cu) // DW_CFA_def_cfa
        {
            row->reg = oc_dwarf_reg(oc_leb(&r, false));
            row->off = (int64_t)oc_leb(&r, false);
            row->expr_bytes = 0u;
        }
        else if (op == 0x0Du) // DW_CFA_def_cfa_register
        {
            if (row->expr_bytes != 0u)
            {
                unread = "DW_CFA_def_cfa_register used while CFA is an expression";
            }
            else
            {
                row->reg = oc_dwarf_reg(oc_leb(&r, false));
            }
        }
        else if (op == 0x0Eu) // DW_CFA_def_cfa_offset
        {
            if (row->expr_bytes != 0u)
            {
                unread = "DW_CFA_def_cfa_offset used while CFA is an expression";
            }
            else
            {
                row->off = (int64_t)oc_leb(&r, false);
            }
        }
        else if (op == 0x0Fu) // DW_CFA_def_cfa_expression
        {
            const uint64_t bytes = oc_leb(&r, false);
            r.bad = r.bad || bytes > r.end - r.at || bytes == 0u;
            row->expr = r.at;
            row->expr_bytes = r.bad ? 0u : (uint32_t)bytes;
            r.at += row->expr_bytes;
        }
        else if (op == 0x10u || op == 0x16u) // DW_CFA_expression, DW_CFA_val_expression
        {
            const uint32_t reg = oc_dwarf_reg(oc_leb(&r, false));
            const uint64_t bytes = oc_leb(&r, false);
            r.bad = r.bad || bytes > r.end - r.at || bytes == 0u;
            if (!r.bad && reg != BUSTER_OC_NONE)
            {
                row->rule[reg] = (uint8_t)(op == 0x10u ? OC_REG_EXPRESSION : OC_REG_VAL_EXPR);
                row->reg_expr[reg] = r.at;
                row->reg_expr_bytes[reg] = (uint32_t)bytes;
            }
            r.at += r.bad ? 0u : (uint32_t)bytes;
        }
        else if (op == 0x11u) // DW_CFA_offset_extended_sf
        {
            const uint64_t reg = oc_leb(&r, false);
            oc_row_set_off(row, reg, OC_REG_OFFSET, (int64_t)oc_leb(&r, true) * cie->data_align);
        }
        else if (op == 0x12u) // DW_CFA_def_cfa_sf
        {
            row->reg = oc_dwarf_reg(oc_leb(&r, false));
            row->off = (int64_t)oc_leb(&r, true) * cie->data_align;
            row->expr_bytes = 0u;
        }
        else if (op == 0x13u) // DW_CFA_def_cfa_offset_sf
        {
            if (row->expr_bytes != 0u)
            {
                unread = "DW_CFA_def_cfa_offset_sf used while CFA is an expression";
            }
            else
            {
                row->off = (int64_t)oc_leb(&r, true) * cie->data_align;
            }
        }
        else if (op == 0x14u) // DW_CFA_val_offset
        {
            const uint64_t reg = oc_leb(&r, false);
            oc_row_set_off(row, reg, OC_REG_VAL_OFFSET, (int64_t)(oc_leb(&r, false) * (uint64_t)cie->data_align));
        }
        else if (op == 0x15u) // DW_CFA_val_offset_sf
        {
            const uint64_t reg = oc_leb(&r, false);
            oc_row_set_off(row, reg, OC_REG_VAL_OFFSET, (int64_t)oc_leb(&r, true) * cie->data_align);
        }
        else if (op == 0x2Eu) // DW_CFA_GNU_args_size
        {
            (void)oc_leb(&r, false);
        }
        else if (op != 0u) // DW_CFA_nop
        {
            unread = "its unwinding program has an operation that this tool can't read";
        }
        if (advance != 0u && rows != NULL)
        {
            OcRow* const done = (OcRow*)wf_corpus_vec_add(rows, 1u, sizeof(*done));
            if (done != NULL)
            {
                *done = *row;
            }
            row->from += advance * cie->code_align;
        }
        unread = r.bad ? "its unwinding program is cut short" : unread;
    }
    return unread;
}

static int oc_fde_order(const void* a, const void* b)
{
    const OcFde* const fa = (const OcFde*)a;
    const OcFde* const fb = (const OcFde*)b;
    return (fa->start > fb->start) - (fa->start < fb->start);
}

// The relocation of the .eh_frame field at OFFSET.
static const OcRel* oc_eh_rel(const Oc* c, uint64_t offset)
{
    const OcRel key = {
        .section = c->eh_section,
        .offset = offset,
    };
    return c->rels.count != 0u ? (const OcRel*)bsearch(&key, c->rels.data, c->rels.count, sizeof(key), oc_rel_order) : NULL;
}

// Reads .eh_frame, whose entries must be the functions of .text, one each.
static void oc_unwind_read(Oc* c, OcUnwind* u)
{
    const WfObj* const o = &c->o;
    const WfObjFunc* const funcs = (const WfObjFunc*)o->funcs.data;
    const Elf64_Shdr* const sh = c->eh_section != 0u ? &o->sections[c->eh_section] : NULL;
    const uint8_t* const data = sh != NULL ? o->file + sh->sh_offset : NULL;
    const uint32_t bytes = sh != NULL ? (uint32_t)sh->sh_size : 0u;
    uint32_t at = 0u;
    while (at < bytes && oc_ok(c))
    {
        OcReader r = {
            .data = data,
            .at = at,
            .end = bytes,
        };
        const uint64_t length = oc_read(&r, 4u);
        const uint32_t id_at = r.at;
        const uint64_t id = length != 0u ? oc_read(&r, 4u) : 0u;
        if (r.bad || length >= 0xFFFFFFF0u || length > bytes - id_at || (length != 0u && length < 4u) || (id != 0u && (id > id_at || length < 13u)))
        {
            oc_fail(c, OC_RULE_UNWIND_COVER, "", sh->sh_offset + at, "the unwinding entry at .eh_frame+0x%x has a wrong length or common part", at);
        }
        else if (id != 0u)
        {
            const uint32_t end = id_at + (uint32_t)length;
            const OcRel* const rel = oc_eh_rel(c, r.at);
            uint64_t start = 0u;
            r.at += 4u;
            r.end = end;
            const uint64_t range = oc_read(&r, 4u);
            const uint64_t extra = oc_leb(&r, false);
            const bool elsewhere = rel != NULL && !oc_is_text(c, o->syms[rel->sym].st_shndx) && oc_has_flag(c, o->syms[rel->sym].st_shndx, SHF_EXECINSTR);
            if (elsewhere || (range == 0u && !r.bad))
            {
                // Of a function in another section, which is a fallback, or of one without bytes.
            }
            else if (rel == NULL || rel->type != R_X86_64_PC32 || !oc_rel_text(c, rel, 0u, &start))
            {
                oc_fail(c, OC_RULE_UNWIND_COVER, "", sh->sh_offset + at, "the unwinding entry at .eh_frame+0x%x is for nothing in .text", at);
            }
            else
            {
                const OcCie cie = oc_cie(data, bytes, id_at - (uint32_t)id);
                OcRow row = {
                    .from = start,
                    .reg = BUSTER_OC_NONE,
                };
                OcFde fde = {
                    .start = start,
                    .end = start + range,
                    .row_first = u->rows.count,
                    .unread = cie.unread != NULL ? cie.unread : extra != 0u ? "its unwinding entry has more than a frame" : NULL,
                };
                fde.unread = fde.unread == NULL ? oc_program(data, cie.program, cie.end, &cie, &row, NULL) : fde.unread;
                fde.unread = fde.unread == NULL ? oc_program(data, r.at, end, &cie, &row, &u->rows) : fde.unread;
                OcRow* const last = (OcRow*)wf_corpus_vec_add(&u->rows, 1u, sizeof(*last));
                if (last != NULL)
                {
                    *last = row;
                }
                fde.row_end = u->rows.count;
                OcFde* const added = (OcFde*)wf_corpus_vec_add(&u->fdes, 1u, sizeof(*added));
                if (added != NULL)
                {
                    *added = fde;
                }
            }
        }
        at = length == 0u ? bytes : id_at + (uint32_t)length;
    }
    OcFde* const fdes = (OcFde*)u->fdes.data;
    if (u->fdes.count != 0u)
    {
        qsort(fdes, u->fdes.count, sizeof(*fdes), oc_fde_order);
    }
    for (uint32_t i = 0u; (i < o->funcs.count || i < u->fdes.count) && oc_ok(c); i += 1u)
    {
        if (i >= u->fdes.count || (i < o->funcs.count && funcs[i].start < fdes[i].start))
        {
            oc_fail(c, OC_RULE_UNWIND_COVER, funcs[i].name, funcs[i].start, "the function has no unwinding entry");
        }
        else if (i >= o->funcs.count || fdes[i].start < funcs[i].start)
        {
            oc_fail(c, OC_RULE_UNWIND_COVER, "", fdes[i].start, "an unwinding entry starts where no function does, or is a second one");
        }
        else if (fdes[i].end != funcs[i].end)
        {
            oc_fail(c, OC_RULE_UNWIND_COVER, funcs[i].name, funcs[i].start, "its unwinding entry covers %llu bytes of its %llu", (unsigned long long)(fdes[i].end - fdes[i].start),
                    (unsigned long long)(funcs[i].end - funcs[i].start));
        }
    }
}

static bool oc_below_rsp(OcVal addr, OcVal sp)
{
    const bool same_below = oc_is_stack(addr) && oc_same_base(addr, sp) && addr.off < sp.off;
    const bool align_below = addr.kind == OC_VAL_ALIGN && sp.kind == OC_VAL_ENTRY && sp.id == BUSTER_OC_RSP &&
                             ((sp.off >= 0 && addr.off <= 0) || (sp.off >= -8 && addr.off < 0));
    return same_below || align_below;
}

// Evaluates a DWARF expression at [EXPR_OFF, EXPR_OFF + EXPR_BYTES) in .eh_frame on a 16-entry value stack.
// For DW_CFA_expression / DW_CFA_val_expression, PUSH_INIT is true and INIT_VAL is the current CFA.
// Rejects any DW_OP_deref of a stack slot strictly below the current stack pointer.
// Returns true with the top-of-stack value in *OUT_VAL, or false with a diagnostic in *ERR_OUT.
static bool oc_eval_expr(const Oc* c, const OcState* s, uint32_t expr_off, uint32_t expr_bytes, bool push_init, OcVal init_val, OcVal* out_val, const char** err_out)
{
    OcVal stk[16];
    uint32_t sp = 0u;
    if (push_init)
    {
        stk[sp++] = init_val;
    }
    OcReader r = {
        .data = c->o.file + c->o.sections[c->eh_section].sh_offset,
        .at = expr_off,
        .end = expr_off + expr_bytes,
    };
    const char* err = expr_bytes == 0u ? "its unwinding expression is empty" : NULL;
    while (r.at < r.end && err == NULL)
    {
        const uint32_t op = (uint32_t)oc_read(&r, 1u);
        if (op >= 0x70u && op <= 0x7Fu) // DW_OP_breg0..15
        {
            const int64_t off = (int64_t)oc_leb(&r, true);
            if (sp < 16u)
            {
                stk[sp++] = oc_plus(s->reg[oc_dwarf_reg(op - 0x70u)], off);
            }
            else
            {
                err = "its unwinding expression overflowed the stack";
            }
        }
        else if (op == 0x92u) // DW_OP_bregx
        {
            const uint32_t dr = oc_dwarf_reg(oc_leb(&r, false));
            const int64_t off = (int64_t)oc_leb(&r, true);
            if (dr < 16u && sp < 16u)
            {
                stk[sp++] = oc_plus(s->reg[dr], off);
            }
            else
            {
                err = dr >= 16u ? "DW_OP_bregx names an unsupported register" : "its unwinding expression overflowed the stack";
            }
        }
        else if (op == 0x06u) // DW_OP_deref
        {
            if (sp != 0u)
            {
                const OcVal addr = stk[sp - 1u];
                if (oc_below_rsp(addr, s->reg[BUSTER_OC_RSP]))
                {
                    err = "its unwinding expression reads from below the stack pointer";
                }
                else
                {
                    const OcVal* const slot = oc_is_stack(addr) ? oc_find_slot(s, addr) : NULL;
                    stk[sp - 1u] = slot != NULL ? *slot : oc_any(BUSTER_OC_NO_MOD);
                }
            }
            else
            {
                err = "DW_OP_deref on an empty stack";
            }
        }
        else if (op == 0x23u) // DW_OP_plus_uconst
        {
            const int64_t add = (int64_t)oc_leb(&r, false);
            if (sp != 0u)
            {
                stk[sp - 1u] = oc_plus(stk[sp - 1u], add);
            }
            else
            {
                err = "DW_OP_plus_uconst on an empty stack";
            }
        }
        else if (op == 0x22u || op == 0x1Cu) // DW_OP_plus, DW_OP_minus
        {
            if (sp >= 2u)
            {
                const OcVal b = stk[--sp];
                const OcVal a = stk[sp - 1u];
                stk[sp - 1u] = op == 0x22u ? oc_add(a, b) : oc_sub(a, b);
            }
            else
            {
                err = "its unwinding expression underflowed the stack";
            }
        }
        else if (op >= 0x30u && op <= 0x4Fu) // DW_OP_lit0..31
        {
            if (sp < 16u)
            {
                stk[sp++] = oc_val(OC_VAL_CONST, 0u, (int64_t)(op - 0x30u));
            }
            else
            {
                err = "its unwinding expression overflowed the stack";
            }
        }
        else if (op >= 0x08u && op <= 0x11u) // DW_OP_const1u..8s, constu, consts
        {
            int64_t k = 0;
            if (op == 0x08u)
            {
                k = (int64_t)oc_read(&r, 1u);
            }
            else if (op == 0x09u)
            {
                k = (int64_t)(int8_t)oc_read(&r, 1u);
            }
            else if (op == 0x0Au)
            {
                k = (int64_t)oc_read(&r, 2u);
            }
            else if (op == 0x0Bu)
            {
                k = (int64_t)(int16_t)oc_read(&r, 2u);
            }
            else if (op == 0x0Cu)
            {
                k = (int64_t)oc_read(&r, 4u);
            }
            else if (op == 0x0Du)
            {
                k = (int64_t)(int32_t)oc_read(&r, 4u);
            }
            else if (op == 0x0Eu || op == 0x0Fu)
            {
                k = (int64_t)oc_read(&r, 8u);
            }
            else
            {
                k = (int64_t)oc_leb(&r, op == 0x11u);
            }
            if (sp < 16u)
            {
                stk[sp++] = oc_val(OC_VAL_CONST, 0u, k);
            }
            else
            {
                err = "its unwinding expression overflowed the stack";
            }
        }
        else if (op == 0x12u) // DW_OP_dup
        {
            if (sp != 0u && sp < 16u)
            {
                stk[sp] = stk[sp - 1u];
                sp += 1u;
            }
            else
            {
                err = "DW_OP_dup stack error";
            }
        }
        else if (op == 0x13u) // DW_OP_drop
        {
            if (sp != 0u)
            {
                sp -= 1u;
            }
            else
            {
                err = "DW_OP_drop on an empty stack";
            }
        }
        else if (op == 0x16u) // DW_OP_swap
        {
            if (sp >= 2u)
            {
                const OcVal t = stk[sp - 1u];
                stk[sp - 1u] = stk[sp - 2u];
                stk[sp - 2u] = t;
            }
            else
            {
                err = "DW_OP_swap on a shallow stack";
            }
        }
        else
        {
            err = "its unwinding expression has an operation that this tool can't read";
        }
        err = r.bad && err == NULL ? "its unwinding expression is cut short" : err;
    }
    if (err == NULL && sp == 0u)
    {
        err = "its unwinding expression left an empty stack";
    }
    *out_val = err == NULL ? stk[sp - 1u] : oc_any(BUSTER_OC_NO_MOD);
    *err_out = err;
    return err == NULL;
}

// Proves that the function's .eh_frame row at IN recovers the caller's CFA, return address and every callee-saved
// register, with no fallback and without reading a saved slot strictly below rsp (except at ret under --allow-ret-below-rsp).
static void oc_unwind_at(Oc* c, const OcUnwind* u, const OcFlow* w, const OcState* s, const WfObjInsn* in)
{
    const OcRow* const rows = (const OcRow*)u->rows.data;
    if (w->fde == NULL)
    {
        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s the function has no unwinding entry", in->mnemonic);
    }
    else if (w->fde->unread != NULL)
    {
        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s %s", in->mnemonic, w->fde->unread);
    }
    else
    {
        const OcRow* row = &rows[w->fde->row_first];
        for (uint32_t i = w->fde->row_first; i < w->fde->row_end; i += 1u)
        {
            row = rows[i].from <= in->addr ? &rows[i] : row;
        }
        const char* expr_err = NULL;
        OcVal cfa = row->reg < 16u ? oc_plus(s->reg[row->reg], row->off) : oc_any(BUSTER_OC_NO_MOD);
        if (row->expr_bytes != 0u && !oc_eval_expr(c, s, row->expr, row->expr_bytes, false, cfa, &cfa, &expr_err))
        {
            oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s %s", in->mnemonic, expr_err);
        }
        const OcVal caller = oc_val(OC_VAL_ENTRY, BUSTER_OC_RSP, 8);
        if (oc_ok(c) && !oc_same(cfa, caller))
        {
            oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame's row does not give the caller's stack pointer", in->mnemonic);
        }
        const OcVal sp = s->reg[BUSTER_OC_RSP];
        for (uint32_t r = 0u; r < 17u && oc_ok(c); r += 1u)
        {
            const bool wanted = r == 16u || ((BUSTER_OC_CALLEE_SAVED >> r) & 1u) != 0u;
            if (wanted)
            {
                const char* const what = r == 16u ? "return address" : "callee-saved registers";
                const OcVal want = r == 16u ? oc_val(OC_VAL_RET, 0u, 0) : oc_val(OC_VAL_ENTRY, r, 0);
                const enum OcRegRule rk = (enum OcRegRule)row->rule[r];
                const bool allow_below = rk == OC_REG_OFFSET && c->allow_epilogue_below_rsp && r < 16u && oc_same(s->reg[r], want);
                if (rk == OC_REG_UNDEFINED)
                {
                    oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame marks the caller's %s undefined", in->mnemonic, what);
                }
                else if (rk == OC_REG_SAME)
                {
                    if (r >= 16u || !oc_same(s->reg[r], want))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame's row does not give the caller's %s", in->mnemonic, what);
                    }
                }
                else if (rk == OC_REG_REGISTER)
                {
                    if (row->src_reg[r] >= 16u || !oc_same(s->reg[row->src_reg[r]], want))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame's register rule does not give the caller's %s", in->mnemonic, what);
                    }
                }
                else if (rk == OC_REG_OFFSET || rk == OC_REG_EXPRESSION)
                {
                    OcVal addr = oc_plus(cfa, row->reg_off[r]);
                    const char* reg_err = NULL;
                    if (rk == OC_REG_EXPRESSION && !oc_eval_expr(c, s, row->reg_expr[r], row->reg_expr_bytes[r], true, cfa, &addr, &reg_err))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s %s", in->mnemonic, reg_err);
                    }
                    else if (!allow_below && oc_below_rsp(addr, sp))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame reads the caller's %s from below the stack pointer", in->mnemonic, what);
                    }
                    else
                    {
                        const OcVal* const slot = oc_find_slot(s, addr);
                        if (slot == NULL || !oc_same(*slot, want))
                        {
                            oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame's row does not give the caller's %s", in->mnemonic, what);
                        }
                    }
                }
                else if (rk == OC_REG_VAL_OFFSET || rk == OC_REG_VAL_EXPR)
                {
                    OcVal val = oc_plus(cfa, row->reg_off[r]);
                    const char* reg_err = NULL;
                    if (rk == OC_REG_VAL_EXPR && !oc_eval_expr(c, s, row->reg_expr[r], row->reg_expr_bytes[r], true, cfa, &val, &reg_err))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s %s", in->mnemonic, reg_err);
                    }
                    else if (!oc_same(val, want))
                    {
                        oc_fail(c, OC_RULE_UNWIND_ROW, w->f->name, in->addr, "at %s .eh_frame's value rule does not give the caller's %s", in->mnemonic, what);
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// The paths of one function
// ---------------------------------------------------------------------------

static bool oc_never_returns(const Oc* c, const WfObjInsn* in)
{
    static const char* const names[] = {
        "abort", "exit", "_exit", "_Exit", "quick_exit", "longjmp", "_longjmp", "siglongjmp", "pthread_exit", "thrd_exit",
        "__assert_fail", "__stack_chk_fail", "__longjmp_chk", "__fortify_fail", "__chk_fail",
    };
    const OcRel* const r = in->rel_count != 0u ? (const OcRel*)c->rels.data + in->rel_first : NULL;
    const char* const name = r != NULL ? c->o.sym_names + c->o.syms[r->sym].st_name : "";
    bool found = false;
    for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
    {
        found = found || strcmp(name, names[i]) == 0;
    }
    return found;
}

// Brings the state S to the instruction at TO, and has it followed again if that changes anything.
static void oc_flow_to(Oc* c, OcFlow* w, const OcState* s, uint32_t to, const WfObjInsn* from)
{
    const uint32_t k = to - w->f->insn_first;
    OcState* const old = w->at[k];
    bool changed = old == NULL;
    if (old == NULL)
    {
        w->at[k] = (OcState*)malloc(sizeof(*s));
        if (w->at[k] != NULL)
        {
            *w->at[k] = *s;
        }
        else
        {
            c->out_of_memory = true;
        }
    }
    else
    {
        const OcVal a = old->reg[BUSTER_OC_RSP];
        const OcVal b = s->reg[BUSTER_OC_RSP];
        if (oc_is_stack(a) && oc_same_base(a, b) && a.off != b.off)
        {
            oc_fail(c, OC_RULE_STACK_JOIN, w->f->name, oc_insns(c)[to].addr, "the stack pointer is %lld bytes lower on the path from .text+0x%llx than on another",
                    (long long)(a.off - b.off), (unsigned long long)from->addr);
        }
        for (uint32_t r = 0u; r < 16u; r += 1u)
        {
            const OcVal v = oc_join(old->reg[r], s->reg[r]);
            changed = changed || !oc_same(v, old->reg[r]);
            old->reg[r] = v;
        }
        uint32_t kept = 0u;
        for (uint32_t i = 0u; i < old->slots; i += 1u)
        {
            const OcVal* const v = oc_find_slot(s, old->slot[i].at);
            const bool same = v != NULL && oc_same(*v, old->slot[i].val);
            changed = changed || !same;
            old->slot[kept] = old->slot[i];
            kept += same ? 1u : 0u;
        }
        old->slots = kept;
    }
    if (changed)
    {
        uint32_t* const next = (uint32_t*)wf_corpus_vec_add(&w->work, 1u, sizeof(*next));
        c->out_of_memory = c->out_of_memory || next == NULL;
        if (next != NULL)
        {
            *next = to;
        }
    }
}

// A return, or a jump that leaves the function: the caller must get its stack pointer and registers back.
static void oc_leave(Oc* c, const OcFlow* w, const OcState* s, const WfObjInsn* in)
{
    const OcVal entry = oc_val(OC_VAL_ENTRY, BUSTER_OC_RSP, 0);
    const OcVal sp = s->reg[BUSTER_OC_RSP];
    const OcVal* const ret = oc_find_slot(s, entry);
    if (!oc_same(sp, entry))
    {
        if (oc_is_stack(sp) && sp.kind == OC_VAL_ENTRY)
        {
            oc_fail(c, OC_RULE_STACK_RETURN, w->f->name, in->addr, "the function leaves with its stack pointer %lld bytes too low", (long long)-sp.off);
        }
        else
        {
            oc_fail(c, OC_RULE_STACK_RETURN, w->f->name, in->addr, "the function leaves with a stack pointer that isn't the one it got");
        }
    }
    else if (ret == NULL || ret->kind != OC_VAL_RET)
    {
        oc_fail(c, OC_RULE_RETURN_ADDRESS, w->f->name, in->addr, "the return address is overwritten");
    }
    for (uint32_t r = 0u; r < 16u; r += 1u)
    {
        if (((BUSTER_OC_CALLEE_SAVED >> r) & 1u) != 0u && !oc_same(s->reg[r], oc_val(OC_VAL_ENTRY, r, 0)))
        {
            static const char* const names[16] = { "", "", "", "%rbx", "", "%rbp", "", "", "", "", "", "", "%r12", "%r13", "%r14", "%r15" };
            oc_fail(c, OC_RULE_CALLEE_SAVED, w->f->name, in->addr, "the function leaves with another value in %s than it got", names[r]);
        }
    }
}

static void oc_call(Oc* c, OcFlow* w, OcState* s, const WfObjInsn* in)
{
    const OcVal sp = s->reg[BUSTER_OC_RSP];
    const uint32_t mod = oc_mod(sp);
    OcOperand ops[BUSTER_OC_OPERANDS];
    if (in->operands[0] == '*' && oc_operands(in, ops) == 1u && ops[0].kind == 'm')
    {
        (void)oc_load(c, w, s, in, oc_address(s, &ops[0]), 8u);
    }
    if (mod == BUSTER_OC_NO_MOD)
    {
        oc_flow_fallback(w, "the stack pointer's alignment at a call isn't known");
    }
    else if (mod != 0u)
    {
        oc_fail(c, OC_RULE_CALL_ALIGNMENT, w->f->name, in->addr, "the stack pointer is %u past a multiple of 16 at this call", mod);
    }
    for (uint32_t r = 0u; r < 16u; r += 1u)
    {
        s->reg[r] = ((BUSTER_OC_CALLEE_SAVED >> r) & 1u) == 0u && r != BUSTER_OC_RSP ? oc_any(BUSTER_OC_NO_MOD) : s->reg[r];
    }
    if (oc_is_stack(sp))
    {
        // What was below the stack pointer is the callee's.
        oc_kill_slots(s, oc_plus(sp, -(INT64_C(1) << 40)), INT64_C(1) << 40);
    }
}

// An indirect jump: to its table's entries, or to every address of the function that is taken, or out of the function.
static void oc_indirect(Oc* c, OcFlow* w, const OcState* s, const WfObjInsn* in)
{
    const WfObjTable* const t = wf_obj_table_at(&c->o, in->addr + in->size);
    const uint64_t* const labels = (const uint64_t*)c->labels.data;
    OcOperand to[BUSTER_OC_OPERANDS];
    const bool pointer = oc_operands(in, to) == 1u && to[0].kind == 'm' && to[0].index == BUSTER_OC_NONE;
    // With the entry's stack pointer, a jump through a pointer in memory is a tail call.
    const bool entry = oc_same(s->reg[BUSTER_OC_RSP], oc_val(OC_VAL_ENTRY, BUSTER_OC_RSP, 0));
    const bool tail = t == NULL && pointer && entry;
    uint32_t targets = 0u;
    for (uint32_t e = 0u; t != NULL && e < t->entries && oc_ok(c); e += 1u)
    {
        oc_flow_to(c, w, s, oc_insn_at(c, wf_obj_table_target(&c->o, t, e)), in);
        targets += 1u;
    }
    for (uint32_t i = 0u; t == NULL && !tail && i < c->labels.count && oc_ok(c); i += 1u)
    {
        const bool inside = labels[i] > w->f->start && labels[i] < w->f->end && (i == 0u || labels[i] != labels[i - 1u]);
        if (inside)
        {
            oc_flow_to(c, w, s, oc_insn_at(c, labels[i]), in);
            targets += 1u;
        }
    }
    if (targets == 0u && entry)
    {
        oc_leave(c, w, s, in);
    }
    else if (targets == 0u)
    {
        oc_flow_fallback(w, "an indirect jump's targets aren't known");
    }
}

// Follows the block at the instruction FIRST to its end.
static void oc_block(Oc* c, const OcUnwind* u, OcFlow* w, uint32_t first)
{
    const WfObjInsn* const insns = oc_insns(c);
    OcState s = *w->at[first - w->f->insn_first];
    bool more = true;
    for (uint32_t i = first; more && oc_ok(c) && w->fallback == NULL; i += 1u)
    {
        if (i == w->f->insn_end)
        {
            const bool call = oc_starts(insns[i - 1u].mnemonic, "call");
            if (!call) // a compiler ends a function with a call that doesn't return
            {
                oc_fail(c, OC_RULE_FALL_THROUGH, w->f->name, insns[i - 1u].addr, "the function runs past its last instruction");
            }
            more = false;
        }
        else if (i != first && w->leader[i - w->f->insn_first])
        {
            oc_flow_to(c, w, &s, i, &insns[i - 1u]);
            more = false;
        }
        else
        {
            const WfObjInsn* const in = &insns[i];
            const char* const m = in->mnemonic;
            if (oc_starts(m, "ret"))
            {
                oc_leave(c, w, &s, in);
                if (oc_ok(c))
                {
                    oc_unwind_at(c, u, w, &s, in);
                }
                more = false;
            }
            else
            {
                oc_unwind_at(c, u, w, &s, in);
                if (!oc_ok(c))
                {
                    more = false;
                }
                else if (oc_starts(m, "call"))
                {
                    oc_call(c, w, &s, in);
                    more = !oc_never_returns(c, in);
                }
                else if (strcmp(m, "ud2") == 0 || strcmp(m, "hlt") == 0 || strcmp(m, "int3") == 0)
                {
                    more = false;
                }
                else if (in->operands[0] == '*' && m[0] == 'j')
                {
                    OcOperand ops[BUSTER_OC_OPERANDS];
                    if (oc_operands(in, ops) == 1u && ops[0].kind == 'm')
                    {
                        (void)oc_load(c, w, &s, in, oc_address(&s, &ops[0]), 8u);
                    }
                    oc_indirect(c, w, &s, in);
                    more = false;
                }
                else if (oc_is_branch(in))
                {
                    const uint64_t addr = in->rel_count == 0u ? strtoull(in->operands, NULL, 16) : 0u;
                    const bool inside = in->rel_count == 0u && addr >= w->f->start && addr < w->f->end;
                    if (oc_starts(m, "loop"))
                    {
                        s.reg[BUSTER_OC_RCX] = oc_any(BUSTER_OC_NO_MOD);
                    }
                    if (inside)
                    {
                        oc_flow_to(c, w, &s, oc_insn_at(c, addr), in);
                    }
                    else if (in->rel_count != 0u && oc_to_section(c, (const OcRel*)c->rels.data + in->rel_first))
                    {
                        oc_flow_fallback(w, "it continues in another section");
                    }
                    else
                    {
                        oc_leave(c, w, &s, in);
                    }
                    more = !oc_starts(m, "jmp");
                }
                else
                {
                    oc_step(c, w, &s, i);
                }
            }
        }
    }
}

static void oc_flow_function(Oc* c, const OcUnwind* u, const WfObjFunc* f, const OcFde* fde)
{
    const WfObjInsn* const insns = oc_insns(c);
    const uint32_t n = f->insn_end - f->insn_first;
    OcFlow w = {
        .f = f,
        .fde = fde,
        .leaf = true,
        .at = (OcState**)calloc(n, sizeof(OcState*)),
        .leader = (bool*)calloc(n, sizeof(bool)),
    };
    if (w.at == NULL || w.leader == NULL || n == 0u)
    {
        c->out_of_memory = true;
    }
    else
    {
        // Where a branch, a table or a taken address leads, a block starts.
        const uint64_t* const labels = (const uint64_t*)c->labels.data;
        for (uint32_t i = f->insn_first; i < f->insn_end; i += 1u)
        {
            const WfObjInsn* const in = &insns[i];
            const bool direct = oc_is_branch(in) && in->operands[0] != '*' && in->rel_count == 0u;
            const uint64_t addr = direct ? strtoull(in->operands, NULL, 16) : 0u;
            w.leaf = w.leaf && !oc_starts(in->mnemonic, "call");
            if (direct && addr >= f->start && addr < f->end)
            {
                w.leader[oc_insn_at(c, addr) - f->insn_first] = true;
            }
            const WfObjTable* const t = in->mnemonic[0] == 'j' && in->operands[0] == '*' ? wf_obj_table_at(&c->o, in->addr + in->size) : NULL;
            for (uint32_t e = 0u; t != NULL && e < t->entries; e += 1u)
            {
                w.leader[oc_insn_at(c, wf_obj_table_target(&c->o, t, e)) - f->insn_first] = true;
            }
        }
        uint32_t first_label = 0u;
        uint32_t end_label = c->labels.count;
        while (first_label < end_label)
        {
            const uint32_t mid = first_label + (end_label - first_label) / 2u;
            first_label = labels[mid] < f->start ? mid + 1u : first_label;
            end_label = labels[mid] < f->start ? end_label : mid;
        }
        for (uint32_t i = first_label; i < c->labels.count && labels[i] < f->end; i += 1u)
        {
            w.leader[oc_insn_at(c, labels[i]) - f->insn_first] = true;
        }
        OcState entry = { 0 };
        for (uint32_t r = 0u; r < 16u; r += 1u)
        {
            entry.reg[r] = oc_val(OC_VAL_ENTRY, r, 0);
        }
        entry.slot[0] = (OcSlot){
            .at = oc_val(OC_VAL_ENTRY, BUSTER_OC_RSP, 0),
            .val = oc_val(OC_VAL_RET, 0u, 0),
        };
        entry.slots = 1u;
        oc_flow_to(c, &w, &entry, f->insn_first, &insns[f->insn_first]);
        while (w.work.count != 0u && oc_ok(c) && w.fallback == NULL && !c->out_of_memory)
        {
            w.work.count -= 1u;
            oc_block(c, u, &w, ((const uint32_t*)w.work.data)[w.work.count]);
        }
        if (w.fallback != NULL)
        {
            wf_record_fallback(&c->record, f->name, w.fallback);
        }
        else
        {
            c->record.checked += 1u;
        }
    }
    for (uint32_t i = 0u; w.at != NULL && i < n; i += 1u)
    {
        free(w.at[i]);
    }
    free(w.at);
    free(w.leader);
    free(w.work.data);
}

static void oc_flow(Oc* c)
{
    OcUnwind u = { 0 };
    oc_unwind_read(c, &u);
    const WfObjFunc* const funcs = (const WfObjFunc*)c->o.funcs.data;
    for (uint32_t i = 0u; i < c->o.funcs.count && oc_ok(c) && !c->out_of_memory; i += 1u)
    {
        // oc_unwind_read has found one entry for each function, in the functions' order.
        oc_flow_function(c, &u, &funcs[i], &((const OcFde*)u.fdes.data)[i]);
    }
    c->out_of_memory = c->out_of_memory || u.fdes.failed || u.rows.failed;
    free(u.fdes.data);
    free(u.rows.data);
}
