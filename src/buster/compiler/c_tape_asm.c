// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's inline assembly (#3743). Included by c_tape_cc.c.
//
// GNU C's asm statement for the templates musl's x86-64 headers are written with, each with the operands it has there
// (arch/x86_64/syscall_arch.h, atomic_arch.h and pthread_arch.h, and the empty template of a barrier). There is no
// assembler here: a template is a row of tape_asm_rows, its instruction's bytes written with its operands in set
// registers. cpuid and xgetbv, which the RAD Debugger reaches through clang's cpuid.h, are statements of their own
// (tape_cc_asm_cpuid, at the end; tape_cc_asm chooses). Any other template, constraint or operand leaves the unit to
// the paths behind this one.
//
// A statement's operands are evaluated first, in the order they are written, each into a slot of the frame (an
// input's value, a memory operand's address), so that no operand's evaluation meets a register another is waiting in.
// Then every input is loaded into its register, the bytes are written, and each register output is stored to its
// local. A statement starts with no temporary in a register and ends with none, so the registers are the statement's.

#ifndef BUSTER_C_TAPE_ASM_C
#define BUSTER_C_TAPE_ASM_C

#include "buster/compiler/x86_register_name.c"

typedef enum TapeAsmShape
{
    TAPE_ASM_SYSCALL,          // syscall                              "=a"(ret) : "a"(n), "D", "S", "d", "r"(r10), "r"(r8), "r"(r9)
    TAPE_ASM_CAS,              // lock ; cmpxchg %3, %1                "=a"(t), "=m"(*p) : "a"(t), "r"(s)
    TAPE_ASM_XCHG,             // xchg %0, %1                          "=r"(v), "=m"(*p) : "0"(v)
    TAPE_ASM_XADD,             // lock ; xadd %0, %1                   "=r"(v), "=m"(*p) : "0"(v)
    TAPE_ASM_AND,              // lock ; and %1, %0                    "=m"(*p) : "r"(v)
    TAPE_ASM_OR,               // lock ; or %1, %0                     "=m"(*p) : "r"(v)
    TAPE_ASM_INC,              // lock ; incl %0                       "=m"(*p) : "m"(*p)
    TAPE_ASM_DEC,              // lock ; decl %0                       "=m"(*p) : "m"(*p)
    TAPE_ASM_STORE,            // mov %1, %0 ; lock ; orl $0,(%%rsp)   "=m"(*p) : "r"(x)
    TAPE_ASM_EMPTY,            // (no instruction)                     "+r"(x), "+m"(x) : "r"(x), in any number
    TAPE_ASM_PAUSE,            // pause
    TAPE_ASM_HLT,              // hlt
    TAPE_ASM_BSF,              // bsf %1,%0                            "=r"(x) : "r"(x)
    TAPE_ASM_BSR,              // bsr %1,%0 ; xor $63,%0               "=r"(x) : "r"(x)
    TAPE_ASM_THREAD,           // mov %%fs:0,%0                        "=r"(tp)
    TAPE_ASM_SQRTSD,           // sqrtsd %1, %0                        "=x"(x) : "x"(x)
    TAPE_ASM_SQRTSS,           // sqrtss %1, %0                        "=x"(x) : "x"(x)
    TAPE_ASM_CVTSD2SI,         // cvtsd2si %1, %0                      "=r"(r) : "x"(x)
    TAPE_ASM_CVTSS2SI,         // cvtss2si %1, %0                      "=r"(r) : "x"(x)
    TAPE_ASM_PCMPEQD,          // pcmpeqd %0, %0                       "=x"(t)
    TAPE_ASM_PSRLQ1,           // psrlq   $1, %0                       "+x"(t)
    TAPE_ASM_PSRLD1,           // psrld   $1, %0                       "+x"(t)
    TAPE_ASM_ANDPS,            // andps   %1, %0                       "+x"(x) : "x"(t)
    TAPE_ASM_FABS,             // fabs                                 "+t"(x)
    TAPE_ASM_FSQRT,            // fsqrt                                "+t"(x)
    TAPE_ASM_FRNDINT,          // frndint                              "+t"(x)
    TAPE_ASM_FISTPLL,          // fistpll %0                           "=m"(r) : "t"(x)
    TAPE_ASM_FPREM,            // fprem; fnstsw %%ax                   "+t"(x), "=a"(fpsr) : "u"(y)
    TAPE_ASM_FPREM1,           // fprem1; fnstsw %%ax                  "+t"(x), "=a"(fpsr) : "u"(y)
    TAPE_ASM_SHAPE_COUNT
} TapeAsmShape;

// A template as it is written, and its operands' constraints, a letter each: outputs a ("=a"), r ("=r"), m ("=m");
// inputs a, r, m and 0 (the first output's register). `*`: the shape checks its own (syscall's list, the empty
// template's any number).
typedef struct TapeAsmRow TapeAsmRow;
struct TapeAsmRow
{
    const char* text;
    const char* outputs;
    const char* inputs;
};

static const TapeAsmRow tape_asm_rows[TAPE_ASM_SHAPE_COUNT] = {
    [TAPE_ASM_SYSCALL] = { "syscall", "a", "*" },
    [TAPE_ASM_CAS] = { "lock ; cmpxchg %3, %1", "am", "ar" },
    [TAPE_ASM_XCHG] = { "xchg %0, %1", "rm", "0" },
    [TAPE_ASM_XADD] = { "lock ; xadd %0, %1", "rm", "0" },
    [TAPE_ASM_AND] = { "lock ; and %1, %0", "m", "r" },
    [TAPE_ASM_OR] = { "lock ; or %1, %0", "m", "r" },
    [TAPE_ASM_INC] = { "lock ; incl %0", "m", "m" },
    [TAPE_ASM_DEC] = { "lock ; decl %0", "m", "m" },
    [TAPE_ASM_STORE] = { "mov %1, %0 ; lock ; orl $0,(%%rsp)", "m", "r" },
    [TAPE_ASM_EMPTY] = { "", "*", "*" },
    [TAPE_ASM_PAUSE] = { "pause", "", "" },
    [TAPE_ASM_HLT] = { "hlt", "", "" },
    [TAPE_ASM_BSF] = { "bsf %1,%0", "r", "r" },
    [TAPE_ASM_BSR] = { "bsr %1,%0 ; xor $63,%0", "r", "r" },
    [TAPE_ASM_THREAD] = { "mov %%fs:0,%0", "r", "" },
    [TAPE_ASM_SQRTSD] = { "sqrtsd %1, %0", "x", "x" },
    [TAPE_ASM_SQRTSS] = { "sqrtss %1, %0", "x", "x" },
    [TAPE_ASM_CVTSD2SI] = { "cvtsd2si %1, %0", "r", "x" },
    [TAPE_ASM_CVTSS2SI] = { "cvtss2si %1, %0", "r", "x" },
    [TAPE_ASM_PCMPEQD] = { "pcmpeqd %0, %0", "x", "" },
    [TAPE_ASM_PSRLQ1] = { "psrlq   $1, %0", "X", "" },
    [TAPE_ASM_PSRLD1] = { "psrld   $1, %0", "X", "" },
    [TAPE_ASM_ANDPS] = { "andps   %1, %0", "X", "x" },
    [TAPE_ASM_FABS] = { "fabs", "T", "" },
    [TAPE_ASM_FSQRT] = { "fsqrt", "T", "" },
    [TAPE_ASM_FRNDINT] = { "frndint", "T", "" },
    [TAPE_ASM_FISTPLL] = { "fistpll %0", "m", "t" },
    [TAPE_ASM_FPREM] = { "fprem; fnstsw %%ax", "Ta", "u" },
    [TAPE_ASM_FPREM1] = { "fprem1; fnstsw %%ax", "Ta", "u" },
};

#define BUSTER_TAPE_ASM_OPERANDS 8u
#define BUSTER_TAPE_ASM_NO_REGISTER 0xffu

typedef struct TapeAsmOperand TapeAsmOperand;
struct TapeAsmOperand
{
    TapeValue place;           // a register output's local; the slot an input's value or a memory operand's address waits in
    uint8_t letter;            // a, D, S, d, r, m, 0; an in-and-out operand's: + ("+r"), M ("+m")
    uint8_t reg;               // the register an input's local was declared with (asm("r10")), or BUSTER_TAPE_ASM_NO_REGISTER
    uint8_t size;              // the operand's size in bytes
    uint8_t pad;
};

// A register's number by the name an asm label gives it: one a call may change (the others are the caller's to keep),
// or BUSTER_TAPE_ASM_NO_REGISTER.
static uint32_t tape_asm_register(const char* name)
{
    static const char* const names[] = { "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11" };
    static const uint8_t registers[] = { TAPE_RAX, TAPE_RCX, TAPE_RDX, TAPE_RSI, TAPE_RDI, TAPE_R8, TAPE_R9, TAPE_R10, TAPE_R11 };
    uint32_t result = BUSTER_TAPE_ASM_NO_REGISTER;
    for (uint32_t i = 0; i < sizeof(registers); i += 1)
    {
        if (strcmp(name, names[i]) == 0)
        {
            result = registers[i];
        }
    }
    return result;
}

// A local declared with a register's name (`register long r10 __asm__("r10") = a4;`): an object of the frame like
// any other, remembered so that an asm statement's "r" operand that names it is loaded into that register. Any other
// label on a local changes nothing here (clang ignores one that isn't a register variable's), and a local the table
// has no room for is one an asm statement then doesn't find: the statement leaves the unit, not the declaration.
static void tape_cc_asm_local(TapeCC* cc, uint32_t ident, int32_t disp, uint32_t asm_name)
{
    const uint32_t reg = tape_asm_register((const char*)cc->compiled->names + asm_name);
    if (reg != BUSTER_TAPE_ASM_NO_REGISTER && cc->asm_local_count < BUSTER_TAPE_ASM_LOCALS)
    {
        cc->asm_locals[cc->asm_local_count] = (TapeAsmLocal){ .ident = ident, .disp = disp, .reg = reg };
        cc->asm_local_count += 1;
    }
}

// Whether the string token `ahead` of the current one is `text`, without a prefix.
static bool tape_asm_string_is(TapeCC* cc, uint32_t ahead, const char* text)
{
    bool result = false;
    if (tape_cc_peek(cc, ahead) == TAPE_STRING)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos + ahead];
        const size_t length = strlen(text);
        result = string->prefix == 0 && string->length == length && memcmp(cc->tape->string_bytes + string->offset, text, length) == 0;
    }
    return result;
}

// A clobber's string: memory, cc, unwind or a register's name clang knows (TargetInfo::isValidClobber, as the
// checker's c_check_asm_input.c reads it). Any other is clang's "unknown register name" (#4332); a prefixed string leaves.
static __attribute__((noinline)) void tape_cc_asm_clobber(TapeCC* cc, const TapeString* string)
{
    const char* const text = (const char*)cc->tape->string_bytes + string->offset;
    const uint32_t length = string->length;
    const bool known = (length == 6u && memcmp(text, "memory", 6u) == 0) || (length == 2u && memcmp(text, "cc", 2u) == 0) ||
                       (length == 6u && memcmp(text, "unwind", 6u) == 0) || x86_register_name_valid(text, length);
    if (string->prefix != 0 || !known)
    {
        tape_cc_bail(cc, "an asm clobber that names no register clang knows");
    }
}

// One operand, `"constraint" ( expression )`, read and evaluated. False where the path doesn't take it (a reason is set).
static bool tape_cc_asm_operand(TapeCC* cc, bool output, TapeAsmOperand* operand)
{
    static const char* const output_texts[] = { "=a", "=r", "=m", "+r", "+m", "=x", "+x", "+t" };
    static const char output_letters[] = { 'a', 'r', 'm', '+', 'M', 'x', 'X', 'T' };
    static const char* const input_texts[] = { "a", "D", "S", "d", "r", "m", "0", "x", "t", "u", "X" };
    static const char input_letters[] = { 'a', 'D', 'S', 'd', 'r', 'm', '0', 'x', 't', 'u', 'X' };
    uint8_t letter = 0;
    for (uint32_t i = 0; i < (output ? sizeof(output_letters) : sizeof(input_letters)); i += 1)
    {
        if (tape_asm_string_is(cc, 0, output ? output_texts[i] : input_texts[i]))
        {
            letter = (uint8_t)(output ? output_letters[i] : input_letters[i]);
        }
    }
    memset(operand, 0, sizeof(*operand));
    operand->letter = letter;
    operand->reg = BUSTER_TAPE_ASM_NO_REGISTER;
    bool ok = letter != 0 && tape_cc_peek(cc, 1) == TAPE_LPAREN;
    if (ok)
    {
        cc->pos += 2;
        const bool named = tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_RPAREN;
        const TapeValue binding = named ? cc->bindings[cc->data[cc->pos]] : (TapeValue){ 0 };
        const uint32_t bcls = named ? tape_cc_class(cc, binding.type) : 0u;
        const bool is_local_rbp = named && binding.kind == TAPE_VALUE_LOCAL && binding.reg == TAPE_RBP;
        const bool local = is_local_rbp && tape_class_in(bcls, BUSTER_TAPE_CLASSES_GP);
        if (output && (letter == 'a' || letter == 'r' || letter == '+'))
        {
            // A GP register output: a local of 2 (for "=a" fpsr), 4 or 8 bytes, named alone, that isn't const.
            const uint32_t size = local ? tape_cc_size(cc, binding.type) : 0;
            ok = (size == 4u || size == 8u || (letter == 'a' && size == 2u)) && (binding.type & BUSTER_TAPE_TYPE_CONST) == 0;
            operand->place = binding;
            operand->size = (uint8_t)size;
            if (ok)
            {
                BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], letter == '+' ? BUSTER_TAPE_WALL_USE_INOUT : BUSTER_TAPE_WALL_USE_OUTPUT);
            }
            cc->pos += ok;
        }
        else if (output && (letter == 'x' || letter == 'X'))
        {
            // An XMM register output: a float (4B) or double (8B) local, named alone, not const.
            const bool is_fp = is_local_rbp && (bcls == TAPE_CLASS_F32 || bcls == TAPE_CLASS_F64);
            const uint32_t size = is_fp ? tape_cc_size(cc, binding.type) : 0;
            ok = (size == 4u || size == 8u) && (binding.type & BUSTER_TAPE_TYPE_CONST) == 0;
            operand->place = binding;
            operand->size = (uint8_t)size;
            if (ok)
            {
                BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], BUSTER_TAPE_WALL_USE_OUTPUT);
            }
            cc->pos += ok;
        }
        else if (output && letter == 'T')
        {
            // An x87 st(0) in-and-out operand ("+t"): a long double local, named alone, not const.
            ok = is_local_rbp && bcls == TAPE_CLASS_F80 && (binding.type & BUSTER_TAPE_TYPE_CONST) == 0;
            operand->place = binding;
            operand->size = 16u;
            if (ok)
            {
                BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], BUSTER_TAPE_WALL_USE_INOUT);
            }
            cc->pos += ok;
        }
        else
        {
            // (An output in memory, "=m", named alone: written, not read, -Wall's variant's look, #4250.)
            if (output && named)
            {
                BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], BUSTER_TAPE_WALL_USE_OUTPUT);
            }
            if (letter == 'r' && local)
            {
                const uint32_t ident = cc->data[cc->pos];
                for (uint32_t i = 0; i < cc->asm_local_count; i += 1)
                {
                    if (cc->asm_locals[i].ident == ident && cc->asm_locals[i].disp == binding.disp)
                    {
                        operand->reg = (uint8_t)cc->asm_locals[i].reg;
                    }
                }
            }
            tape_cc_expr(cc, 0);
            ok = cc->bail == NULL;
            if (ok)
            {
                TapeValue* const v = cc->vtop;
                if (letter == 'X')
                {
                    // Any-constraint barrier input ("X"): evaluate for side effects and release.
                    tape_cc_release(cc, v);
                    operand->size = 8u;
                }
                else if (letter == 'x')
                {
                    const uint32_t cls = tape_cc_decay(cc, v);
                    ok = cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64;
                    if (ok)
                    {
                        const uint32_t size = cls == TAPE_CLASS_F32 ? 4u : 8u;
                        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
                        operand->place = (TapeValue){ .type = cls == TAPE_CLASS_F32 ? (uint32_t)BUSTER_TAPE_T_FLOAT : (uint32_t)BUSTER_TAPE_T_DOUBLE, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                        operand->size = (uint8_t)size;
                        tape_cc_store(cc, &operand->place, v);
                    }
                    else
                    {
                        tape_cc_release(cc, v);
                    }
                }
                else if (letter == 't' || letter == 'u')
                {
                    const uint32_t cls = tape_cc_decay(cc, v);
                    ok = cls == TAPE_CLASS_F80;
                    if (ok)
                    {
                        const int32_t slot = tape_cc_temp_slot(cc, 16, 16);
                        operand->place = (TapeValue){ .type = BUSTER_TAPE_T_LDOUBLE, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                        operand->size = 16u;
                        tape_cc_store(cc, &operand->place, v);
                    }
                    else
                    {
                        tape_cc_release(cc, v);
                    }
                }
                else
                {
                    const bool memory = letter == 'm' || letter == 'M';
                    uint32_t cls = memory ? tape_cc_class(cc, v->type) : tape_cc_decay(cc, v);
                    const uint32_t size = tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) ? tape_class_sizes[cls] : 0;
                    ok = size == 4u || size == 8u || (!memory && size != 0);
                    if (ok && memory)
                    {
                        // A memory operand: its address waits.
                        tape_cc_address(cc, v);
                        cls = TAPE_CLASS_PTR;
                        ok = cc->bail == NULL;
                    }
                    if (ok)
                    {
                        if (v->kind == TAPE_VALUE_FLAGS)
                        {
                            tape_cc_flags_to_reg(cc, v);
                        }
                        const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
                        operand->place = (TapeValue){ .type = cls == TAPE_CLASS_PTR ? v->type : (uint32_t)BUSTER_TAPE_T_LONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                        operand->size = (uint8_t)size;
                        tape_cc_store(cc, &operand->place, v);
                    }
                    else
                    {
                        tape_cc_release(cc, v);
                    }
                }
                cc->vtop -= 1;
            }
        }
        ok = ok && cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_RPAREN;
        cc->pos += ok;
    }
    if (!ok)
    {
        tape_cc_bail(cc, "an operand of inline assembly the path doesn't take");
    }
    return ok;
}

// An input (or a memory operand's address) from its slot into `reg`, all 64 bits.
static inline void tape_asm_load(TapeCC* cc, const TapeAsmOperand* operand, uint32_t reg)
{
    tape_x_rb(cc, 0x8bu | BUSTER_TAPE_X_W, reg, TAPE_RBP, operand->place.disp);
}

// A register output from `reg` to its local.
static inline void tape_asm_keep(TapeCC* cc, const TapeAsmOperand* operand, uint32_t reg)
{
    const uint32_t width = operand->size == 8u ? BUSTER_TAPE_X_W : (operand->size == 2u ? BUSTER_TAPE_X_66 : 0u);
    tape_x_rb(cc, 0x89u | width, reg, TAPE_RBP, operand->place.disp);
}

static inline void tape_asm_load_xmm(TapeCC* cc, const TapeAsmOperand* operand, uint32_t xmm)
{
    const uint32_t prefix = operand->size == 8u ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3;
    tape_x_rb(cc, 0x10u | BUSTER_TAPE_X_0F | prefix, xmm, TAPE_RBP, operand->place.disp);
}

static inline void tape_asm_keep_xmm(TapeCC* cc, const TapeAsmOperand* operand, uint32_t xmm)
{
    const uint32_t prefix = operand->size == 8u ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3;
    tape_x_rb(cc, 0x11u | BUSTER_TAPE_X_0F | prefix, xmm, TAPE_RBP, operand->place.disp);
}

static inline void tape_asm_bytes(TapeCC* cc, const uint8_t* bytes, uint32_t count)
{
    memcpy(cc->cp, bytes, count);
    cc->cp += count;
}

// `prefix` then an instruction of opcode bytes `opcode` (one or two) with a ModRM of `reg` and [rdx], REX.W where the
// operand is 8 bytes.
static void tape_asm_memory(TapeCC* cc, bool lock, bool wide, uint32_t opcode, uint32_t opcode_bytes, uint32_t reg)
{
    uint8_t* p = cc->cp;
    if (lock)
    {
        *p++ = 0xf0;
    }
    if (wide)
    {
        *p++ = 0x48;
    }
    if (opcode_bytes == 2u)
    {
        *p++ = 0x0f;
    }
    *p++ = (uint8_t)opcode;
    *p++ = (uint8_t)(((reg & 7u) << 3) | TAPE_RDX);
    cc->cp = p;
}

// The asm statement at the current token (`asm`), to the token after its `)`.
static __attribute__((noinline)) void tape_cc_asm_statement(TapeCC* cc)
{
    cc->pos += 1;
    while (tape_cc_peek(cc, 0) == TAPE_KW_VOLATILE || tape_cc_peek(cc, 0) == TAPE_KW_INLINE)
    {
        cc->pos += 1;
    }
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after asm");
    // The template: adjacent literals joined.
    char text[64];
    uint32_t length = 0;
    bool whole = tape_cc_peek(cc, 0) == TAPE_STRING;
    while (tape_cc_peek(cc, 0) == TAPE_STRING)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
        if (string->prefix != 0 || length + string->length >= sizeof(text))
        {
            whole = false;
        }
        else
        {
            memcpy(text + length, cc->tape->string_bytes + string->offset, string->length);
            length += string->length;
        }
        cc->pos += 1;
    }
    uint32_t shape = TAPE_ASM_SHAPE_COUNT;
    for (uint32_t i = 0; i < TAPE_ASM_SHAPE_COUNT && whole; i += 1)
    {
        if (strlen(tape_asm_rows[i].text) == length && memcmp(tape_asm_rows[i].text, text, length) == 0)
        {
            shape = i;
        }
    }
    TapeAsmOperand outputs[BUSTER_TAPE_ASM_OPERANDS];
    TapeAsmOperand inputs[BUSTER_TAPE_ASM_OPERANDS];
    uint32_t output_count = 0;
    uint32_t input_count = 0;
    bool ok = shape != TAPE_ASM_SHAPE_COUNT && cc->bail == NULL;
    if (!ok)
    {
        tape_cc_bail(cc, "inline assembly the path doesn't know");
    }
    // The outputs, the inputs and the clobbers, each after a colon and each optional.
    for (uint32_t section = 0; section < 3 && ok && tape_cc_accept(cc, TAPE_COLON); section += 1)
    {
        bool more = tape_cc_peek(cc, 0) == TAPE_STRING;
        while (more && ok)
        {
            if (section == 2)
            {
                // A clobber: the statement keeps nothing in a register or in the flags across itself. One clang
                // doesn't know is its error (#4332).
                tape_cc_asm_clobber(cc, cc->tape->strings + cc->data[cc->pos]);
                cc->pos += 1;
            }
            else if ((section == 0 ? output_count : input_count) >= BUSTER_TAPE_ASM_OPERANDS)
            {
                tape_cc_bail(cc, "inline assembly with more operands than the path takes");
                ok = false;
            }
            else if (section == 0)
            {
                ok = tape_cc_asm_operand(cc, true, outputs + output_count);
                output_count += ok;
            }
            else
            {
                ok = tape_cc_asm_operand(cc, false, inputs + input_count);
                input_count += ok;
            }
            more = ok && tape_cc_accept(cc, TAPE_COMMA);
            if (more && tape_cc_peek(cc, 0) != TAPE_STRING)
            {
                tape_cc_bail(cc, "inline assembly the path doesn't read");
                ok = false;
            }
        }
    }
    if (ok && tape_cc_peek(cc, 0) != TAPE_RPAREN)
    {
        tape_cc_bail(cc, "inline assembly the path doesn't read");
        ok = false;
    }
    cc->pos += ok;
    // The operands against the template's own.
    const TapeAsmRow* const row = tape_asm_rows + (ok ? shape : (uint32_t)TAPE_ASM_PAUSE);
    bool fits = ok;
    if (ok && row->outputs[0] != '*')
    {
        fits = fits && strlen(row->outputs) == output_count;
        for (uint32_t i = 0; i < output_count && fits; i += 1)
        {
            fits = outputs[i].letter == (uint8_t)row->outputs[i];
        }
    }
    if (ok && row->inputs[0] != '*')
    {
        fits = fits && strlen(row->inputs) == input_count;
        for (uint32_t i = 0; i < input_count && fits; i += 1)
        {
            fits = inputs[i].letter == (uint8_t)row->inputs[i];
        }
    }
    // The memory operand, where the template has one: the last output. Its size is the instruction's.
    const TapeAsmOperand* const memory = output_count != 0 ? outputs + output_count - 1u : outputs;
    const bool wide = fits && output_count != 0 && memory->size == 8u;
    if (fits)
    {
        switch (shape)
        {
            case TAPE_ASM_SYSCALL:
            {
                // The number in rax, the arguments where the kernel reads them: each register once.
                uint8_t registers[BUSTER_TAPE_ASM_OPERANDS] = { 0 };
                uint32_t used = 0;
                fits = outputs[0].size == 8u && input_count >= 1u && input_count <= 7u && inputs[0].letter == 'a';
                for (uint32_t i = 0; i < input_count && fits; i += 1)
                {
                    const uint8_t letter = inputs[i].letter;
                    const uint32_t reg = letter == 'a' ? (uint32_t)TAPE_RAX : letter == 'D' ? (uint32_t)TAPE_RDI : letter == 'S' ? (uint32_t)TAPE_RSI : letter == 'd' ? (uint32_t)TAPE_RDX :
                                         letter == 'r' ? (uint32_t)inputs[i].reg : BUSTER_TAPE_ASM_NO_REGISTER;
                    // (rcx and r11 are the instruction's own.)
                    fits = reg != BUSTER_TAPE_ASM_NO_REGISTER && reg != TAPE_RCX && reg != TAPE_R11 && (used & (1u << reg)) == 0 && (i == 0) == (letter == 'a');
                    used |= fits ? 1u << reg : 0u;
                    registers[i] = (uint8_t)reg;
                }
                if (fits)
                {
                    for (uint32_t i = 0; i < input_count; i += 1)
                    {
                        tape_asm_load(cc, inputs + i, registers[i]);
                    }
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x0f, 0x05 }, 2);
                    tape_asm_keep(cc, outputs, TAPE_RAX);
                }
                break;
            }
            case TAPE_ASM_CAS:
                // rax: what is expected and, after it, what was there; rcx: the new value; rdx: the object.
                fits = (memory->size == 4u || memory->size == 8u) && outputs[0].size == memory->size;
                if (fits)
                {
                    tape_asm_load(cc, inputs + 0, TAPE_RAX);
                    tape_asm_load(cc, inputs + 1, TAPE_RCX);
                    tape_asm_load(cc, memory, TAPE_RDX);
                    tape_asm_memory(cc, true, wide, 0xb1, 2, TAPE_RCX);
                    tape_asm_keep(cc, outputs, TAPE_RAX);
                }
                break;
            case TAPE_ASM_XCHG:
            case TAPE_ASM_XADD:
                fits = (memory->size == 4u || memory->size == 8u) && outputs[0].size == memory->size;
                if (fits)
                {
                    tape_asm_load(cc, inputs + 0, TAPE_RAX);
                    tape_asm_load(cc, memory, TAPE_RDX);
                    if (shape == TAPE_ASM_XCHG)
                    {
                        tape_asm_memory(cc, false, wide, 0x87, 1, TAPE_RAX);
                    }
                    else
                    {
                        tape_asm_memory(cc, true, wide, 0xc1, 2, TAPE_RAX);
                    }
                    tape_asm_keep(cc, outputs, TAPE_RAX);
                }
                break;
            case TAPE_ASM_AND:
            case TAPE_ASM_OR:
                tape_asm_load(cc, inputs + 0, TAPE_RAX);
                tape_asm_load(cc, memory, TAPE_RDX);
                tape_asm_memory(cc, true, wide, shape == TAPE_ASM_AND ? 0x21 : 0x09, 1, TAPE_RAX);
                break;
            case TAPE_ASM_INC:
            case TAPE_ASM_DEC:
                // (incl and decl name four bytes.)
                fits = memory->size == 4u && inputs[0].size == 4u;
                if (fits)
                {
                    tape_asm_load(cc, memory, TAPE_RDX);
                    tape_asm_memory(cc, true, false, 0xff, 1, shape == TAPE_ASM_INC ? 0u : 1u);
                }
                break;
            case TAPE_ASM_STORE:
                tape_asm_load(cc, inputs + 0, TAPE_RAX);
                tape_asm_load(cc, memory, TAPE_RDX);
                tape_asm_memory(cc, false, wide, 0x89, 1, TAPE_RAX);
                tape_asm_bytes(cc, (const uint8_t[]){ 0xf0, 0x83, 0x0c, 0x24, 0x00 }, 5);
                break;
            case TAPE_ASM_EMPTY:
                // A barrier: its operands were evaluated, and every object is where it was. An output stays as it is.
                for (uint32_t i = 0; i < output_count && fits; i += 1)
                {
                    fits = outputs[i].letter == '+' || outputs[i].letter == 'M';
                }
                for (uint32_t i = 0; i < input_count && fits; i += 1)
                {
                    fits = inputs[i].letter == 'r' || inputs[i].letter == 'm' || inputs[i].letter == 'X';
                }
                break;
            case TAPE_ASM_PAUSE:
                tape_asm_bytes(cc, (const uint8_t[]){ 0xf3, 0x90 }, 2);
                break;
            case TAPE_ASM_HLT:
                tape_asm_bytes(cc, (const uint8_t[]){ 0xf4 }, 1);
                break;
            case TAPE_ASM_BSF:
            case TAPE_ASM_BSR:
                fits = outputs[0].size == 8u && inputs[0].size == 8u;
                if (fits)
                {
                    tape_asm_load(cc, inputs + 0, TAPE_RAX);
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x48, 0x0f, shape == TAPE_ASM_BSF ? 0xbc : 0xbd, 0xc0 }, 4);
                    if (shape == TAPE_ASM_BSR)
                    {
                        tape_asm_bytes(cc, (const uint8_t[]){ 0x48, 0x83, 0xf0, 0x3f }, 4);
                    }
                    tape_asm_keep(cc, outputs, TAPE_RAX);
                }
                break;
            case TAPE_ASM_THREAD:
                fits = outputs[0].size == 8u;
                if (fits)
                {
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00 }, 9);
                    tape_asm_keep(cc, outputs, TAPE_RAX);
                }
                break;
            case TAPE_ASM_SQRTSD:
            case TAPE_ASM_SQRTSS:
            {
                const uint32_t sz = shape == TAPE_ASM_SQRTSD ? 8u : 4u;
                fits = outputs[0].size == sz && inputs[0].size == sz;
                if (fits)
                {
                    tape_asm_load_xmm(cc, inputs + 0, 0);
                    tape_asm_bytes(cc, (const uint8_t[]){ shape == TAPE_ASM_SQRTSD ? 0xf2 : 0xf3, 0x0f, 0x51, 0xc0 }, 4);
                    tape_asm_keep_xmm(cc, outputs + 0, 0);
                }
                break;
            }
            case TAPE_ASM_CVTSD2SI:
            case TAPE_ASM_CVTSS2SI:
            {
                const uint32_t isz = shape == TAPE_ASM_CVTSD2SI ? 8u : 4u;
                fits = outputs[0].size == 8u && inputs[0].size == isz;
                if (fits)
                {
                    tape_asm_load_xmm(cc, inputs + 0, 0);
                    tape_asm_bytes(cc, (const uint8_t[]){ shape == TAPE_ASM_CVTSD2SI ? 0xf2 : 0xf3, 0x48, 0x0f, 0x2d, 0xc0 }, 5);
                    tape_asm_keep(cc, outputs + 0, TAPE_RAX);
                }
                break;
            }
            case TAPE_ASM_PCMPEQD:
                fits = outputs[0].size == 4u || outputs[0].size == 8u;
                if (fits)
                {
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x66, 0x0f, 0x76, 0xc0 }, 4);
                    tape_asm_keep_xmm(cc, outputs + 0, 0);
                }
                break;
            case TAPE_ASM_PSRLQ1:
            case TAPE_ASM_PSRLD1:
            {
                const uint32_t sz = shape == TAPE_ASM_PSRLQ1 ? 8u : 4u;
                fits = outputs[0].size == sz;
                if (fits)
                {
                    tape_asm_load_xmm(cc, outputs + 0, 0);
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x66, 0x0f, shape == TAPE_ASM_PSRLQ1 ? 0x73 : 0x72, 0xd0, 0x01 }, 5);
                    tape_asm_keep_xmm(cc, outputs + 0, 0);
                }
                break;
            }
            case TAPE_ASM_ANDPS:
                fits = (outputs[0].size == 4u || outputs[0].size == 8u) && outputs[0].size == inputs[0].size;
                if (fits)
                {
                    tape_asm_load_xmm(cc, outputs + 0, 0);
                    tape_asm_load_xmm(cc, inputs + 0, 1);
                    tape_asm_bytes(cc, (const uint8_t[]){ 0x0f, 0x54, 0xc1 }, 3);
                    tape_asm_keep_xmm(cc, outputs + 0, 0);
                }
                break;
            case TAPE_ASM_FABS:
            case TAPE_ASM_FSQRT:
            case TAPE_ASM_FRNDINT:
                fits = outputs[0].size == 16u;
                if (fits)
                {
                    tape_x_rb(cc, 0xdb, 5, TAPE_RBP, outputs[0].place.disp);
                    tape_asm_bytes(cc, (const uint8_t[]){ 0xd9, shape == TAPE_ASM_FABS ? 0xe1 : (shape == TAPE_ASM_FSQRT ? 0xfa : 0xfc) }, 2);
                    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, outputs[0].place.disp);
                }
                break;
            case TAPE_ASM_FISTPLL:
                fits = outputs[0].size == 8u && inputs[0].size == 16u;
                if (fits)
                {
                    tape_x_rb(cc, 0xdb, 5, TAPE_RBP, inputs[0].place.disp);
                    tape_asm_load(cc, outputs + 0, TAPE_RDX);
                    tape_asm_bytes(cc, (const uint8_t[]){ 0xdf, 0x3a }, 2); // fistpll qword ptr [rdx]
                }
                break;
            case TAPE_ASM_FPREM:
            case TAPE_ASM_FPREM1:
                fits = outputs[0].size == 16u && (outputs[1].size == 2u || outputs[1].size == 4u) && inputs[0].size == 16u;
                if (fits)
                {
                    tape_x_rb(cc, 0xdb, 5, TAPE_RBP, inputs[0].place.disp);  // st(0) = y
                    tape_x_rb(cc, 0xdb, 5, TAPE_RBP, outputs[0].place.disp); // st(0) = x, st(1) = y
                    tape_asm_bytes(cc, (const uint8_t[]){ 0xd9, shape == TAPE_ASM_FPREM ? 0xf8 : 0xf5, 0x31, 0xc0, 0xdf, 0xe0 }, 6); // fprem(1); xor eax,eax; fnstsw ax
                    tape_x_rb(cc, 0xdb, 7, TAPE_RBP, outputs[0].place.disp); // pop x
                    tape_asm_bytes(cc, (const uint8_t[]){ 0xdd, 0xd8 }, 2);  // fstp st(0) (pop y)
                    tape_asm_keep(cc, outputs + 1, TAPE_RAX);
                }
                break;
            default:
                fits = false;
                break;
        }
    }
    if (ok && !fits)
    {
        tape_cc_bail(cc, "inline assembly whose operands aren't the template's");
    }
}

// cpuid and xgetbv, the RAD Debugger's (#3743): cpuid, plain or in clang's cpuid.h form that keeps rbx in another
// register, and xgetbv. cpuid.h writes cpuid's outputs to any object (`*__eax`, `info[0]`), which the table's register
// outputs (a local named alone) don't take: such a statement is recognized whole by its template, each output's
// address and each input's value kept in a slot of the frame, and each output stored through its address at its
// object's width. Other constraints on these templates leave the unit.

// A template with its dialects' alternatives resolved to the first (AT&T's), `%%` made `%`, and its white space and
// semicolons collapsed to single spaces: its length in `out`.
static uint32_t tape_asm_normalize(const uint8_t* in, uint32_t length, char* out, uint32_t capacity)
{
    char first[512];
    uint32_t used = 0;
    bool alternative = false;
    bool skipping = false;
    for (uint32_t i = 0; i < length && used + 1u < sizeof(first); i += 1)
    {
        const char c = (char)in[i];
        if (c == '{' && !alternative)
        {
            alternative = true;
        }
        else if (alternative && c == '|')
        {
            skipping = true;
        }
        else if (alternative && c == '}')
        {
            alternative = false;
            skipping = false;
        }
        else if (!skipping)
        {
            first[used++] = c;
        }
    }
    uint32_t written = 0;
    bool space = false;
    for (uint32_t i = 0; i < used && written + 2u < capacity; i += 1)
    {
        const char c = first[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == ';')
        {
            space = written != 0;
        }
        else
        {
            if (space)
            {
                out[written++] = ' ';
                space = false;
            }
            out[written++] = c;
            i += c == '%' && i + 1u < used && first[i + 1u] == '%';
        }
    }
    out[written] = 0;
    return written;
}

// The template of the asm statement at the current token (`asm`), normalized (tape_asm_normalize), the tokens only
// looked at: empty where it isn't one string or more.
static void tape_asm_peek(TapeCC* cc, char* out, uint32_t capacity)
{
    uint32_t ahead = 1;
    while (tape_cc_peek(cc, ahead) == TAPE_KW_VOLATILE || tape_cc_peek(cc, ahead) == TAPE_KW_INLINE)
    {
        ahead += 1;
    }
    uint8_t bytes[512];
    uint32_t length = 0;
    bool whole = tape_cc_peek(cc, ahead) == TAPE_LPAREN && tape_cc_peek(cc, ahead + 1u) == TAPE_STRING;
    ahead += 1;
    while (whole && tape_cc_peek(cc, ahead) == TAPE_STRING)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos + ahead];
        whole = string->prefix == 0 && length + string->length <= sizeof(bytes);
        if (whole)
        {
            memcpy(bytes + length, cc->tape->string_bytes + string->offset, string->length);
            length += string->length;
        }
        ahead += 1;
    }
    out[0] = 0;
    if (whole)
    {
        (void)tape_asm_normalize(bytes, length, out, capacity);
    }
}

// cpuid's or xgetbv's asm statement at the current token (`asm`), to the token after its `)`.
static __attribute__((noinline, cold)) void tape_cc_asm_cpuid(TapeCC* cc)
{
    cc->pos += 1;
    while (tape_cc_peek(cc, 0) == TAPE_KW_VOLATILE || tape_cc_peek(cc, 0) == TAPE_KW_INLINE)
    {
        cc->pos += 1;
    }
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after asm");
    uint8_t template_bytes[512];
    uint32_t template_length = 0;
    while (tape_cc_peek(cc, 0) == TAPE_STRING && cc->bail == NULL)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
        if (template_length + string->length > sizeof(template_bytes))
        {
            tape_cc_bail(cc, "an asm template too long for the path");
        }
        else
        {
            memcpy(template_bytes + template_length, cc->tape->string_bytes + string->offset, string->length);
            template_length += string->length;
        }
        cc->pos += 1;
    }
    // The operands: each output's address and each input's value set aside in a slot of the frame, in order.
    char constraints[2][BUSTER_TAPE_ASM_OPERANDS][8];
    int32_t slots[2][BUSTER_TAPE_ASM_OPERANDS];
    uint32_t sizes[2][BUSTER_TAPE_ASM_OPERANDS];
    uint32_t counts[2] = { 0, 0 };
    for (uint32_t section = 0; section < 3u && cc->bail == NULL && tape_cc_accept(cc, TAPE_COLON); section += 1)
    {
        bool more = tape_cc_peek(cc, 0) == TAPE_STRING;
        while (more && cc->bail == NULL)
        {
            const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
            cc->pos += 1;
            if (section == 2u)
            {
                // A clobber: what it names changes nothing the path keeps across a statement. One clang doesn't know
                // is its error (#4332).
                tape_cc_asm_clobber(cc, string);
            }
            else if (counts[section] >= BUSTER_TAPE_ASM_OPERANDS || string->length >= 8u)
            {
                tape_cc_bail(cc, "an asm statement with operands the path doesn't take");
            }
            else
            {
                const uint32_t n = counts[section];
                memcpy(constraints[section][n], cc->tape->string_bytes + string->offset, string->length);
                constraints[section][n][string->length] = 0;
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( before an asm operand");
                tape_cc_expr(cc, 0);
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an asm operand");
                TapeValue* const v = cc->vtop;
                const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
                if (section == 0u)
                {
                    sizes[0][n] = tape_cc_size(cc, v->type);
                    tape_cc_address(cc, v);
                }
                else
                {
                    const uint32_t cls = tape_cc_decay(cc, v);
                    if (v->kind == TAPE_VALUE_FLAGS)
                    {
                        tape_cc_flags_to_reg(cc, v);
                    }
                    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
                    {
                        tape_cc_bail(cc, "an asm input that isn't an integer");
                    }
                    else if (tape_class_sizes[cls] < 8u)
                    {
                        tape_cc_convert(cc, v, cls, tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG);
                    }
                    sizes[1][n] = 8;
                }
                TapeValue place = { .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                if (cc->bail == NULL)
                {
                    v->type = section == 0u ? BUSTER_TAPE_T_ULONG : v->type;
                    tape_cc_store(cc, &place, v);
                }
                cc->vtop -= 1;
                slots[section][n] = slot;
                counts[section] = n + 1u;
            }
            more = tape_cc_accept(cc, TAPE_COMMA);
        }
    }
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after an asm statement");
    char text[512];
    (void)tape_asm_normalize(template_bytes, template_length, text, sizeof(text));
    const uint32_t outputs = counts[0];
    const uint32_t inputs = counts[1];
    const bool cpuid_rbx = strcmp(text, "xchgq %rbx,%q1 cpuid xchgq %rbx,%q1") == 0 && outputs == 4u && strcmp(constraints[0][0], "=a") == 0 && strcmp(constraints[0][1], "=r") == 0 &&
                           strcmp(constraints[0][2], "=c") == 0 && strcmp(constraints[0][3], "=d") == 0 && inputs >= 1u && inputs <= 2u && strcmp(constraints[1][0], "0") == 0 &&
                           (inputs == 1u || strcmp(constraints[1][1], "2") == 0);
    const bool cpuid_plain = strcmp(text, "cpuid") == 0 && outputs == 4u && strcmp(constraints[0][0], "=a") == 0 && strcmp(constraints[0][1], "=b") == 0 &&
                             strcmp(constraints[0][2], "=c") == 0 && strcmp(constraints[0][3], "=d") == 0 && inputs >= 1u && inputs <= 2u && strcmp(constraints[1][0], "a") == 0 &&
                             (inputs == 1u || strcmp(constraints[1][1], "c") == 0);
    const bool xgetbv = strcmp(text, "xgetbv") == 0 && outputs == 2u && inputs == 1u && strcmp(constraints[0][0], "=a") == 0 && strcmp(constraints[0][1], "=d") == 0 &&
                        strcmp(constraints[1][0], "c") == 0;
    if (cc->bail != NULL)
    {
        // (A reason is set.)
    }
    else if (cpuid_rbx || cpuid_plain || xgetbv)
    {
        // eax (and ecx) from the inputs; the instruction, rbx kept in r11 around cpuid; each output stored through its
        // address (r10) at its object's width.
        tape_x_rb(cc, 0x8b, TAPE_RAX, TAPE_RBP, slots[1][0]);
        if (xgetbv)
        {
            tape_x_rr(cc, 0x8b, TAPE_RCX, TAPE_RAX);
            tape_x_byte(cc, 0x0f);
            tape_x_byte(cc, 0x01);
            tape_x_byte(cc, 0xd0);
        }
        else
        {
            if (inputs == 2u)
            {
                tape_x_rb(cc, 0x8b, TAPE_RCX, TAPE_RBP, slots[1][1]);
            }
            else
            {
                tape_x_rr(cc, 0x31, TAPE_RCX, TAPE_RCX);
            }
            tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBX);
            tape_x_byte(cc, 0x0f);
            tape_x_byte(cc, 0xa2);
            tape_x_rr(cc, 0x87 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBX);
        }
        static const uint8_t cpuid_registers[4] = { TAPE_RAX, TAPE_R11, TAPE_RCX, TAPE_RDX };
        static const uint8_t xgetbv_registers[2] = { TAPE_RAX, TAPE_RDX };
        for (uint32_t i = 0; i < outputs; i += 1)
        {
            const uint32_t reg = xgetbv ? xgetbv_registers[i] : cpuid_registers[i];
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R10, TAPE_RBP, slots[0][i]);
            if (sizes[0][i] == 8u)
            {
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_R10, 0);
            }
            else if (sizes[0][i] == 4u)
            {
                tape_x_rb(cc, 0x89, reg, TAPE_R10, 0);
            }
            else
            {
                tape_cc_bail(cc, "an asm output of a width the path doesn't store");
            }
        }
    }
    else
    {
        tape_cc_bail(cc, "cpuid or xgetbv with operands the path doesn't take");
    }
}

// The asm statement at the current token (`asm`), to the token after its `)`: cpuid's and xgetbv's
// (tape_cc_asm_cpuid), any other a template of the table's (tape_cc_asm_statement).
static __attribute__((noinline)) void tape_cc_asm(TapeCC* cc)
{
    char text[64];
    tape_asm_peek(cc, text, sizeof(text));
    if (strcmp(text, "cpuid") == 0 || strcmp(text, "xgetbv") == 0 || strcmp(text, "xchgq %rbx,%q1 cpuid xchgq %rbx,%q1") == 0)
    {
        tape_cc_asm_cpuid(cc);
    }
    else
    {
        tape_cc_asm_statement(cc);
    }
}

#endif
