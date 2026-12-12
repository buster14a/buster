// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's inline assembly (#3743, #4247). Included by c_tape_cc.c.
//
// GNU C's asm statement in general: its template with the operands substituted as GCC and clang print them in AT&T
// syntax, assembled by buster's assembler (CTapeRequest.assemble, assembler.c's asm_assemble) into the function's code,
// with each operand in the register its constraint asks for, which this file chooses. A statement is compiled in five
// steps, and keeps no temporary in a register across itself (a body with asm has no homes, #3820):
//
//   - Its operands, in clang's order: each output's object (a local or a global as it is, any other through its address,
//     which waits in a slot of the frame; a register output's slot is its object where that is a local), with a `+`
//     output's value read into its slot then; then each input's value into
//     a slot, a memory input's object as an output's. So no operand's evaluation meets a register another waits in.
//   - Their places (tape_asm_place): a general register of the constraint's (its letter's fixed one, a register
//     variable's, or the first free of rax, rcx, rdx, rsi, rdi, r8 to r11, rbx, r12 to r15), an XMM or MMX register, the
//     x87 stack's st(0) or st(1) (t, u), memory (a local's [rbp + disp] as it is, another object's address in a general
//     register), an integer constant, a flag output's condition, or a matching input's output's register. Every operand
//     has a register of its own but a matching pair, and none is a clobber's, so an early clobber needs nothing more.
//   - The template, substituted (tape_asm_substitute), and assembled: a template of white space alone is no code.
//   - The code: the callee-saved registers the statement takes or clobbers saved to slots, the inputs loaded (an x87
//     input pushed, st(1)'s first), a flag output's slot cleared, the template's bytes.
//   - After it (tape_asm_finish), on each way out (an asm goto's labels each have one, a jump to its C label at its end):
//     each flag output's setcc, each register output stored to its slot, the x87 stack emptied (its outputs stored, the
//     inputs the template left popped), the saved registers restored, and each output's slot stored to its object at the
//     object's type.
//
// A template of white space alone is a compiler barrier: it is no code, and an operand of it that no register holds (a
// "+v" vector's, the benchmarks') is evaluated and stays where it is (TAPE_ASM_BARRIER), where it is no matching
// input's output. Its other operands go through their registers as any template's, which moves a value as clang's code
// does (a matching input's zero-extended to its output's width, an x87 operand's through the stack).
//
// It is scalar, a statement at a time, as the full pipeline's planning is (docs/c-inline-assembly.md, "Why it is
// scalar"): asm statements are rare outside musl's system calls and atomics, each has a few operands and a template of
// a few instructions, and the assembler's call is per statement; docs/tape-path.md ("Inline assembly") has what it costs
// musl's units.
//
// A naked function's "i" operand's address of a function or an object the unit defines, or of an internal one (clang's:
// one it may address PC-relative, #4252), is a symbol (TAPE_ASM_SYMBOL; the full pipeline takes one there alone, #1845): the template names it by a name of its own (%c, %p and
// %P print it bare, %a as `name(%rip)`), and the code's references to that name are the object's relocations against
// the symbol, or a call's fixup where it is an internal function's, which the unit's end resolves as a call's.
//
// What leaves the unit, each with a reason: a constraint with alternatives (`,`) or a letter not above (f, k, Y...); an
// operand whose type its place doesn't hold (a general register's 1, 2, 4 or 8 bytes; an XMM register's float or double;
// an MMX register's 4 or 8 bytes; the x87's float, double or long double); a constant out of its letter's range or a
// symbol's address as one; a symbol printed as an immediate (an absolute relocation) or referred to otherwise
// than by a PC-relative field; two operands of one fixed register; a clobber of rsp or rbp; a register variable of a
// register the path doesn't name; an asm goto whose label leaves or enters a cleanup's scope (c_tape_cleanup.c
// validates the edge at the label, #4247); a file-scope asm with operands, a goto or a clobber (clang's error); and
// every template the assembler refuses
// or whose bytes aren't the path's to place (c_tape_assemble's reasons: sections of a kind it doesn't place,
// data relocations to symbols, named labels, other symbols). A template's other sections go to those sections
// of the object and its code to .text, at file scope as in a function (#4247). A template's names (#4252) are the
// unit's: a name its code reads is an earlier template's label or the unit's file-scope object or function of that
// name (tape_asm_name_symbol), and a local label it defines a symbol the object names (tape_asm_labels); a name the
// unit doesn't declare, a later template's label and a label defined twice leave.

#ifndef BUSTER_C_TAPE_ASM_C
#define BUSTER_C_TAPE_ASM_C

#include "buster/compiler/x86_register_name.c"

#define BUSTER_TAPE_ASM_OPERANDS 30u
#define BUSTER_TAPE_ASM_LABELS 16u
// (A template's text and code: x86_semantics_test.c's trampoline is 187 strings and 11 KB, #4252.)
#define BUSTER_TAPE_ASM_TEXT 16384u
#define BUSTER_TAPE_ASM_STRINGS 256u
// The names a template's code reads and the labels it defines (#4252), their bytes.
#define BUSTER_TAPE_ASM_NAMES 2048u
#define BUSTER_TAPE_ASM_CODE_LABELS 8u
#define BUSTER_TAPE_ASM_NO_REGISTER 0xffu
// A register variable whose label names a register the path doesn't place (ah, mm2, xmm0...): an asm statement that
// names it leaves the unit.
#define BUSTER_TAPE_ASM_OTHER_REGISTER 0xfeu

// An operand's place.
typedef enum TapeAsmKind
{
    TAPE_ASM_GENERAL,
    TAPE_ASM_XMM,
    TAPE_ASM_MMX,
    TAPE_ASM_X87,
    TAPE_ASM_MEMORY,
    TAPE_ASM_CONSTANT,
    TAPE_ASM_FLAG,
    TAPE_ASM_BARRIER,          // a barrier's operand: evaluated, and nothing else
    TAPE_ASM_SYMBOL,           // an "i" operand's address of a symbol: place's sym and disp
} TapeAsmKind;

// What a constraint allows (TapeAsmConstraint.allows).
#define BUSTER_TAPE_ASM_ALLOWS_GENERAL 0x01u
#define BUSTER_TAPE_ASM_ALLOWS_XMM 0x02u
#define BUSTER_TAPE_ASM_ALLOWS_MMX 0x04u
#define BUSTER_TAPE_ASM_ALLOWS_X87 0x08u
#define BUSTER_TAPE_ASM_ALLOWS_MEMORY 0x10u
#define BUSTER_TAPE_ASM_ALLOWS_CONSTANT 0x20u
#define BUSTER_TAPE_ASM_ALLOWS_FLAG 0x40u

// The general registers a constraint's letters allow, as clang's: r, q (on x86-64, any), R and l (the eight legacy
// ones), Q (rax, rbx, rcx, rdx), a b c d S D and A (its own).
#define BUSTER_TAPE_ASM_GP_ALL 0xffcfu
#define BUSTER_TAPE_ASM_GP_LEGACY 0x00cfu
#define BUSTER_TAPE_ASM_GP_ABCD 0x000fu
#define BUSTER_TAPE_ASM_CALLEE_SAVED ((1u << TAPE_RBX) | (1u << 12) | (1u << 13) | (1u << 14) | (1u << 15))

typedef struct TapeAsmConstraint TapeAsmConstraint;
struct TapeAsmConstraint
{
    int64_t low;               // an integer constant's range, where allows has BUSTER_TAPE_ASM_ALLOWS_CONSTANT
    int64_t high;
    uint32_t general;          // the general registers it allows
    uint32_t tied;             // an input's output, or BUSTER_TAPE_ASM_NO_REGISTER
    uint8_t allows;
    uint8_t x87;               // 1: t (st(0)); 2: u (st(1))
    uint8_t condition;         // a flag output's condition code
    uint8_t read;              // `+`
    uint8_t unsigned32;        // Z: a constant whose zero-extended value fits 32 bits
    uint8_t early;             // `&`
    uint8_t symbolic;          // i: a symbol's address too (n is a number's alone)
    uint8_t pad;
};

typedef struct TapeAsmOperand TapeAsmOperand;
struct TapeAsmOperand
{
    TapeValue place;           // an output's object: a local or global as it is, any other through a slot (IND_SLOT)
    int64_t constant;          // a constant's value
    int32_t slot;              // the slot a register operand's value waits in and comes back to, or a memory
                               // operand's address's (where `direct` isn't set)
    int32_t disp;              // a direct memory operand's displacement from rbp
    int32_t store;             // the slot an output's register is stored to after the template: `slot`, but for an
                               // in-place output after one that isn't (the stores keep the outputs' order)
    uint32_t type;             // its value's type (an output's object's)
    uint32_t name;             // its [name]'s identifier, or 0
    uint32_t general;          // the general registers its constraint allows
    uint8_t kind;              // TapeAsmKind
    uint8_t reg;               // its register (an x87 operand's depth); a memory operand's address's
    uint8_t size;              // its value's bytes
    uint8_t output;
    uint8_t read;              // an output that is read too (`+`): its value is loaded before the template
    uint8_t tied;              // an input's output, or BUSTER_TAPE_ASM_NO_REGISTER
    uint8_t direct;            // a memory operand that is a local: printed as disp(%rbp)
    uint8_t condition;         // a flag output's condition code
    uint8_t fixed;             // reg is its constraint's or its register variable's own
    uint8_t x87;               // 1: t; 2: u
    uint8_t early;             // an early clobber's output (`&`)
    uint8_t in_place;          // a register output whose object is a local: its slot is the object itself
};

// CRC32 hash of substituted inline assembly text for 16-wide AVX-512 TapeAsmCache lookup (#4637).
static inline uint32_t tape_asm_hash(const char* text, uint32_t length)
{
    uint64_t h = (uint64_t)length * UINT64_C(0x9e3779b97f4a7c15);
    uint32_t i = 0u;
    while (i + 8u <= length)
    {
        uint64_t w;
        memcpy(&w, text + i, 8u);
        h = _mm_crc32_u64(h, w);
        i += 8u;
    }
    while (i < length)
    {
        h = _mm_crc32_u8((uint32_t)h, (uint8_t)text[i]);
        i += 1u;
    }
    return ((uint32_t)h ^ (uint32_t)(h >> 32)) | 1u;
}

// The cached code of a substituted text: its entry, or BUSTER_TAPE_ASM_CACHE (16-wide AVX-512 hash match).
static uint32_t tape_asm_cached(const TapeAsmCache* cache, const char* text, uint32_t length, uint32_t hash)
{
    uint32_t found = BUSTER_TAPE_ASM_CACHE;
    if (cache != NULL && cache->count != 0u)
    {
        const uint32_t count = cache->count;
        const __m512i target = _mm512_set1_epi32((int32_t)hash);
        for (uint32_t base = 0u; base < count && found == BUSTER_TAPE_ASM_CACHE; base += 16u)
        {
            const uint32_t rem = count - base;
            const __mmask16 valid = rem >= 16u ? (__mmask16)0xffffu : (__mmask16)_bzhi_u32(0xffffu, rem);
            const __m512i hashes = _mm512_loadu_si512((const __m512i*)(cache->text_hash + base));
            uint32_t m = (uint32_t)_mm512_mask_cmpeq_epi32_mask(valid, hashes, target);
            while (m != 0u && found == BUSTER_TAPE_ASM_CACHE)
            {
                const uint32_t idx = base + (uint32_t)_tzcnt_u32(m);
                if (cache->text_length[idx] == length && memcmp(cache->pool + cache->text[idx], text, length) == 0)
                {
                    found = idx;
                }
                m = _blsr_u32(m);
            }
        }
    }
    return found;
}

// A template's code kept for the compile's (or lane's) later statements of the same text, where there is room.
static void tape_asm_cache(TapeCC* cc, const char* text, uint32_t length, uint32_t hash, const CTapeAsmCode* code)
{
    if (cc->asm_cache == NULL)
    {
        // (A lane's arena is reused unit after unit, so its pages may hold an earlier unit's bytes.)
        cc->asm_cache = (TapeAsmCache*)tape_arena_span(cc->arena, sizeof(TapeAsmCache));
        if (cc->asm_cache != NULL)
        {
            cc->asm_cache->count = 0;
            cc->asm_cache->used = 0;
        }
    }
    TapeAsmCache* const cache = cc->asm_cache;
    if (cache != NULL && cache->count < BUSTER_TAPE_ASM_CACHE && (uint64_t)cache->used + length + code->size <= BUSTER_TAPE_ASM_CACHE_BYTES)
    {
        const uint32_t i = cache->count;
        cache->text_hash[i] = hash;
        cache->text[i] = cache->used;
        cache->text_length[i] = length;
        memcpy(cache->pool + cache->used, text, length);
        cache->code[i] = cache->used + length;
        cache->code_size[i] = code->size;
        memcpy(cache->pool + cache->code[i], code->bytes, code->size);
        cache->used += length + code->size;
        cache->count = i + 1u;
    }
}

// The statement being compiled.
typedef struct TapeAsm TapeAsm;
struct TapeAsm
{
    TapeAsmOperand operands[BUSTER_TAPE_ASM_OPERANDS];
    uint32_t labels[BUSTER_TAPE_ASM_LABELS];
    uint32_t output_count;
    uint32_t count;
    uint32_t label_count;
    uint32_t clobbered;        // general registers the clobbers name
    uint32_t clobbered_xmm;
    uint32_t clobbered_mmx;
    uint32_t saved;            // callee-saved general registers it saves around itself
    int32_t saves[16];         // their slots
    bool basic;                // no operands' colons: the template is its text
    bool pops_top;             // "st" clobbered: the template pops st(0)
    bool pops_second;          // "st(1)" clobbered
    bool memory_clobber;
    uint32_t strings[BUSTER_TAPE_ASM_STRINGS]; // the template's string literals (Tape.strings' indices)
    uint32_t string_count;
    bool blank;                // the template is white space alone
};

// A register variable's register, by its label's name: one of the general registers but rsp and rbp, by its 64-bit name,
// or BUSTER_TAPE_ASM_OTHER_REGISTER for any other name.
static uint32_t tape_asm_register(const char* name)
{
    static const char* const names[] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
    uint32_t result = BUSTER_TAPE_ASM_OTHER_REGISTER;
    for (uint32_t i = 0; i < 16u; i += 1)
    {
        if (i != TAPE_RSP && i != TAPE_RBP && strcmp(name, names[i]) == 0)
        {
            result = i;
        }
    }
    return result;
}

// A local declared with a register's name (`register long r10 __asm__("r10") = a4;`): an object of the frame like
// any other, remembered so that an asm statement's operand that names it is placed in that register. A label of a
// register the path doesn't place is remembered too, and an operand that names it leaves the unit; a local the table
// has no room for is counted, and then any register object an operand names leaves.
static void tape_cc_asm_local(TapeCC* cc, uint32_t ident, int32_t disp, uint32_t asm_name)
{
    const char* const label = (const char*)cc->compiled->names + asm_name;
    if (__builtin_expect(!x86_register_name_valid(label, strlen(label)), 0))
    {
        // clang's "unknown register name in asm" (#4712), as an asm clobber's (tape_cc_asm_clobber).
        tape_cc_bail(cc, "a register variable's asm label that names no register clang knows");
    }
    const uint32_t reg = tape_asm_register(label);
    if (cc->asm_local_count < BUSTER_TAPE_ASM_LOCALS)
    {
        cc->asm_locals[cc->asm_local_count] = (TapeAsmLocal){ .ident = ident, .disp = disp, .reg = reg };
    }
    cc->asm_local_count += 1;
}

// A clobber's string: memory, cc, unwind or a register's name clang knows (TargetInfo::isValidClobber, as the
// checker's c_check_asm_input.c reads it). Any other is clang's "unknown register name" (#4332); a prefixed string leaves.
// The registers it names are kept from the operands (and a callee-saved one saved around the statement).
static __attribute__((noinline)) void tape_cc_asm_clobber(TapeCC* cc, const TapeString* string, TapeAsm* statement)
{
    const char* text = (const char*)cc->tape->string_bytes + string->offset;
    uint32_t length = string->length;
    const bool known = (length == 6u && memcmp(text, "memory", 6u) == 0) || (length == 2u && memcmp(text, "cc", 2u) == 0) ||
                       (length == 6u && memcmp(text, "unwind", 6u) == 0) || x86_register_name_valid(text, length);
    if (string->prefix != 0 || !known)
    {
        tape_cc_bail(cc, "an asm clobber that names no register clang knows");
    }
    else
    {
        if (length != 0 && (text[0] == '%' || text[0] == '#'))
        {
            text += 1;
            length -= 1;
        }
        char name[16] = { 0 };
        memcpy(name, text, length < 15u ? length : 15u);
        static const char* const general[4][16] = {
            { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" },
            { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d" },
            { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w" },
            { "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil", "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b" },
        };
        static const char* const high[4] = { "ah", "ch", "dh", "bh" };
        bool placed = length == 6u && memcmp(text, "memory", 6u) == 0;
        statement->memory_clobber |= placed;
        placed |= (length == 2u && memcmp(text, "cc", 2u) == 0) || (length == 6u && memcmp(text, "unwind", 6u) == 0);
        for (uint32_t row = 0; row < 4u; row += 1)
        {
            for (uint32_t reg = 0; reg < 16u; reg += 1)
            {
                if (strcmp(name, general[row][reg]) == 0)
                {
                    statement->clobbered |= 1u << reg;
                    placed = true;
                }
            }
        }
        for (uint32_t reg = 0; reg < 4u; reg += 1)
        {
            if (strcmp(name, high[reg]) == 0)
            {
                statement->clobbered |= 1u << reg;
                placed = true;
            }
        }
        // xmm, ymm and zmm N (N < 16), mm N, and the x87's st and st(N), which pop.
        const bool vector = length >= 4u && length <= 5u && (name[0] == 'x' || name[0] == 'y' || name[0] == 'z') && name[1] == 'm' && name[2] == 'm';
        const uint32_t number = vector ? (uint32_t)atoi(name + 3) : 0u;
        if (vector && number < 16u)
        {
            statement->clobbered_xmm |= 1u << number;
            placed = true;
        }
        else if (vector)
        {
            // (A register past xmm15: the path places no operand there.)
            placed = true;
        }
        if (length == 3u && name[0] == 'm' && name[1] == 'm' && name[2] >= '0' && name[2] <= '7')
        {
            statement->clobbered_mmx |= 1u << (name[2] - '0');
            placed = true;
        }
        if ((length == 2u && memcmp(name, "st", 2u) == 0) || (length == 5u && memcmp(name, "st(0)", 5u) == 0))
        {
            statement->pops_top = true;
            placed = true;
        }
        else if (length == 5u && memcmp(name, "st(1)", 5u) == 0)
        {
            statement->pops_second = true;
            placed = true;
        }
        else if (length == 5u && memcmp(name, "st(", 3u) == 0)
        {
            // st(2) to st(7): the template leaves the stack below its operands as it found it.
            placed = true;
        }
        if ((statement->clobbered & ((1u << TAPE_RSP) | (1u << TAPE_RBP))) != 0)
        {
            tape_cc_bail(cc, "an asm clobber of rsp or rbp");
        }
        else if (!placed)
        {
            // fpsr, dirflag, k0 to k7, the APX and segment registers' names: nothing the path places, but a register
            // it doesn't know isn't one it keeps from the operands.
            static const char* const harmless[] = { "fpsr", "fpcr", "dirflag", "flags", "eflags", "rflags", "mxcsr" };
            for (uint32_t i = 0; i < sizeof(harmless) / sizeof(harmless[0]); i += 1)
            {
                placed |= strcmp(name, harmless[i]) == 0;
            }
            placed |= length == 2u && name[0] == 'k' && name[1] >= '0' && name[1] <= '7';
            if (!placed)
            {
                tape_cc_bail(cc, "an asm clobber of a register the path doesn't place");
            }
        }
    }
}

// The string token at the current one, which the path reads whole and unprefixed into `out` (room for `capacity`, with a
// terminating zero): its length, or a reason set.
static uint32_t tape_asm_string(TapeCC* cc, char* out, uint32_t capacity)
{
    const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
    uint32_t length = 0;
    if (string->prefix != 0 || string->length + 1u > capacity)
    {
        tape_cc_bail(cc, "an asm constraint the path doesn't read");
    }
    else
    {
        memcpy(out, cc->tape->string_bytes + string->offset, string->length);
        length = string->length;
    }
    out[length] = 0;
    cc->pos += 1;
    return length;
}

// A flag output's condition, the text after `@cc` (clang's x86 list): its condition code, or -1.
static int32_t tape_asm_condition(const char* text)
{
    static const char* const names[] = { "o", "no", "b", "c", "nae", "ae", "nb", "nc", "e", "z", "ne", "nz", "be", "na", "a", "nbe",
                                         "s", "ns", "p", "pe", "np", "po", "l", "nge", "ge", "nl", "le", "ng", "g", "nle" };
    static const int8_t codes[] = { 0, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };
    int32_t result = -1;
    for (uint32_t i = 0; i < sizeof(codes); i += 1)
    {
        if (strcmp(text, names[i]) == 0)
        {
            result = codes[i];
        }
    }
    return result;
}

// The identifier `name` is an operand's [name] of the statement: its index, or BUSTER_TAPE_ASM_NO_REGISTER.
static uint32_t tape_asm_named(TapeCC* cc, const TapeAsm* statement, const char* name, uint32_t length, uint32_t count)
{
    uint32_t found = BUSTER_TAPE_ASM_NO_REGISTER;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t ident = statement->operands[i].name;
        if (ident != 0 && tape_ident_length(cc->tape->names, ident) == length && memcmp(tape_ident_text(cc->tape->names, ident), name, length) == 0)
        {
            found = i;
        }
    }
    return found;
}

// A constraint's letters, as clang's x86 target reads them (check_asm_constraint_parse's), its first alternative alone:
// false, with a reason, for one the path doesn't place.
// The code's references to its operands' symbols (#4252), the code at `start` in .text: a PC-relative one to an internal
// function's start (a call's, or an address's) is a call's fixup, which the unit's end resolves in place as the C calls'
// (and an assembler its local symbol's); any other is a relocation against the symbol, R_X86_64_PLT32 for a call's and
// R_X86_64_PC32 for another, as clang's (an internal object's is against the symbol, as the path's C code's are).
//
// A name the template spells and doesn't define (#4252: x86_semantics_test.c's `[rip + x86_semantics_test_state]` and
// `leaq x86_semantics_test_return(%rip)`) is the symbol of that name: a label an earlier template defined
// (tape_asm_labels), or the unit's file-scope object or function the identifier names, whose symbol has that name (not
// an asm label's); its references are an operand's symbol's. Any other name (an undeclared one, a later label's)
// leaves the unit.
static uint32_t tape_asm_name_symbol(TapeCC* cc, const uint8_t* name, uint32_t length)
{
    TapeCompiled* const compiled = cc->compiled;
    uint32_t sym = 0;
    for (uint32_t i = 0; i < cc->asm_label_count && sym == 0; i += 1)
    {
        const char* const label = (const char*)compiled->names + compiled->syms[cc->asm_labels[i]].name;
        sym = strlen(label) == length && memcmp(label, name, length) == 0 ? cc->asm_labels[i] : 0u;
    }
    if (sym == 0)
    {
        const uint32_t ident = tape_ident_find(compiled->identifiers, name, length);
        sym = ident != 0 ? cc->globals[ident] : 0u;
        sym = sym != 0 && compiled->syms[sym].name == 0 && compiled->syms[sym].ident == ident ? sym : 0u;
    }
    return sym;
}

static __attribute__((noinline, cold)) void tape_asm_symbols(TapeCC* cc, const TapeAsm* statement, const CTapeAsmCode* code, uint64_t start)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint8_t internal = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
    const char* reason = NULL;
    for (uint32_t f = 0; f < code->fixup_count && reason == NULL; f += 1)
    {
        const CTapeAsmFixup* const fixup = code->fixups + f;
        if (fixup->kind != BUSTER_C_TAPE_ASM_FIXUP_LABEL && fixup->kind != BUSTER_C_TAPE_ASM_FIXUP_SECTION)
        {
            const bool named = fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_NAME || fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_NAME_CALL;
            const TapeAsmOperand* const operand = !named && fixup->label < statement->count ? statement->operands + fixup->label : NULL;
            const uint32_t sym = named ? tape_asm_name_symbol(cc, code->names + fixup->label, fixup->name_length) : operand != NULL && operand->kind == TAPE_ASM_SYMBOL ? operand->place.sym : 0u;
            const bool call = sym != 0 && (compiled->syms[sym].flags & internal) == internal;
            reason = sym == 0 ? "inline assembly that names a symbol the unit doesn't declare (or a later template's label)" :
                     call && fixup->addend != -4 ? "inline assembly's reference to a function past its start" : NULL;
            if (reason == NULL && call)
            {
                tape_object_fixup(compiled, start + fixup->offset, sym);
            }
            else if (reason == NULL)
            {
                // (A label an earlier template defined, a local symbol of .text, by a PC-relative relocation without the
                // PLT: -S prints `jmp label` as clang's text has it, which an assembler resolves, #4252.)
                bool label = false;
                for (uint32_t i = 0; i < cc->asm_label_count && i < sizeof(cc->asm_labels) / sizeof(cc->asm_labels[0]); i += 1)
                {
                    label = label || cc->asm_labels[i] == sym;
                }
                const bool plt = !label && (fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_SYMBOL_CALL || fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_NAME_CALL);
                compiled->syms[sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                tape_object_reloc(compiled, TAPE_SECTION_TEXT, start + fixup->offset, sym, fixup->addend, plt ? R_X86_64_PLT32 : R_X86_64_PC32);
            }
        }
    }
    if (reason != NULL)
    {
        tape_cc_bail(cc, reason);
    }
}

// The labels a template's code defines that the object names (#4252: x86_semantics_test.c's trampoline's
// `x86_semantics_test_return:`, which a later function's template reads), the code at `start` in .text: each a local
// symbol of no type there, as clang's assembler makes it, which later templates' names find (tape_asm_name_symbol). A
// label defined twice, or of a name the unit declares, is clang's error; past the unit's room for them the unit leaves.
static __attribute__((noinline, cold)) void tape_asm_labels(TapeCC* cc, const CTapeAsmCode* code, uint64_t start)
{
    TapeCompiled* const compiled = cc->compiled;
    for (uint32_t l = 0; l < code->label_count && cc->bail == NULL; l += 1)
    {
        const CTapeAsmLabel* const label = code->labels + l;
        const uint8_t* const name = code->names + label->name;
        const uint32_t ident = tape_ident_find(compiled->identifiers, name, label->name_length);
        if (tape_asm_name_symbol(cc, name, label->name_length) != 0 || (ident != 0 && cc->bindings[ident].kind != TAPE_VALUE_NONE))
        {
            tape_cc_bail(cc, "inline assembly that defines a label twice, or of a declaration's name");
        }
        else
        {
            const uint32_t text = cc->asm_label_count < sizeof(cc->asm_labels) / sizeof(cc->asm_labels[0]) ? tape_object_name(compiled, (const char*)name, label->name_length) : 0u;
            const uint32_t sym = text != 0 ? tape_object_symbol(compiled, 0, BUSTER_TAPE_T_VOID, BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_STATIC) : 0u;
            if (sym == 0)
            {
                tape_cc_bail(cc, "more inline assembly labels than the path keeps");
            }
            else
            {
                compiled->syms[sym].name = text;
                compiled->syms[sym].section = TAPE_SECTION_TEXT;
                compiled->syms[sym].value = start + label->offset;
                cc->asm_labels[cc->asm_label_count] = sym;
                cc->asm_label_count += 1u;
            }
        }
    }
}

// Whether an "i" operand may be the address of symbol `sym` (#4252): one clang's code addresses PC-relative, as its
// constraint check asks (an "i" of another is clang's error): an internal or hidden one, or a function the unit has
// defined, not weak, where the unit isn't a library's (-fPIC, where another module may take the function's place). (An
// external object's address is the GOT's in the path's position-independent code, and a thread-local object's the
// thread's: neither is a symbol's address here.)
static bool tape_asm_symbol(const TapeCC* cc, uint32_t sym)
{
    const uint8_t flags = cc->compiled->syms[sym].flags;
    const bool local = (flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_HIDDEN)) != 0;
    const bool defined = (flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_FUNCTION)) == (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_FUNCTION);
    return (flags & BUSTER_TAPE_SYM_WEAK) == 0 && (local || (defined && !cc->library));
}

static bool tape_asm_constraint(TapeCC* cc, const TapeAsm* statement, const char* text, uint32_t length, bool output, TapeAsmConstraint* result)
{
    *result = (TapeAsmConstraint){ .tied = BUSTER_TAPE_ASM_NO_REGISTER };
    bool ok = !output || (length != 0 && (text[0] == '=' || text[0] == '+'));
    result->read = output && length != 0 && text[0] == '+';
    for (uint32_t at = output ? 1u : 0u; ok && at < length; at += 1)
    {
        const char byte = text[at];
        int64_t low = 0;
        int64_t high = -1;
        if (byte >= '0' && byte <= '9' && !output)
        {
            uint32_t tied = 0;
            while (at < length && text[at] >= '0' && text[at] <= '9' && tied < 1000u)
            {
                tied = tied * 10u + (uint32_t)(text[at] - '0');
                at += 1;
            }
            at -= 1;
            ok = tied < statement->output_count && result->tied == BUSTER_TAPE_ASM_NO_REGISTER;
            result->tied = tied;
        }
        else if (byte == '[' && !output)
        {
            const uint32_t begin = at + 1u;
            while (at < length && text[at] != ']')
            {
                at += 1;
            }
            const uint32_t tied = at < length ? tape_asm_named(cc, statement, text + begin, at - begin, statement->output_count) : BUSTER_TAPE_ASM_NO_REGISTER;
            ok = tied != BUSTER_TAPE_ASM_NO_REGISTER && result->tied == BUSTER_TAPE_ASM_NO_REGISTER;
            result->tied = tied;
        }
        else if (byte == 'r' || byte == 'q' || byte == 'g' || byte == 'X')
        {
            result->general |= BUSTER_TAPE_ASM_GP_ALL;
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_GENERAL;
            if (byte == 'g' || byte == 'X')
            {
                result->allows |= BUSTER_TAPE_ASM_ALLOWS_MEMORY;
                low = output ? 0 : INT64_MIN;
                high = output ? -1 : INT64_MAX;
            }
        }
        else if (byte == 'R' || byte == 'l')
        {
            result->general |= BUSTER_TAPE_ASM_GP_LEGACY;
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_GENERAL;
        }
        else if (byte == 'Q')
        {
            result->general |= BUSTER_TAPE_ASM_GP_ABCD;
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_GENERAL;
        }
        else if (byte == 'a' || byte == 'b' || byte == 'c' || byte == 'd' || byte == 'S' || byte == 'D' || byte == 'A')
        {
            static const char letters[] = "acdbSDA";
            static const uint8_t registers[] = { TAPE_RAX, TAPE_RCX, TAPE_RDX, TAPE_RBX, TAPE_RSI, TAPE_RDI, TAPE_RAX };
            result->general |= 1u << registers[strchr(letters, byte) - letters];
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_GENERAL;
        }
        else if (byte == 'x' || byte == 'v')
        {
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_XMM;
        }
        else if (byte == 'y')
        {
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_MMX;
        }
        else if (byte == 't' || byte == 'u')
        {
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_X87;
            ok = result->x87 == 0;
            result->x87 = byte == 't' ? 1u : 2u;
        }
        else if (byte == 'm' || byte == 'o' || byte == 'V' || byte == '<' || byte == '>')
        {
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_MEMORY;
        }
        else if ((byte == 'i' || byte == 'n') && !output)
        {
            low = INT64_MIN;
            high = INT64_MAX;
            result->symbolic = (uint8_t)(result->symbolic | (byte == 'i'));
        }
        else if (byte == 'e' && !output)
        {
            low = INT32_MIN;
            high = INT32_MAX;
        }
        else if (byte == 'Z' && !output)
        {
            result->unsigned32 = 1;
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_CONSTANT;
        }
        else if (strchr("IJKMNO", byte) != NULL && byte != 0 && !output)
        {
            static const char letters[] = "IJKMNO";
            static const int64_t lows[] = { 0, 0, -128, 0, 0, 0 };
            static const int64_t highs[] = { 31, 63, 127, 3, 255, 127 };
            low = lows[strchr(letters, byte) - letters];
            high = highs[strchr(letters, byte) - letters];
        }
        else if (byte == '@' && output && at + 3u <= length && text[at + 1u] == 'c' && text[at + 2u] == 'c' && tape_asm_condition(text + at + 3u) >= 0)
        {
            result->condition = (uint8_t)tape_asm_condition(text + at + 3u);
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_FLAG;
            at = length;
        }
        else if (byte == '&')
        {
            result->early = 1;
        }
        else if (byte == '%' || byte == '?' || byte == '!' || byte == '*' || byte == ' ' || byte == '\t')
        {
            // An early clobber is kept apart from the inputs anyway: every operand has a register of its own.
        }
        else
        {
            ok = false;
        }
        if (high >= low)
        {
            const bool ranged = (result->allows & BUSTER_TAPE_ASM_ALLOWS_CONSTANT) != 0 && result->unsigned32 == 0;
            result->low = ranged && result->low < low ? result->low : low;
            result->high = ranged && result->high > high ? result->high : high;
            result->allows |= BUSTER_TAPE_ASM_ALLOWS_CONSTANT;
        }
    }
    if (!ok || (result->allows == 0 && result->tied == BUSTER_TAPE_ASM_NO_REGISTER))
    {
        tape_cc_bail(cc, "an asm constraint the path doesn't place");
        ok = false;
    }
    return ok;
}

// A value from the stack's top into a new slot of its own type's size (at least 8 bytes, 16 for a long double), which it
// is loaded from before the template. Its registers are released.
static int32_t tape_asm_stash(TapeCC* cc, TapeValue* v, uint32_t type)
{
    const uint32_t size = tape_cc_size(cc, type);
    const int32_t slot = tape_cc_temp_slot(cc, size > 16u ? size : (size > 8u ? 16u : 8u), size > 8u ? 16u : 8u);
    TapeValue place = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_cc_store(cc, &place, v);
    return slot;
}

// An operand's object (`v`, the expression's value) kept where it is through the statement: a local of the frame or a
// global as it is, any other through its address, which waits in a slot. False where it isn't an object the asm may
// read or, where `written`, write (clang's errors: a const one, a temporary, a bit-field).
static bool tape_asm_object(TapeCC* cc, TapeValue* v, TapeValue* place, bool written)
{
    const uint32_t cls = tape_cc_class(cc, v->type);
    if (written)
    {
        // (A const object, at its own level: tape_cc_const_place_check's test, which leaves with its reason.)
        tape_cc_const_place_check(cc, v);
    }
    bool ok = cc->bail == NULL && (v->flags & BUSTER_TAPE_VALUE_TEMPORARY) == 0 && cls != TAPE_CLASS_BITFIELD && cls != TAPE_CLASS_FUNCTION && cls != TAPE_CLASS_VOID &&
              cls != TAPE_CLASS_UNSUPPORTED;
    if (ok && v->kind == TAPE_VALUE_LOCAL && v->reg == TAPE_RBP)
    {
        *place = *v;
    }
    else if (ok && v->kind == TAPE_VALUE_GLOBAL)
    {
        *place = *v;
    }
    else if (ok && (v->kind == TAPE_VALUE_IND || v->kind == TAPE_VALUE_IND_SLOT))
    {
        const uint32_t type = v->type;
        tape_cc_address(cc, v);
        ok = cc->bail == NULL;
        if (ok)
        {
            const int32_t slot = tape_asm_stash(cc, v, v->type);
            *place = (TapeValue){ .type = type, .kind = TAPE_VALUE_IND_SLOT, .sym = (uint32_t)slot };
        }
    }
    else
    {
        ok = false;
    }
    if (!ok)
    {
        tape_cc_release(cc, v);
    }
    return ok;
}

// A memory operand's object (`place`, kept by tape_asm_object): a local is printed as itself; any other's address
// waits in a slot (a global's taken now, through a slot's already there).
static void tape_asm_memory(TapeCC* cc, TapeAsmOperand* operand)
{
    operand->kind = TAPE_ASM_MEMORY;
    if (operand->place.kind == TAPE_VALUE_LOCAL && (operand->place.sym & BUSTER_TAPE_LOCAL_REGISTER) != 0)
    {
        // A register object's address: clang's error.
        tape_cc_bail(cc, "the address of a register object");
    }
    operand->size = (uint8_t)(tape_cc_size(cc, operand->place.type) < 255u ? tape_cc_size(cc, operand->place.type) : 0u);
    if (operand->place.kind == TAPE_VALUE_LOCAL)
    {
        operand->direct = 1;
        operand->disp = operand->place.disp;
    }
    else if (operand->place.kind == TAPE_VALUE_IND_SLOT)
    {
        operand->slot = (int32_t)operand->place.sym;
    }
    else
    {
        TapeValue address = operand->place;
        tape_cc_address(cc, &address);
        operand->slot = cc->bail == NULL ? tape_asm_stash(cc, &address, address.type) : 0;
    }
}

// Whether a value of `type` is a vector an XMM operand's register holds (#4252: main_unit_backend.c's MXCSR probes'
// `"+x"(x)` of an __m128i and `"+v"(a)` of an __m512i): 16 bytes, 32 where the unit's target has AVX (a YMM register),
// 64 where it has AVX-512F (a ZMM one), as clang allows them ("invalid output size for constraint" otherwise; a
// function's target attribute alone leaves).
static bool tape_asm_vector(TapeCC* cc, uint32_t type)
{
    const bool vector = tape_cc_is_vector(cc, type);
    const uint32_t size = vector ? tape_cc_size(cc, type) : 0u;
    const uint32_t unit = tape_cc_target_unit(cc);
    return size == 16u || (size == 32u && (unit & BUSTER_C_TAPE_FEATURE_AVX) != 0) || (size == 64u && (unit & BUSTER_C_TAPE_FEATURE_AVX512F) != 0);
}

// The register class a value of class `cls` and `size` bytes takes in a place the constraint allows, a register's first:
// TAPE_ASM_GENERAL, XMM, MMX or X87, or TAPE_ASM_MEMORY where only memory takes it (the operand then needs an object),
// or TAPE_ASM_BARRIER where none does. A vector an XMM register holds (`vector`, tape_asm_vector) takes one as a float
// does.
static uint32_t tape_asm_kind(const TapeAsmConstraint* constraint, uint32_t cls, uint32_t size, bool vector)
{
    const bool integer = tape_class_in(cls, BUSTER_TAPE_CLASSES_GP);
    const bool floating = cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64;
    uint32_t kind = TAPE_ASM_BARRIER;
    if ((constraint->allows & BUSTER_TAPE_ASM_ALLOWS_X87) != 0 && (floating || cls == TAPE_CLASS_F80))
    {
        kind = TAPE_ASM_X87;
    }
    else if ((constraint->allows & BUSTER_TAPE_ASM_ALLOWS_GENERAL) != 0 && integer && (size == 1u || size == 2u || size == 4u || size == 8u))
    {
        kind = TAPE_ASM_GENERAL;
    }
    else if ((constraint->allows & BUSTER_TAPE_ASM_ALLOWS_XMM) != 0 && (floating || vector))
    {
        kind = TAPE_ASM_XMM;
    }
    else if ((constraint->allows & BUSTER_TAPE_ASM_ALLOWS_MMX) != 0 && integer && (size == 4u || size == 8u))
    {
        kind = TAPE_ASM_MMX;
    }
    else if ((constraint->allows & BUSTER_TAPE_ASM_ALLOWS_MEMORY) != 0)
    {
        kind = TAPE_ASM_MEMORY;
    }
    return kind;
}

// The register variable a lone name of a register object is, where it is one (`*reg` its register, or
// BUSTER_TAPE_ASM_OTHER_REGISTER for one the path doesn't place, or one it may have had no room for); false for any other.
static bool tape_asm_variable(TapeCC* cc, uint32_t* reg)
{
    const bool named = tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_RPAREN;
    const TapeValue binding = named ? cc->bindings[cc->data[cc->pos]] : (TapeValue){ 0 };
    const bool variable = named && binding.kind == TAPE_VALUE_LOCAL && binding.reg == TAPE_RBP && (binding.sym & BUSTER_TAPE_LOCAL_REGISTER) != 0;
    bool found = false;
    *reg = BUSTER_TAPE_ASM_NO_REGISTER;
    for (uint32_t i = 0; variable && i < cc->asm_local_count && i < BUSTER_TAPE_ASM_LOCALS; i += 1)
    {
        if (cc->asm_locals[i].ident == cc->data[cc->pos] && cc->asm_locals[i].disp == binding.disp)
        {
            *reg = cc->asm_locals[i].reg;
            found = true;
        }
    }
    if (variable && !found && cc->asm_local_count > BUSTER_TAPE_ASM_LOCALS)
    {
        *reg = BUSTER_TAPE_ASM_OTHER_REGISTER;
        found = true;
    }
    return found;
}

// One operand, `[name] "constraint" ( expression )`, read and evaluated (the file's first step). False where the path
// doesn't take it (a reason is set).
static bool tape_cc_asm_operand(TapeCC* cc, TapeAsm* statement, bool output)
{
    TapeAsmOperand* const operand = statement->operands + statement->count;
    memset(operand, 0, sizeof(*operand));
    operand->tied = BUSTER_TAPE_ASM_NO_REGISTER;
    operand->reg = BUSTER_TAPE_ASM_NO_REGISTER;
    operand->output = output;
    if (tape_cc_accept(cc, TAPE_LBRACKET))
    {
        operand->name = tape_cc_peek(cc, 0) == TAPE_IDENT ? cc->data[cc->pos] : 0u;
        cc->pos += operand->name != 0;
        tape_cc_expect(cc, TAPE_RBRACKET, "an asm operand's name the path doesn't read");
    }
    char text[32];
    const uint32_t length = cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_STRING ? tape_asm_string(cc, text, sizeof(text)) : 0u;
    TapeAsmConstraint constraint;
    bool ok = cc->bail == NULL && length != 0 && tape_asm_constraint(cc, statement, text, length, output, &constraint);
    ok = ok && tape_cc_accept(cc, TAPE_LPAREN);
    uint32_t variable = BUSTER_TAPE_ASM_NO_REGISTER;
    const bool is_variable = ok && tape_asm_variable(cc, &variable);
#if BUSTER_TAPE_WALL
    // (The -Wall variant's, #4250: an output that is a name alone is written there, and a `+` one read first, so the
    // expression's read of the name below is no read of an unset object.)
    if (ok && output && tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_RPAREN)
    {
        BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], constraint.read ? BUSTER_TAPE_WALL_USE_INOUT : BUSTER_TAPE_WALL_USE_OUTPUT);
    }
#endif
    if (ok)
    {
        tape_cc_expr(cc, 0);
        ok = cc->bail == NULL;
    }
    if (ok)
    {
        TapeValue* const v = cc->vtop;
        operand->read = constraint.read;
        operand->tied = (uint8_t)constraint.tied;
        operand->general = constraint.general;
        operand->condition = constraint.condition;
        operand->x87 = constraint.x87;
        operand->early = constraint.early;
        const TapeAsmOperand* const tie = constraint.tied != BUSTER_TAPE_ASM_NO_REGISTER ? statement->operands + constraint.tied : NULL;
        if (output)
        {
            // An output's object, kept; a `+` one's value read now, as clang reads it.
            ok = tape_asm_object(cc, v, &operand->place, true);
            const uint32_t cls = ok ? tape_cc_class(cc, operand->place.type) : TAPE_CLASS_VOID;
            const uint32_t size = ok ? tape_cc_size(cc, operand->place.type) : 0u;
            operand->type = operand->place.type;
            operand->size = (uint8_t)(size < 255u ? size : 0u);
            if (ok && (constraint.allows & BUSTER_TAPE_ASM_ALLOWS_FLAG) != 0)
            {
                ok = !constraint.read && tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) && cls != TAPE_CLASS_PTR && size <= 8u;
                operand->kind = TAPE_ASM_FLAG;
                operand->slot = tape_cc_temp_slot(cc, 8, 8);
            }
            else if (ok)
            {
                operand->kind = (uint8_t)tape_asm_kind(&constraint, cls, size, tape_asm_vector(cc, operand->type));
                if (statement->blank && constraint.read && operand->kind != TAPE_ASM_X87)
                {
                    // A blank template's `+` output is as it was: no register moves it.
                    operand->kind = TAPE_ASM_BARRIER;
                }
                else if (operand->kind == TAPE_ASM_MEMORY)
                {
                    tape_asm_memory(cc, operand);
                }
                else if (operand->kind == TAPE_ASM_BARRIER)
                {
                    // A blank template's output that no register holds (a "+v" vector's): its object is as it was.
                    ok = statement->blank;
                }
                else if (operand->place.kind == TAPE_VALUE_LOCAL)
                {
                    // A local of the frame is its own slot: loaded from and stored to where it is.
                    operand->slot = operand->place.disp;
                    operand->in_place = 1;
                }
                else if (constraint.read)
                {
                    TapeValue current = operand->place;
                    operand->slot = tape_asm_stash(cc, &current, operand->type);
                }
                else
                {
                    operand->slot = tape_cc_temp_slot(cc, size > 16u ? size : 16u, 16);
                }
            }
        }
        else if (tie != NULL)
        {
            // A matching input: its output's place, its value converted as clang's code converts it, zero-extended where
            // it is narrower (an integer's) and to the output's type where both are floating.
            const uint32_t cls = tape_cc_decay(cc, v);
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            const uint32_t out_cls = tape_cc_class(cc, tie->type);
            const bool integers = tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) && tape_class_in(out_cls, BUSTER_TAPE_CLASSES_GP);
            const bool floats = (cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64 || cls == TAPE_CLASS_F80) && (out_cls == TAPE_CLASS_F32 || out_cls == TAPE_CLASS_F64 || out_cls == TAPE_CLASS_F80);
            ok = (integers || floats) && tie->kind != TAPE_ASM_MEMORY && tie->kind != TAPE_ASM_FLAG && tie->kind != TAPE_ASM_BARRIER && !tie->read;
            operand->kind = tie->kind;
            operand->x87 = tie->x87;
            // An integer, or an x87 operand, waits at its own width and is loaded at it (a narrower integer
            // zero-extended, as clang's code extends it); an XMM register's is converted to its output's type.
            const bool own = integers || tie->kind == TAPE_ASM_X87;
            operand->type = own ? v->type : tie->type;
            operand->size = own ? (uint8_t)tape_cc_size(cc, v->type) : tie->size;
            ok = ok && (!integers || operand->size <= tie->size);
            if (ok)
            {
                operand->slot = tape_asm_stash(cc, v, operand->type);
            }
            else
            {
                tape_cc_release(cc, v);
            }
        }
        else
        {
            // An input: a constant where its constraint takes one, its object where only memory does, else its value.
            const bool memory_only = (constraint.allows & (BUSTER_TAPE_ASM_ALLOWS_GENERAL | BUSTER_TAPE_ASM_ALLOWS_XMM | BUSTER_TAPE_ASM_ALLOWS_MMX | BUSTER_TAPE_ASM_ALLOWS_X87 |
                                                           BUSTER_TAPE_ASM_ALLOWS_CONSTANT)) == 0;
            const uint32_t object_cls = tape_cc_class(cc, v->type);
            const bool scalar_register = (tape_class_in(object_cls, BUSTER_TAPE_CLASSES_GP) && (constraint.allows & (BUSTER_TAPE_ASM_ALLOWS_GENERAL | BUSTER_TAPE_ASM_ALLOWS_MMX)) != 0) ||
                                         ((object_cls == TAPE_CLASS_F32 || object_cls == TAPE_CLASS_F64) && (constraint.allows & (BUSTER_TAPE_ASM_ALLOWS_XMM | BUSTER_TAPE_ASM_ALLOWS_X87)) != 0) ||
                                         (object_cls == TAPE_CLASS_F80 && (constraint.allows & BUSTER_TAPE_ASM_ALLOWS_X87) != 0) || v->kind == TAPE_VALUE_IMM ||
                                         object_cls == TAPE_CLASS_ARRAY || object_cls == TAPE_CLASS_FUNCTION;
            if ((memory_only || ((constraint.allows & BUSTER_TAPE_ASM_ALLOWS_MEMORY) != 0 && !scalar_register)) && !statement->blank)
            {
                // Memory: the operand's object, which clang requires of an lvalue (an rvalue there is its error).
                TapeValue object = *v;
                const bool lvalue = (v->flags & BUSTER_TAPE_VALUE_TEMPORARY) == 0 && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && object_cls != TAPE_CLASS_BITFIELD;
                ok = lvalue && tape_asm_object(cc, &object, &operand->place, false);
                if (!lvalue)
                {
                    tape_cc_release(cc, v);
                }
                if (ok)
                {
                    operand->type = operand->place.type;
                    tape_asm_memory(cc, operand);
                }
            }
            else
            {
                const uint32_t cls = tape_cc_decay(cc, v);
                if (v->kind == TAPE_VALUE_FLAGS)
                {
                    tape_cc_flags_to_reg(cc, v);
                }
                const bool vector = tape_asm_vector(cc, v->type);
                const uint32_t size = tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_F80 || vector ? tape_cc_size(cc, v->type) : 0u;
                const bool integer = tape_class_in(cls, BUSTER_TAPE_CLASSES_GP);
                // Its value as clang prints it and checks a letter's range by it: its type's bits sign-extended (Z
                // checks them zero-extended).
                const int64_t imm = v->kind == TAPE_VALUE_IMM && integer ? v->imm : 0;
                const uint32_t shift = size >= 1u && size < 8u ? 64u - 8u * size : 0u;
                const int64_t value = (int64_t)((uint64_t)imm << shift) >> shift;
                const uint64_t zero_extended = size >= 8u ? (uint64_t)imm : (uint64_t)imm & ((UINT64_C(1) << (8u * size)) - 1u);
                const bool fits = (constraint.allows & BUSTER_TAPE_ASM_ALLOWS_CONSTANT) != 0 && v->kind == TAPE_VALUE_IMM && integer &&
                                  ((constraint.unsigned32 && zero_extended <= UINT32_MAX) || (!constraint.unsigned32 && value >= constraint.low && value <= constraint.high));
                const uint32_t kind = tape_asm_kind(&constraint, cls, size, vector);
                if (fits)
                {
                    // A constant, where a letter takes it (before a register, as clang's code places one: "rI"(31) is $31).
                    operand->kind = TAPE_ASM_CONSTANT;
                    operand->constant = value;
                    operand->type = v->type;
                    operand->size = (uint8_t)size;
                    tape_cc_release(cc, v);
                }
                else if (constraint.symbolic && v->kind == TAPE_VALUE_ADDR_GLOBAL && (cc->frame_rare & 4u) != 0 && tape_asm_symbol(cc, v->sym))
                {
                    // A symbol's address in a naked function, which the template names (#4252): the probes' "i"(function).
                    // (The full pipeline takes one in a naked function's statements alone, #1845.)
                    operand->kind = TAPE_ASM_SYMBOL;
                    operand->place = *v;
                    operand->type = v->type;
                }
                else if (statement->blank && kind != TAPE_ASM_X87)
                {
                    // A blank template's input that isn't on the x87 stack: evaluated, and nothing reads it.
                    tape_cc_release(cc, v);
                    operand->kind = TAPE_ASM_BARRIER;
                }
                else if (kind == TAPE_ASM_GENERAL || kind == TAPE_ASM_XMM || kind == TAPE_ASM_MMX || kind == TAPE_ASM_X87)
                {
                    operand->kind = (uint8_t)kind;
                    operand->type = v->type;
                    operand->size = (uint8_t)size;
                    operand->slot = tape_asm_stash(cc, v, v->type);
                }
                else
                {
                    // A blank template's input that no register holds is evaluated alone; elsewhere, a constant out of
                    // its letter's range, an address as a constant, or a value no place holds.
                    tape_cc_release(cc, v);
                    operand->kind = TAPE_ASM_BARRIER;
                    ok = statement->blank && (constraint.allows & ~BUSTER_TAPE_ASM_ALLOWS_CONSTANT) != 0;
                }
            }
        }
        cc->vtop -= 1;
        ok = ok && cc->bail == NULL;
        if (ok && is_variable)
        {
            // A register variable named alone: its register, where its constraint allows one.
            ok = variable != BUSTER_TAPE_ASM_OTHER_REGISTER && (operand->kind == TAPE_ASM_BARRIER || (operand->kind == TAPE_ASM_GENERAL && (constraint.general >> variable & 1u) != 0));
            operand->reg = (uint8_t)variable;
            operand->fixed = 1;
        }
    }
    ok = ok && cc->bail == NULL && tape_cc_accept(cc, TAPE_RPAREN);
    if (!ok)
    {
        tape_cc_bail(cc, "an operand of inline assembly the path doesn't take");
    }
    statement->count += ok;
    return ok;
}

// The general register the next operand of `allowed` takes: caller-saved ones first, then the callee-saved ones, which
// the statement saves around itself. BUSTER_TAPE_ASM_NO_REGISTER where none is free.
static uint32_t tape_asm_take(uint32_t allowed, uint32_t* taken)
{
    static const uint8_t order[14] = { TAPE_RAX, TAPE_RCX, TAPE_RDX, TAPE_RSI, TAPE_RDI, TAPE_R8, TAPE_R9, TAPE_R10, TAPE_R11, TAPE_RBX, 12, 13, 14, 15 };
    uint32_t found = BUSTER_TAPE_ASM_NO_REGISTER;
    for (uint32_t i = 0; i < sizeof(order) && found == BUSTER_TAPE_ASM_NO_REGISTER; i += 1)
    {
        if ((allowed >> order[i] & 1u) != 0 && (*taken >> order[i] & 1u) == 0)
        {
            found = order[i];
        }
    }
    *taken |= found != BUSTER_TAPE_ASM_NO_REGISTER ? 1u << found : 0u;
    return found;
}

// Every operand's register (the file's second step): the fixed ones, then each other in order. False with a reason
// where two need one register or none is left.
static bool tape_asm_place(TapeCC* cc, TapeAsm* statement)
{
    uint32_t taken_xmm = statement->clobbered_xmm;
    uint32_t taken_mmx = statement->clobbered_mmx;
    uint32_t x87_inputs = 0;
    uint32_t x87_outputs = 0;
    bool ok = true;
    // A fixed register (a letter's own or a register variable's) first: an output's may be an input's too, as the
    // template reads its inputs before it writes its outputs, but for an early clobber's; none may be a clobber's.
    uint32_t fixed_outputs = 0;
    uint32_t fixed_inputs = 0;
    uint32_t fixed_early = 0;
    for (uint32_t i = 0; i < statement->count && ok; i += 1)
    {
        TapeAsmOperand* const operand = statement->operands + i;
        const bool single = operand->kind == TAPE_ASM_GENERAL && operand->tied == BUSTER_TAPE_ASM_NO_REGISTER && __builtin_popcount(operand->general) == 1;
        if (operand->kind == TAPE_ASM_GENERAL && operand->tied == BUSTER_TAPE_ASM_NO_REGISTER && (single || operand->fixed))
        {
            const uint32_t reg = operand->fixed ? operand->reg : (uint32_t)__builtin_ctz(operand->general);
            const uint32_t bit = 1u << reg;
            if (operand->output)
            {
                ok = ((fixed_outputs | statement->clobbered) & bit) == 0 && (!operand->early || (fixed_inputs & bit) == 0) && (!operand->read || (fixed_inputs & bit) == 0);
                fixed_outputs |= bit;
                fixed_early |= operand->early || operand->read ? bit : 0u;
                fixed_inputs |= operand->read ? bit : 0u;
            }
            else
            {
                ok = ((fixed_inputs | fixed_early | statement->clobbered) & bit) == 0;
                fixed_inputs |= bit;
            }
            operand->reg = (uint8_t)reg;
            operand->fixed = 1;
        }
    }
    uint32_t taken = statement->clobbered | fixed_outputs | fixed_inputs | (1u << TAPE_RSP) | (1u << TAPE_RBP);
    for (uint32_t i = 0; i < statement->count && ok; i += 1)
    {
        TapeAsmOperand* const operand = statement->operands + i;
        if (operand->tied != BUSTER_TAPE_ASM_NO_REGISTER)
        {
            // (Its output's, placed before it.) An x87 one is its output's depth's input.
            operand->reg = statement->operands[operand->tied].reg;
            if (operand->kind == TAPE_ASM_X87)
            {
                ok = (x87_inputs & operand->x87) == 0;
                x87_inputs |= operand->x87;
            }
        }
        else if (operand->kind == TAPE_ASM_GENERAL && !operand->fixed)
        {
            operand->reg = (uint8_t)tape_asm_take(operand->general, &taken);
            ok = operand->reg != BUSTER_TAPE_ASM_NO_REGISTER;
        }
        else if (operand->kind == TAPE_ASM_FLAG || (operand->kind == TAPE_ASM_MEMORY && !operand->direct))
        {
            // A flag output's register is what the template prints for it (clang's setcc register's); a memory
            // operand's holds its address.
            operand->reg = (uint8_t)tape_asm_take(operand->kind == TAPE_ASM_FLAG ? BUSTER_TAPE_ASM_GP_ABCD | BUSTER_TAPE_ASM_GP_ALL : BUSTER_TAPE_ASM_GP_ALL, &taken);
            ok = operand->reg != BUSTER_TAPE_ASM_NO_REGISTER;
        }
        else if (operand->kind == TAPE_ASM_XMM || operand->kind == TAPE_ASM_MMX)
        {
            uint32_t* const pool = operand->kind == TAPE_ASM_XMM ? &taken_xmm : &taken_mmx;
            const uint32_t free = ~*pool & (operand->kind == TAPE_ASM_XMM ? 0xffffu : 0xffu);
            ok = free != 0;
            operand->reg = (uint8_t)(ok ? __builtin_ctz(free) : 0);
            *pool |= ok ? 1u << operand->reg : 0u;
        }
        else if (operand->kind == TAPE_ASM_X87)
        {
            // t's st(0) or u's st(1), each once among the outputs and once among the inputs.
            uint32_t* const seen = operand->output ? &x87_outputs : &x87_inputs;
            ok = operand->x87 != 0 && (*seen & operand->x87) == 0;
            *seen |= operand->x87;
            operand->reg = (uint8_t)(operand->x87 - 1u);
            if (operand->output && operand->read)
            {
                ok = ok && (x87_inputs & operand->x87) == 0;
                x87_inputs |= operand->x87;
            }
        }
    }
    // An x87 st(1) input with nothing in st(0) under the template is no stack clang's code makes.
    ok = ok && ((x87_inputs & 2u) == 0 || (x87_inputs & 1u) != 0);
    statement->saved = (taken & ~((1u << TAPE_RSP) | (1u << TAPE_RBP)) & BUSTER_TAPE_ASM_CALLEE_SAVED);
    if (!ok)
    {
        tape_cc_bail(cc, "inline assembly whose operands the path can't place in registers");
    }
    return ok;
}

// Appends text to the substituted template: false where it doesn't fit.
static bool tape_asm_emit(char* out, uint32_t* used, const char* text, uint32_t length)
{
    const bool fits = *used + length < BUSTER_TAPE_ASM_TEXT;
    if (fits)
    {
        memcpy(out + *used, text, length);
        *used += length;
    }
    return fits;
}

static bool tape_asm_emit_text(char* out, uint32_t* used, const char* text)
{
    return tape_asm_emit(out, used, text, (uint32_t)strlen(text));
}

static bool tape_asm_emit_number(char* out, uint32_t* used, int64_t value)
{
    char digits[24];
    const int length = snprintf(digits, sizeof(digits), "%lld", (long long)value);
    return tape_asm_emit(out, used, digits, (uint32_t)length);
}

// An operand as GCC and clang print it in AT&T syntax, with its modifier (0 for none): false where the path doesn't
// print that modifier of that operand. `index` is its number, which a symbol's name has.
static bool tape_asm_print(char* out, uint32_t* used, const TapeAsmOperand* operand, uint32_t index, uint8_t modifier)
{
    static const char* const registers[4][16] = {
        { "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil", "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b" },
        { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w" },
        { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d" },
        { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" },
    };
    static const char* const high[4] = { "%ah", "%ch", "%dh", "%bh" };
    bool ok = true;
    const uint32_t kind = operand->kind;
    if (kind == TAPE_ASM_GENERAL || kind == TAPE_ASM_FLAG)
    {
        // A flag output prints as its register, 32 bits wide as clang's (an i32's) whatever its object.
        const uint32_t own = kind == TAPE_ASM_FLAG ? 4u : operand->size;
        const uint32_t size = modifier == 'b' ? 1u : modifier == 'w' ? 2u : modifier == 'k' ? 4u : (modifier == 'q' || modifier == 'V' || modifier == 'a' || modifier == 'A') ? 8u : own;
        const uint32_t row = size == 1u ? 0u : size == 2u ? 1u : size == 4u ? 2u : 3u;
        if (modifier == 'h')
        {
            ok = operand->reg < 4u && tape_asm_emit_text(out, used, high[operand->reg]);
        }
        else if (modifier == 0 || modifier == 'b' || modifier == 'w' || modifier == 'k' || modifier == 'q' || modifier == 'V' || modifier == 'a' || modifier == 'A')
        {
            ok = tape_asm_emit_text(out, used, modifier == 'a' ? "(%" : modifier == 'A' ? "*%" : modifier == 'V' ? "" : "%") &&
                 tape_asm_emit_text(out, used, registers[row][operand->reg]) && tape_asm_emit_text(out, used, modifier == 'a' ? ")" : "");
        }
        else if (modifier == 'z')
        {
            ok = tape_asm_emit_text(out, used, size == 1u ? "b" : size == 2u ? "w" : size == 4u ? "l" : "q");
        }
        else
        {
            ok = false;
        }
    }
    else if (kind == TAPE_ASM_XMM)
    {
        // (Unmodified, the register of the operand's width, a vector's YMM or ZMM one.)
        const uint32_t width = modifier == 'x' ? 16u : modifier == 't' ? 32u : modifier == 'g' ? 64u : operand->size;
        ok = (modifier == 0 || modifier == 'x' || modifier == 't' || modifier == 'g') &&
             tape_asm_emit_text(out, used, width == 64u ? "%zmm" : width == 32u ? "%ymm" : "%xmm") && tape_asm_emit_number(out, used, operand->reg);
    }
    else if (kind == TAPE_ASM_MMX)
    {
        ok = modifier == 0 && tape_asm_emit_text(out, used, "%mm") && tape_asm_emit_number(out, used, operand->reg);
    }
    else if (kind == TAPE_ASM_X87)
    {
        ok = modifier == 0 && tape_asm_emit_text(out, used, operand->reg == 0 ? "%st" : "%st(1)");
    }
    else if (kind == TAPE_ASM_MEMORY)
    {
        if (modifier == 0 || modifier == 'H' || modifier == 'A')
        {
            const int64_t disp = (operand->direct ? operand->disp : 0) + (modifier == 'H' ? 8 : 0);
            ok = tape_asm_emit_text(out, used, modifier == 'A' ? "*" : "") && (disp == 0 || tape_asm_emit_number(out, used, disp)) && tape_asm_emit_text(out, used, "(%") &&
                 tape_asm_emit_text(out, used, operand->direct ? "rbp" : registers[3][operand->reg]) && tape_asm_emit_text(out, used, ")");
        }
        else if (modifier == 'z')
        {
            const uint32_t size = operand->size;
            ok = (size == 1u || size == 2u || size == 4u || size == 8u) && tape_asm_emit_text(out, used, size == 1u ? "b" : size == 2u ? "w" : size == 4u ? "l" : "q");
        }
        else
        {
            ok = false;
        }
    }
    else if (kind == TAPE_ASM_SYMBOL)
    {
        // A symbol by its operand's name and its offset, as clang prints the symbol's ("call %P0" of "i"(f) is call f,
        // "%c0" of "i"(a + 1) a+4, "%a0" a+4(%rip)); unmodified, an immediate ($a+4), whose absolute relocation the
        // code's check refuses.
        const bool bare = modifier == 'c' || modifier == 'P' || modifier == 'p' || modifier == 'a';
        const int32_t disp = operand->place.disp;
        ok = (modifier == 0 || bare) && tape_asm_emit_text(out, used, bare ? "" : "$") && tape_asm_emit_text(out, used, BUSTER_C_TAPE_ASM_SYMBOL_PREFIX) &&
             tape_asm_emit_number(out, used, index) && (disp <= 0 || tape_asm_emit_text(out, used, "+")) && (disp == 0 || tape_asm_emit_number(out, used, disp)) &&
             (modifier != 'a' || tape_asm_emit_text(out, used, "(%rip)"));
    }
    else if (kind == TAPE_ASM_CONSTANT)
    {
        // The register modifiers print a constant as it is, as clang's do ("shll %b1" of "cI"(3) is shll $3).
        const bool bare = modifier == 'c' || modifier == 'P' || modifier == 'p' || modifier == 'a' || modifier == 'n';
        ok = (modifier == 0 || bare || modifier == 'b' || modifier == 'h' || modifier == 'w' || modifier == 'k' || modifier == 'q' || modifier == 'V') &&
             tape_asm_emit_text(out, used, bare ? "" : "$") && tape_asm_emit_number(out, used, modifier == 'n' ? (int64_t)(0 - (uint64_t)operand->constant) : operand->constant);
    }
    else
    {
        ok = false;
    }
    return ok;
}

// The template (its strings) with its operands substituted (the file's third step) into
// `out`: its length, or a reason set. `unique` is %='s number, the statement's own in the unit.
static uint32_t tape_asm_substitute(TapeCC* cc, const TapeAsm* statement, char* out, uint32_t unique)
{
    uint32_t used = 0;
    bool ok = true;
    uint32_t read_write = 0;
    for (uint32_t k = 0; k < statement->output_count; k += 1)
    {
        read_write += statement->operands[k].read;
    }
    // 0 outside braces, 1 in the AT&T alternative, 2 in a later one, which isn't printed.
    uint32_t dialect = 0;
    for (uint32_t s = 0; s < statement->string_count && ok; s += 1)
    {
        const TapeString* const string = cc->tape->strings + statement->strings[s];
        const char* const source = (const char*)cc->tape->string_bytes + string->offset;
        const uint32_t length = string->length;
        ok = string->prefix == 0;
        for (uint32_t at = 0; at < length && ok; at += 1)
        {
            const char byte = source[at];
            if (statement->basic)
            {
                ok = tape_asm_emit(out, &used, &byte, 1);
            }
            else if (byte == '%' && at + 1u < length)
            {
                at += 1;
                const char next = source[at];
                if (next == '%' || next == '{' || next == '|' || next == '}')
                {
                    ok = dialect == 2u || tape_asm_emit(out, &used, &next, 1);
                }
                else if (next == '=')
                {
                    ok = dialect == 2u || tape_asm_emit_number(out, &used, unique);
                }
                else
                {
                    uint8_t modifier = 0;
                    if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z'))
                    {
                        modifier = (uint8_t)next;
                        at += 1;
                    }
                    uint32_t operand = BUSTER_TAPE_ASM_NO_REGISTER;
                    bool named = false;
                    if (at < length && source[at] == '[')
                    {
                        const uint32_t name = at + 1u;
                        while (at < length && source[at] != ']')
                        {
                            at += 1;
                        }
                        named = true;
                        if (modifier == 'l')
                        {
                            for (uint32_t l = 0; l < statement->label_count; l += 1)
                            {
                                const uint32_t ident = statement->labels[l];
                                if (tape_ident_length(cc->tape->names, ident) == at - name && memcmp(tape_ident_text(cc->tape->names, ident), source + name, at - name) == 0)
                                {
                                    operand = l;
                                }
                            }
                        }
                        else
                        {
                            operand = tape_asm_named(cc, statement, source + name, at - name, statement->count);
                        }
                    }
                    else
                    {
                        uint32_t number = 0;
                        const uint32_t digits = at;
                        while (at < length && source[at] >= '0' && source[at] <= '9' && number < 1000u)
                        {
                            number = number * 10u + (uint32_t)(source[at] - '0');
                            at += 1;
                        }
                        operand = at > digits ? number : BUSTER_TAPE_ASM_NO_REGISTER;
                        at -= 1;
                    }
                    if (modifier == 'l' || (operand != BUSTER_TAPE_ASM_NO_REGISTER && operand >= statement->count && !named))
                    {
                        // An asm goto's label: by its name, or by its number after the operands and the `+` ones'
                        // inputs; printed as a symbol the assembler leaves undefined, which the code's fixup names.
                        const uint32_t label = named ? operand : (operand >= statement->count + read_write ? operand - statement->count - read_write : BUSTER_TAPE_ASM_NO_REGISTER);
                        ok = label < statement->label_count;
                        ok = ok && (dialect == 2u || (tape_asm_emit_text(out, &used, BUSTER_C_TAPE_ASM_GOTO_PREFIX) && tape_asm_emit_number(out, &used, label)));
                    }
                    else
                    {
                        ok = operand < statement->count && (dialect == 2u || tape_asm_print(out, &used, statement->operands + operand, operand, modifier));
                    }
                }
            }
            else if (byte == '{' && dialect == 0u)
            {
                dialect = 1;
            }
            else if (byte == '|' && dialect != 0u)
            {
                dialect = 2;
            }
            else if (byte == '}' && dialect != 0u)
            {
                dialect = 0;
            }
            else if (dialect != 2u)
            {
                ok = tape_asm_emit(out, &used, &byte, 1);
            }
        }
    }
    if (!ok)
    {
        tape_cc_bail(cc, "an asm template the path doesn't substitute");
        used = 0;
    }
    out[used] = 0;
    return used;
}

// The opcode word that moves a general register of `size` bytes to or from memory: mov's, a load of fewer than four
// bytes zero-extended.
static uint32_t tape_asm_move(uint32_t size, bool load)
{
    uint32_t op = 0;
    if (load)
    {
        op = size == 8u ? (0x8bu | BUSTER_TAPE_X_W) : size == 4u ? 0x8bu : size == 2u ? (0xb7u | BUSTER_TAPE_X_0F) : (0xb6u | BUSTER_TAPE_X_0F);
    }
    else
    {
        op = size == 8u ? (0x89u | BUSTER_TAPE_X_W) : size == 4u ? 0x89u : size == 2u ? (0x89u | BUSTER_TAPE_X_66) : (0x88u | BUSTER_TAPE_X_BYTE);
    }
    return op;
}

// An x87 load (fld) or a store that pops (fstp) of a value of `size` bytes (4, 8, or a long double's 16): its opcode and
// its ModRM's digit.
static void tape_asm_x87(TapeCC* cc, uint32_t size, bool load, int32_t disp)
{
    const uint32_t op = size == 4u ? 0xd9u : size == 8u ? 0xddu : 0xdbu;
    const uint32_t digit = size == 16u || size == 10u ? (load ? 5u : 7u) : (load ? 0u : 3u);
    tape_x_rb(cc, op, digit, TAPE_RBP, disp);
}

// The statement's code before its template (the file's fourth step, but the template): the saves, the flag outputs'
// slots cleared, the inputs loaded.
static void tape_asm_before(TapeCC* cc, TapeAsm* statement)
{
    for (uint32_t reg = 0; reg < 16u; reg += 1)
    {
        if ((statement->saved >> reg & 1u) != 0)
        {
            statement->saves[reg] = tape_cc_temp_slot(cc, 8, 8);
            tape_x_rb(cc, 0x89u | BUSTER_TAPE_X_W, reg, TAPE_RBP, statement->saves[reg]);
        }
    }
    // The x87's inputs, st(1)'s pushed first.
    for (uint32_t depth = 2; depth != 0; depth -= 1)
    {
        for (uint32_t i = 0; i < statement->count; i += 1)
        {
            const TapeAsmOperand* const operand = statement->operands + i;
            const bool input = !operand->output || operand->read;
            if (operand->kind == TAPE_ASM_X87 && input && operand->reg == depth - 1u)
            {
                tape_asm_x87(cc, operand->size, true, operand->slot);
            }
        }
    }
    for (uint32_t i = 0; i < statement->count; i += 1)
    {
        const TapeAsmOperand* const operand = statement->operands + i;
        const bool input = !operand->output || operand->read;
        if (operand->kind == TAPE_ASM_FLAG)
        {
            const uint32_t zero = 0;
            tape_x_rb(cc, 0xc7u | BUSTER_TAPE_X_W, 0, TAPE_RBP, operand->slot);
            memcpy(cc->cp, &zero, 4);
            cc->cp += 4;
        }
        else if (operand->kind == TAPE_ASM_MEMORY && !operand->direct)
        {
            tape_x_rb(cc, 0x8bu | BUSTER_TAPE_X_W, operand->reg, TAPE_RBP, operand->slot);
        }
        else if (operand->kind == TAPE_ASM_GENERAL && input)
        {
            tape_x_rb(cc, tape_asm_move(operand->size, true), operand->reg, TAPE_RBP, operand->slot);
        }
        else if (operand->kind == TAPE_ASM_XMM && input && operand->size >= 16u)
        {
            TapeValue slot = { .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = operand->slot };
            tape_v_move(cc, operand->reg, operand->size, false, &slot);
        }
        else if (operand->kind == TAPE_ASM_XMM && input)
        {
            tape_x_rb(cc, 0x10u | BUSTER_TAPE_X_0F | (operand->size == 8u ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3), operand->reg, TAPE_RBP, operand->slot);
        }
        else if (operand->kind == TAPE_ASM_MMX && input)
        {
            tape_x_rb(cc, (operand->size == 8u ? 0x6fu : 0x6eu) | BUSTER_TAPE_X_0F, operand->reg, TAPE_RBP, operand->slot);
        }
    }
}

// The statement's code after its template on one way out (the file's last step).
static void tape_asm_finish(TapeCC* cc, const TapeAsm* statement)
{
    // The flags first, while they are the template's.
    for (uint32_t i = 0; i < statement->output_count; i += 1)
    {
        const TapeAsmOperand* const operand = statement->operands + i;
        if (operand->kind == TAPE_ASM_FLAG)
        {
            tape_x_rb(cc, (0x90u + operand->condition) | BUSTER_TAPE_X_0F, 0, TAPE_RBP, operand->slot);
        }
    }
    for (uint32_t i = 0; i < statement->output_count; i += 1)
    {
        const TapeAsmOperand* const operand = statement->operands + i;
        if (operand->kind == TAPE_ASM_GENERAL)
        {
            tape_x_rb(cc, tape_asm_move(operand->size, false), operand->reg, TAPE_RBP, operand->store);
        }
        else if (operand->kind == TAPE_ASM_XMM && operand->size >= 16u)
        {
            tape_v_store_slot(cc, operand->reg, operand->size, operand->store);
        }
        else if (operand->kind == TAPE_ASM_XMM)
        {
            tape_x_rb(cc, 0x11u | BUSTER_TAPE_X_0F | (operand->size == 8u ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3), operand->reg, TAPE_RBP, operand->store);
        }
        else if (operand->kind == TAPE_ASM_MMX)
        {
            tape_x_rb(cc, (operand->size == 8u ? 0x7fu : 0x7eu) | BUSTER_TAPE_X_0F, operand->reg, TAPE_RBP, operand->store);
        }
    }
    // The x87 stack after the template: its outputs on top (st(0)'s, then st(1)'s), then the inputs it didn't pop
    // (one is popped where it is an output's too or clobbered), each stored or dropped from the top.
    const TapeAsmOperand* outputs[2] = { NULL, NULL };
    bool inputs[2] = { false, false };
    bool consumed[2] = { statement->pops_top, statement->pops_second };
    for (uint32_t i = 0; i < statement->count; i += 1)
    {
        const TapeAsmOperand* const operand = statement->operands + i;
        if (operand->kind == TAPE_ASM_X87)
        {
            if (operand->output)
            {
                outputs[operand->reg] = operand;
            }
            if (!operand->output || operand->read)
            {
                inputs[operand->reg] = true;
            }
            if (operand->output && operand->read)
            {
                consumed[operand->reg] = true;
            }
            if (!operand->output && operand->tied != BUSTER_TAPE_ASM_NO_REGISTER)
            {
                consumed[operand->reg] = true;
            }
        }
    }
    for (uint32_t depth = 0; depth < 2u; depth += 1)
    {
        if (outputs[depth] != NULL)
        {
            tape_asm_x87(cc, outputs[depth]->size, false, outputs[depth]->store);
        }
    }
    for (uint32_t depth = 0; depth < 2u; depth += 1)
    {
        if (inputs[depth] && !consumed[depth])
        {
            tape_x_byte(cc, 0xdd);
            tape_x_byte(cc, 0xd8);
        }
    }
    for (uint32_t reg = 0; reg < 16u; reg += 1)
    {
        if ((statement->saved >> reg & 1u) != 0)
        {
            tape_x_rb(cc, 0x8bu | BUSTER_TAPE_X_W, reg, TAPE_RBP, statement->saves[reg]);
        }
    }
    // Each output's slot to its object, at the object's type (a flag's 0 or 1 as an int), but where the slot is the object.
    for (uint32_t i = 0; i < statement->output_count && cc->bail == NULL; i += 1)
    {
        const TapeAsmOperand* const operand = statement->operands + i;
        const bool stored = operand->kind == TAPE_ASM_GENERAL || operand->kind == TAPE_ASM_XMM || operand->kind == TAPE_ASM_MMX || operand->kind == TAPE_ASM_X87;
        if ((stored && !operand->in_place) || operand->kind == TAPE_ASM_FLAG)
        {
            TapeValue place = operand->place;
            TapeValue value = { .type = operand->kind == TAPE_ASM_FLAG ? (uint32_t)BUSTER_TAPE_T_INT : operand->type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = operand->store };
            tape_cc_store(cc, &place, &value);
        }
    }
}

// Whether the template's strings are white space alone.
static bool tape_asm_blank(TapeCC* cc, const TapeAsm* statement)
{
    bool blank = true;
    for (uint32_t s = 0; s < statement->string_count; s += 1)
    {
        const TapeString* const string = cc->tape->strings + statement->strings[s];
        const uint8_t* const bytes = cc->tape->string_bytes + string->offset;
        for (uint32_t at = 0; at < string->length; at += 1)
        {
            blank = blank && (bytes[at] == ' ' || bytes[at] == '\t' || bytes[at] == '\n');
        }
    }
    return blank;
}

// One section a template moved to, placed where the statement stands (#4247): the fixed section of its name
// (.rodata, .data, .bss, .data.rel.ro), or the named section of its name, type and flags made or found, its
// bytes appended at its alignment and its fixups as relocations against their sections' symbols (a goto
// label's completed by the label places at the function's end). Its tape section goes to `section_out`.
static bool tape_asm_place_section(TapeCC* cc, const TapeAsm* statement, const CTapeAsmSection* extra, uint64_t text_base,
                                   const uint64_t* bases, const uint32_t* sections, uint64_t* at_out, uint32_t* section_out)
{
    TapeCompiled* const compiled = cc->compiled;
    const bool fixed = (extra->name_length == 7u && memcmp(extra->name, ".rodata", 7u) == 0 && extra->type == SHT_PROGBITS) ||
                       (extra->name_length == 5u && memcmp(extra->name, ".data", 5u) == 0 && extra->type == SHT_PROGBITS) ||
                       (extra->name_length == 4u && memcmp(extra->name, ".bss", 4u) == 0 && extra->type == SHT_NOBITS) ||
                       (extra->name_length == 12u && memcmp(extra->name, ".data.rel.ro", 12u) == 0 && extra->type == SHT_PROGBITS);
    uint32_t section = 0;
    if (fixed)
    {
        section = extra->name_length == 7u  ? (uint32_t)TAPE_SECTION_RODATA :
                  extra->name_length == 4u  ? (uint32_t)TAPE_SECTION_BSS :
                  extra->name_length == 12u ? (uint32_t)TAPE_SECTION_RELRO :
                                              (uint32_t)TAPE_SECTION_DATA;
    }
    else
    {
        for (uint32_t i = 0; i < compiled->extra_count && section == 0; i += 1)
        {
            const char* const other = (const char*)compiled->names + compiled->extras[i].name;
            if (strlen(other) == extra->name_length && memcmp(other, extra->name, extra->name_length) == 0 &&
                compiled->extras[i].type == extra->type && compiled->extras[i].flags == extra->flags)
            {
                section = TAPE_SECTION_COUNT + i;
            }
        }
        if (section == 0)
        {
            section = tape_object_extra_section(compiled, extra->name, extra->name_length, extra->type, extra->flags, 0);
        }
    }
    bool ok = section != 0 && compiled->bail == NULL;
    uint64_t at = 0;
    if (!ok)
    {
        tape_cc_bail(cc, compiled->bail != NULL ? compiled->bail : "a named section the object has no room for");
    }
    else
    {
        const uint64_t old_used = compiled->sections[section].used;
        at = tape_object_reserve(compiled, section, extra->size, extra->alignment);
        ok = at != UINT64_MAX && compiled->bail == NULL;
        if (!ok)
        {
            tape_cc_bail(cc, compiled->bail != NULL ? compiled->bail : "a section is full");
        }
        else
        {
            uint8_t* const bytes = compiled->sections[section].bytes;
            if (bytes != NULL)
            {
                memset(bytes + old_used, 0, (size_t)(at + extra->size - old_used));
                memcpy(bytes + at, extra->bytes, extra->size);
            }
            if (extra->fixup_count != 0 && compiled->relocs[section] == NULL)
            {
                tape_cc_bail(cc, "inline assembly with a relocation the path doesn't place");
                ok = false;
            }
            for (uint32_t f = 0; ok && f < extra->fixup_count; f += 1)
            {
                const CTapeAsmFixup* const fixup = extra->fixups + f;
                if (fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_SECTION)
                {
                    const uint32_t target_section = fixup->label == BUSTER_C_TAPE_ASM_TEXT_SECTION ? (uint32_t)TAPE_SECTION_TEXT : sections[fixup->label];
                    const uint64_t target_base = fixup->label == BUSTER_C_TAPE_ASM_TEXT_SECTION ? text_base : bases[fixup->label];
                    tape_object_reloc(compiled, section, at + fixup->offset, compiled->section_syms[target_section],
                                      (int64_t)fixup->addend + (int64_t)target_base, fixup->type);
                }
                else if (statement == NULL || fixup->label >= statement->label_count)
                {
                    tape_cc_bail(cc, "inline assembly with a relocation the path doesn't place");
                    ok = false;
                }
                else
                {
                    TapeLabel* const label = tape_cc_label(cc, statement->labels[fixup->label]);
                    tape_object_reloc(compiled, section, at + fixup->offset, compiled->section_syms[TAPE_SECTION_TEXT], fixup->addend, fixup->type);
                    const uint32_t count = compiled->reloc_counts[section];
                    if (ok && compiled->bail == NULL && count != 0)
                    {
                        if (cc->label_ref_count >= cc->label_ref_capacity)
                        {
                            tape_cc_bail(cc, "a function with too many labels' addresses for the path");
                            ok = false;
                        }
                        else
                        {
                            cc->label_refs[cc->label_ref_count] =
                                (TapeLabelRef){ .section = section, .reloc = count - 1u, .label = (uint32_t)(label - cc->labels), .addend = fixup->addend };
                            cc->label_ref_count += 1u;
                        }
                    }
                }
                ok = ok && compiled->bail == NULL;
                if (!ok && cc->bail == NULL)
                {
                    tape_cc_bail(cc, compiled->bail != NULL ? compiled->bail : "inline assembly with a relocation the path doesn't place");
                }
            }
        }
    }
    *at_out = at;
    *section_out = section;
    return ok && cc->bail == NULL;
}

// A template's other sections and the code's references to them, placed (#4247). `text_base` is the code's
// offset in .text (where its bytes go); a code fixup to a section becomes a relocation in .text against that
// section's symbol, its addend completed with the section's place.
static bool tape_asm_place_all(TapeCC* cc, const CTapeAsmCode* code, const TapeAsm* statement, uint64_t text_base)
{
    TapeCompiled* const compiled = cc->compiled;
    uint64_t bases[BUSTER_C_TAPE_ASM_SECTIONS] = { 0 };
    uint32_t sections[BUSTER_C_TAPE_ASM_SECTIONS] = { 0 };
    bool ok = true;
    for (uint32_t i = 0; ok && i < code->section_count; i += 1)
    {
        ok = tape_asm_place_section(cc, statement, code->sections + i, text_base, bases, sections, bases + i, sections + i);
    }
    for (uint32_t f = 0; ok && f < code->fixup_count; f += 1)
    {
        const CTapeAsmFixup* const fixup = code->fixups + f;
        if (fixup->kind == BUSTER_C_TAPE_ASM_FIXUP_SECTION)
        {
            const uint32_t target_section = fixup->label == BUSTER_C_TAPE_ASM_TEXT_SECTION ? (uint32_t)TAPE_SECTION_TEXT : sections[fixup->label];
            const uint64_t target_base = fixup->label == BUSTER_C_TAPE_ASM_TEXT_SECTION ? text_base : bases[fixup->label];
            tape_object_reloc(compiled, TAPE_SECTION_TEXT, text_base + fixup->offset, compiled->section_syms[target_section],
                              (int64_t)fixup->addend + (int64_t)target_base, fixup->type);
            ok = compiled->bail == NULL;
            if (!ok && cc->bail == NULL)
            {
                tape_cc_bail(cc, compiled->bail);
            }
        }
    }
    return ok && cc->bail == NULL;
}

// An asm goto's edge under a cleanup (c_tape_cleanup.c, included after this file).
static void tape_cc_asm_cleanup_edge(TapeCC* cc, TapeLabel* label);

// A naked function's first asm statement (#4252, tape_cc_naked_begin), at its `asm`: the prologue's code and the
// parameters' stores taken back, and the body's identifiers to its closing brace (asm statements alone, which hold no
// brace) read, now that the parameters are bound: one bound to a local is a parameter's, clang's error wherever it is
// (an operand, sizeof, __builtin_constant_p).
static __attribute__((noinline, cold)) void tape_cc_asm_naked_first(TapeCC* cc)
{
    cc->cp = cc->text + cc->naked_start;
    cc->naked_rewind = 0;
    bool named = false;
    for (uint32_t ahead = 0; tape_cc_peek(cc, ahead) != TAPE_RBRACE && tape_cc_peek(cc, ahead) != TAPE_EOF; ahead += 1u)
    {
        named = named || (cc->kinds[cc->pos + ahead] == TAPE_IDENT && cc->bindings[cc->data[cc->pos + ahead]].kind == TAPE_VALUE_LOCAL);
    }
    if (named)
    {
        tape_cc_bail(cc, "a naked function's parameter named in its body (clang's error)");
    }
}

// The asm statement at the current token (`asm`), to the token after its `)`.
static __attribute__((noinline)) void tape_cc_asm(TapeCC* cc)
{
    TapeAsm statement;
    memset(&statement, 0, sizeof(statement));
    if (cc->naked_rewind != 0)
    {
        tape_cc_asm_naked_first(cc);
    }
    cc->pos += 1;
    bool is_goto = false;
    while (tape_cc_peek(cc, 0) == TAPE_KW_VOLATILE || tape_cc_peek(cc, 0) == TAPE_KW_INLINE || tape_cc_peek(cc, 0) == TAPE_KW_GOTO)
    {
        is_goto |= tape_cc_peek(cc, 0) == TAPE_KW_GOTO;
        cc->pos += 1;
    }
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after asm");
    // The template's strings, by their literals (which the unit keeps), as the window moves on under the operands.
    while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_STRING)
    {
        if (statement.string_count < BUSTER_TAPE_ASM_STRINGS)
        {
            statement.strings[statement.string_count] = cc->data[cc->pos];
        }
        statement.string_count += 1;
        cc->pos += 1;
    }
    bool ok = cc->bail == NULL && statement.string_count != 0 && statement.string_count <= BUSTER_TAPE_ASM_STRINGS;
    if (!ok)
    {
        tape_cc_bail(cc, "an asm statement's template the path doesn't read");
    }
    statement.basic = ok && tape_cc_peek(cc, 0) == TAPE_RPAREN;
    statement.blank = ok && tape_asm_blank(cc, &statement);
    // The outputs, the inputs, the clobbers and an asm goto's labels, each after a colon and each optional.
    for (uint32_t section = 0; section < 4u && ok && tape_cc_accept(cc, TAPE_COLON); section += 1)
    {
        const uint32_t first = section == 3u ? (uint32_t)TAPE_IDENT : (uint32_t)TAPE_STRING;
        bool more = tape_cc_peek(cc, 0) == first || (section < 2u && tape_cc_peek(cc, 0) == TAPE_LBRACKET);
        while (more && ok)
        {
            if (section == 3u)
            {
                ok = is_goto && statement.label_count < BUSTER_TAPE_ASM_LABELS;
                statement.labels[statement.label_count] = ok ? cc->data[cc->pos] : 0u;
                statement.label_count += ok;
                cc->pos += ok;
                if (!ok)
                {
                    tape_cc_bail(cc, "an asm goto's labels the path doesn't take");
                }
            }
            else if (section == 2u)
            {
                tape_cc_asm_clobber(cc, cc->tape->strings + cc->data[cc->pos], &statement);
                cc->pos += 1;
                ok = cc->bail == NULL;
            }
            else if (statement.count >= BUSTER_TAPE_ASM_OPERANDS)
            {
                tape_cc_bail(cc, "inline assembly with more operands than the path takes");
                ok = false;
            }
            else
            {
                ok = tape_cc_asm_operand(cc, &statement, section == 0u);
                statement.output_count = statement.count * (section == 0u) + statement.output_count * (section != 0u);
            }
            more = ok && tape_cc_accept(cc, TAPE_COMMA);
            if (more && tape_cc_peek(cc, 0) != first && !(section < 2u && tape_cc_peek(cc, 0) == TAPE_LBRACKET))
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
    if (ok && (cc->frame_rare & 4u) != 0)
    {
        // A naked function's (#4252): each operand an integer constant or a symbol's address. A register's is loaded or stored around the
        // template (and a blank template's isn't, where clang's is, for the next statement to read), a global's memory
        // through a register, and a local's memory, a parameter's, is the frame's, which a naked function hasn't.
        for (uint32_t i = 0; i < statement.count; i += 1)
        {
            ok = ok && (statement.operands[i].kind == TAPE_ASM_CONSTANT || statement.operands[i].kind == TAPE_ASM_SYMBOL);
        }
        if (!ok)
        {
            tape_cc_bail(cc, "a naked function's asm operand that isn't an integer constant or a symbol's address");
        }
    }
    // An output stored where it is (a local) keeps the outputs' order only where every output before it is one too:
    // two outputs may name one object, and the later one's value is the object's after the statement.
    bool leading = true;
    for (uint32_t i = 0; ok && i < statement.output_count; i += 1)
    {
        TapeAsmOperand* const operand = statement.operands + i;
        const bool stored = operand->kind == TAPE_ASM_GENERAL || operand->kind == TAPE_ASM_XMM || operand->kind == TAPE_ASM_MMX || operand->kind == TAPE_ASM_X87;
        if (operand->in_place && !leading)
        {
            operand->in_place = 0;
            operand->store = tape_cc_temp_slot(cc, operand->size > 16u ? operand->size : 16u, 16);
        }
        else
        {
            operand->store = operand->slot;
        }
        leading = leading && (operand->in_place || !stored) && operand->kind != TAPE_ASM_FLAG;
    }
    // An asm goto under a cleanup records each label's edge in the stub loop below, validated at the label
    // (c_tape_cleanup.c, #4247): within the scope it stays, out of it or into it the unit leaves there.
    if (ok)
    {
        ok = tape_asm_place(cc, &statement);
        char text[BUSTER_TAPE_ASM_TEXT];
        cc->asm_unique += ok;
        const uint32_t length = ok ? tape_asm_substitute(cc, &statement, text, cc->asm_unique) : 0u;
        ok = ok && cc->bail == NULL;
        uint8_t bytes[BUSTER_TAPE_ASM_TEXT];
        CTapeAsmFixup fixups[BUSTER_TAPE_ASM_LABELS * 4u];
        uint8_t names[BUSTER_TAPE_ASM_NAMES];
        CTapeAsmLabel labels[BUSTER_TAPE_ASM_CODE_LABELS];
        CTapeAsmCode code = { .alignment = 1, .bytes = bytes, .capacity = sizeof(bytes), .fixups = fixups, .fixup_capacity = sizeof(fixups) / sizeof(fixups[0]),
                              .section_count = 0, .file_scope = false,
                              .names = names, .names_capacity = sizeof(names), .labels = labels, .label_capacity = BUSTER_TAPE_ASM_CODE_LABELS };
        bool blank = true;
        for (uint32_t at = 0; at < length; at += 1)
        {
            blank = blank && (text[at] == ' ' || text[at] == '\t' || text[at] == '\n');
        }
        if (ok)
        {
            tape_asm_before(cc, &statement);
        }
        if (ok && !blank)
        {
            // Assembled where it goes, after the loads: its alignment directives pad against that offset, and .text is
            // aligned as far as they ask.
            const char* reason = "inline assembly without the assembler";
            code.offset = (uint64_t)(cc->cp - cc->text);
            const uint32_t text_hash = tape_asm_hash(text, length);
            const uint32_t cached = tape_asm_cached(cc->asm_cache, text, length, text_hash);
            if (cached != BUSTER_TAPE_ASM_CACHE)
            {
                code.size = cc->asm_cache->code_size[cached];
                memcpy(bytes, cc->asm_cache->pool + cc->asm_cache->code[cached], code.size);
            }
            else
            {
                ok = cc->request->assemble != NULL && cc->request->assemble((const uint8_t*)text, length, &code, &reason);
                // (A template with labels or sections defines them where it is: no other place's copy.)
                if (ok && code.alignment == 1u && code.fixup_count == 0 && code.section_count == 0 && code.label_count == 0)
                {
                    tape_asm_cache(cc, text, length, text_hash, &code);
                }
            }
            if (!ok)
            {
                tape_cc_bail(cc, reason);
            }
            else if (code.alignment > cc->compiled->section_align[TAPE_SECTION_TEXT])
            {
                cc->compiled->section_align[TAPE_SECTION_TEXT] = code.alignment;
            }
            if (ok)
            {
                // The sections the template moved to, and the code's references to them (#4247).
                ok = tape_asm_place_all(cc, &code, &statement, code.offset);
            }
        }
        if (ok)
        {
            uint8_t* const start = cc->cp;
            memcpy(cc->cp, bytes, code.size);
            cc->cp += code.size;
            cc->naked_bytes += code.size;
            tape_asm_finish(cc, &statement);
            uint32_t label_fixups = 0;
            for (uint32_t f = 0; f < code.fixup_count; f += 1)
            {
                label_fixups += (uint32_t)(code.fixups[f].kind == BUSTER_C_TAPE_ASM_FIXUP_LABEL);
            }
            if (code.label_count != 0)
            {
                tape_asm_labels(cc, &code, (uint64_t)(start - cc->text));
            }
            if (label_fixups != code.fixup_count)
            {
                tape_asm_symbols(cc, &statement, &code, (uint64_t)(start - cc->text));
            }
            if (statement.label_count != 0)
            {
                // An asm goto's ways out: past the labels' stubs on the way through, and each label's stub the outputs'
                // stores and a jump to its C label, which each of the template's references to it reaches.
                const uint32_t over = tape_cc_jump(cc, 0);
                for (uint32_t l = 0; l < statement.label_count; l += 1)
                {
                    const uint32_t stub = tape_cc_here(cc);
                    tape_asm_finish(cc, &statement);
                    for (uint32_t f = 0; f < code.fixup_count; f += 1)
                    {
                        if (code.fixups[f].kind == BUSTER_C_TAPE_ASM_FIXUP_LABEL && code.fixups[f].label == l)
                        {
                            const int32_t field = (int32_t)(start - cc->text) + (int32_t)code.fixups[f].offset;
                            const int32_t rel = (int32_t)stub + code.fixups[f].addend - field;
                            memcpy(start + code.fixups[f].offset, &rel, 4);
                        }
                    }
                    TapeLabel* const label = tape_cc_label(cc, statement.labels[l]);
                    tape_cc_asm_cleanup_edge(cc, label);
                    if (cc->bail != NULL)
                    {
                        break;
                    }
                    else if (label->offset != 0)
                    {
                        tape_cc_jump_back(cc, label->offset);
                    }
                    else
                    {
                        label->fixups = tape_cc_jump(cc, label->fixups);
                    }
                }
                for (uint32_t f = 0; f < code.fixup_count; f += 1)
                {
                    ok = ok && (code.fixups[f].kind != BUSTER_C_TAPE_ASM_FIXUP_LABEL || code.fixups[f].label < statement.label_count);
                }
                tape_cc_patch_chain(cc, over, tape_cc_here(cc));
                if (!ok)
                {
                    tape_cc_bail(cc, "an asm goto's reference to a label it doesn't name");
                }
            }
            else if (label_fixups != 0)
            {
                // A goto fixup with no labels to reach (a section fixup's place is already made).
                for (uint32_t f = 0; f < code.fixup_count; f += 1)
                {
                    ok = ok && code.fixups[f].kind != BUSTER_C_TAPE_ASM_FIXUP_GOTO;
                }
                if (!ok)
                {
                    tape_cc_bail(cc, "an asm goto's reference to a label it doesn't name");
                }
            }
        }
    }
}

// A file-scope asm (`asm("...");` at the unit's top level, #4247): its template verbatim (clang substitutes
// nothing there), assembled whole, its code into .text where the statement stands and its other sections as a
// statement template's. Operands, a goto or clobbers there are clang's error and leave the unit. The typed
// stream has no hook for it, so the stream variant refuses it and places nothing.

static void tape_cc_file_asm(TapeCC* cc)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "assembly at file scope");
    cc->pos += 1;
    while (cc->bail == NULL && (tape_cc_peek(cc, 0) == TAPE_KW_VOLATILE || tape_cc_peek(cc, 0) == TAPE_KW_INLINE || tape_cc_peek(cc, 0) == TAPE_KW_GOTO))
    {
        if (tape_cc_peek(cc, 0) == TAPE_KW_GOTO)
        {
            tape_cc_bail(cc, "assembly at file scope");
        }
        cc->pos += 1;
    }
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after asm");
    char text[BUSTER_TAPE_ASM_TEXT];
    uint32_t used = 0;
    uint32_t strings = 0;
    while (cc->bail == NULL && tape_cc_peek(cc, 0) == TAPE_STRING)
    {
        const TapeString* const string = cc->tape->strings + cc->data[cc->pos];
        if (string->prefix != 0 || used + string->length > BUSTER_TAPE_ASM_TEXT)
        {
            tape_cc_bail(cc, "assembly at file scope");
        }
        else
        {
            memcpy(text + used, cc->tape->string_bytes + string->offset, string->length);
            used += string->length;
            strings += 1u;
        }
        cc->pos += 1;
    }
    if (cc->bail == NULL && (strings == 0 || tape_cc_peek(cc, 0) != TAPE_RPAREN))
    {
        tape_cc_bail(cc, "assembly at file scope");
    }
    cc->pos += cc->bail == NULL;
#if !BUSTER_TAPE_STREAM
    if (cc->bail == NULL)
    {
        uint8_t bytes[BUSTER_TAPE_ASM_TEXT];
        CTapeAsmFixup fixups[BUSTER_TAPE_ASM_LABELS * 4u];
        CTapeAsmCode code = { .alignment = 1, .bytes = bytes, .capacity = sizeof(bytes), .fixups = fixups, .fixup_capacity = sizeof(fixups) / sizeof(fixups[0]), .section_count = 0, .file_scope = true };
        const char* reason = "inline assembly without the assembler";
        bool ok = cc->request->assemble != NULL && cc->request->assemble((const uint8_t*)text, used, &code, &reason);
        if (!ok)
        {
            tape_cc_bail(cc, reason);
        }
        else
        {
            TapeCompiled* const compiled = cc->compiled;
            // .text's used is the code's end (cc->cp), synced at the unit's end: place the template's code there.
            compiled->sections[TAPE_SECTION_TEXT].used = (uint64_t)(cc->cp - cc->text);
            const uint64_t old_used = compiled->sections[TAPE_SECTION_TEXT].used;
            const uint64_t at = tape_object_reserve(compiled, TAPE_SECTION_TEXT, code.size, code.alignment);
            if (at == UINT64_MAX || compiled->bail != NULL)
            {
                tape_cc_bail(cc, compiled->bail != NULL ? compiled->bail : "a section is full");
            }
            else
            {
                uint8_t* const text_bytes = compiled->sections[TAPE_SECTION_TEXT].bytes;
                memset(text_bytes + old_used, 0, (size_t)(at + code.size - old_used));
                memcpy(text_bytes + at, bytes, code.size);
                cc->cp = text_bytes + compiled->sections[TAPE_SECTION_TEXT].used;
                (void)tape_asm_place_all(cc, &code, NULL, at);
            }
        }
    }
#endif
}

#endif
