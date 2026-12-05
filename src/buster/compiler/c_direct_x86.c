// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Direct x86-64 machine-code byte emitter and zero-copy ELF64 object writer for c_direct (#2850).
//
// Design:
//   - Emits x86-64 machine-code bytes directly into a linear .text buffer via unaligned scalar stores,
//     avoiding X86Instruction materialization, branch-sizing passes, code atoms, and intermediate copies.
//   - Builds Elf64_Rela relocations, Elf64_Sym symbols, .rodata/.rodata.str1.1/.data/.data.rel.ro/.bss,
//     and standard DWARF .eh_frame CIE+FDE records directly in ELF64 binary format.
//   - A compile writes into a sink (FastObj), and the unit's object (FastImage) is its sinks' fragments joined in the
//     unit's order (#3703, step 5); one lane's sink writes the image's own buffers.
//   - Writes the complete ELF64 .o file with writev(), the text gathered from the sinks' buffers.
//   - Strictly iterative (no recursion), arena-backed, safe bounds checking.

#ifndef BUSTER_C_DIRECT_X86_INCLUDED
#define BUSTER_C_DIRECT_X86_INCLUDED

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/uio.h>
#include <sys/stat.h>
#include <elf.h>
#include <immintrin.h>

// ---------------------------------------------------------------------------------------------------------------------
// x86-64 register & condition code constants

typedef enum FastReg
{
    FREG_RAX = 0,
    FREG_RCX = 1,
    FREG_RDX = 2,
    FREG_RBX = 3,
    FREG_RSP = 4,
    FREG_RBP = 5,
    FREG_RSI = 6,
    FREG_RDI = 7,
    FREG_R8  = 8,
    FREG_R9  = 9,
    FREG_R10 = 10,
    FREG_R11 = 11,
    FREG_R12 = 12,
    FREG_R13 = 13,
    FREG_R14 = 14,
    FREG_R15 = 15
} FastReg;

// x86-64 condition codes (exact opcode low nibble for 0F 8x jcc / 0F 9x setcc)
typedef enum FastCC
{
    FCC_O  = 0x0,
    FCC_NO = 0x1,
    FCC_B  = 0x2,   // unsigned <
    FCC_AE = 0x3,   // unsigned >=
    FCC_E  = 0x4,   // ==
    FCC_NE = 0x5,   // !=
    FCC_BE = 0x6,   // unsigned <=
    FCC_A  = 0x7,   // unsigned >
    FCC_S  = 0x8,
    FCC_NS = 0x9,
    FCC_P  = 0xa,   // parity (NaN in ucomisd)
    FCC_NP = 0xb,
    FCC_L  = 0xc,   // signed <
    FCC_GE = 0xd,   // signed >=
    FCC_LE = 0xe,   // signed <=
    FCC_G  = 0xf    // signed >
} FastCC;

// Section IDs matching our ELF64 section header table
typedef enum FastSecId
{
    FSEC_NULL = 0,
    FSEC_TEXT = 1,
    FSEC_RELA_TEXT = 2,
    FSEC_RODATA = 3,
    FSEC_RELA_RODATA = 4,
    FSEC_RODATA_STR = 5,
    FSEC_DATA = 6,
    FSEC_RELA_DATA = 7,
    FSEC_DATA_REL_RO = 8,
    FSEC_RELA_DATA_REL_RO = 9,
    FSEC_BSS = 10,
    FSEC_EH_FRAME = 11,
    FSEC_RELA_EH_FRAME = 12,
    FSEC_NOTE_STACK = 13,
    FSEC_COMMENT = 14,
    FSEC_SYMTAB = 15,
    FSEC_STRTAB = 16,
    FSEC_SHSTRTAB = 17,
    FSEC_COUNT = 18
} FastSecId;

// ---------------------------------------------------------------------------------------------------------------------
// A lane's sink, the object as written, and what the join between them needs (#3703, step 5)
//
// Whoever compiles, a function's body or the file scope between two bodies, writes into a sink (FastObj): code into
// its text, data into its sections, relocations against its own symbols. What a sink took between two cuts (FastCut)
// is a fragment: one body, or all that one sink took of a unit in order. The join (fast_join, below; fast_cc_join,
// c_direct_cc.c) places a unit's fragments in the unit's order into the image (FastImage), the object as it is
// written, and gives each what only that order decides:
//
//   - .text: the image's text is parts of sinks' texts in order (FastTextPart), each at a 16-byte boundary, gathered
//     when the object is written. No byte of code is copied, and a relocation's place, a jump table's targets and an
//     unwind record's start move by their part's distance.
//   - .rodata, .data, .data.rel.ro and .bss: a fragment's allocations (FastAlloc), placed again one by one with their
//     alignments, as the sections stand when the fragment's turn comes. A place in one moves by its allocation's
//     distance, which is why a sink names such a place by a symbol of the allocation (an anchor) and never by its
//     section's symbol and an offset.
//   - .rodata.str1.1: a fragment's strings, byte-aligned, move together.
//   - symbols: a sink's symbol stands for a file-scope symbol, a static local or an anchor (BUSTER_FOBJ_*). The image's
//     symbol of a file-scope symbol is made at its first mention in the unit's order, a static local's is numbered
//     then, and the sink's relocations are rewritten to them (FastSymMap).
//   - the constants a unit keeps one copy of (FastCached): a sink allocates one at its own first use, and the join
//     places the unit's first and gives the others its place.
//
// A sink is attached or its own. An attached sink's sections, relocations and unwind records are the image's own
// buffers past what is joined: one lane that compiles a unit in order writes each byte where it stays, and the join,
// at the unit's end, finds every distance zero. A sink of its own (a lane's among several) has buffers of its own,
// which the join copies from. Either way it is the one join.

// A run of instructions under one cursor test is at most BUSTER_FTEXT_BATCH bytes, and .text's buffer has
// BUSTER_FTEXT_GUARD bytes past its capacity for one that starts at the limit (fast_text_begin).
#define BUSTER_FTEXT_BATCH 512u
#define BUSTER_FTEXT_GUARD 1024u

typedef struct FastByteBuf FastByteBuf;
struct FastByteBuf
{
    uint8_t* data;
    uint32_t len;
    uint32_t cap;
};

typedef struct FastRelaBuf FastRelaBuf;
struct FastRelaBuf
{
    Elf64_Rela* data;
    uint32_t count;
    uint32_t cap;
};

// A sink's symbol's target, in its name_off: the kind in the top two bits, and below them a file-scope symbol's index
// (FastSym), a static local's identifier, nothing for an anchor, whose place is its allocation's, or the identifier
// of a symbol a body declared for itself (a builtin's library function the unit didn't declare), which is the image's
// symbol of that name, a new one each time.
#define BUSTER_FOBJ_FILE   0u
#define BUSTER_FOBJ_STATIC 1u
#define BUSTER_FOBJ_ANCHOR 2u
#define BUSTER_FOBJ_NAMED  3u
#define BUSTER_FOBJ_KIND_SHIFT 30u
#define BUSTER_FOBJ_PAYLOAD 0x3fffffffu

// A symbol: the image's (sorted local-first when .symtab is made), or a sink's.
typedef struct FastObjSym FastObjSym;
struct FastObjSym
{
    uint32_t name_off;    // the image's: offset in strtab; a sink's: its target (BUSTER_FOBJ_*)
    uint32_t section;     // FSEC_* or SHN_UNDEF (0)
    uint64_t value;       // offset within section; a sink's: within the sink's own section or text
    uint32_t size;        // symbol size
    uint32_t alloc;       // a sink's: the allocation its place is in, plus one; zero in .text or without a place
    uint8_t binding;      // STB_LOCAL, STB_GLOBAL, STB_WEAK
    uint8_t type;         // STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION
    uint8_t visibility;   // STV_DEFAULT, STV_HIDDEN, STV_PROTECTED
    uint8_t defined;      // 1 if defined in this TU
    uint32_t final_idx;   // the image's: remapped index in ELF .symtab (assigned at finalize!)
};

_Static_assert(sizeof(FastObjSym) == 32u, "object symbol size");

// What the join made of a sink's symbol: the image's symbol its relocations name, and what their addends gain (an
// anchor's place in its section; for the text's and the strings' section symbols, the fragment's distance).
typedef struct FastSymMap FastSymMap;
struct FastSymMap
{
    uint32_t sym;
    int32_t add;
};

// The image's symbol of a sink's symbol that the join can't give one: a section's symbol but the text's or the
// strings', whose places don't move together.
#define BUSTER_FOBJ_UNMAPPED 0x80000000u

// An allocation in one of a sink's sections, and where the join placed it.
typedef struct FastAlloc FastAlloc;
struct FastAlloc
{
    uint32_t offset;      // in the sink's section
    uint32_t size;
    uint32_t placed;      // in the image's section
    uint32_t align;
    uint8_t section;      // FSEC_RODATA, FSEC_DATA, FSEC_DATA_REL_RO or FSEC_BSS
    uint8_t cached;       // one of the unit's cached constants (FastCached) plus one, or zero
};

// The constants a unit has one copy of in .rodata, whoever needs one first.
typedef enum FastCached
{
    FCACHED_SIGN_F32 = 0,
    FCACHED_SIGN_F64 = 1,
    FCACHED_F64_2P63 = 2, // 0x43e0000000000000 (2^63) for double -> u64
    FCACHED_F32_2P63 = 3, // 0x5f000000 (2^63f) for float -> u64
    FCACHED_ONE_F32 = 4,
    FCACHED_ONE_F64 = 5,
    FCACHED_COUNT = 6
} FastCached;

typedef struct FastJumpFixup FastJumpFixup;
struct FastJumpFixup
{
    uint32_t patch_off;   // offset of rel32 inside .text
    uint32_t label_id;    // target label ID
};

typedef struct FastFuncFDE FastFuncFDE;
struct FastFuncFDE
{
    uint32_t text_off;    // function start offset in .text
    uint32_t text_size;   // function byte length
};

// A fragment's bounds: a sink's places in the streams the join reads. (What a fragment took of .rodata, .data,
// .data.rel.ro and .bss is its allocations'.)
typedef struct FastCut FastCut;
struct FastCut
{
    uint32_t text;
    uint32_t rodata_str;
    uint32_t rela_text;
    uint32_t rela_rodata;
    uint32_t rela_data;
    uint32_t rela_data_rel_ro;
    uint32_t syms;
    uint32_t allocs;
    uint32_t defines;
    uint32_t references;
    uint32_t fdes;
};

// A sink's places as a compile that is dropped (an inline body checked where it is defined) goes back to them: a cut,
// and its sections' lengths.
typedef struct FastMark FastMark;
struct FastMark
{
    FastCut cut;
    uint32_t rodata;
    uint32_t data;
    uint32_t data_rel_ro;
    uint64_t bss_size;
};

// A run of one sink's text in the image's: its bytes, and its place in .text (a multiple of 16, as its start in the
// sink is).
typedef struct FastTextPart FastTextPart;
struct FastTextPart
{
    const uint8_t* bytes;
    uint32_t start;       // in the sink's text
    uint32_t length;
    uint32_t offset;      // in the image's .text
};

typedef struct FastImage FastImage;
struct FastImage
{
    FastArena* arena;

    FastTextPart* parts;
    uint32_t part_count;
    uint32_t part_cap;
    const uint8_t* part_text; // the sink's text the last part is of
    uint32_t text_len;

    FastByteBuf rodata;
    FastByteBuf rodata_str;
    FastByteBuf data;
    FastByteBuf data_rel_ro;
    FastByteBuf eh_frame;
    uint64_t bss_size;
    uint64_t bss_align;

    FastRelaBuf rela_text;
    FastRelaBuf rela_rodata;
    FastRelaBuf rela_data;
    FastRelaBuf rela_data_rel_ro;
    FastRelaBuf rela_eh_frame;

    FastObjSym* syms;
    uint32_t sym_count;
    uint32_t sym_cap;

    FastByteBuf strtab;

    // FDE records for .eh_frame
    FastFuncFDE* fdes;
    uint32_t fde_count;
    uint32_t fde_cap;

    // Section max alignments
    uint32_t text_align;
    uint32_t rodata_align;
    uint32_t data_align;
    uint32_t data_rel_ro_align;

    // The cached constants' places in .rodata (UINT32_MAX = not yet placed), and the static locals numbered so far
    // (a static local's symbol is its name, a dot and its number).
    uint32_t cached[FCACHED_COUNT];
    uint32_t static_locals;

    bool pic;
    bool unwind_tables;
    bool overflow;
};

typedef struct FastObj FastObj;
struct FastObj
{
    // The text's cursor: the next instruction's place, and the last place one may start (fast_text_begin).
    uint8_t* text_at;
    uint8_t* text_limit;
    FastArena* arena;
    FastByteBuf text;
    FastByteBuf rodata;
    FastByteBuf rodata_str;
    FastByteBuf data;
    FastByteBuf data_rel_ro;
    uint64_t bss_size;

    FastRelaBuf rela_text;
    FastRelaBuf rela_rodata;
    FastRelaBuf rela_data;
    FastRelaBuf rela_data_rel_ro;

    // The sink's symbols, and what the join made of each (sym_map, by the same index)
    FastObjSym* syms;
    FastSymMap* sym_map;
    uint32_t sym_count;
    uint32_t sym_cap;

    // Pre-allocated section symbol IDs (indices 1..6 in syms[], and in the image's)
    uint32_t sec_sym_text;
    uint32_t sec_sym_rodata;
    uint32_t sec_sym_rodata_str;
    uint32_t sec_sym_data;
    uint32_t sec_sym_data_rel_ro;
    uint32_t sec_sym_bss;

    // The functions' unwind records
    FastFuncFDE* fdes;
    uint32_t fde_count;
    uint32_t fde_cap;

    // Per-function local labels & jump fixups (reset per function!)
    uint32_t* labels;          // label_id -> .text offset (UINT32_MAX if unbound)
    uint32_t label_count;
    uint32_t label_cap;
    FastJumpFixup* fixups;
    uint32_t fixup_count;
    uint32_t fixup_cap;

    // What the join replays: the allocations in order, the symbols given a place (their indices), and the
    // file-scope symbols whose first reference readies a deferred body (FastSym indices)
    FastAlloc* allocs;
    uint32_t alloc_count;
    uint32_t alloc_cap;
    uint32_t* defines;
    uint32_t define_count;
    uint32_t define_cap;
    uint32_t* references;
    uint32_t reference_count;
    uint32_t reference_cap;

    // Where the open fragment starts
    FastCut cut;

    bool pic;
    bool attached;             // the sections, relocations and unwind records are the image's own buffers
    bool overflow;
};

static bool fast_image_init(FastImage* image, FastArena* arena, bool pic, bool unwind_tables)
{
    memset(image, 0, sizeof(*image));
    image->arena = arena;
    image->pic = pic;
    image->unwind_tables = unwind_tables;
    image->text_align = 16u;
    image->rodata_align = 16u;
    image->data_align = 16u;
    image->data_rel_ro_align = 16u;
    image->bss_align = 8u;

    image->part_cap = 4096u;
    image->rodata.cap = 256u * 1024u;
    image->rodata_str.cap = 256u * 1024u;
    image->data.cap = 256u * 1024u;
    image->data_rel_ro.cap = 128u * 1024u;
    image->eh_frame.cap = 256u * 1024u;
    image->strtab.cap = 256u * 1024u;

    image->rela_text.cap = 65536u;
    image->rela_rodata.cap = 8192u;
    image->rela_data.cap = 4096u;
    image->rela_data_rel_ro.cap = 4096u;
    image->rela_eh_frame.cap = 8192u;

    image->sym_cap = 16384u;
    image->fde_cap = 8192u;

    image->rodata.data = (uint8_t*)fast_arena_alloc(arena, image->rodata.cap, 64);
    image->rodata_str.data = (uint8_t*)fast_arena_alloc(arena, image->rodata_str.cap, 64);
    image->data.data = (uint8_t*)fast_arena_alloc(arena, image->data.cap, 64);
    image->data_rel_ro.data = (uint8_t*)fast_arena_alloc(arena, image->data_rel_ro.cap, 64);
    image->eh_frame.data = (uint8_t*)fast_arena_alloc(arena, image->eh_frame.cap, 64);
    image->strtab.data = (uint8_t*)fast_arena_alloc(arena, image->strtab.cap, 64);

    image->rela_text.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)image->rela_text.cap * sizeof(Elf64_Rela), 64);
    image->rela_rodata.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)image->rela_rodata.cap * sizeof(Elf64_Rela), 64);
    image->rela_data.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)image->rela_data.cap * sizeof(Elf64_Rela), 64);
    image->rela_data_rel_ro.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)image->rela_data_rel_ro.cap * sizeof(Elf64_Rela), 64);
    image->rela_eh_frame.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)image->rela_eh_frame.cap * sizeof(Elf64_Rela), 64);

    image->syms = (FastObjSym*)fast_arena_alloc(arena, (uint64_t)image->sym_cap * sizeof(FastObjSym), 64);
    image->fdes = (FastFuncFDE*)fast_arena_alloc(arena, (uint64_t)image->fde_cap * sizeof(FastFuncFDE), 64);
    image->parts = (FastTextPart*)fast_arena_alloc(arena, (uint64_t)image->part_cap * sizeof(FastTextPart), 64);

    const bool ok = image->rodata.data != NULL && image->rodata_str.data != NULL && image->data.data != NULL &&
                    image->data_rel_ro.data != NULL && image->eh_frame.data != NULL && image->strtab.data != NULL &&
                    image->rela_text.data != NULL && image->rela_rodata.data != NULL && image->rela_data.data != NULL &&
                    image->rela_data_rel_ro.data != NULL && image->rela_eh_frame.data != NULL && image->syms != NULL &&
                    image->fdes != NULL && image->parts != NULL;
    if (ok)
    {
        // Strtab byte 0 is always '\0'
        image->strtab.data[0] = 0;
        image->strtab.len = 1u;

        // Symbol 0 is always STN_UNDEF (NULL symbol)
        image->syms[0] = (FastObjSym){ 0 };
        image->sym_count = 1u;

        // Add section symbols (always local, indices 1..6)
        const uint32_t secs[6] = { FSEC_TEXT, FSEC_RODATA, FSEC_RODATA_STR, FSEC_DATA, FSEC_DATA_REL_RO, FSEC_BSS };
        for (uint32_t i = 0; i < 6u; i += 1)
        {
            const uint32_t idx = image->sym_count++;
            image->syms[idx] = (FastObjSym){
                .name_off = 0,
                .section = secs[i],
                .value = 0,
                .size = 0,
                .binding = STB_LOCAL,
                .type = STT_SECTION,
                .visibility = STV_DEFAULT,
                .defined = 1u,
            };
        }
        for (uint32_t i = 0; i < FCACHED_COUNT; i += 1)
        {
            image->cached[i] = UINT32_MAX;
        }
    }
    return ok;
}

static inline void fast_obj_cut(const FastObj* obj, FastCut* cut);

// A sink: attached to IMAGE, whose sections, relocations and unwind records it writes in place, or with buffers of its
// own (IMAGE null).
static bool fast_obj_init(FastObj* obj, FastArena* arena, bool pic, FastImage* image)
{
    memset(obj, 0, sizeof(*obj));
    obj->arena = arena;
    obj->pic = pic;
    obj->attached = image != NULL;

    // The symbols and the logs grow (fast_obj_grow_syms, fast_obj_grow_log).
    obj->text.cap = 2560u * 1024u;
    obj->sym_cap = 2048u;
    obj->label_cap = 8192u;
    obj->fixup_cap = 16384u;
    obj->alloc_cap = 1024u;
    obj->define_cap = 1024u;
    obj->reference_cap = 1024u;

    obj->text.data = (uint8_t*)fast_arena_alloc(arena, (uint64_t)obj->text.cap + BUSTER_FTEXT_GUARD, 64);
    if (image != NULL)
    {
        obj->rodata = image->rodata;
        obj->rodata_str = image->rodata_str;
        obj->data = image->data;
        obj->data_rel_ro = image->data_rel_ro;
        obj->rela_text = image->rela_text;
        obj->rela_rodata = image->rela_rodata;
        obj->rela_data = image->rela_data;
        obj->rela_data_rel_ro = image->rela_data_rel_ro;
        obj->fdes = image->fdes;
        obj->fde_cap = image->fde_cap;
    }
    else
    {
        obj->rodata.cap = 256u * 1024u;
        obj->rodata_str.cap = 256u * 1024u;
        obj->data.cap = 256u * 1024u;
        obj->data_rel_ro.cap = 128u * 1024u;
        obj->rela_text.cap = 65536u;
        obj->rela_rodata.cap = 8192u;
        obj->rela_data.cap = 4096u;
        obj->rela_data_rel_ro.cap = 4096u;
        obj->fde_cap = 8192u;
        obj->rodata.data = (uint8_t*)fast_arena_alloc(arena, obj->rodata.cap, 64);
        obj->rodata_str.data = (uint8_t*)fast_arena_alloc(arena, obj->rodata_str.cap, 64);
        obj->data.data = (uint8_t*)fast_arena_alloc(arena, obj->data.cap, 64);
        obj->data_rel_ro.data = (uint8_t*)fast_arena_alloc(arena, obj->data_rel_ro.cap, 64);
        obj->rela_text.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)obj->rela_text.cap * sizeof(Elf64_Rela), 64);
        obj->rela_rodata.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)obj->rela_rodata.cap * sizeof(Elf64_Rela), 64);
        obj->rela_data.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)obj->rela_data.cap * sizeof(Elf64_Rela), 64);
        obj->rela_data_rel_ro.data = (Elf64_Rela*)fast_arena_alloc(arena, (uint64_t)obj->rela_data_rel_ro.cap * sizeof(Elf64_Rela), 64);
        obj->fdes = (FastFuncFDE*)fast_arena_alloc(arena, (uint64_t)obj->fde_cap * sizeof(FastFuncFDE), 64);
    }

    obj->allocs = (FastAlloc*)fast_arena_alloc(arena, (uint64_t)obj->alloc_cap * sizeof(FastAlloc), 64);
    obj->defines = (uint32_t*)fast_arena_alloc(arena, (uint64_t)obj->define_cap * sizeof(uint32_t), 64);
    obj->references = (uint32_t*)fast_arena_alloc(arena, (uint64_t)obj->reference_cap * sizeof(uint32_t), 64);
    obj->syms = (FastObjSym*)fast_arena_alloc(arena, (uint64_t)obj->sym_cap * sizeof(FastObjSym), 64);
    obj->sym_map = (FastSymMap*)fast_arena_alloc(arena, (uint64_t)obj->sym_cap * sizeof(FastSymMap), 64);
    obj->labels = (uint32_t*)fast_arena_alloc(arena, (uint64_t)obj->label_cap * sizeof(uint32_t), 64);
    obj->fixups = (FastJumpFixup*)fast_arena_alloc(arena, (uint64_t)obj->fixup_cap * sizeof(FastJumpFixup), 64);

    bool ok = obj->text.data != NULL && obj->rodata.data != NULL && obj->rodata_str.data != NULL &&
              obj->data.data != NULL && obj->data_rel_ro.data != NULL &&
              obj->rela_text.data != NULL && obj->rela_rodata.data != NULL &&
              obj->rela_data.data != NULL && obj->rela_data_rel_ro.data != NULL &&
              obj->syms != NULL && obj->sym_map != NULL && obj->fdes != NULL && obj->labels != NULL && obj->fixups != NULL &&
              obj->allocs != NULL && obj->defines != NULL && obj->references != NULL;
    if (ok)
    {
        obj->text_at = obj->text.data;
        obj->text_limit = obj->text.data + obj->text.cap - 16u;

        // Symbol 0 is the null symbol, and the section symbols are the image's (indices 1..6): of them the join moves
        // the text's and the strings' alone (BUSTER_FOBJ_UNMAPPED).
        obj->syms[0] = (FastObjSym){ 0 };
        obj->sym_map[0] = (FastSymMap){ 0 };
        obj->sym_count = 1u;
        const uint32_t secs[6] = { FSEC_TEXT, FSEC_RODATA, FSEC_RODATA_STR, FSEC_DATA, FSEC_DATA_REL_RO, FSEC_BSS };
        for (uint32_t i = 0; i < 6u; i += 1)
        {
            const uint32_t idx = obj->sym_count++;
            obj->syms[idx] = (FastObjSym){
                .name_off = 0,
                .section = secs[i],
                .value = 0,
                .size = 0,
                .binding = STB_LOCAL,
                .type = STT_SECTION,
                .visibility = STV_DEFAULT,
                .defined = 1u,
            };
            obj->sym_map[idx] = (FastSymMap){ .sym = (secs[i] == FSEC_TEXT || secs[i] == FSEC_RODATA_STR) ? idx : BUSTER_FOBJ_UNMAPPED };
        }
        obj->sec_sym_text = 1u;
        obj->sec_sym_rodata = 2u;
        obj->sec_sym_rodata_str = 3u;
        obj->sec_sym_data = 4u;
        obj->sec_sym_data_rel_ro = 5u;
        obj->sec_sym_bss = 6u;
        fast_obj_cut(obj, &obj->cut);
    }
    return ok;
}

// The sink's places in the join's streams as they stand: where a fragment ends and the next starts.
static inline void fast_obj_cut(const FastObj* obj, FastCut* cut)
{
    *cut = (FastCut){
        .text = (uint32_t)(obj->text_at - obj->text.data),
        .rodata_str = obj->rodata_str.len,
        .rela_text = obj->rela_text.count,
        .rela_rodata = obj->rela_rodata.count,
        .rela_data = obj->rela_data.count,
        .rela_data_rel_ro = obj->rela_data_rel_ro.count,
        .syms = obj->sym_count,
        .allocs = obj->alloc_count,
        .defines = obj->define_count,
        .references = obj->reference_count,
        .fdes = obj->fde_count,
    };
}

// The sink's places as they stand, for fast_obj_rewind.
static inline void fast_obj_mark(const FastObj* obj, FastMark* mark)
{
    fast_obj_cut(obj, &mark->cut);
    mark->rodata = obj->rodata.len;
    mark->data = obj->data.len;
    mark->data_rel_ro = obj->data_rel_ro.len;
    mark->bss_size = obj->bss_size;
}

// Back to MARK: what the sink took since is dropped. (The labels and fixups are a function's, emptied at its end.)
static void fast_obj_rewind(FastObj* obj, const FastMark* mark)
{
    obj->text_at = obj->text.data + mark->cut.text;
    obj->rodata.len = mark->rodata;
    obj->rodata_str.len = mark->cut.rodata_str;
    obj->data.len = mark->data;
    obj->data_rel_ro.len = mark->data_rel_ro;
    obj->bss_size = mark->bss_size;
    obj->rela_text.count = mark->cut.rela_text;
    obj->rela_rodata.count = mark->cut.rela_rodata;
    obj->rela_data.count = mark->cut.rela_data;
    obj->rela_data_rel_ro.count = mark->cut.rela_data_rel_ro;
    obj->sym_count = mark->cut.syms;
    obj->alloc_count = mark->cut.allocs;
    obj->define_count = mark->cut.defines;
    obj->reference_count = mark->cut.references;
    obj->fde_count = mark->cut.fdes;
    obj->label_count = 0;
    obj->fixup_count = 0;
}

static uint32_t fast_image_add_str(FastImage* image, const char* s, uint32_t len)
{
    uint32_t off = 0;
    if (image->strtab.len + len + 1u <= image->strtab.cap)
    {
        off = image->strtab.len;
        memcpy(image->strtab.data + off, s, len);
        image->strtab.data[off + len] = '\0';
        image->strtab.len += len + 1u;
    }
    else
    {
        image->overflow = true;
    }
    return off;
}

static uint32_t fast_image_add_sym(FastImage* image, const char* name, uint32_t name_len, uint8_t binding, uint8_t type)
{
    uint32_t idx = 0;
    if (image->sym_count < image->sym_cap)
    {
        idx = image->sym_count++;
        image->syms[idx] = (FastObjSym){
            .name_off = name_len > 0 ? fast_image_add_str(image, name, name_len) : 0u,
            .section = SHN_UNDEF,
            .value = 0,
            .size = 0,
            .binding = binding,
            .type = type,
            .visibility = STV_DEFAULT,
            .defined = 0u,
        };
    }
    else
    {
        image->overflow = true;
    }
    return idx;
}

// Twice the room for the sink's symbols and their maps, from the arena, when they are full.
static __attribute__((cold, noinline)) void fast_obj_grow_syms(FastObj* obj)
{
    const uint32_t cap = obj->sym_cap * 2u;
    FastObjSym* syms = (FastObjSym*)fast_arena_alloc(obj->arena, (uint64_t)cap * sizeof(FastObjSym), 64);
    FastSymMap* map = (FastSymMap*)fast_arena_alloc(obj->arena, (uint64_t)cap * sizeof(FastSymMap), 64);
    if (syms != NULL && map != NULL)
    {
        memcpy(syms, obj->syms, (uint64_t)obj->sym_count * sizeof(FastObjSym));
        memcpy(map, obj->sym_map, (uint64_t)obj->sym_count * sizeof(FastSymMap));
        obj->syms = syms;
        obj->sym_map = map;
        obj->sym_cap = cap;
    }
}

// Twice the room for one of the sink's logs (COUNT entries of SIZE bytes at *DATA), from the arena, when it is full.
static __attribute__((cold, noinline)) void fast_obj_grow_log(FastObj* obj, void** data, uint32_t count, uint32_t* cap, uint32_t size)
{
    const uint32_t grown = *cap * 2u;
    void* room = fast_arena_alloc(obj->arena, (uint64_t)grown * size, 64);
    if (room != NULL)
    {
        memcpy(room, *data, (uint64_t)count * size);
        *data = room;
        *cap = grown;
    }
}

// A symbol of the sink's for a target of KIND (BUSTER_FOBJ_*) and PAYLOAD. The image's symbol, and its name, are the
// join's to make.
static uint32_t fast_obj_add_sym(FastObj* obj, uint32_t kind, uint32_t payload, uint8_t binding, uint8_t type)
{
    uint32_t idx = 0;
    if (__builtin_expect(obj->sym_count == obj->sym_cap, 0)) { fast_obj_grow_syms(obj); }
    if (obj->sym_count < obj->sym_cap)
    {
        idx = obj->sym_count++;
        obj->syms[idx] = (FastObjSym){
            .name_off = (kind << BUSTER_FOBJ_KIND_SHIFT) | (payload & BUSTER_FOBJ_PAYLOAD),
            .section = SHN_UNDEF,
            .value = 0,
            .size = 0,
            .binding = binding,
            .type = type,
            .visibility = STV_DEFAULT,
            .defined = 0u,
        };
    }
    else
    {
        obj->overflow = true;
    }
    return idx;
}

static uint32_t fast_obj_add_string_lit(FastObj* obj, const char* bytes, uint32_t len)
{
    uint32_t off = 0;
    if (obj->rodata_str.len + len + 1u <= obj->rodata_str.cap)
    {
        off = obj->rodata_str.len;
        memcpy(obj->rodata_str.data + off, bytes, len);
        obj->rodata_str.data[off + len] = '\0';
        obj->rodata_str.len += len + 1u;
    }
    else
    {
        obj->overflow = true;
    }
    return off;
}

// SIZE bytes of SEC at ALIGN, zeroed, and their record for the join (the sink's last: fast_obj_anchor,
// fast_obj_define and fast_obj_grow name it). The section's alignment in the object is the join's to raise.
static uint32_t fast_obj_alloc_section(FastObj* obj, FastSecId sec, uint32_t size, uint32_t align, uint8_t** out_ptr)
{
    uint32_t off = 0;
    bool placed = false;
    if (align == 0) { align = 1u; }
    if (out_ptr != NULL) { *out_ptr = NULL; }
    if (sec == FSEC_BSS)
    {
        const uint64_t mask = (uint64_t)align - 1u;
        const uint64_t aligned = (obj->bss_size + mask) & ~mask;
        off = (uint32_t)aligned;
        obj->bss_size = aligned + size;
        placed = true;
    }
    else
    {
        FastByteBuf* buf = sec == FSEC_DATA ? &obj->data :
                           sec == FSEC_RODATA ? &obj->rodata :
                           sec == FSEC_DATA_REL_RO ? &obj->data_rel_ro : &obj->rodata_str;
        const uint32_t mask = align - 1u;
        const uint32_t aligned = (buf->len + mask) & ~mask;
        if (aligned + size <= buf->cap)
        {
            if (aligned > buf->len)
            {
                memset(buf->data + buf->len, 0, aligned - buf->len);
            }
            memset(buf->data + aligned, 0, size);
            off = aligned;
            buf->len = aligned + size;
            if (out_ptr != NULL) { *out_ptr = buf->data + off; }
            placed = true;
        }
    }
    if (placed && obj->alloc_count == obj->alloc_cap) { fast_obj_grow_log(obj, (void**)&obj->allocs, obj->alloc_count, &obj->alloc_cap, sizeof(FastAlloc)); }
    if (placed && obj->alloc_count < obj->alloc_cap)
    {
        obj->allocs[obj->alloc_count++] = (FastAlloc){ .offset = off, .size = size, .align = align, .section = (uint8_t)sec };
    }
    else
    {
        obj->overflow = true;
        if (out_ptr != NULL) { *out_ptr = NULL; }
    }
    return off;
}

// The sink's last allocation, in the section BUF, takes the bytes up to END that its section already holds past its
// length (an array of unknown size as its initializer goes).
static void fast_obj_extend(FastObj* obj, FastByteBuf* buf, uint32_t end)
{
    FastAlloc* last = obj->alloc_count != 0 ? obj->allocs + (obj->alloc_count - 1u) : NULL;
    const FastByteBuf* own = last == NULL ? NULL :
                             last->section == FSEC_DATA ? &obj->data :
                             last->section == FSEC_RODATA ? &obj->rodata :
                             last->section == FSEC_DATA_REL_RO ? &obj->data_rel_ro : NULL;
    if (own == buf && last->offset + last->size == buf->len && end >= buf->len && end <= buf->cap)
    {
        buf->len = end;
        last->size = end - last->offset;
    }
    else
    {
        obj->overflow = true;
    }
}

// The same, of SEC, the new bytes zeroed.
static void fast_obj_grow(FastObj* obj, FastSecId sec, uint32_t end)
{
    FastByteBuf* buf = sec == FSEC_DATA ? &obj->data : sec == FSEC_RODATA ? &obj->rodata : &obj->data_rel_ro;
    if (end >= buf->len && end <= buf->cap)
    {
        memset(buf->data + buf->len, 0, end - buf->len);
    }
    fast_obj_extend(obj, buf, end);
}

// A symbol for the sink's last allocation's place, which a relocation names where one section's symbol and an offset
// would not survive the join: an anchor.
static uint32_t fast_obj_anchor(FastObj* obj)
{
    uint32_t idx = 0;
    if (obj->alloc_count != 0)
    {
        const FastAlloc* last = obj->allocs + (obj->alloc_count - 1u);
        idx = fast_obj_add_sym(obj, BUSTER_FOBJ_ANCHOR, 0u, STB_LOCAL, STT_SECTION);
        obj->syms[idx].section = last->section;
        obj->syms[idx].value = last->offset;
        obj->syms[idx].alloc = obj->alloc_count;
        obj->syms[idx].defined = 1u;
    }
    else
    {
        obj->overflow = true;
    }
    return idx;
}

// The sink's symbol SYM is defined at VALUE of SEC, SIZE bytes: in the text, or at the start of the sink's last
// allocation.
static void fast_obj_define(FastObj* obj, uint32_t sym, FastSecId sec, uint32_t value, uint32_t size)
{
    uint32_t alloc = 0;
    if (obj->define_count == obj->define_cap) { fast_obj_grow_log(obj, (void**)&obj->defines, obj->define_count, &obj->define_cap, sizeof(uint32_t)); }
    bool ok = sym != 0 && sym < obj->sym_count && obj->define_count < obj->define_cap;
    if (ok && sec != FSEC_TEXT)
    {
        const FastAlloc* last = obj->alloc_count != 0 ? obj->allocs + (obj->alloc_count - 1u) : NULL;
        ok = last != NULL && last->section == (uint8_t)sec && last->offset == value;
        alloc = obj->alloc_count;
    }
    if (ok)
    {
        FastObjSym* s = obj->syms + sym;
        s->section = sec;
        s->value = value;
        s->size = size;
        s->alloc = alloc;
        s->defined = 1u;
        obj->defines[obj->define_count++] = sym;
    }
    else
    {
        obj->overflow = true;
    }
}

static inline void fast_obj_add_rela(FastObj* obj, FastRelaBuf* rb, uint64_t offset, uint32_t sym_idx, uint32_t rtype, int64_t addend)
{
    if (__builtin_expect(rb->count < rb->cap, 1))
    {
        rb->data[rb->count++] = (Elf64_Rela){
            .r_offset = offset,
            .r_info = ELF64_R_INFO((uint64_t)sym_idx, (uint64_t)rtype),
            .r_addend = addend,
        };
    }
    else
    {
        obj->overflow = true;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// x86-64 machine code into .text: the cursor, and each instruction as stored words (#3703)
//
// The text's next byte is obj->text_at, and obj->text_limit is the last place an instruction may start: 16 bytes
// before the buffer's capacity (the earlier length + 16 <= capacity), and the buffer has BUSTER_FTEXT_GUARD bytes more
// past that capacity. An instruction is built in a register as a little-endian word of its bytes and stored whole, 8
// bytes at a time; the bytes past its end are garbage that the next instruction overwrites, and the object takes the
// text up to the cursor alone. Each byte stored through the object's struct, as before, reloaded the length, the data
// and the capacity (-fno-strict-aliasing), and an instruction of five bytes made five bounds tests.
//
// The x86w_* encoders write at P and return the place after the instruction, with no test. The x86_* emitters take the
// cursor (fast_text_begin), encode and put it back (fast_text_end): one test an instruction. A run of instructions of
// at most BUSTER_FTEXT_BATCH bytes may take the cursor once around all of them. Past the limit the object overflows:
// the cursor's place becomes the limit, whose guard takes a run's bytes, and the object is never written.

// The cursor's offset in .text: a label's, a relocation's or a jump's place, and the text's length.
static inline __attribute__((always_inline)) uint32_t fast_text_offset(const FastObj* obj, const uint8_t* p)
{
    return (uint32_t)(p - obj->text.data);
}

// Past the limit the object overflows, and the cursor's place is the limit. Written here, not called: a call on the
// cold path makes the function it is in save the registers that live across the call, on the hot path too.
static inline __attribute__((always_inline)) uint8_t* fast_text_begin(FastObj* obj)
{
    uint8_t* p = obj->text_at;
    if (__builtin_expect(p > obj->text_limit, 0))
    {
        obj->overflow = true;
        p = obj->text_limit;
    }
    return p;
}

static inline __attribute__((always_inline)) void fast_text_end(FastObj* obj, uint8_t* p)
{
    obj->text_at = p;
}

static inline __attribute__((always_inline)) uint8_t* x86w_word(uint8_t* p, uint64_t word, uint32_t length)
{
    memcpy(p, &word, 8);
    return p + length;
}

// An optional prefix byte, stored whether it is present or not, and the place where the rest starts: after it where
// it is present (PRESENT 1), on it where it isn't, whose byte the rest's word overwrites. Two stores and no shift.
static inline __attribute__((always_inline)) uint8_t* x86w_optional(uint8_t* p, uint32_t prefix, uint32_t present)
{
    *p = (uint8_t)prefix;
    return p + present;
}

// A REX prefix's byte (W, and R, X and B from the registers' fourth bits) and whether it is written: where any bit is
// set, or FORCE (a byte register's spl, bpl, sil, dil).
static inline __attribute__((always_inline)) uint32_t x86w_rex_byte(bool w, uint32_t reg, uint32_t idx, uint32_t rm)
{
    return 0x40u | (w ? 8u : 0u) | ((reg & 8u) >> 1) | ((idx & 8u) >> 2) | ((rm & 8u) >> 3);
}

static inline __attribute__((always_inline)) uint32_t x86w_rex_present(uint32_t rex, bool force)
{
    return (uint32_t)(rex != 0x40u) | (uint32_t)force;
}

// [BASE + DISP] for the field REG: the ModRM byte, a SIB byte where the base is rsp or r12, and the displacement in the
// fewest bytes (none where it is 0 and the base isn't rbp or r13), as a word in their order; *LENGTH their count, 1 to
// 6.
static inline __attribute__((always_inline)) uint64_t x86w_mem(uint32_t reg, uint32_t base, int32_t disp, uint32_t* length)
{
    // Selected, not branched on: whether a local's displacement fits a byte isn't predictable, and a test of it
    // mispredicted 36 K times a compile of sqlite3.c (#3703). mod is 0 (no displacement), 1 (disp8) or 2 (disp32),
    // and the displacement's bytes mod + (mod & 2): 0, 1 or 4.
    const uint32_t b = base & 7u;
    const uint32_t sib = (uint32_t)(b == 4u);
    const uint32_t none = (uint32_t)(disp == 0) & (uint32_t)(b != 5u);
    const uint32_t short_disp = (uint32_t)((int32_t)(int8_t)disp == disp);
    const uint32_t mod = 2u - short_disp - none;
    const uint32_t disp_bytes = mod + (mod & 2u);
    const uint64_t disp_bits = (uint64_t)(uint32_t)disp & ((UINT64_C(1) << (disp_bytes * 8u)) - 1u);
    *length = 1u + sib + disp_bytes;
    return (uint64_t)((mod << 6) | ((reg & 7u) << 3) | b) | ((uint64_t)(sib * 0x24u) << 8) | (disp_bits << (8u + sib * 8u));
}

static inline __attribute__((always_inline)) uint32_t x86w_modrm_rr(uint32_t reg, uint32_t rm)
{
    return 0xc0u | ((reg & 7u) << 3) | (rm & 7u);
}

// OPCODE (OPCODE_LENGTH bytes) and the ModRM byte of REG and RM, after the REX prefix that W, REG and RM ask for (or
// FORCE).
static inline __attribute__((always_inline)) uint8_t* x86w_rr(uint8_t* p, bool w, uint32_t opcode, uint32_t opcode_length, uint32_t reg, uint32_t rm, bool force)
{
    const uint32_t rex = x86w_rex_byte(w, reg, 0, rm);
    uint8_t* q = x86w_optional(p, rex, x86w_rex_present(rex, force));
    const uint64_t body = (uint64_t)opcode | ((uint64_t)x86w_modrm_rr(reg, rm) << (opcode_length * 8u));
    return x86w_word(q, body, opcode_length + 1u);
}

// mov dst, src (89 /r); nothing where a 64-bit move's registers are the same.
static inline __attribute__((always_inline)) uint8_t* x86w_mov_rr(uint8_t* p, bool w64, uint32_t dst, uint32_t src)
{
    uint8_t* next = p;
    if (!(dst == src && w64))
    {
        next = x86w_rr(p, w64, 0x89u, 1u, src, dst, false);
    }
    return next;
}

// dst = imm: xor r32, r32 for 0; mov r32, imm32 where it fits 32 bits unsigned; mov r/m64, simm32 where a 64-bit
// value fits it signed; movabs otherwise.
static inline __attribute__((always_inline)) uint8_t* x86w_mov_ri(uint8_t* p, bool w64, uint32_t dst, uint64_t imm)
{
    uint8_t* next = p;
    if (imm == 0)
    {
        next = x86w_rr(p, false, 0x31u, 1u, dst, dst, false);
    }
    else if (imm <= UINT32_MAX)
    {
        uint8_t* q = x86w_optional(p, 0x41u, (uint32_t)(dst >= 8u));
        next = x86w_word(q, (uint64_t)(0xb8u + (dst & 7u)) | (imm << 8), 5u);
    }
    else if (w64 && (int64_t)imm >= INT32_MIN && (int64_t)imm <= INT32_MAX)
    {
        const uint64_t word = (uint64_t)(0x48u | ((dst & 8u) >> 3)) | (UINT64_C(0xc7) << 8) | ((uint64_t)(0xc0u | (dst & 7u)) << 16) |
                              ((uint64_t)(uint32_t)imm << 24);
        next = x86w_word(p, word, 7u);
    }
    else
    {
        const uint64_t head = (uint64_t)(0x48u | ((dst & 8u) >> 3)) | ((uint64_t)(0xb8u + (dst & 7u)) << 8);
        memcpy(p, &head, 8);
        memcpy(p + 2, &imm, 8);
        next = p + 10;
    }
    return next;
}

// Load 1/2/4/8 bytes from [base + disp] into dst: mov for 4 and 8, movsx/movzx into the 32-bit register for 1 and 2.
// x86_load's opcode by signedness and size (past 15 as 15): mov (8B) for 4 and more, movsx/movzx r32 for the rest
// (0F BF/B7 for 2, 0F BE/B6 otherwise), and its length in bits 16 and up.
static const uint32_t x86w_load_opcodes[2][16] = {
    {
        0x2b60fu, 0x2b60fu, 0x2b70fu, 0x2b60fu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu,
        0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu,
    },
    {
        0x2be0fu, 0x2be0fu, 0x2bf0fu, 0x2be0fu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu,
        0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu, 0x1008bu,
    },
};

// The opcode (OPCODE_LENGTH bytes, 1 or 2) and then [BASE + DISP] for REG, as one word.
static inline __attribute__((always_inline)) uint8_t* x86w_op_mem(uint8_t* p, uint64_t opcode, uint32_t opcode_length, uint32_t reg, uint32_t base, int32_t disp)
{
    uint32_t mem_length = 0;
    const uint64_t mem = x86w_mem(reg, base, disp, &mem_length);
    return x86w_word(p, opcode | (mem << (opcode_length * 8u)), opcode_length + mem_length);
}

// The frame's [rbp + disp] forms (#3703): a third of a unit's instructions load from it or store to it (sqlite3.c:
// 57,565 of its 315,220 are 64-bit loads from it, 22,910 64-bit stores to it). Each is a template, the instruction's bytes up to
// its ModRM (mod 1, a disp8's) in a constant table by size, signedness and register, and the bytes' count in the top
// byte; the displacement is patched in, a disp32 with the ModRM's mod flipped to 2.
#define BUSTER_X86W_REX(w, reg) (0x40u | ((w) ? 8u : 0u) | (((reg) & 8u) >> 1))
#define BUSTER_X86W_MODRM_FRAME(reg) (0x45u | (((reg) & 7u) << 3))
// PREFIX (where PRESENT), OPCODE (OPCODE_LENGTH bytes) and the ModRM byte, and their count in the top byte.
#define BUSTER_X86W_FRAME_HEAD(prefix, present, opcode, opcode_length, modrm) \
    ((present) ? ((UINT64_C(0xff) & (prefix)) | ((uint64_t)(opcode) << 8) | ((uint64_t)(modrm) << (8u + 8u * (opcode_length))) | ((uint64_t)(2u + (opcode_length)) << 56)) \
               : ((uint64_t)(opcode) | ((uint64_t)(modrm) << (8u * (opcode_length))) | ((uint64_t)(1u + (opcode_length)) << 56)))
// x86_load's opcode for a size and signedness, as x86w_load_opcodes has it.
#define BUSTER_X86W_LOAD_OPCODE(size, sgn) ((size) >= 4u ? 0x8bu : ((size) == 2u ? ((sgn) ? 0xbf0fu : 0xb70fu) : ((sgn) ? 0xbe0fu : 0xb60fu)))
#define BUSTER_X86W_LOAD_FRAME(size, sgn, dst) \
    BUSTER_X86W_FRAME_HEAD(BUSTER_X86W_REX((size) == 8u, dst), BUSTER_X86W_REX((size) == 8u, dst) != 0x40u, BUSTER_X86W_LOAD_OPCODE(size, sgn), \
                           (size) >= 4u ? 1u : 2u, BUSTER_X86W_MODRM_FRAME(dst))
#define BUSTER_X86W_LOAD_FRAME_ROW(size, sgn) \
    { \
        BUSTER_X86W_LOAD_FRAME(size, sgn, 0u), BUSTER_X86W_LOAD_FRAME(size, sgn, 1u), BUSTER_X86W_LOAD_FRAME(size, sgn, 2u), BUSTER_X86W_LOAD_FRAME(size, sgn, 3u), \
        BUSTER_X86W_LOAD_FRAME(size, sgn, 4u), BUSTER_X86W_LOAD_FRAME(size, sgn, 5u), BUSTER_X86W_LOAD_FRAME(size, sgn, 6u), BUSTER_X86W_LOAD_FRAME(size, sgn, 7u), \
        BUSTER_X86W_LOAD_FRAME(size, sgn, 8u), BUSTER_X86W_LOAD_FRAME(size, sgn, 9u), BUSTER_X86W_LOAD_FRAME(size, sgn, 10u), BUSTER_X86W_LOAD_FRAME(size, sgn, 11u), \
        BUSTER_X86W_LOAD_FRAME(size, sgn, 12u), BUSTER_X86W_LOAD_FRAME(size, sgn, 13u), BUSTER_X86W_LOAD_FRAME(size, sgn, 14u), BUSTER_X86W_LOAD_FRAME(size, sgn, 15u), \
    }
#define BUSTER_X86W_LOAD_FRAME_SIZES(sgn) \
    { \
        BUSTER_X86W_LOAD_FRAME_ROW(0u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(1u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(2u, sgn), \
        BUSTER_X86W_LOAD_FRAME_ROW(3u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(4u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(5u, sgn), \
        BUSTER_X86W_LOAD_FRAME_ROW(6u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(7u, sgn), BUSTER_X86W_LOAD_FRAME_ROW(8u, sgn), \
    }
// x86_store's: the operand-size prefix for 2, REX (W for 8; for 1, spl, bpl, sil and dil need it), 88 for 1 and 89.
#define BUSTER_X86W_STORE_REX(size, src) (BUSTER_X86W_REX((size) == 8u, src) != 0x40u || ((size) == 1u && (src) >= 4u && (src) <= 7u))
#define BUSTER_X86W_STORE_FRAME_PLAIN(size, src) \
    BUSTER_X86W_FRAME_HEAD(BUSTER_X86W_REX((size) == 8u, src), BUSTER_X86W_STORE_REX(size, src), (size) == 1u ? 0x88u : 0x89u, 1u, BUSTER_X86W_MODRM_FRAME(src))
#define BUSTER_X86W_STORE_FRAME(size, src) \
    ((size) == 2u ? (((BUSTER_X86W_STORE_FRAME_PLAIN(size, src) & UINT64_C(0x00ffffffffffffff)) << 8) | 0x66u | ((BUSTER_X86W_STORE_FRAME_PLAIN(size, src) >> 56) + 1u) << 56) \
                  : BUSTER_X86W_STORE_FRAME_PLAIN(size, src))
#define BUSTER_X86W_STORE_FRAME_ROW(size) \
    { \
        BUSTER_X86W_STORE_FRAME(size, 0u), BUSTER_X86W_STORE_FRAME(size, 1u), BUSTER_X86W_STORE_FRAME(size, 2u), BUSTER_X86W_STORE_FRAME(size, 3u), \
        BUSTER_X86W_STORE_FRAME(size, 4u), BUSTER_X86W_STORE_FRAME(size, 5u), BUSTER_X86W_STORE_FRAME(size, 6u), BUSTER_X86W_STORE_FRAME(size, 7u), \
        BUSTER_X86W_STORE_FRAME(size, 8u), BUSTER_X86W_STORE_FRAME(size, 9u), BUSTER_X86W_STORE_FRAME(size, 10u), BUSTER_X86W_STORE_FRAME(size, 11u), \
        BUSTER_X86W_STORE_FRAME(size, 12u), BUSTER_X86W_STORE_FRAME(size, 13u), BUSTER_X86W_STORE_FRAME(size, 14u), BUSTER_X86W_STORE_FRAME(size, 15u), \
    }

// Loads by signedness, size (0 to 8) and destination; stores by size and source.
static const uint64_t x86w_load_frame_heads[2][9][16] = {
    BUSTER_X86W_LOAD_FRAME_SIZES(0u),
    BUSTER_X86W_LOAD_FRAME_SIZES(1u),
};
static const uint64_t x86w_store_frame_heads[9][16] = {
    BUSTER_X86W_STORE_FRAME_ROW(0u), BUSTER_X86W_STORE_FRAME_ROW(1u), BUSTER_X86W_STORE_FRAME_ROW(2u),
    BUSTER_X86W_STORE_FRAME_ROW(3u), BUSTER_X86W_STORE_FRAME_ROW(4u), BUSTER_X86W_STORE_FRAME_ROW(5u),
    BUSTER_X86W_STORE_FRAME_ROW(6u), BUSTER_X86W_STORE_FRAME_ROW(7u), BUSTER_X86W_STORE_FRAME_ROW(8u),
};

// A frame form's HEAD (a template above) with [rbp + DISP]'s displacement: a disp8's after the ModRM, or a disp32's
// with the ModRM's mod 1 made 2 (01 ^ 11). At most 4 bytes of head and 4 of displacement: one word. Selected, not
// branched on (x86w_mem).
static inline __attribute__((always_inline)) uint8_t* x86w_frame(uint8_t* p, uint64_t head, int32_t disp)
{
    const uint32_t head_length = (uint32_t)(head >> 56);
    const uint64_t bytes = head & UINT64_C(0xffffffff);
    const uint32_t shift = head_length * 8u;
    const uint32_t short_disp = (uint32_t)((int32_t)(int8_t)disp == disp);
    const uint64_t short_word = bytes | ((uint64_t)(uint8_t)disp << shift);
    const uint64_t long_word = (bytes ^ (UINT64_C(0xc0) << (shift - 8u))) | ((uint64_t)(uint32_t)disp << shift);
    return x86w_word(p, short_disp != 0 ? short_word : long_word, head_length + 4u - 3u * short_disp);
}

static inline __attribute__((always_inline)) uint8_t* x86w_load(uint8_t* p, uint32_t dst, uint32_t base, int32_t disp, uint32_t size, bool is_signed)
{
    const uint32_t rex = x86w_rex_byte(size == 8u, dst, 0, base);
    uint8_t* q = x86w_optional(p, rex, (uint32_t)(rex != 0x40u));
    const uint32_t opcode = x86w_load_opcodes[is_signed ? 1 : 0][size < 16u ? size : 15u];
    return x86w_op_mem(q, opcode & 0xffffu, opcode >> 16, dst, base, disp);
}

// Store 1/2/4/8 bytes from src to [base + disp].
static inline __attribute__((always_inline)) uint8_t* x86w_store(uint8_t* p, uint32_t base, int32_t disp, uint32_t src, uint32_t size)
{
    const uint32_t rex = x86w_rex_byte(size == 8u, src, 0, base);
    uint8_t* q = x86w_optional(p, 0x66u, (uint32_t)(size == 2u));
    q = x86w_optional(q, rex, x86w_rex_present(rex, size == 1u && src >= 4u && src <= 7u));
    return x86w_op_mem(q, size == 1u ? UINT64_C(0x88) : UINT64_C(0x89), 1u, src, base, disp);
}

// Store an immediate into [base + disp] (size 1/2/4/8; 8 takes a sign-extended imm32).
static inline __attribute__((always_inline)) uint8_t* x86w_store_imm(uint8_t* p, uint32_t base, int32_t disp, int32_t imm, uint32_t size)
{
    // 8 and 4 take C7 and an imm32, 2 the operand-size prefix and an imm16, and any other size C6 and an imm8.
    const uint32_t wide = (uint32_t)(size == 8u) | (uint32_t)(size == 4u);
    const uint32_t operand16 = (uint32_t)(size == 2u);
    const uint32_t rex = x86w_rex_byte(size == 8u, 0, 0, base);
    uint8_t* q = x86w_optional(p, 0x66u, operand16);
    q = x86w_optional(q, rex, (uint32_t)(rex != 0x40u));
    q = x86w_op_mem(q, (wide | operand16) != 0 ? UINT64_C(0xc7) : UINT64_C(0xc6), 1u, 0, base, disp);
    const uint32_t imm_length = wide != 0 ? 4u : (operand16 != 0 ? 2u : 1u);
    return x86w_word(q, (uint64_t)(uint32_t)imm, imm_length);
}

// lea dst, [base + disp]: at most 8 bytes, one word.
static inline __attribute__((always_inline)) uint8_t* x86w_lea(uint8_t* p, uint32_t dst, uint32_t base, int32_t disp)
{
    uint32_t mem_length = 0;
    const uint64_t mem = x86w_mem(dst, base, disp, &mem_length);
    const uint64_t word = (uint64_t)x86w_rex_byte(true, dst, 0, base) | (UINT64_C(0x8d) << 8) | (mem << 16);
    return x86w_word(p, word, 2u + mem_length);
}

// Integer ALU reg, reg: op = 0x01 (ADD), 0x09 (OR), 0x21 (AND), 0x29 (SUB), 0x31 (XOR), 0x39 (CMP), 0x85 (TEST).
static inline __attribute__((always_inline)) uint8_t* x86w_alu_rr(uint8_t* p, bool w64, uint8_t op, uint32_t dst, uint32_t src)
{
    return x86w_rr(p, w64, op, 1u, src, dst, false);
}

// Integer ALU reg, imm (ext: 0 = ADD, 1 = OR, 4 = AND, 5 = SUB, 6 = XOR, 7 = CMP): 83 /ext ib, or 81 /ext id.
static inline __attribute__((always_inline)) uint8_t* x86w_alu_ri(uint8_t* p, bool w64, uint8_t ext, uint32_t dst, int32_t imm)
{
    const uint32_t rex = x86w_rex_byte(w64, 0, 0, dst);
    uint8_t* q = x86w_optional(p, rex, (uint32_t)(rex != 0x40u));
    const uint32_t short_imm = (uint32_t)(imm >= -128 && imm <= 127);
    const uint64_t modrm = (uint64_t)(0xc0u | ((uint32_t)ext << 3) | (dst & 7u));
    const uint64_t body = short_imm != 0 ? (UINT64_C(0x83) | (modrm << 8) | ((uint64_t)(uint8_t)(int8_t)imm << 16))
                                         : (UINT64_C(0x81) | (modrm << 8) | ((uint64_t)(uint32_t)imm << 16));
    return x86w_word(q, body, short_imm != 0 ? 3u : 6u);
}

// IMUL dst, src (0F AF /r).
static inline __attribute__((always_inline)) uint8_t* x86w_imul_rr(uint8_t* p, bool w64, uint32_t dst, uint32_t src)
{
    return x86w_rr(p, w64, 0xaf0fu, 2u, dst, src, false);
}

// IMUL dst, src, imm (6B /r ib, or 69 /r id).
static inline __attribute__((always_inline)) uint8_t* x86w_imul_rri(uint8_t* p, bool w64, uint32_t dst, uint32_t src, int32_t imm)
{
    const uint32_t rex = x86w_rex_byte(w64, dst, 0, src);
    uint8_t* q = x86w_optional(p, rex, (uint32_t)(rex != 0x40u));
    const uint32_t short_imm = (uint32_t)(imm >= -128 && imm <= 127);
    const uint64_t modrm = (uint64_t)x86w_modrm_rr(dst, src);
    const uint64_t body = short_imm != 0 ? (UINT64_C(0x6b) | (modrm << 8) | ((uint64_t)(uint8_t)(int8_t)imm << 16))
                                         : (UINT64_C(0x69) | (modrm << 8) | ((uint64_t)(uint32_t)imm << 16));
    return x86w_word(q, body, short_imm != 0 ? 3u : 6u);
}

// Unary F7: ext = 2 (NOT), 3 (NEG), 6 (DIV), 7 (IDIV).
static inline __attribute__((always_inline)) uint8_t* x86w_f7(uint8_t* p, bool w64, uint8_t ext, uint32_t reg)
{
    return x86w_rr(p, w64, 0xf7u, 1u, ext, reg, false);
}

// Shift reg by imm8 (ext: 4 = SHL, 5 = SHR, 7 = SAR): D1 /ext for 1, C1 /ext ib otherwise.
static inline __attribute__((always_inline)) uint8_t* x86w_shift_ri(uint8_t* p, bool w64, uint8_t ext, uint32_t reg, uint8_t count)
{
    const uint32_t rex = x86w_rex_byte(w64, 0, 0, reg);
    uint8_t* q = x86w_optional(p, rex, (uint32_t)(rex != 0x40u));
    const uint32_t one = (uint32_t)(count == 1u);
    const uint64_t modrm = (uint64_t)(0xc0u | ((uint32_t)ext << 3) | (reg & 7u));
    const uint64_t body = one != 0 ? (UINT64_C(0xd1) | (modrm << 8)) : (UINT64_C(0xc1) | (modrm << 8) | ((uint64_t)count << 16));
    return x86w_word(q, body, 3u - one);
}

static inline __attribute__((always_inline)) uint8_t* x86w_shift_cl(uint8_t* p, bool w64, uint8_t ext, uint32_t reg)
{
    return x86w_rr(p, w64, 0xd3u, 1u, ext, reg, false);
}

// Sign / zero extend register (dst = ext(src)) from 1, 2 or 4 bytes; nothing for another size.
static inline __attribute__((always_inline)) uint8_t* x86w_extend(uint8_t* p, uint32_t dst, uint32_t src, uint32_t from_size, bool is_signed)
{
    uint8_t* next = p;
    if (from_size == 1u)
    {
        next = x86w_rr(p, false, is_signed ? 0xbe0fu : 0xb60fu, 2u, dst, src, src >= 4u && src <= 7u);
    }
    else if (from_size == 2u)
    {
        next = x86w_rr(p, false, is_signed ? 0xbf0fu : 0xb70fu, 2u, dst, src, false);
    }
    else if (from_size == 4u)
    {
        // movsxd dst64, src32; or mov dst32, src32, which zero-extends.
        next = is_signed ? x86w_rr(p, true, 0x63u, 1u, dst, src, false) : x86w_rr(p, false, 0x89u, 1u, src, dst, false);
    }
    return next;
}

// setcc r8, then movzx r32, r8.
static inline __attribute__((always_inline)) uint8_t* x86w_setcc_zext(uint8_t* p, uint32_t cc, uint32_t dst)
{
    const bool byte_register = dst >= 4u && dst <= 7u;
    uint8_t* next = x86w_rr(p, false, 0x0fu | ((0x90u + (cc & 0xfu)) << 8), 2u, 0, dst, byte_register);
    return x86w_rr(next, false, 0xb60fu, 2u, dst, dst, byte_register);
}

static inline __attribute__((always_inline)) uint8_t* x86w_push(uint8_t* p, uint32_t reg)
{
    return x86w_word(x86w_optional(p, 0x41u, (uint32_t)(reg >= 8u)), 0x50u + (reg & 7u), 1u);
}

static inline __attribute__((always_inline)) uint8_t* x86w_pop(uint8_t* p, uint32_t reg)
{
    return x86w_word(x86w_optional(p, 0x41u, (uint32_t)(reg >= 8u)), 0x58u + (reg & 7u), 1u);
}

// SSE2 scalar float/double register to register (F2 for double, F3 for float): op 0x10 = mov, 0x58 = add,
// 0x5c = sub, 0x59 = mul, 0x5e = div.
static inline __attribute__((always_inline)) uint8_t* x86w_sse_rr(uint8_t* p, bool is_double, uint8_t op, uint32_t dst, uint32_t src)
{
    const uint32_t rex = x86w_rex_byte(false, dst, 0, src);
    uint8_t* q = x86w_optional(p, is_double ? 0xf2u : 0xf3u, 1u);
    q = x86w_optional(q, rex, (uint32_t)(rex != 0x40u));
    return x86w_word(q, UINT64_C(0x0f) | ((uint64_t)op << 8) | ((uint64_t)x86w_modrm_rr(dst, src) << 16), 3u);
}

// movsd/movss between xmm and [base + disp]: 0x10 loads, 0x11 stores.
static inline __attribute__((always_inline)) uint8_t* x86w_sse_mem(uint8_t* p, bool is_double, uint8_t op, uint32_t xmm, uint32_t base, int32_t disp)
{
    const uint32_t rex = x86w_rex_byte(false, xmm, 0, base);
    uint8_t* q = x86w_optional(p, is_double ? 0xf2u : 0xf3u, 1u);
    q = x86w_optional(q, rex, (uint32_t)(rex != 0x40u));
    return x86w_op_mem(q, UINT64_C(0x0f) | ((uint64_t)op << 8), 2u, xmm, base, disp);
}

// A rel32 field at P, 0 until its relocation (TYPE against SYM_IDX, with ADDEND as the field's place makes it): the
// field's place is the relocation's offset.
static inline __attribute__((always_inline)) void x86w_rela(FastObj* obj, const uint8_t* field, uint32_t sym_idx, uint32_t rtype, int64_t addend)
{
    fast_obj_add_rela(obj, &obj->rela_text, fast_text_offset(obj, field), sym_idx, rtype, addend);
}

// [rip + disp32] for REG after HEAD (HEAD_LENGTH bytes, at most 3), the field against SYM_IDX: the word's bytes past
// the ModRM byte are the field's zeros.
static inline __attribute__((always_inline)) uint8_t* x86w_head_rip(FastObj* obj, uint8_t* p, uint64_t head, uint32_t head_length, uint32_t reg, uint32_t sym_idx, uint32_t rtype, int64_t addend)
{
    const uint64_t word = head | ((uint64_t)(((reg & 7u) << 3) | 5u) << (head_length * 8u));
    memcpy(p, &word, 8);
    x86w_rela(obj, p + head_length + 1u, sym_idx, rtype, addend - 4);
    return p + head_length + 5u;
}

// lea dst, [rip + sym + addend], or mov dst, [rip + sym@GOTPCREL] (relaxable to lea by the linker outside PIC) for an
// external or preemptible symbol, and then its addend: lea dst, [dst + addend], or add dst, imm32 past 2 GB.
static inline __attribute__((always_inline)) uint8_t* x86w_lea_sym(FastObj* obj, uint8_t* p, uint32_t dst, uint32_t sym_idx, int64_t addend)
{
    const FastObjSym* s = obj->syms + sym_idx;
    const bool use_got = (obj->pic || s->section == 0) && s->binding != STB_LOCAL && s->visibility == STV_DEFAULT && s->type != STT_SECTION;
    const uint64_t rex = x86w_rex_byte(true, dst, 0, 0);
    uint8_t* next = p;
    if (use_got)
    {
        next = x86w_head_rip(obj, p, rex | (UINT64_C(0x8b) << 8), 2u, dst, sym_idx, R_X86_64_REX_GOTPCRELX, 0);
        if (addend != 0)
        {
            if (addend >= INT32_MIN && addend <= INT32_MAX)
            {
                next = x86w_lea(next, dst, dst, (int32_t)addend);
            }
            else
            {
                const uint64_t word = (uint64_t)x86w_rex_byte(true, 0, 0, dst) | (UINT64_C(0x81) << 8) | ((uint64_t)(0xc0u | (dst & 7u)) << 16) |
                                      ((uint64_t)(uint32_t)addend << 24);
                next = x86w_word(next, word, 7u);
            }
        }
    }
    else
    {
        next = x86w_head_rip(obj, p, rex | (UINT64_C(0x8d) << 8), 2u, dst, sym_idx, R_X86_64_PC32, addend);
    }
    return next;
}

static inline __attribute__((always_inline)) uint8_t* x86w_call_sym(FastObj* obj, uint8_t* p, uint32_t sym_idx)
{
    const uint64_t word = 0xe8u;
    memcpy(p, &word, 8);
    x86w_rela(obj, p + 1, sym_idx, R_X86_64_PLT32, -4);
    return p + 5;
}

static inline __attribute__((always_inline)) void fast_obj_add_fixup(FastObj* obj, uint32_t patch, uint32_t label_id)
{
    if (__builtin_expect(obj->fixup_count < obj->fixup_cap, 1))
    {
        obj->fixups[obj->fixup_count++] = (FastJumpFixup){ .patch_off = patch, .label_id = label_id };
    }
    else
    {
        obj->overflow = true;
    }
}

// jmp rel32 to a label of the function (E9), patched at its end (fast_obj_patch_func_jumps).
static inline __attribute__((always_inline)) uint8_t* x86w_jmp_label(FastObj* obj, uint8_t* p, uint32_t label_id)
{
    const uint64_t word = 0xe9u;
    memcpy(p, &word, 8);
    fast_obj_add_fixup(obj, fast_text_offset(obj, p + 1), label_id);
    return p + 5;
}

// jcc rel32 to a label of the function (0F 8x).
static inline __attribute__((always_inline)) uint8_t* x86w_jcc_label(FastObj* obj, uint8_t* p, uint32_t cc, uint32_t label_id)
{
    const uint64_t word = 0x0fu | ((uint64_t)(0x80u + (cc & 0xfu)) << 8);
    memcpy(p, &word, 8);
    fast_obj_add_fixup(obj, fast_text_offset(obj, p + 2), label_id);
    return p + 6;
}

// ---------------------------------------------------------------------------------------------------------------------
// The emitters: one cursor test an instruction

static inline __attribute__((always_inline)) void x86_u8(FastObj* obj, uint8_t b)
{
    fast_text_end(obj, x86w_word(fast_text_begin(obj), b, 1u));
}

static inline __attribute__((always_inline)) void x86_u16(FastObj* obj, uint16_t v)
{
    fast_text_end(obj, x86w_word(fast_text_begin(obj), v, 2u));
}

static inline __attribute__((always_inline)) void x86_u32(FastObj* obj, uint32_t v)
{
    fast_text_end(obj, x86w_word(fast_text_begin(obj), v, 4u));
}

static inline __attribute__((always_inline)) void x86_u64(FastObj* obj, uint64_t v)
{
    fast_text_end(obj, x86w_word(fast_text_begin(obj), v, 8u));
}

// REX prefix builder: W = 64-bit, R = reg.3, X = idx.3, B = rm/base.3
static inline __attribute__((always_inline)) void x86_rex(FastObj* obj, bool w, uint32_t reg, uint32_t idx, uint32_t rm, bool force)
{
    const uint32_t rex = x86w_rex_byte(w, reg, idx, rm);
    if (x86w_rex_present(rex, force) != 0)
    {
        x86_u8(obj, (uint8_t)rex);
    }
}

// ModRM + optional SIB + disp for [base + disp]
static inline __attribute__((always_inline)) void x86_mem_disp(FastObj* obj, uint32_t reg, uint32_t base, int32_t disp)
{
    uint32_t length = 0;
    const uint64_t mem = x86w_mem(reg, base, disp, &length);
    fast_text_end(obj, x86w_word(fast_text_begin(obj), mem, length));
}

// Emit ModRM + SIB + disp for [base + idx*scale + disp] (scale_log2: 0=1, 1=2, 2=4, 3=8; idx != RSP)
static inline __attribute__((always_inline)) void x86_mem_sib(FastObj* obj, uint32_t reg, uint32_t base, uint32_t idx, uint32_t scale_log2, int32_t disp)
{
    const uint32_t r = reg & 7u;
    const uint32_t b = base & 7u;
    const uint32_t x = idx & 7u;
    const uint8_t sib = (uint8_t)((scale_log2 << 6) | (x << 3) | b);
    if (disp == 0 && b != 5u)
    {
        x86_u8(obj, (uint8_t)((r << 3) | 4u));
        x86_u8(obj, sib);
    }
    else if (disp >= -128 && disp <= 127)
    {
        x86_u8(obj, (uint8_t)(0x40u | (r << 3) | 4u));
        x86_u8(obj, sib);
        x86_u8(obj, (uint8_t)(int8_t)disp);
    }
    else
    {
        x86_u8(obj, (uint8_t)(0x80u | (r << 3) | 4u));
        x86_u8(obj, sib);
        x86_u32(obj, (uint32_t)disp);
    }
}

// Emit [rip + disp32] with relocation
static inline __attribute__((always_inline)) void x86_mem_rip(FastObj* obj, uint32_t reg, uint32_t sym_idx, uint32_t rtype, int64_t addend)
{
    uint8_t* p = fast_text_begin(obj);
    fast_text_end(obj, x86w_head_rip(obj, p, 0, 0, reg, sym_idx, rtype, addend));
}

static inline __attribute__((always_inline)) void x86_push(FastObj* obj, uint32_t reg)
{
    fast_text_end(obj, x86w_push(fast_text_begin(obj), reg));
}

static inline __attribute__((always_inline)) void x86_pop(FastObj* obj, uint32_t reg)
{
    fast_text_end(obj, x86w_pop(fast_text_begin(obj), reg));
}

static inline __attribute__((always_inline)) void x86_mov_rr(FastObj* obj, bool w64, uint32_t dst, uint32_t src)
{
    fast_text_end(obj, x86w_mov_rr(fast_text_begin(obj), w64, dst, src));
}

static inline __attribute__((always_inline)) void x86_mov_ri(FastObj* obj, bool w64, uint32_t dst, uint64_t imm)
{
    fast_text_end(obj, x86w_mov_ri(fast_text_begin(obj), w64, dst, imm));
}

// Load 1/2/4/8 bytes from [base + disp] into dst (sign- or zero-extending into a 32-bit register below 4): a local's or
// a spill slot's [rbp + disp], a constant base where it is inlined, from the frame's templates, and any other base by
// the general encoder. A size past the templates' (no scalar has one) takes the general encoder out of line: inline,
// its registers made the frame's emitters save some.
static __attribute__((noinline, cold)) void x86_load_wide(FastObj* obj, uint32_t dst, uint32_t base, int32_t disp, uint32_t size, bool is_signed)
{
    fast_text_end(obj, x86w_load(fast_text_begin(obj), dst, base, disp, size, is_signed));
}

static __attribute__((noinline, cold)) void x86_store_wide(FastObj* obj, uint32_t base, int32_t disp, uint32_t src, uint32_t size)
{
    fast_text_end(obj, x86w_store(fast_text_begin(obj), base, disp, src, size));
}

static inline __attribute__((always_inline)) void x86_load_frame(FastObj* obj, uint32_t dst, int32_t disp, uint32_t size, bool is_signed)
{
    if (__builtin_expect(size <= 8u, 1))
    {
        fast_text_end(obj, x86w_frame(fast_text_begin(obj), x86w_load_frame_heads[is_signed ? 1 : 0][size][dst & 15u], disp));
    }
    else
    {
        x86_load_wide(obj, dst, FREG_RBP, disp, size, is_signed);
    }
}

static inline __attribute__((always_inline)) void x86_load_based(FastObj* obj, uint32_t dst, uint32_t base, int32_t disp, uint32_t size, bool is_signed)
{
    fast_text_end(obj, x86w_load(fast_text_begin(obj), dst, base, disp, size, is_signed));
}

static inline __attribute__((always_inline)) void x86_load(FastObj* obj, uint32_t dst, uint32_t base, int32_t disp, uint32_t size, bool is_signed)
{
    if (__builtin_constant_p(base) && base == FREG_RBP)
    {
        x86_load_frame(obj, dst, disp, size, is_signed);
    }
    else
    {
        x86_load_based(obj, dst, base, disp, size, is_signed);
    }
}

// Store 1/2/4/8 bytes from src to [base + disp]: the frame's from its templates, as x86_load.
static inline __attribute__((always_inline)) void x86_store_frame(FastObj* obj, int32_t disp, uint32_t src, uint32_t size)
{
    if (__builtin_expect(size <= 8u, 1))
    {
        fast_text_end(obj, x86w_frame(fast_text_begin(obj), x86w_store_frame_heads[size][src & 15u], disp));
    }
    else
    {
        x86_store_wide(obj, FREG_RBP, disp, src, size);
    }
}

static inline __attribute__((always_inline)) void x86_store_based(FastObj* obj, uint32_t base, int32_t disp, uint32_t src, uint32_t size)
{
    fast_text_end(obj, x86w_store(fast_text_begin(obj), base, disp, src, size));
}

static inline __attribute__((always_inline)) void x86_store(FastObj* obj, uint32_t base, int32_t disp, uint32_t src, uint32_t size)
{
    if (__builtin_constant_p(base) && base == FREG_RBP)
    {
        x86_store_frame(obj, disp, src, size);
    }
    else
    {
        x86_store_based(obj, base, disp, src, size);
    }
}

// Store immediate into [base + disp] (size 1/2/4/8 where imm fits sign-extended imm32)
static inline __attribute__((always_inline)) void x86_store_imm(FastObj* obj, uint32_t base, int32_t disp, int32_t imm, uint32_t size)
{
    fast_text_end(obj, x86w_store_imm(fast_text_begin(obj), base, disp, imm, size));
}

// LEA dst, [base + disp]
static inline __attribute__((always_inline)) void x86_lea(FastObj* obj, uint32_t dst, uint32_t base, int32_t disp)
{
    fast_text_end(obj, x86w_lea(fast_text_begin(obj), dst, base, disp));
}

// LEA dst, [base + idx * (1<<scale) + disp]
static inline __attribute__((always_inline)) void x86_lea_sib(FastObj* obj, uint32_t dst, uint32_t base, uint32_t idx, uint32_t scale_log2, int32_t disp)
{
    x86_rex(obj, true, dst, idx, base, false);
    x86_u8(obj, 0x8du);
    x86_mem_sib(obj, dst, base, idx, scale_log2, disp);
}

// LEA dst, [rip + sym + addend] (or MOV dst, [rip + sym@REX_GOTPCRELX] for external/PIC symbols!)
static inline __attribute__((always_inline)) void x86_lea_sym(FastObj* obj, uint32_t dst, uint32_t sym_idx, int64_t addend)
{
    uint8_t* p = fast_text_begin(obj);
    fast_text_end(obj, x86w_lea_sym(obj, p, dst, sym_idx, addend));
}

// Integer ALU reg, reg: op_base = 0x01(ADD), 0x09(OR), 0x21(AND), 0x29(SUB), 0x31(XOR), 0x39(CMP), 0x85(TEST)
static inline __attribute__((always_inline)) void x86_alu_rr(FastObj* obj, bool w64, uint8_t op, uint32_t dst, uint32_t src)
{
    fast_text_end(obj, x86w_alu_rr(fast_text_begin(obj), w64, op, dst, src));
}

// 64-bit integer ALU with a memory source: OR, SBB, XOR and CMP use the register-destination encoding.
static inline __attribute__((always_inline)) void x86_alu_memory64(FastObj* obj, uint8_t opcode, uint32_t dst, uint32_t base, int32_t disp)
{
    const uint64_t head = x86w_rex_byte(true, dst, 0, base) | ((uint64_t)opcode << 8);
    fast_text_end(obj, x86w_op_mem(fast_text_begin(obj), head, 2u, dst, base, disp));
}

// Integer ALU reg, imm32 (ext: 0=ADD, 1=OR, 4=AND, 5=SUB, 6=XOR, 7=CMP)
static inline __attribute__((always_inline)) void x86_alu_ri(FastObj* obj, bool w64, uint8_t ext, uint32_t dst, int32_t imm)
{
    fast_text_end(obj, x86w_alu_ri(fast_text_begin(obj), w64, ext, dst, imm));
}

// IMUL dst, src
static inline __attribute__((always_inline)) void x86_imul_rr(FastObj* obj, bool w64, uint32_t dst, uint32_t src)
{
    fast_text_end(obj, x86w_imul_rr(fast_text_begin(obj), w64, dst, src));
}

// IMUL dst, src, imm32
static inline __attribute__((always_inline)) void x86_imul_rri(FastObj* obj, bool w64, uint32_t dst, uint32_t src, int32_t imm)
{
    fast_text_end(obj, x86w_imul_rri(fast_text_begin(obj), w64, dst, src, imm));
}

// Unary F7: ext=2(NOT), 3(NEG), 6(DIV), 7(IDIV)
static inline __attribute__((always_inline)) void x86_f7(FastObj* obj, bool w64, uint8_t ext, uint32_t reg)
{
    fast_text_end(obj, x86w_f7(fast_text_begin(obj), w64, ext, reg));
}

// Shift reg by imm8 or CL (ext: 4=SHL, 5=SHR, 7=SAR)
static inline __attribute__((always_inline)) void x86_shift_ri(FastObj* obj, bool w64, uint8_t ext, uint32_t reg, uint8_t count)
{
    fast_text_end(obj, x86w_shift_ri(fast_text_begin(obj), w64, ext, reg, count));
}

static inline __attribute__((always_inline)) void x86_shift_cl(FastObj* obj, bool w64, uint8_t ext, uint32_t reg)
{
    fast_text_end(obj, x86w_shift_cl(fast_text_begin(obj), w64, ext, reg));
}

// Double-precision 64-bit shifts for 128-bit integers: shld (0xA4) / shrd (0xAC) dst, src, imm8
static inline __attribute__((always_inline)) void x86_shld_ri(FastObj* obj, uint32_t dst, uint32_t src, uint8_t count)
{
    x86_rex(obj, true, src, 0, dst, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0xa4u);
    x86_u8(obj, (uint8_t)(0xc0u | ((src & 7u) << 3) | (dst & 7u)));
    x86_u8(obj, count);
}

static inline __attribute__((always_inline)) void x86_shrd_ri(FastObj* obj, uint32_t dst, uint32_t src, uint8_t count)
{
    x86_rex(obj, true, src, 0, dst, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0xacu);
    x86_u8(obj, (uint8_t)(0xc0u | ((src & 7u) << 3) | (dst & 7u)));
    x86_u8(obj, count);
}

// Sign / zero extend register in-place (dst = ext(src))
static inline __attribute__((always_inline)) void x86_extend(FastObj* obj, uint32_t dst, uint32_t src, uint32_t from_size, bool is_signed)
{
    fast_text_end(obj, x86w_extend(fast_text_begin(obj), dst, src, from_size, is_signed));
}

// setcc r8 + movzx r32, r8
static inline __attribute__((always_inline)) void x86_setcc_zext(FastObj* obj, uint32_t cc, uint32_t dst)
{
    fast_text_end(obj, x86w_setcc_zext(fast_text_begin(obj), cc, dst));
}

// SSE2 scalar float/double instructions (is_double: true -> F2 prefix, false -> F3 prefix)
static inline __attribute__((always_inline)) void x86_sse_rr(FastObj* obj, bool is_double, uint8_t op, uint32_t dst, uint32_t src)
{
    fast_text_end(obj, x86w_sse_rr(fast_text_begin(obj), is_double, op, dst, src));
}

static inline __attribute__((always_inline)) void x86_sse_load(FastObj* obj, bool is_double, uint32_t xmm, uint32_t base, int32_t disp)
{
    fast_text_end(obj, x86w_sse_mem(fast_text_begin(obj), is_double, 0x10u, xmm, base, disp));
}

static inline __attribute__((always_inline)) void x86_sse_store(FastObj* obj, bool is_double, uint32_t base, int32_t disp, uint32_t xmm)
{
    fast_text_end(obj, x86w_sse_mem(fast_text_begin(obj), is_double, 0x11u, xmm, base, disp));
}

static inline __attribute__((always_inline)) void x86_ucomis(FastObj* obj, bool is_double, uint32_t lhs, uint32_t rhs)
{
    if (is_double) { x86_u8(obj, 0x66u); }
    x86_rex(obj, false, lhs, 0, rhs, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x2eu);
    x86_u8(obj, (uint8_t)(0xc0u | ((lhs & 7u) << 3) | (rhs & 7u)));
}

// cvtsi2sd/ss xmm, gpr (w64=true for 64-bit int, false for 32-bit int)
static inline __attribute__((always_inline)) void x86_cvtsi2fp(FastObj* obj, bool is_double, bool w64, uint32_t xmm, uint32_t gpr)
{
    x86_u8(obj, is_double ? 0xf2u : 0xf3u);
    x86_rex(obj, w64, xmm, 0, gpr, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x2au);
    x86_u8(obj, (uint8_t)(0xc0u | ((xmm & 7u) << 3) | (gpr & 7u)));
}

// cvttsd/ss2si gpr, xmm (w64=true for 64-bit int, false for 32-bit int)
static inline __attribute__((always_inline)) void x86_cvttfp2si(FastObj* obj, bool is_double, bool w64, uint32_t gpr, uint32_t xmm)
{
    x86_u8(obj, is_double ? 0xf2u : 0xf3u);
    x86_rex(obj, w64, gpr, 0, xmm, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x2cu);
    x86_u8(obj, (uint8_t)(0xc0u | ((gpr & 7u) << 3) | (xmm & 7u)));
}

// movq/movd xmm, gpr (to_xmm=true -> 66 0F 6E; to_xmm=false -> 66 0F 7E)
static inline __attribute__((always_inline)) void x86_mov_xmm_gpr(FastObj* obj, bool w64, bool to_xmm, uint32_t xmm, uint32_t gpr)
{
    x86_u8(obj, 0x66u);
    x86_rex(obj, w64, xmm, 0, gpr, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, to_xmm ? 0x6eu : 0x7eu);
    x86_u8(obj, (uint8_t)(0xc0u | ((xmm & 7u) << 3) | (gpr & 7u)));
}

// Call direct symbol (PLT32) or indirect register
static inline __attribute__((always_inline)) void x86_call_sym(FastObj* obj, uint32_t sym_idx)
{
    uint8_t* p = fast_text_begin(obj);
    fast_text_end(obj, x86w_call_sym(obj, p, sym_idx));
}

static inline __attribute__((always_inline)) void x86_call_reg(FastObj* obj, uint32_t reg)
{
    fast_text_end(obj, x86w_rr(fast_text_begin(obj), false, 0xffu, 1u, 2u, reg, false));
}

static inline __attribute__((always_inline)) void x86_jmp_reg(FastObj* obj, uint32_t reg)
{
    fast_text_end(obj, x86w_rr(fast_text_begin(obj), false, 0xffu, 1u, 4u, reg, false));
}

static inline __attribute__((always_inline)) void x86_ret(FastObj* obj) { x86_u8(obj, 0xc3u); }
static inline __attribute__((always_inline)) void x86_leave(FastObj* obj) { x86_u8(obj, 0xc9u); }
static inline __attribute__((always_inline)) void x86_cdq(FastObj* obj) { x86_u8(obj, 0x99u); }
static inline __attribute__((always_inline)) void x86_cqo(FastObj* obj) { x86_u16(obj, 0x9948u); }
static inline __attribute__((always_inline)) void x86_rep_movsb(FastObj* obj) { x86_u16(obj, 0xa4f3u); }
static inline __attribute__((always_inline)) void x86_rep_stosb(FastObj* obj) { x86_u16(obj, 0xaaf3u); }
static inline __attribute__((always_inline)) void x86_ud2(FastObj* obj) { x86_u16(obj, 0x0b0fu); }

// movsxd dst64, dword [base + idx*4] (for dense switch jump tables!)
static inline __attribute__((always_inline)) void x86_movsxd_sib4(FastObj* obj, uint32_t dst, uint32_t base, uint32_t idx)
{
    x86_rex(obj, true, dst, idx, base, false);
    x86_u8(obj, 0x63u);
    x86_mem_sib(obj, dst, base, idx, 2u, 0);
}

// SSE conversions float <-> double, zeroing, RIP-relative load & sign-flip XOR
static inline __attribute__((always_inline)) void x86_cvtss2sd(FastObj* obj, uint32_t dst, uint32_t src)
{
    x86_u8(obj, 0xf3u);
    x86_rex(obj, false, dst, 0, src, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x5au);
    x86_u8(obj, (uint8_t)(0xc0u | ((dst & 7u) << 3) | (src & 7u)));
}

static inline __attribute__((always_inline)) void x86_cvtsd2ss(FastObj* obj, uint32_t dst, uint32_t src)
{
    x86_u8(obj, 0xf2u);
    x86_rex(obj, false, dst, 0, src, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x5au);
    x86_u8(obj, (uint8_t)(0xc0u | ((dst & 7u) << 3) | (src & 7u)));
}

static inline __attribute__((always_inline)) void x86_sse_zero(FastObj* obj, uint32_t xmm)
{
    x86_rex(obj, false, xmm, 0, xmm, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x57u); // xorps xmm, xmm (zero-idiom!)
    x86_u8(obj, (uint8_t)(0xc0u | ((xmm & 7u) << 3) | (xmm & 7u)));
}

static inline __attribute__((always_inline)) void x86_sse_load_rip(FastObj* obj, bool is_double, uint32_t xmm, uint32_t sym_idx, int64_t addend)
{
    x86_u8(obj, is_double ? 0xf2u : 0xf3u);
    x86_rex(obj, false, xmm, 0, 0, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x10u);
    x86_mem_rip(obj, xmm, sym_idx, R_X86_64_PC32, addend);
}

static inline __attribute__((always_inline)) void x86_sse_xor_rip(FastObj* obj, bool is_double, uint32_t xmm, uint32_t sym_idx, int64_t addend)
{
    if (is_double) { x86_u8(obj, 0x66u); }
    x86_rex(obj, false, xmm, 0, 0, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0x57u); // xorpd / xorps xmm, [rip + disp]
    x86_mem_rip(obj, xmm, sym_idx, R_X86_64_PC32, addend);
}

// Bit-scan & byte-swap instructions for __builtin_clz/ctz/bswap/popcount
static inline __attribute__((always_inline)) void x86_bsr(FastObj* obj, bool w64, uint32_t dst, uint32_t src)
{
    x86_rex(obj, w64, dst, 0, src, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0xbdu);
    x86_u8(obj, (uint8_t)(0xc0u | ((dst & 7u) << 3) | (src & 7u)));
}

static inline __attribute__((always_inline)) void x86_bsf(FastObj* obj, bool w64, uint32_t dst, uint32_t src)
{
    x86_rex(obj, w64, dst, 0, src, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0xbcu);
    x86_u8(obj, (uint8_t)(0xc0u | ((dst & 7u) << 3) | (src & 7u)));
}

static inline __attribute__((always_inline)) void x86_bswap(FastObj* obj, bool w64, uint32_t reg)
{
    x86_rex(obj, w64, 0, 0, reg, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, (uint8_t)(0xc8u + (reg & 7u)));
}

static inline __attribute__((always_inline)) void x86_popcnt(FastObj* obj, bool w64, uint32_t dst, uint32_t src)
{
    x86_u8(obj, 0xf3u);
    x86_rex(obj, w64, dst, 0, src, false);
    x86_u8(obj, 0x0fu);
    x86_u8(obj, 0xb8u);
    x86_u8(obj, (uint8_t)(0xc0u | ((dst & 7u) << 3) | (src & 7u)));
}

// test r8, r8 (e.g. test al, al in variadic prologue)
static inline __attribute__((always_inline)) void x86_test_r8(FastObj* obj, uint32_t reg)
{
    x86_rex(obj, false, reg, 0, reg, reg >= 4u && reg <= 7u);
    x86_u8(obj, 0x84u);
    x86_u8(obj, (uint8_t)(0xc0u | ((reg & 7u) << 3) | (reg & 7u)));
}

// Labels and jumps (per-function)
static inline uint32_t fast_label_new(FastObj* obj)
{
    uint32_t id = 0;
    if (__builtin_expect(obj->label_count < obj->label_cap, 1))
    {
        id = obj->label_count++;
        obj->labels[id] = UINT32_MAX;
    }
    else
    {
        obj->overflow = true;
    }
    return id;
}

static inline void fast_label_bind(FastObj* obj, uint32_t id)
{
    if (id < obj->label_count)
    {
        obj->labels[id] = fast_text_offset(obj, obj->text_at);
    }
}

static inline __attribute__((always_inline)) void x86_jmp_label(FastObj* obj, uint32_t label_id)
{
    uint8_t* p = fast_text_begin(obj);
    fast_text_end(obj, x86w_jmp_label(obj, p, label_id));
}

// Switch dispatch follows its case bodies, so their displacements are already known.
static inline __attribute__((always_inline)) void x86_jcc_offset(FastObj* obj, uint32_t cc, uint32_t target)
{
    uint8_t* p = fast_text_begin(obj);
    const uint32_t displacement = target - fast_text_offset(obj, p + 6);
    const uint64_t word = 0x0fu | ((uint64_t)(0x80u + (cc & 0xfu)) << 8) | ((uint64_t)displacement << 16);
    fast_text_end(obj, x86w_word(p, word, 6u));
}

static inline __attribute__((always_inline)) void x86_jcc_label(FastObj* obj, uint32_t cc, uint32_t label_id)
{
    uint8_t* p = fast_text_begin(obj);
    fast_text_end(obj, x86w_jcc_label(obj, p, cc, label_id));
}

static void fast_obj_patch_func_jumps(FastObj* obj)
{
    uint8_t* const text = obj->text.data;
    const uint32_t* const labels = obj->labels;
    const FastJumpFixup* const fixups = obj->fixups;
    const uint32_t count = obj->fixup_count;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t target = labels[fixups[i].label_id];
        if (__builtin_expect(target == UINT32_MAX, 0))
        {
            obj->overflow = true;
            break;
        }
        const int32_t rel = (int32_t)(target - (fixups[i].patch_off + 4u));
        memcpy(text + fixups[i].patch_off, &rel, 4);
    }
    obj->label_count = 0;
    obj->fixup_count = 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The join (#3703, step 5): a fragment's allocations, strings, text, unwind records, symbols and relocations placed in
// the image. A fragment is whatever a sink took between two cuts: one function, or a whole unit's file scope and
// bodies where one sink took them in order, and the join's loops are over the fragment's items, with nothing a
// function costs but its own items.

// The sink's allocations [BEGIN, END) placed in the image's sections in their order, each at its alignment from where
// its section stands (and the section's alignment raised to it), its bytes copied where the sink's buffer isn't the
// image's own. A cached constant the unit has already is dropped, and takes the unit's place.
static __attribute__((noinline)) void fast_join_allocs(FastImage* image, FastObj* sink, uint32_t begin, uint32_t end)
{
    FastAlloc* const allocs = sink->allocs;
    uint32_t bad = 0;
    for (uint32_t i = begin; i < end; i += 1)
    {
        FastAlloc* a = allocs + i;
        const uint32_t align = a->align;
        const uint32_t cached = a->cached;
        if (cached != 0 && image->cached[cached - 1u] != UINT32_MAX)
        {
            a->placed = image->cached[cached - 1u];
            // An attached sink is the unit's only one, and its copy the unit's first.
            bad |= (uint32_t)sink->attached;
        }
        else if (a->section == FSEC_BSS)
        {
            const uint64_t mask = (uint64_t)align - 1u;
            const uint64_t aligned = (image->bss_size + mask) & ~mask;
            a->placed = (uint32_t)aligned;
            image->bss_size = aligned + a->size;
            if (align > image->bss_align) { image->bss_align = align; }
        }
        else if (a->section == FSEC_RODATA || a->section == FSEC_DATA || a->section == FSEC_DATA_REL_RO)
        {
            FastByteBuf* out = a->section == FSEC_DATA ? &image->data : a->section == FSEC_RODATA ? &image->rodata : &image->data_rel_ro;
            const FastByteBuf* in = a->section == FSEC_DATA ? &sink->data : a->section == FSEC_RODATA ? &sink->rodata : &sink->data_rel_ro;
            uint32_t* out_align = a->section == FSEC_DATA ? &image->data_align : a->section == FSEC_RODATA ? &image->rodata_align : &image->data_rel_ro_align;
            const uint32_t mask = align - 1u;
            const uint32_t aligned = (out->len + mask) & ~mask;
            if ((uint64_t)aligned + a->size <= out->cap)
            {
                if (out->data != in->data)
                {
                    memset(out->data + out->len, 0, aligned - out->len);
                    memcpy(out->data + aligned, in->data + a->offset, a->size);
                }
                else
                {
                    // In place: the sink put it where the image has it.
                    bad |= (uint32_t)(aligned != a->offset);
                }
                a->placed = aligned;
                out->len = aligned + a->size;
                if (align > *out_align) { *out_align = align; }
                if (cached != 0) { image->cached[cached - 1u] = aligned; }
            }
            else
            {
                bad = 1u;
            }
        }
        else
        {
            bad = 1u;
        }
    }
    if (bad != 0) { image->overflow = true; }
}

// A part of the image's text that starts at the first function of the sink's text [BEGIN, END), which doesn't follow
// the image's last part: at the next 16-byte boundary of both. Null, and the image overflows, without room for one.
static __attribute__((noinline)) FastTextPart* fast_join_part(FastImage* image, const FastObj* sink, uint32_t begin, uint32_t end)
{
    FastTextPart* part = NULL;
    if (image->part_count == image->part_cap)
    {
        const uint32_t grown = image->part_cap * 2u;
        FastTextPart* parts = (FastTextPart*)fast_arena_alloc(image->arena, (uint64_t)grown * sizeof(FastTextPart), 64);
        if (parts != NULL)
        {
            memcpy(parts, image->parts, (uint64_t)image->part_count * sizeof(FastTextPart));
            image->parts = parts;
            image->part_cap = grown;
        }
    }
    const uint32_t start = (begin + 15u) & ~15u;
    if (image->part_count < image->part_cap && start <= end)
    {
        part = image->parts + image->part_count++;
        *part = (FastTextPart){ .bytes = sink->text.data + start, .start = start, .length = 0, .offset = (image->text_len + 15u) & ~15u };
        image->part_text = sink->text.data;
    }
    else
    {
        image->overflow = true;
    }
    return part;
}

// COUNT relocations from SRC to DST (the same place, where the sink's buffer is the image's): each one's symbol the
// image's and its addend moved as the join mapped the sink's symbol (MAP: a FastSymMap as a word, the symbol below
// the addend's gain), and its place moved by MOVED. Returns the mapped symbols' bits, BUSTER_FOBJ_UNMAPPED's among
// them where one had no image symbol.
//
// One relocation at a time: its symbol's map entry is a load by an index the relocation holds, and Zen 5's gathers
// cost more than the scalar loads they replace (a zmm vpgatherdd is 64 µops, one every 12.6 cycles:
// docs/coding-style.md, "SIMD and Zen 5"). What is left of a relocation is three stores.
static inline __attribute__((always_inline)) uint64_t fast_join_relas_moved(Elf64_Rela* dst, const Elf64_Rela* src, uint32_t count, const FastSymMap* map,
                                                                            uint64_t moved)
{
    uint64_t seen = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint64_t info = src[i].r_info;
        uint64_t target;
        memcpy(&target, map + (info >> 32), sizeof(target));
        seen |= target;
        dst[i].r_offset = src[i].r_offset + moved;
        dst[i].r_info = (target << 32) | (uint32_t)info;
        dst[i].r_addend = src[i].r_addend + ((int64_t)target >> 32);
    }
    return seen;
}

// The sink's relocations [BEGIN, END) of a data section SEC, IN, after OUT's: as fast_join_relas_moved, each one's
// place moved with the allocation of [ALLOC_BEGIN, ALLOC_END) it lies in. A section's relocations come in its
// allocations' order, so the search goes on from the last one's allocation.
static __attribute__((noinline)) void fast_join_data_relas(FastImage* image, const FastObj* sink, FastRelaBuf* out, const FastRelaBuf* in, uint32_t begin,
                                                           uint32_t end, FastSecId sec, uint32_t alloc_begin, uint32_t alloc_end)
{
    const uint32_t count = end - begin;
    if ((uint64_t)out->count + count <= out->cap)
    {
        const Elf64_Rela* const src = in->data + begin;
        Elf64_Rela* const dst = out->data + out->count;
        const FastSymMap* const map = sink->sym_map;
        const FastAlloc* const allocs = sink->allocs;
        const uint32_t span = alloc_end - alloc_begin;
        uint32_t cursor = alloc_begin;
        uint64_t seen = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint64_t at = src[i].r_offset;
            uint32_t scanned = 0;
            while (scanned < span && !(allocs[cursor].section == (uint8_t)sec && at - allocs[cursor].offset < allocs[cursor].size))
            {
                cursor = cursor + 1u == alloc_end ? alloc_begin : cursor + 1u;
                scanned += 1u;
            }
            const uint32_t found = (uint32_t)(scanned < span);
            const uint64_t moved = found != 0 ? (uint64_t)allocs[cursor].placed - allocs[cursor].offset : 0u;
            seen |= fast_join_relas_moved(dst + i, src + i, 1u, map, moved) | ((uint64_t)(found ^ 1u) << 31);
        }
        if ((seen & BUSTER_FOBJ_UNMAPPED) != 0) { image->overflow = true; }
        out->count += count;
    }
    else
    {
        image->overflow = true;
    }
}

// What the join asks its caller for: the image's symbol of a sink's SYMBOL that stands for a file-scope symbol, a
// static local or a body's own declaration (KIND, PAYLOAD: BUSTER_FOBJ_FILE, BUSTER_FOBJ_STATIC, BUSTER_FOBJ_NAMED),
// made in IMAGE where it is the first to stand for it. The join calls it for a fragment's new symbols in the order
// the sink made them.
typedef uint32_t FastJoinSymbol(void* context, FastImage* image, uint32_t kind, uint32_t payload, const FastObjSym* symbol);

// The join: the sink's fragment between BEGIN and END placed in the image after every fragment joined before it,
// which must be every fragment before it in the unit's order. Its allocations, strings, code and unwind records are
// placed; each symbol the sink made in it gets the image's (the caller's for a file-scope symbol or a static local; an
// anchor's is its section's, at its allocation's place); the symbols it defined get their places; and its
// relocations are rewritten to all of that.
static void fast_join(FastImage* image, FastObj* sink, const FastCut* begin, const FastCut* end, FastJoinSymbol* symbol, void* context)
{
    const FastObjSym* const syms = sink->syms;
    FastSymMap* const map = sink->sym_map;
    const FastAlloc* const allocs = sink->allocs;
    uint32_t bad = (uint32_t)sink->overflow;
    const bool data = end->allocs != begin->allocs;
    if (data) { fast_join_allocs(image, sink, begin->allocs, end->allocs); }

    // The strings, byte-aligned, after the image's: they move together.
    {
        const uint32_t length = end->rodata_str - begin->rodata_str;
        const uint32_t at = image->rodata_str.len;
        if ((uint64_t)at + length <= image->rodata_str.cap)
        {
            if (image->rodata_str.data != sink->rodata_str.data)
            {
                memcpy(image->rodata_str.data + at, sink->rodata_str.data + begin->rodata_str, length);
            }
            image->rodata_str.len = at + length;
        }
        else
        {
            bad = 1u;
        }
        map[sink->sec_sym_rodata_str].add = (int32_t)(at - begin->rodata_str);
    }

    // The text, a fragment's functions each after its nops to a 16-byte boundary: the image's last part goes on where
    // the fragment follows it in the sink, and a part of its own starts at the fragment's first function otherwise.
    // A fragment without code moves none.
    int32_t text_delta = 0;
    if (end->text != begin->text)
    {
        FastTextPart* last = image->part_count != 0 ? image->parts + (image->part_count - 1u) : NULL;
        if (last == NULL || image->part_text != sink->text.data || last->start + last->length != begin->text)
        {
            last = fast_join_part(image, sink, begin->text, end->text);
        }
        if (last != NULL)
        {
            last->length = end->text - last->start;
            image->text_len = last->offset + last->length;
            text_delta = (int32_t)(last->offset - last->start);
        }
    }
    map[sink->sec_sym_text].add = text_delta;

    // The unwind records after the image's, eight at a time, their starts moved by the text's distance.
    {
        const uint32_t count = end->fdes - begin->fdes;
        if ((uint64_t)image->fde_count + count <= image->fde_cap)
        {
            const FastFuncFDE* in = sink->fdes + begin->fdes;
            FastFuncFDE* out = image->fdes + image->fde_count;
            const __m512i moved = _mm512_set1_epi64((int64_t)(uint64_t)(uint32_t)text_delta);
            for (uint32_t i = 0; i < count; i += 8u)
            {
                // (BZHI reads its index's low byte: the records left are clamped to a vector's eight first.)
                const uint32_t left = count - i;
                const __mmask8 lanes = (__mmask8)_bzhi_u32(0xffu, left < 8u ? left : 8u);
                _mm512_mask_storeu_epi64(out + i, lanes, _mm512_add_epi32(_mm512_maskz_loadu_epi64(lanes, in + i), moved));
            }
            image->fde_count += count;
        }
        else
        {
            bad = 1u;
        }
    }

    // The symbols the sink made in the fragment, in the order it made them, which is the image's.
    for (uint32_t i = begin->syms; i < end->syms; i += 1)
    {
        const FastObjSym* ls = syms + i;
        const uint32_t kind = ls->name_off >> BUSTER_FOBJ_KIND_SHIFT;
        if (kind == BUSTER_FOBJ_ANCHOR)
        {
            const FastAlloc* a = allocs + (ls->alloc - 1u);
            const uint32_t section_sym = a->section == FSEC_RODATA ? sink->sec_sym_rodata : a->section == FSEC_DATA ? sink->sec_sym_data :
                                         a->section == FSEC_DATA_REL_RO ? sink->sec_sym_data_rel_ro : sink->sec_sym_bss;
            map[i] = (FastSymMap){ .sym = section_sym, .add = (int32_t)(a->placed + ((uint32_t)ls->value - a->offset)) };
        }
        else
        {
            map[i] = (FastSymMap){ .sym = symbol(context, image, kind, ls->name_off & BUSTER_FOBJ_PAYLOAD, ls) };
        }
    }

    // The symbols the fragment defined: their places in the image.
    const uint32_t* const defines = sink->defines;
    const uint32_t image_syms = image->sym_count;
    for (uint32_t i = begin->defines; i < end->defines; i += 1)
    {
        const uint32_t index = defines[i];
        const FastObjSym defined = syms[index];
        const uint32_t target = map[index].sym;
        const uint32_t kind = defined.name_off >> BUSTER_FOBJ_KIND_SHIFT;
        if (target != 0 && target < image_syms && kind != BUSTER_FOBJ_ANCHOR)
        {
            FastObjSym* out = image->syms + target;
            const uint32_t moved = defined.alloc != 0 ? allocs[defined.alloc - 1u].placed - allocs[defined.alloc - 1u].offset : (uint32_t)text_delta;
            out->section = defined.section;
            out->value = (uint32_t)defined.value + moved;
            out->size = defined.size;
            out->defined = 1u;
        }
        else
        {
            bad = 1u;
        }
    }

    // The relocations: the text's move with it, and a data section's each with its allocation.
    {
        const uint32_t count = end->rela_text - begin->rela_text;
        if ((uint64_t)image->rela_text.count + count <= image->rela_text.cap)
        {
            const uint64_t seen = fast_join_relas_moved(image->rela_text.data + image->rela_text.count, sink->rela_text.data + begin->rela_text, count, map,
                                                        (uint64_t)(int64_t)text_delta);
            bad |= (uint32_t)((seen & BUSTER_FOBJ_UNMAPPED) != 0);
            image->rela_text.count += count;
        }
        else
        {
            bad = 1u;
        }
    }
    if (data)
    {
        fast_join_data_relas(image, sink, &image->rela_rodata, &sink->rela_rodata, begin->rela_rodata, end->rela_rodata, FSEC_RODATA, begin->allocs, end->allocs);
        fast_join_data_relas(image, sink, &image->rela_data, &sink->rela_data, begin->rela_data, end->rela_data, FSEC_DATA, begin->allocs, end->allocs);
        fast_join_data_relas(image, sink, &image->rela_data_rel_ro, &sink->rela_data_rel_ro, begin->rela_data_rel_ro, end->rela_data_rel_ro, FSEC_DATA_REL_RO,
                             begin->allocs, end->allocs);
    }
    else
    {
        // A data section's relocation lies in an allocation.
        bad |= (uint32_t)(end->rela_rodata != begin->rela_rodata) | (uint32_t)(end->rela_data != begin->rela_data) |
               (uint32_t)(end->rela_data_rel_ro != begin->rela_data_rel_ro);
    }
    if (bad != 0) { image->overflow = true; }
}

// ---------------------------------------------------------------------------------------------------------------------
// Build .eh_frame (standard SysV AMD64 CIE + 24-byte FDE per function) and write complete ELF64 .o via writev()

static void fast_image_add_rela(FastImage* image, FastRelaBuf* rb, uint64_t offset, uint32_t sym_idx, uint32_t rtype, int64_t addend)
{
    if (rb->count < rb->cap)
    {
        rb->data[rb->count++] = (Elf64_Rela){
            .r_offset = offset,
            .r_info = ELF64_R_INFO((uint64_t)sym_idx, (uint64_t)rtype),
            .r_addend = addend,
        };
    }
    else
    {
        image->overflow = true;
    }
}

static void fast_image_build_eh_frame(FastImage* image)
{
    if (!image->unwind_tables || image->fde_count == 0)
    {
        return;
    }
    // Standard 24-byte CIE for x86-64:
    //   length=20 (4B), cie_id=0 (4B), version=1 (1B), aug="zR\0" (3B),
    //   code_align=1 (1B), data_align=-8 (0x78, 1B), ret_reg=16 (1B),
    //   aug_len=1 (1B), fde_enc=0x1b (DW_EH_PE_pcrel|DW_EH_PE_sdata4, 1B),
    //   DW_CFA_def_cfa(rsp=7, 8): 0x0c 0x07 0x08 (3B),
    //   DW_CFA_offset(rip=16, -8 -> 1): 0x90 0x01 (2B),
    //   nop padding (2B): 0x00 0x00
    static const uint8_t cie[24] = {
        0x14, 0x00, 0x00, 0x00, // length = 20
        0x00, 0x00, 0x00, 0x00, // CIE_id = 0
        0x01,                   // version = 1
        'z', 'R', 0x00,         // augmentation = "zR"
        0x01,                   // code_alignment_factor = 1
        0x78,                   // data_alignment_factor = -8 (SLEB128)
        0x10,                   // return_address_register = 16 (rip)
        0x01, 0x1b,             // aug_data: len=1, encoding=pcrel|sdata4
        0x0c, 0x07, 0x08,       // DW_CFA_def_cfa: r7 (rsp) ofs 8
        0x90, 0x01,             // DW_CFA_offset: r16 (rip) at cfa-8
        0x00, 0x00,             // DW_CFA_nop x2
    };
    const uint64_t total_eh = 24u + (uint64_t)image->fde_count * 32u;
    if (total_eh > image->eh_frame.cap)
    {
        image->overflow = true;
        return;
    }
    memcpy(image->eh_frame.data, cie, 24u);
    uint32_t eh_off = 24u;
    const uint32_t text_sym = 1u;

    for (uint32_t i = 0; i < image->fde_count; i += 1)
    {
        // 32-byte FDE for `push rbp (1B); mov rbp, rsp (3B)`:
        //   length=28 (4B), cie_ptr=eh_off+4 (4B), pc_begin=0 (4B + R_X86_64_PC32), pc_range=size (4B),
        //   aug_len=0 (1B), DW_CFA_advance_loc(1)=0x41, DW_CFA_def_cfa_offset(16)=0x0e 0x10,
        //   DW_CFA_offset(rbp=6, 2)=0x86 0x02, DW_CFA_advance_loc(3)=0x43, DW_CFA_def_cfa_register(rbp=6)=0x0d 0x06,
        //   7B nop padding to 8-byte alignment.
        uint8_t* f = image->eh_frame.data + eh_off;
        const uint32_t fde_len = 28u;
        const uint32_t cie_ptr = eh_off + 4u;
        const uint32_t pc_range = image->fdes[i].text_size;
        memcpy(f + 0, &fde_len, 4);
        memcpy(f + 4, &cie_ptr, 4);
        memset(f + 8, 0, 4);
        memcpy(f + 12, &pc_range, 4);
        f[16] = 0x00u; // aug len = 0
        f[17] = 0x41u; // advance_loc 1 (after push rbp)
        f[18] = 0x0eu; f[19] = 0x10u; // def_cfa_offset 16
        f[20] = 0x86u; f[21] = 0x02u; // offset r6 (rbp) at cfa-16
        f[22] = 0x43u; // advance_loc 3 (after mov rbp, rsp)
        f[23] = 0x0du; f[24] = 0x06u; // def_cfa_register r6 (rbp)
        memset(f + 25, 0, 7u);
        fast_image_add_rela(image, &image->rela_eh_frame, eh_off + 8u, text_sym, R_X86_64_PC32, (int64_t)image->fdes[i].text_off);
        eh_off += 32u;
    }
    image->eh_frame.len = eh_off;
}

static void fast_image_remap_relas(FastRelaBuf* rb, const FastObjSym* syms)
{
    Elf64_Rela* const relas = rb->data;
    const uint32_t n = rb->count;
    for (uint32_t i = 0; i < n; i += 1)
    {
        const uint32_t old_sym = (uint32_t)ELF64_R_SYM(relas[i].r_info);
        const uint32_t rtype = (uint32_t)ELF64_R_TYPE(relas[i].r_info);
        relas[i].r_info = ELF64_R_INFO((uint64_t)syms[old_sym].final_idx, (uint64_t)rtype);
    }
}

// The most buffers one writev takes (IOV_MAX, which Linux fixes at 1024).
#define BUSTER_FIMAGE_WRITE_BUFFERS 1024u

static bool fast_image_write_elf(FastImage* image, const char* path)
{
    if (image->overflow)
    {
        return false;
    }
    fast_image_build_eh_frame(image);
    if (image->overflow)
    {
        return false;
    }

    // Build final ELF64 .symtab with all STB_LOCAL symbols first, then STB_GLOBAL / STB_WEAK!
    Elf64_Sym* elf_syms = (Elf64_Sym*)fast_arena_alloc(image->arena, (uint64_t)image->sym_count * sizeof(Elf64_Sym), 8);
    // The header, each section's padding and bytes, the text's parts with the nops before each, and the section table.
    const uint32_t iov_cap = 64u + image->part_count * 2u;
    struct iovec* iov = (struct iovec*)fast_arena_alloc(image->arena, (uint64_t)iov_cap * sizeof(struct iovec), 8);
    if (elf_syms == NULL || iov == NULL)
    {
        return false;
    }
    elf_syms[0] = (Elf64_Sym){ 0 };
    image->syms[0].final_idx = 0;
    uint32_t out_idx = 1u;

    // Pass 1: locals
    for (uint32_t i = 1u; i < image->sym_count; i += 1)
    {
        if (image->syms[i].binding == STB_LOCAL)
        {
            image->syms[i].final_idx = out_idx;
            elf_syms[out_idx++] = (Elf64_Sym){
                .st_name = image->syms[i].name_off,
                .st_info = ELF64_ST_INFO(image->syms[i].binding, image->syms[i].type),
                .st_other = image->syms[i].visibility,
                .st_shndx = (uint16_t)image->syms[i].section,
                .st_value = image->syms[i].value,
                .st_size = image->syms[i].size,
            };
        }
    }
    const uint32_t first_global = out_idx;

    // Pass 2: globals & weaks
    for (uint32_t i = 1u; i < image->sym_count; i += 1)
    {
        if (image->syms[i].binding != STB_LOCAL)
        {
            image->syms[i].final_idx = out_idx;
            elf_syms[out_idx++] = (Elf64_Sym){
                .st_name = image->syms[i].name_off,
                .st_info = ELF64_ST_INFO(image->syms[i].binding, image->syms[i].type),
                .st_other = image->syms[i].visibility,
                .st_shndx = (uint16_t)image->syms[i].section,
                .st_value = image->syms[i].value,
                .st_size = image->syms[i].size,
            };
        }
    }

    // Remap all relocation symbol indices to final ELF .symtab indices!
    fast_image_remap_relas(&image->rela_text, image->syms);
    fast_image_remap_relas(&image->rela_rodata, image->syms);
    fast_image_remap_relas(&image->rela_data, image->syms);
    fast_image_remap_relas(&image->rela_data_rel_ro, image->syms);
    fast_image_remap_relas(&image->rela_eh_frame, image->syms);

    // Fixed section header string table
    static const char shstrtab[] =
        "\0"                        // 0
        ".text\0"                   // 1
        ".rela.text\0"              // 7
        ".rodata\0"                 // 18
        ".rela.rodata\0"            // 26
        ".rodata.str1.1\0"          // 39
        ".data\0"                   // 54
        ".rela.data\0"              // 60
        ".data.rel.ro\0"            // 71
        ".rela.data.rel.ro\0"       // 84
        ".bss\0"                    // 102
        ".eh_frame\0"               // 107
        ".rela.eh_frame\0"          // 117
        ".note.GNU-stack\0"         // 132
        ".comment\0"                // 148
        ".symtab\0"                 // 157
        ".strtab\0"                 // 165
        ".shstrtab\0";              // 173
    static const char comment_str[] = "buster direct";
    static const uint8_t zero_pad_16[16] = { 0 };
    static const uint8_t nop_pad_16[16] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };

    // A section's padding is less than its alignment, and the nops before a text part less than the text's: past 16
    // bytes (an _Alignas(64) object, an aligned(32) function) they come from buffers of the arena as long as the widest.
    uint64_t pad_max = image->text_align;
    pad_max = image->rodata_align > pad_max ? image->rodata_align : pad_max;
    pad_max = image->data_align > pad_max ? image->data_align : pad_max;
    pad_max = image->data_rel_ro_align > pad_max ? image->data_rel_ro_align : pad_max;
    const uint8_t* zero_pad = zero_pad_16;
    const uint8_t* nop_pad = nop_pad_16;
    if (pad_max > sizeof(zero_pad_16))
    {
        uint8_t* zeros = (uint8_t*)fast_arena_alloc(image->arena, pad_max, 64);
        uint8_t* nops = (uint8_t*)fast_arena_alloc(image->arena, pad_max, 64);
        if (zeros == NULL || nops == NULL)
        {
            return false;
        }
        memset(zeros, 0, pad_max);
        memset(nops, 0x90, pad_max);
        zero_pad = zeros;
        nop_pad = nops;
    }

    // Layout all sections into file offsets and an iovec array for a single writev()!
    Elf64_Shdr shdrs[FSEC_COUNT];
    memset(shdrs, 0, sizeof(shdrs));

    uint32_t iov_n = 0;

    Elf64_Ehdr ehdr;
    memset(&ehdr, 0, sizeof(ehdr));
    ehdr.e_ident[EI_MAG0] = ELFMAG0;
    ehdr.e_ident[EI_MAG1] = ELFMAG1;
    ehdr.e_ident[EI_MAG2] = ELFMAG2;
    ehdr.e_ident[EI_MAG3] = ELFMAG3;
    ehdr.e_ident[EI_CLASS] = ELFCLASS64;
    ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
    ehdr.e_ident[EI_VERSION] = EV_CURRENT;
    ehdr.e_ident[EI_OSABI] = ELFOSABI_NONE;
    ehdr.e_type = ET_REL;
    ehdr.e_machine = EM_X86_64;
    ehdr.e_version = EV_CURRENT;
    ehdr.e_ehsize = sizeof(Elf64_Ehdr);
    ehdr.e_shentsize = sizeof(Elf64_Shdr);
    ehdr.e_shnum = FSEC_COUNT;
    ehdr.e_shstrndx = FSEC_SHSTRTAB;

    iov[iov_n++] = (struct iovec){ .iov_base = &ehdr, .iov_len = sizeof(ehdr) };
    uint64_t foff = sizeof(ehdr);

    // Helper macro to align and append section payload to iov
    #define BUSTER_ELF_ADD_SEC(id, nm_off, typ, flg, lnk, inf, aln, ent, ptr, sz) do { \
        const uint64_t a_ = (aln) > 1u ? (aln) : 1u; \
        const uint64_t pad_ = ((foff + a_ - 1u) & ~(a_ - 1u)) - foff; \
        if (pad_ > 0 && (typ) != SHT_NOBITS) { \
            iov[iov_n++] = (struct iovec){ .iov_base = (void*)(uintptr_t)zero_pad, .iov_len = pad_ }; \
            foff += pad_; \
        } \
        shdrs[(id)] = (Elf64_Shdr){ \
            .sh_name = (nm_off), .sh_type = (typ), .sh_flags = (flg), .sh_addr = 0, \
            .sh_offset = foff, .sh_size = (sz), .sh_link = (lnk), .sh_info = (inf), \
            .sh_addralign = (aln), .sh_entsize = (ent), \
        }; \
        if ((sz) > 0 && (typ) != SHT_NOBITS) { \
            iov[iov_n++] = (struct iovec){ .iov_base = (void*)(uintptr_t)(ptr), .iov_len = (sz) }; \
            foff += (sz); \
        } \
    } while (0)

    // .text: its header as any section's, with no bytes yet, and then the parts in order, each after the nops to its
    // 16-byte boundary (within a part the sinks wrote them).
    BUSTER_ELF_ADD_SEC(FSEC_TEXT, 1u, SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 0, 0, image->text_align, 0, NULL, 0);
    shdrs[FSEC_TEXT].sh_size = image->text_len;
    uint32_t text_at = 0;
    for (uint32_t i = 0; i < image->part_count; i += 1)
    {
        const FastTextPart part = image->parts[i];
        if (part.offset > text_at)
        {
            iov[iov_n++] = (struct iovec){ .iov_base = (void*)(uintptr_t)nop_pad, .iov_len = part.offset - text_at };
        }
        if (part.length != 0)
        {
            iov[iov_n++] = (struct iovec){ .iov_base = (void*)(uintptr_t)part.bytes, .iov_len = part.length };
        }
        text_at = part.offset + part.length;
    }
    foff += image->text_len;
    BUSTER_ELF_ADD_SEC(FSEC_RELA_TEXT, 7u, SHT_RELA, SHF_INFO_LINK, FSEC_SYMTAB, FSEC_TEXT, 8u, sizeof(Elf64_Rela),
                       image->rela_text.data, (uint64_t)image->rela_text.count * sizeof(Elf64_Rela));
    BUSTER_ELF_ADD_SEC(FSEC_RODATA, 18u, SHT_PROGBITS, SHF_ALLOC, 0, 0, image->rodata_align, 0,
                       image->rodata.data, image->rodata.len);
    BUSTER_ELF_ADD_SEC(FSEC_RELA_RODATA, 26u, SHT_RELA, SHF_INFO_LINK, FSEC_SYMTAB, FSEC_RODATA, 8u, sizeof(Elf64_Rela),
                       image->rela_rodata.data, (uint64_t)image->rela_rodata.count * sizeof(Elf64_Rela));
    BUSTER_ELF_ADD_SEC(FSEC_RODATA_STR, 39u, SHT_PROGBITS, SHF_ALLOC, 0, 0, 1u, 0u,
                       image->rodata_str.data, image->rodata_str.len);
    BUSTER_ELF_ADD_SEC(FSEC_DATA, 54u, SHT_PROGBITS, SHF_WRITE | SHF_ALLOC, 0, 0, image->data_align, 0,
                       image->data.data, image->data.len);
    BUSTER_ELF_ADD_SEC(FSEC_RELA_DATA, 60u, SHT_RELA, SHF_INFO_LINK, FSEC_SYMTAB, FSEC_DATA, 8u, sizeof(Elf64_Rela),
                       image->rela_data.data, (uint64_t)image->rela_data.count * sizeof(Elf64_Rela));
    BUSTER_ELF_ADD_SEC(FSEC_DATA_REL_RO, 71u, SHT_PROGBITS, SHF_WRITE | SHF_ALLOC, 0, 0, image->data_rel_ro_align, 0,
                       image->data_rel_ro.data, image->data_rel_ro.len);
    BUSTER_ELF_ADD_SEC(FSEC_RELA_DATA_REL_RO, 84u, SHT_RELA, SHF_INFO_LINK, FSEC_SYMTAB, FSEC_DATA_REL_RO, 8u, sizeof(Elf64_Rela),
                       image->rela_data_rel_ro.data, (uint64_t)image->rela_data_rel_ro.count * sizeof(Elf64_Rela));
    BUSTER_ELF_ADD_SEC(FSEC_BSS, 102u, SHT_NOBITS, SHF_WRITE | SHF_ALLOC, 0, 0, image->bss_align, 0,
                       NULL, image->bss_size);
    BUSTER_ELF_ADD_SEC(FSEC_EH_FRAME, 107u, SHT_X86_64_UNWIND, SHF_ALLOC, 0, 0, 8u, 0,
                       image->eh_frame.data, image->eh_frame.len);
    BUSTER_ELF_ADD_SEC(FSEC_RELA_EH_FRAME, 117u, SHT_RELA, SHF_INFO_LINK, FSEC_SYMTAB, FSEC_EH_FRAME, 8u, sizeof(Elf64_Rela),
                       image->rela_eh_frame.data, (uint64_t)image->rela_eh_frame.count * sizeof(Elf64_Rela));
    BUSTER_ELF_ADD_SEC(FSEC_NOTE_STACK, 132u, SHT_PROGBITS, 0, 0, 0, 1u, 0, NULL, 0);
    BUSTER_ELF_ADD_SEC(FSEC_COMMENT, 148u, SHT_PROGBITS, SHF_MERGE | SHF_STRINGS, 0, 0, 1u, 1u,
                       comment_str, sizeof(comment_str));
    BUSTER_ELF_ADD_SEC(FSEC_SYMTAB, 157u, SHT_SYMTAB, 0, FSEC_STRTAB, first_global, 8u, sizeof(Elf64_Sym),
                       elf_syms, (uint64_t)out_idx * sizeof(Elf64_Sym));
    BUSTER_ELF_ADD_SEC(FSEC_STRTAB, 165u, SHT_STRTAB, 0, 0, 0, 1u, 0,
                       image->strtab.data, image->strtab.len);
    BUSTER_ELF_ADD_SEC(FSEC_SHSTRTAB, 173u, SHT_STRTAB, 0, 0, 0, 1u, 0,
                       shstrtab, sizeof(shstrtab));

    #undef BUSTER_ELF_ADD_SEC

    // Align section headers to 8 bytes
    const uint64_t sh_pad = ((foff + 7u) & ~UINT64_C(7)) - foff;
    if (sh_pad > 0)
    {
        iov[iov_n++] = (struct iovec){ .iov_base = (void*)(uintptr_t)zero_pad, .iov_len = sh_pad };
        foff += sh_pad;
    }
    ehdr.e_shoff = foff;
    iov[iov_n++] = (struct iovec){ .iov_base = shdrs, .iov_len = sizeof(shdrs) };
    const uint64_t total_bytes = foff + sizeof(shdrs);

    // An object that is there already is written over where it stands and cut to the new length afterwards. Opening it
    // with O_TRUNC gave its pages back to the kernel first and took as many again for the same bytes: a sixth of the
    // compile's time in the kernel for sqlite3.c's 2 MB (#2850's profile on the 9700X).
    const int fd = open(path, O_WRONLY | O_CREAT, 0644);
    bool ok = false;
    if (fd >= 0)
    {
        // Write all iovecs (loop in case of partial writev, and for more buffers than one call takes)
        uint64_t written = 0;
        uint32_t cur = 0;
        ok = true;
        while (cur < iov_n)
        {
            const uint32_t left = iov_n - cur;
            const ssize_t n = writev(fd, iov + cur, (int)(left < BUSTER_FIMAGE_WRITE_BUFFERS ? left : BUSTER_FIMAGE_WRITE_BUFFERS));
            if (n <= 0)
            {
                ok = false;
                break;
            }
            written += (uint64_t)n;
            uint64_t adv = (uint64_t)n;
            while (cur < iov_n && adv >= iov[cur].iov_len)
            {
                adv -= iov[cur].iov_len;
                cur += 1u;
            }
            if (cur < iov_n && adv > 0)
            {
                iov[cur].iov_base = (uint8_t*)iov[cur].iov_base + adv;
                iov[cur].iov_len -= adv;
            }
        }
        struct stat status;
        if (fstat(fd, &status) == 0 && S_ISREG(status.st_mode) && (uint64_t)status.st_size != written)
        {
            // What is left of a longer object, or of this one where a write failed.
            if (ftruncate(fd, (off_t)written) != 0) { ok = false; }
        }
        if (close(fd) != 0) { ok = false; }
        ok = ok && written == total_bytes;
    }
    return ok;
}

#endif
