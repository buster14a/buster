// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Black-box checks of --dedup-unwind, the writer's pooling of CIEs (linker/write_impl.c, "Pooling CIEs"). Its option's
// order and its composition with COMDAT pruning and section GC; assembly programs for each rule that keeps or drops a
// CIE; and C++ exceptions through pooled frames in a PIE, a static executable and a shared library. The oracle is the
// same link without the option: foreign_driver_dedup_compare walks both files and asks that each FDE be the same one,
// by where its fields point rather than by their bytes. Include after tests/linker/driver.c.

#include <tests/linker/driver_dedup.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <buster/linker/write.h>
#include <buster/linker/write_internal.h>
#include <tests/linker/convert.h>
#include <tests/linker/driver.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <elf.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

static const ForeignLinkTestSource foreign_driver_dedup_sources[] = {
    {
        .name = "fwd_first",
        .text =
            ".section .text.fwd_shared,\"axG\",@progbits,fwd_shared,comdat\n.weak fwd_shared\n.type fwd_shared,@function\n"
            "fwd_shared:\n.cfi_startproc\nmov $23,%eax\nret\n.cfi_endproc\n.size fwd_shared,.-fwd_shared\n"
            ".section .text.fwd_live_a,\"ax\",@progbits\n.globl fwd_live_a\n.type fwd_live_a,@function\n"
            "fwd_live_a:\n.cfi_startproc\nmov $11,%eax\nret\n.cfi_endproc\n.size fwd_live_a,.-fwd_live_a\n"
            ".section .note.GNU-stack,\"\",@progbits\n",
    },
    {
        .name = "fwd_second",
        .text =
            ".section .text.fwd_shared,\"axG\",@progbits,fwd_shared,comdat\n.weak fwd_shared\n.type fwd_shared,@function\n"
            "fwd_shared:\n.cfi_startproc\nmov $99,%eax\nret\n.cfi_endproc\n.size fwd_shared,.-fwd_shared\n"
            ".section .text.fwd_dead,\"ax\",@progbits\n.globl fwd_dead\n.type fwd_dead,@function\n"
            "fwd_dead:\n.cfi_startproc\nmov $101,%eax\nret\n.cfi_endproc\n.size fwd_dead,.-fwd_dead\n"
            ".section .text.fwd_live_b,\"ax\",@progbits\n.globl fwd_live_b\n.type fwd_live_b,@function\n"
            "fwd_live_b:\n.cfi_startproc\nmov $8,%eax\nret\n.cfi_endproc\n.size fwd_live_b,.-fwd_live_b\n"
            ".section .note.GNU-stack,\"\",@progbits\n",
    },
    {
        .name = "fwd_entry",
        .text =
            ".text\n.globl _start\n.type _start,@function\n_start:\ncall fwd_shared\nmov %eax,%ebx\n"
            "call fwd_live_a\nadd %eax,%ebx\ncall fwd_live_b\nadd %eax,%ebx\ncmp $42,%ebx\njne .Lfail\n"
            "mov $42,%edi\njmp .Lexit\n.Lfail:\nmov $101,%edi\n.Lexit:\nmov $60,%eax\nsyscall\n.size _start,.-_start\n"
            ".section .data.fwd_manual,\"aw\",@progbits\n.globl fwd_manual\n.type fwd_manual,@object\nfwd_manual:\n.quad 17\n.size fwd_manual,8\n"
            ".section .note.GNU-stack,\"\",@progbits\n",
    },
};

// An output's unwind tables, as the comparison reads them.
typedef struct ForeignDriverDedupFrames ForeignDriverDedupFrames;
struct ForeignDriverDedupFrames
{
    ExecutableTestImage image;
    const uint8_t* bytes;
    uint64_t size;
    uint64_t address;
    uint64_t* cies;
    uint64_t cie_count;
    uint64_t cie_bytes;
    ExecutableTestFde* fdes;
    uint64_t fde_count;
    bool valid;
};

// A CIE's fields that hold places: its personality's, `personality_bytes` at `personality` (0 for none), and whether its
// FDEs have an LSDA's. Every length and factor of a test's CIE is one byte.
typedef struct ForeignDriverDedupCie ForeignDriverDedupCie;
struct ForeignDriverDedupCie
{
    uint64_t personality;
    uint64_t personality_bytes;
    bool relative;
    bool lsda;
};

static ForeignDriverDedupFrames foreign_driver_dedup_frames(String8 file, uint16_t type, Arena* arena)
{
    ForeignDriverDedupFrames result = {
        .image = executable_test_image_of(file, type),
    };
    const Elf64_Shdr* section = executable_test_section(&result.image, ".eh_frame");
    if (section != 0 && section->sh_offset <= file.length && section->sh_size <= file.length - section->sh_offset)
    {
        const uint64_t capacity = section->sh_size / 8 + 1;
        result.bytes = (const uint8_t*)file.pointer + section->sh_offset;
        result.size = section->sh_size;
        result.address = section->sh_addr;
        result.cies = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity);
        result.fdes = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableTestFde, capacity);
        result.fde_count = result.cies != 0 && result.fdes != 0 ? executable_test_walk_frames(result.bytes, result.size, result.address, result.cies, result.fdes, capacity) : UINT64_MAX;
        result.valid = result.fde_count != UINT64_MAX;
    }
    uint64_t offset = 0;
    while (result.valid && result.size - offset >= 8)
    {
        const uint64_t length = 4 + (uint64_t)executable_load32(result.bytes + offset);
        const bool cie = length >= 8 && executable_load32(result.bytes + offset + 4) == 0;
        result.cie_count += cie ? 1 : 0;
        result.cie_bytes += cie ? length : 0;
        offset += length;
    }
    return result;
}

static ForeignDriverDedupCie foreign_driver_dedup_cie(const uint8_t* bytes, uint64_t cie)
{
    // The length, the id and the version, the augmentation's string, the two factors, the return address's register and
    // the augmentation's length, then a byte or a pointer for each letter after the 'z'.
    const char* augmentation = (const char*)bytes + cie + 9;
    const uint64_t letters = strlen(augmentation);
    uint64_t at = cie + 9 + letters + 1 + 4;
    ForeignDriverDedupCie result = { 0 };
    for (uint64_t i = 1; i < letters; i += 1)
    {
        const uint8_t encoding = bytes[at];
        if (augmentation[i] == 'P')
        {
            result.personality = at + 1;
            result.personality_bytes = (encoding & 0x0f) == 0 ? 8 : 4;
            result.relative = (encoding & 0x70) == 0x10;
            at += 1 + result.personality_bytes;
        }
        else if (augmentation[i] != 'S')
        {
            result.lsda = result.lsda || augmentation[i] == 'L';
            at += 1;
        }
    }
    return result;
}

// Whether two addresses, one in each image, are the same place of the same section, or both 0.
static bool foreign_driver_dedup_place(const ExecutableTestImage* a, uint64_t left, const ExecutableTestImage* b, uint64_t right)
{
    bool same = left == 0 && right == 0;
    for (uint32_t s = 1; !same && s < a->header->e_shnum && a->header->e_shnum == b->header->e_shnum; s += 1)
    {
        const Elf64_Shdr* x = &a->section_headers[s];
        const Elf64_Shdr* y = &b->section_headers[s];
        same = (x->sh_flags & SHF_ALLOC) != 0 && left >= x->sh_addr && left - x->sh_addr < x->sh_size && right - y->sh_addr == left - x->sh_addr && right - y->sh_addr < y->sh_size;
    }
    return same;
}

// The address a pointer field of the frames holds, `bytes` at `at`.
static uint64_t foreign_driver_dedup_pointer(const ForeignDriverDedupFrames* frames, uint64_t at, uint64_t bytes, bool relative)
{
    int64_t value = 0;
    int32_t narrow = 0;
    if (bytes == 8)
    {
        memcpy(&value, frames->bytes + at, sizeof(value));
    }
    else
    {
        memcpy(&narrow, frames->bytes + at, sizeof(narrow));
        value = narrow;
    }
    return (uint64_t)value + (relative && value != 0 ? frames->address + at : 0);
}

// Whether two CIEs, at offsets of their images' frames, are alike: the same bytes but the personality's pointer, and
// the same personality.
static bool foreign_driver_dedup_same_cie(const ForeignDriverDedupFrames* a, uint64_t left, const ForeignDriverDedupFrames* b, uint64_t right)
{
    const uint64_t length = 4 + (uint64_t)executable_load32(a->bytes + left);
    bool same = length == 4 + (uint64_t)executable_load32(b->bytes + right);
    if (same)
    {
        const ForeignDriverDedupCie x = foreign_driver_dedup_cie(a->bytes, left);
        const ForeignDriverDedupCie y = foreign_driver_dedup_cie(b->bytes, right);
        const uint64_t before = x.personality != 0 ? x.personality - left : length;
        const uint64_t after = x.personality != 0 ? before + x.personality_bytes : length;
        same = x.personality_bytes == y.personality_bytes && (x.personality == 0 || y.personality - right == before) && memcmp(a->bytes + left, b->bytes + right, before) == 0 &&
               memcmp(a->bytes + left + after, b->bytes + right + after, length - after) == 0 &&
               (x.personality == 0 || foreign_driver_dedup_place(&a->image, foreign_driver_dedup_pointer(a, x.personality, x.personality_bytes, x.relative), &b->image,
                                                                 foreign_driver_dedup_pointer(b, y.personality, y.personality_bytes, y.relative)));
    }
    return same;
}

// The frames of a pooled output against those of the same link's without pooling: each FDE is the same function's, in
// the same order, with the same range, LSDA and instructions and a CIE alike; what the section lost is CIEs; and
// .eh_frame_hdr has each FDE once, by its function's address, unless the unpooled output has none either. `kept`, the CIEs it must have, or UINT64_MAX for one of
// each kind that the unpooled output has.
static void foreign_driver_dedup_compare(ForeignTestTally* tally, String8 plain_file, String8 pooled_file, uint16_t type, uint64_t kept, const char* name, Arena* arena)
{
    const uint64_t saved = arena->length;
    const ForeignDriverDedupFrames plain = foreign_driver_dedup_frames(plain_file, type, arena);
    const ForeignDriverDedupFrames pooled = foreign_driver_dedup_frames(pooled_file, type, arena);
    const bool walked = plain.valid && pooled.valid && plain.fde_count == pooled.fde_count && plain.fde_count != 0;
    foreign_test_expect(tally, walked, "pooling keeps every FDE, each pointing back to a CIE", name);
    uint64_t distinct = 0;
    for (uint64_t c = 0; walked && c < plain.cie_count; c += 1)
    {
        bool found = false;
        for (uint64_t d = 0; !found && d < c; d += 1)
        {
            found = foreign_driver_dedup_same_cie(&plain, plain.cies[c], &plain, plain.cies[d]);
        }
        distinct += found ? 0 : 1;
    }
    const uint64_t expected = kept != UINT64_MAX ? kept : distinct;
    foreign_test_expect(tally, walked && pooled.cie_count == expected && (kept != UINT64_MAX || plain.cie_count > expected), "pooling keeps the CIEs it must and no other", name);
    foreign_test_expect(tally, walked && plain.size - pooled.size == plain.cie_bytes - pooled.cie_bytes, "the section loses its CIEs' bytes alone", name);
    bool same = walked;
    for (uint64_t f = 0; same && f < plain.fde_count; f += 1)
    {
        const uint64_t left = plain.fdes[f].address - plain.address;
        const uint64_t right = pooled.fdes[f].address - pooled.address;
        const uint64_t left_cie = left + 4 - executable_load32(plain.bytes + left + 4);
        const uint64_t right_cie = right + 4 - executable_load32(pooled.bytes + right + 4);
        const uint64_t length = 4 + (uint64_t)executable_load32(plain.bytes + left);
        same = length == 4 + (uint64_t)executable_load32(pooled.bytes + right) && plain.fdes[f].range == pooled.fdes[f].range &&
               foreign_driver_dedup_place(&plain.image, (uint64_t)plain.fdes[f].initial, &pooled.image, (uint64_t)pooled.fdes[f].initial) &&
               foreign_driver_dedup_same_cie(&plain, left_cie, &pooled, right_cie);
        // The augmentation's length, one byte, then the LSDA's pointer if the CIE says so and there is one, then the rest.
        const bool lsda = same && foreign_driver_dedup_cie(plain.bytes, left_cie).lsda && plain.bytes[left + 16] >= 4;
        const uint64_t rest = lsda ? 21 : 16;
        same = same && plain.bytes[left + 16] == pooled.bytes[right + 16] && memcmp(plain.bytes + left + rest, pooled.bytes + right + rest, length - rest) == 0 &&
               (!lsda || foreign_driver_dedup_place(&plain.image, foreign_driver_dedup_pointer(&plain, left + 17, 4, true), &pooled.image,
                                                    foreign_driver_dedup_pointer(&pooled, right + 17, 4, true)));
    }
    foreign_test_expect(tally, same, "each FDE has the same function, range, LSDA, instructions and CIE as without pooling", name);
    const Elf64_Shdr* header = executable_test_section(&pooled.image, ".eh_frame_hdr");
    bool indexed = walked && header != 0 && header->sh_size == 12 + 8 * pooled.fde_count;
    int32_t last = INT32_MIN;
    for (uint64_t i = 0; indexed && i < pooled.fde_count; i += 1)
    {
        int32_t entry[2];
        memcpy(entry, pooled_file.pointer + header->sh_offset + 12 + 8 * i, sizeof(entry));
        const uint64_t fde = executable_test_fde_at(pooled.fdes, pooled.fde_count, (uint64_t)((int64_t)header->sh_addr + entry[1]));
        indexed = entry[0] > last && fde < pooled.fde_count && pooled.fdes[fde].initial == (int64_t)header->sh_addr + entry[0];
        last = entry[0];
    }
    const bool headerless = walked && header == 0 && executable_test_section(&plain.image, ".eh_frame_hdr") == 0;
    foreign_test_expect(tally, indexed || headerless, "the header has each pooled FDE by its function's address", name);
    const Elf64_Shdr* plain_note = executable_test_section(&plain.image, ".note.gnu.property");
    const Elf64_Shdr* pooled_note = executable_test_section(&pooled.image, ".note.gnu.property");
    foreign_test_expect(tally, (plain_note == 0) == (pooled_note == 0) && (plain_note == 0 || (plain_note->sh_size == pooled_note->sh_size &&
                               memcmp(plain_file.pointer + plain_note->sh_offset, pooled_file.pointer + pooled_note->sh_offset, plain_note->sh_size) == 0)),
                        "pooling keeps the output's GNU properties", name);
    arena_pop_to(arena, saved);
}

// Compiles a source by `compiler` into the test's directory as fdedup_<name>.o, its path.
char* foreign_driver_dedup_compile(ForeignTestTally* tally, const char* directory, const char* name, const char* prelude, const char* text, const char* extension, const char* compiler, Arena* arena)
{
    ForeignTestPath source;
    ForeignTestPath output;
    ForeignTestPath errors;
    char object[96];
    snprintf(object, sizeof(object), "fdedup_%s.o", name);
    snprintf(source, sizeof(source), "%s/fdedup_%s.%s", directory, name, extension);
    snprintf(output, sizeof(output), "%s/fdedup_%s.compile.out", directory, name);
    snprintf(errors, sizeof(errors), "%s/fdedup_%s.compile.err", directory, name);
    char* path = foreign_test_path(directory, object, arena);
    char* arguments[] = {
        (char*)compiler,
        (char*)"-c",
        (char*)"-O1",
        (char*)"-fPIC",
        source,
        (char*)"-o",
        path,
        0,
    };
    const uint64_t saved = arena->length;
    const uint64_t length = strlen(prelude) + strlen(text);
    char* joined = arena_push(arena, length + 1, 1);
    bool ready = path != 0 && joined != 0;
    if (ready)
    {
        snprintf(joined, length + 1, "%s%s", prelude, text);
        ready = foreign_test_write(source, joined, length) && test_run(arguments, output, errors) == 0;
    }
    arena_pop_to(arena, saved);
    foreign_test_expect(tally, ready, "compile a pooling fixture", name);
    return ready ? path : 0;
}

// The assembly fixtures' macros. Every object says its code has IBT and SHSTK, so that the output does. `function`, `caught`
// and `signal` are functions that return a value, whose FDEs' CIEs are the plain one, one with a personality and an LSDA,
// and a signal frame's. `written` is a function whose CIE, the plain one's bytes and `pad` more, and FDE are data, with
// labels at both. `filler` is `caught` without a name. `expect` and `finish` are the entry's.
static const char foreign_driver_dedup_macros[] =
    ".section .note.gnu.property,\"a\",@note\n.p2align 3\n.long 4,16,5\n.asciz \"GNU\"\n.long 0xc0000002,4,3,0\n"
    ".section .note.GNU-stack,\"\",@progbits\n"
    ".macro begin name\n.section .text.\\name,\"ax\",@progbits\n.globl \\name\n.type \\name,@function\n\\name:\n.endm\n"
    ".macro function name, value\nbegin \\name\n.cfi_startproc\nmov $\\value,%eax\nret\n.cfi_endproc\n.size \\name,.-\\name\n.endm\n"
    ".macro signal name, value\nbegin \\name\n.cfi_startproc\n.cfi_signal_frame\nmov $\\value,%eax\nret\n.cfi_endproc\n.size \\name,.-\\name\n.endm\n"
    ".macro caught name, value, personality, encoding=0x1b\nbegin \\name\n.cfi_startproc\n.cfi_personality \\encoding,\\personality\n.cfi_lsda 0x1b,.Llsda_\\name\n"
    "mov $\\value,%eax\nret\n.cfi_endproc\n.size \\name,.-\\name\n.section .gcc_except_table,\"a\",@progbits\n.Llsda_\\name:\n.long \\value\n.endm\n"
    ".macro filler personality\n.cfi_startproc\n.cfi_personality 0x1b,\\personality\n.cfi_lsda 0x1b,.Lfiller\\@\nret\n.cfi_endproc\n"
    ".pushsection .gcc_except_table,\"a\",@progbits\n.Lfiller\\@:\n.long 0\n.popsection\n.endm\n"
    ".macro written name, value, pad=0\nbegin \\name\nmov $\\value,%eax\nret\n.Lend_\\name:\n.section .eh_frame,\"a\",@unwind\n"
    ".Lcie_\\name:\n.long 20+\\pad,0\n.byte 1\n.asciz \"zR\"\n.byte 1,0x78,16,1,0x1b,12,7,8,0x90,1,0,0\n.zero \\pad\n"
    ".Lfde_\\name:\n.long 16+(4-\\pad)%4,.-.Lcie_\\name,\\name-.,.Lend_\\name-\\name\n.zero 4+(4-\\pad)%4\n.endm\n"
    ".macro expect name, value\ncall \\name\ncmp $\\value,%eax\njne failed\n.endm\n"
    ".macro finish\nmov $42,%edi\nmov $60,%eax\nsyscall\nfailed:\nmov $101,%edi\nmov $60,%eax\nsyscall\n.globl keeper\nkeeper:\nret\n.globl other_keeper\nother_keeper:\nret\n.endm\n";

typedef struct ForeignDriverDedupCase ForeignDriverDedupCase;
struct ForeignDriverDedupCase
{
    const char* name;
    // The objects, the first one's CIEs the first in link order, and then the entry's.
    const char* sources[4];
    const char* options[4];
    uint64_t kept;
    uint16_t type;
    // Whether a chunk of the output is to be cut between an FDE's CIE pointer and its pc_begin.
    bool cut;
};

static const ForeignDriverDedupCase foreign_driver_dedup_cases[] = {
    {
        // Atoms of three CIEs, each of which another object has: the later atom loses all three, in the middle too.
        .name = "several",
        .sources = {
            "function several_a, 1\ncaught several_b, 2, keeper\nsignal several_c, 3\n",
            "function several_d, 4\ncaught several_e, 5, keeper\nsignal several_f, 6\n",
            ".text\n.globl _start\n_start:\nexpect several_a, 1\nexpect several_b, 2\nexpect several_c, 3\nexpect several_d, 4\nexpect several_e, 5\nexpect several_f, 6\nfinish\n",
        },
        .kept = 3,
    },
    {
        // The second atom owns the CIE between two that it loses, and the third's FDEs point to it there.
        .name = "between",
        .sources = {
            "function between_a, 1\nsignal between_b, 2\n",
            "function between_c, 3\ncaught between_d, 4, keeper\nsignal between_e, 5\n",
            "caught between_f, 6, keeper\nfunction between_g, 7\n",
            ".text\n.globl _start\n_start:\nexpect between_a, 1\nexpect between_c, 3\nexpect between_d, 4\nexpect between_e, 5\nexpect between_f, 6\nexpect between_g, 7\nfinish\n",
        },
        .kept = 3,
    },
    {
        // The same bytes, but for the personality their fixup names.
        .name = "personality",
        .sources = {
            "caught personality_a, 1, keeper\n",
            "caught personality_b, 2, other_keeper\n",
            "caught personality_c, 3, other_keeper\ncaught personality_d, 4, keeper\n",
            ".text\n.globl _start\n_start:\nexpect personality_a, 1\nexpect personality_b, 2\nexpect personality_c, 3\nexpect personality_d, 4\nfinish\n",
        },
        .kept = 2,
    },
    {
        // A symbol of its own in an atom, whose offsets then have to stay the atom's.
        .name = "named",
        .sources = {
            "function named_a, 1\n",
            ".section .eh_frame,\"a\",@unwind\n.globl named_frame\nnamed_frame:\nwritten named_b, 2\n",
            "written named_c, 3\n",
            ".text\n.globl _start\n_start:\nexpect named_a, 1\nexpect named_b, 2\nexpect named_c, 3\nlea named_frame(%rip),%rax\ncmpl $20,(%rax)\njne failed\nfinish\n",
        },
        .kept = 2,
    },
    {
        // A fixup that reaches an atom's FDE through its section's symbol, which 200 local symbols come before, so
        // that its place in a bitset of the symbols is past the first words.
        .name = "referenced",
        .sources = {
            "function referenced_a, 1\n.macro another\nreferenced_other_\\@:\n.endm\n.rept 200\nanother\n.endr\n",
            "written referenced_b, 2\n.data\n.globl referenced_frame\nreferenced_frame:\n.quad .Lfde_referenced_b\n",
            "written referenced_c, 3\n",
            ".text\n.globl _start\n_start:\nexpect referenced_a, 1\nexpect referenced_b, 2\nexpect referenced_c, 3\nmov referenced_frame(%rip),%rax\ncmpl $16,(%rax)\njne failed\nfinish\n",
        },
        .kept = 2,
    },
    {
        // The section's symbol in the table, as an older GNU as leaves it, with nothing that reaches it in the link.
        .name = "unreferenced",
        .sources = {
            "function unreferenced_a, 1\n",
            "written unreferenced_b, 2\n.section .excluded,\"e\",@progbits\n.quad .Lfde_unreferenced_b\n",
            ".text\n.globl _start\n_start:\nexpect unreferenced_a, 1\nexpect unreferenced_b, 2\nfinish\n",
        },
        .kept = 1,
    },
    {
        // More CIEs in an atom than the walk keeps the places of: they stay, and the first object's too.
        .name = "many",
        .sources = {
            "function many_a, 1\n",
            "written many_b, 2\nwritten many_c, 3\nwritten many_d, 4\nwritten many_e, 5\nwritten many_f, 6\nwritten many_g, 7\nwritten many_h, 8\nwritten many_i, 9\nwritten many_j, 10\n",
            "written many_k, 11\nwritten many_l, 12\nwritten many_m, 13\nwritten many_n, 14\nwritten many_o, 15\nwritten many_p, 16\nwritten many_q, 17\nwritten many_r, 18\n",
            ".text\n.globl _start\n_start:\nexpect many_a, 1\nexpect many_b, 2\nexpect many_j, 10\nexpect many_k, 11\nexpect many_r, 18\nfinish\n",
        },
        .kept = 10,
    },
    {
        // CIEs of an odd length, whose going would leave the next record out of place.
        .name = "ragged",
        .sources = {
            "written ragged_a, 1, 1\n",
            "written ragged_b, 2, 1\n",
            ".text\n.globl _start\n_start:\nexpect ragged_a, 1\nexpect ragged_b, 2\nfinish\n",
        },
        .kept = 2,
    },
    {
        // A CIE longer than the image before .eh_frame, twice in the first atom: were the whole atom where the second
        // one's FDE is, it would start before the image. A far absolute symbol has the patch check every value.
        .name = "long",
        .sources = {
            "written long_a, 1, 4000\nwritten long_b, 2, 4000\n",
            ".globl long_far\nlong_far = 0x123456789abc\n.data\n.quad long_far\n.text\n.globl _start\n_start:\nexpect long_a, 1\nexpect long_b, 2\nfinish\n",
        },
        .kept = 1,
    },
    {
        // A run past four chunks of the output, of FDEs of 24 bytes that start at multiples of 8, so that three chunks'
        // cuts fall 0, 8 and 16 bytes into one: the second between its CIE pointer and its pc_begin.
        .name = "cut",
        .sources = {
            "signal cut_a, 1\ncaught cut_b, 2, keeper\n",
            "signal cut_c, 3\nsignal cut_e, 5\n.text\n.rept 44000\nfiller keeper\n.endr\ncaught cut_d, 4, keeper\n",
            ".text\n.globl _start\n_start:\nexpect cut_a, 1\nexpect cut_b, 2\nexpect cut_c, 3\nexpect cut_d, 4\nexpect cut_e, 5\nfinish\n",
        },
        .kept = 2,
        .cut = true,
    },
    {
        // After literal pooling, whose link the writer then has: the program asks for one literal at one address.
        .name = "literals",
        .sources = {
            "caught literals_a, 1, keeper\nfunction literals_b, 2\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.globl literal_a\nliteral_a:\n.asciz \"the same\"\n",
            "function literals_c, 3\ncaught literals_d, 4, keeper\n.section .rodata.str1.1,\"aMS\",@progbits,1\n.globl literal_b\nliteral_b:\n.asciz \"the same\"\n",
            ".data\nliterals:\n.quad literal_a,literal_b\n.text\n.globl _start\n_start:\nexpect literals_a, 1\nexpect literals_b, 2\nexpect literals_c, 3\nexpect literals_d, 4\n"
            "mov literals(%rip),%rax\ncmp literals+8(%rip),%rax\njne failed\nfinish\n",
        },
        .options = { "--merge-strings" },
        .kept = 2,
    },
    {
        // Without .eh_frame_hdr, whose lanes' shares are the same.
        .name = "headerless",
        .sources = {
            "function headerless_a, 1\ncaught headerless_b, 2, keeper\n",
            "caught headerless_c, 3, keeper\nfunction headerless_d, 4\n",
            ".text\n.globl _start\n_start:\nexpect headerless_a, 1\nexpect headerless_b, 2\nexpect headerless_c, 3\nexpect headerless_d, 4\nfinish\n",
        },
        .options = { "--no-eh-frame-hdr" },
        .kept = 2,
    },
    {
        // A personality's absolute address, which the loader relocates in its CIE.
        .name = "relocated",
        .sources = {
            "caught relocated_a, 1, keeper, 0\n",
            "caught relocated_b, 2, keeper, 0\n",
            ".text\n.globl _start\n_start:\nexpect relocated_a, 1\nexpect relocated_b, 2\nfinish\n",
        },
        .options = { "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-znotext" },
        .kept = 2,
        .type = ET_DYN,
    },
    {
        // The same in a position-dependent output, where the address is the link's.
        .name = "absolute",
        .sources = {
            "caught absolute_a, 1, keeper, 0\n",
            "caught absolute_b, 2, keeper, 0\n",
            ".text\n.globl _start\n_start:\nexpect absolute_a, 1\nexpect absolute_b, 2\nfinish\n",
        },
        .kept = 1,
    },
};

// Whether a map gives .eh_frame's inputs places one after another that fill the section, whose line has its address and
// its size, as the inputs' lines, each after a space, end with theirs.
static bool foreign_driver_dedup_map(String8 map)
{
    const char* at = map.pointer != 0 ? strstr(map.pointer, "\n.eh_frame ") : 0;
    unsigned long long address = 0;
    unsigned long long size = 0;
    bool valid = at != 0 && sscanf(at + 1, ".eh_frame %llx %llx", &address, &size) == 2 && size != 0;
    unsigned long long cursor = address;
    const char* line = valid ? strchr(at + 1, '\n') : 0;
    uint32_t inputs = 0;
    while (valid && line != 0 && line[1] == ' ')
    {
        unsigned long long place = 0;
        unsigned long long bytes = 0;
        const char* fields = strstr(line, ") 0x");
        valid = fields != 0 && sscanf(fields, ") %llx %llx", &place, &bytes) == 2 && place == cursor;
        cursor += bytes;
        inputs += 1;
        line = strchr(line + 1, '\n');
    }
    return valid && inputs != 0 && cursor == address + size;
}

static void foreign_driver_dedup_test_rules(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(foreign_driver_dedup_cases); c += 1)
    {
        const ForeignDriverDedupCase* fixture = &foreign_driver_dedup_cases[c];
        const uint64_t saved = arena->length;
        const uint16_t type = fixture->type != 0 ? fixture->type : ET_EXEC;
        char* arguments[16];
        uint32_t count = 0;
        bool ready = true;
        for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(fixture->sources) && fixture->sources[s] != 0; s += 1)
        {
            char name[64];
            snprintf(name, sizeof(name), "%s_%u", fixture->name, s);
            arguments[count] = foreign_driver_dedup_compile(tally, directory, name, foreign_driver_dedup_macros, fixture->sources[s], "s", BUSTER_TEST_CC, arena);
            ready = ready && arguments[count] != 0;
            count += 1;
        }
        for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(fixture->options) && fixture->options[o] != 0; o += 1)
        {
            arguments[count] = (char*)fixture->options[o];
            count += 1;
        }
        char name[80];
        snprintf(name, sizeof(name), "dedup_%s_plain", fixture->name);
        arguments[count] = (char*)"--no-dedup-unwind";
        const String8 plain = ready ? foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count + 1, true, 42, arena) : (String8){ 0 };
        String8 first = { 0 };
        ForeignTestPath map;
        snprintf(map, sizeof(map), "%s/fdedup_%s.map", directory, fixture->name);
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char lanes[16];
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            snprintf(name, sizeof(name), "dedup_%s_lanes%u", fixture->name, foreign_test_lanes[l]);
            arguments[count] = (char*)"--lanes";
            arguments[count + 1] = lanes;
            arguments[count + 2] = (char*)"-Map";
            arguments[count + 3] = map;
            arguments[count + 4] = (char*)"--dedup-unwind";
            // The first by the option, and the others, which must have its bytes, by default.
            const String8 pooled = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count + (l == 0 ? 5 : 4), true, 42, arena);
            foreign_test_expect(tally, foreign_driver_dedup_map(foreign_test_read(arena, map)), "the map gives each input's frames their place and what is left of them", name);
            if (l == 0)
            {
                first = pooled;
                foreign_driver_dedup_compare(tally, plain, pooled, type, fixture->kept, name, arena);
                const ForeignDriverDedupFrames frames = foreign_driver_dedup_frames(pooled, type, arena);
                bool cut = false;
                for (uint64_t f = 0; frames.valid && f < frames.fde_count; f += 1)
                {
                    const uint64_t begin = (uint64_t)(frames.bytes - (const uint8_t*)pooled.pointer) + frames.fdes[f].address - frames.address + 8;
                    cut = cut || begin % BUSTER_EXECUTABLE_CHUNK_BYTES == 0;
                }
                foreign_test_expect(tally, cut || !fixture->cut, "a chunk's cut falls between an FDE's CIE pointer and its pc_begin", name);
            }
            else
            {
                foreign_test_expect(tally, foreign_driver_test_same(first, pooled), "every lane count pools the same bytes", name);
            }
        }
        // An output written in order is patched in place, in the writer's copy of the frames.
        ForeignTestPath fifo;
        ForeignTestPath copy;
        snprintf(fifo, sizeof(fifo), "%s/fdedup_%s.fifo", directory, fixture->name);
        snprintf(copy, sizeof(copy), "%s/fdedup_%s.copy", directory, fixture->name);
        const pid_t reader = ready && mkfifo(fifo, 0600) == 0 ? executable_test_read_fifo(fifo, -1, copy) : -1;
        bool ordered = false;
        if (reader > 0)
        {
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(output, sizeof(output), "%s.out", fifo);
            snprintf(errors, sizeof(errors), "%s.err", fifo);
            char* command[24] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--dedup-unwind", (char*)"-o", fifo };
            memcpy(command + 5, arguments, count * sizeof(char*));
            ordered = test_run(command, output, errors) == 0;
            // A link that failed before it opened the FIFO would leave its reader waiting.
            if (!ordered)
            {
                kill(reader, SIGKILL);
            }
            ordered = executable_test_succeeded(reader) && ordered;
        }
        foreign_test_expect(tally, ordered && foreign_driver_test_same(first, foreign_test_read(arena, copy)), "an output written in order has the same bytes", fixture->name);
        arena_pop_to(arena, saved);
    }
}

// Two objects of a library, or of an executable, that a throw unwinds through, each frame with a cleanup, and the caller.
static const char* const foreign_driver_dedup_cpp[] = {
    "extern \"C\" int dedup_drops; struct Guard { ~Guard() { dedup_drops += 1; } };\n"
    "extern \"C\" int dedup_throw(int n) { Guard guard; if (n) throw n; return 0; }\n",
    "extern \"C\" int dedup_drops; struct Guard { ~Guard() { dedup_drops += 1; } }; extern \"C\" int dedup_throw(int);\n"
    "extern \"C\" int dedup_pass(int n) { Guard guard; return dedup_throw(n) + 1; }\n"
    "extern \"C\" int dedup_keep(int n) { try { return dedup_pass(n); } catch (char) { return -1; } }\n",
    "extern \"C\" int dedup_drops; int dedup_drops; extern \"C\" int dedup_keep(int);\n"
    "int main() { int result = 100; try { dedup_keep(28); } catch (int n) { result = n == 28 && dedup_drops == 2 ? 42 : 101; } return result; }\n",
};

// The kinds of output whose frames the C++ runtime unwinds: a PIE, a static executable, and a PIE with a shared library
// of the frames in between.
static void foreign_driver_dedup_test_exceptions(ForeignTestTally* tally, const char* directory, Arena* arena, ForeignTestSystem* system)
{
    char* objects[BUSTER_ARRAY_LENGTH(foreign_driver_dedup_cpp)] = { 0 };
    bool ready = system->found;
    foreign_test_expect(tally, ready, "find the system's runtime", 0);
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(objects); i += 1)
    {
        char name[32];
        snprintf(name, sizeof(name), "cpp_%u", i);
        objects[i] = foreign_driver_dedup_compile(tally, directory, name, "", foreign_driver_dedup_cpp[i], "cpp", "g++", arena);
        ready = objects[i] != 0;
    }
    Runtime runtime = { 0 };
    ready = ready && runtime_discover(&runtime, RUNTIME_KIND_STATIC) == RUNTIME_ERROR_NONE;
    foreign_test_expect(tally, ready, "find the system's static runtime", 0);
    ForeignTestPath library;
    snprintf(library, sizeof(library), "%s/libfdedup.so", directory);
    for (uint32_t kind = 0; ready && kind < 3; kind += 1)
    {
        static const char* const names[] = {
            "pie",
            "static",
            "shared",
        };
        const uint64_t saved = arena->length;
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        *line = (ForeignTestLine){ 0 };
        ForeignTestPath startup[RUNTIME_OBJECTS];
        if (kind == 1)
        {
            for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
            {
                snprintf(startup[i], sizeof(startup[i]), "%.*s", (int)runtime.object_paths[i].length, runtime.object_paths[i].pointer);
            }
            foreign_test_add(line, (char*)"-static", true, false);
            for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
            {
                foreign_test_add(line, startup[i], true, false);
            }
        }
        else
        {
            foreign_test_add(line, (char*)"-pie", true, false);
            foreign_test_add(line, (char*)"--dynamic-linker", true, false);
            foreign_test_add(line, (char*)"/lib64/ld-linux-x86-64.so.2", true, false);
            foreign_test_pie_begin(line, system);
        }
        const bool shared = kind == 2;
        for (uint32_t pooled = 0; shared && pooled < 2; pooled += 1)
        {
            // The library without pooling, then with it, which the executable's runs then load.
            const String8 before = pooled != 0 ? foreign_test_read(arena, library) : (String8){ 0 };
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(output, sizeof(output), "%s.out", library);
            snprintf(errors, sizeof(errors), "%s.err", library);
            char* arguments[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-shared",
                (char*)"-soname",
                (char*)"libfdedup.so",
                (char*)(pooled != 0 ? "--dedup-unwind" : "--no-dedup-unwind"),
                (char*)"-o",
                library,
                objects[0],
                objects[1],
                system->directories[0],
                system->directories[1],
                (char*)"-lstdc++",
                (char*)"-lc",
                0,
            };
            foreign_test_expect(tally, test_run(arguments, output, errors) == 0, "link a C++ shared library", pooled != 0 ? "pooled" : "plain");
            if (pooled != 0)
            {
                foreign_driver_dedup_compare(tally, before, foreign_test_read(arena, library), ET_DYN, UINT64_MAX, "libfdedup.so", arena);
            }
        }
        foreign_test_add(line, shared ? library : objects[0], true, false);
        if (!shared)
        {
            foreign_test_add(line, objects[1], true, false);
        }
        foreign_test_add(line, objects[2], true, false);
        if (kind == 1)
        {
            static char* const libraries[] = {
                "-lstdc++",
                "-lm",
                "--start-group",
                "-lgcc",
                "-lgcc_eh",
                "-lc",
                "--end-group",
            };
            foreign_test_add(line, system->directories[0], true, false);
            foreign_test_add(line, system->directories[1], true, false);
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(libraries); i += 1)
            {
                foreign_test_add(line, libraries[i], true, false);
            }
            for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
            {
                foreign_test_add(line, startup[i], true, false);
            }
        }
        else
        {
            foreign_test_add(line, (char*)"-lstdc++", true, false);
            foreign_test_add(line, (char*)"-lm", true, false);
            foreign_test_pie_end(line, system);
        }
        foreign_test_add(line, (char*)"--no-dedup-unwind", true, false);
        const uint32_t count = line->our_count;
        char name[64];
        snprintf(name, sizeof(name), "dedup_cpp_%s_plain", names[kind]);
        const String8 plain = foreign_driver_test_invoke(tally, directory, name, "-o", line->ours, count, true, 42, arena);
        foreign_test_add(line, (char*)"--dedup-unwind", true, false);
        foreign_test_add(line, (char*)"--lanes", true, false);
        foreign_test_add(line, (char*)"1", true, false);
        snprintf(name, sizeof(name), "dedup_cpp_%s_lanes1", names[kind]);
        const String8 one = foreign_driver_test_invoke(tally, directory, name, "-o", line->ours, line->our_count, true, 42, arena);
        line->ours[line->our_count - 1] = (char*)"8";
        snprintf(name, sizeof(name), "dedup_cpp_%s_lanes8", names[kind]);
        const String8 eight = foreign_driver_test_invoke(tally, directory, name, "-o", line->ours, line->our_count, true, 42, arena);
        foreign_test_expect(tally, foreign_driver_test_same(one, eight), "every lane count pools the same C++ bytes", name);
        if (kind == 1)
        {
            // Without a header the unwinder walks the .eh_frame that crtbeginT.o registers, CIE pointers and all.
            foreign_test_add(line, (char*)"--no-eh-frame-hdr", true, false);
            foreign_driver_test_invoke(tally, directory, "dedup_cpp_static_headerless", "-o", line->ours, line->our_count, true, 42, arena);
        }
        if (!shared)
        {
            foreign_driver_dedup_compare(tally, plain, one, kind == 1 ? ET_EXEC : ET_DYN, UINT64_MAX, names[kind], arena);
        }
        arena_pop_to(arena, saved);
    }
    runtime_release(&runtime);
}

// The option's order, and pooling after COMDAT pruning and optional section GC: the composition fixture executes all its
// live functions, and its .eh_frame's size says whether the CIEs went.
static void foreign_driver_dedup_test_composition(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    ForeignTestLine line = { 0 };
    bool ready = true;
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(foreign_driver_dedup_sources); i += 1)
    {
        char* object = foreign_driver_dedup_compile(tally, directory, foreign_driver_dedup_sources[i].name, "", foreign_driver_dedup_sources[i].text, "s", BUSTER_TEST_CC, arena);
        ready = object != 0;
        foreign_test_add(&line, object, true, false);
    }
    String8 baseline[2] = { 0 };
    String8 pooled[2] = { 0 };
    uint64_t baseline_size[2] = { 0 };
    for (uint32_t mode = 0; ready && mode < 8; mode += 1)
    {
        char name[64];
        snprintf(name, sizeof(name), "unwind_option_%u", mode);
        char* arguments[BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS];
        uint32_t count = line.our_count;
        memcpy(arguments, line.ours, count * sizeof(char*));
        const uint32_t gc = mode >= 4 && mode <= 6 ? 1 : 0;
        if (gc != 0)
        {
            arguments[count++] = (char*)"--gc-sections";
        }
        // Modes 1 and 6 pool by default.
        if (mode == 2 || mode == 5 || mode == 7)
        {
            arguments[count++] = (char*)"--dedup-unwind";
        }
        if (mode == 0 || mode == 2 || mode == 3 || mode == 4)
        {
            arguments[count++] = (char*)"--no-dedup-unwind";
        }
        if (mode == 3)
        {
            arguments[count++] = (char*)"--dedup-unwind";
        }
        if (mode == 7)
        {
            arguments[count++] = (char*)"--lanes";
            arguments[count++] = (char*)"8";
        }
        const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena);
        const ExecutableTestImage image = executable_test_image(bytes);
        const Elf64_Shdr* frames = executable_test_section(&image, ".eh_frame");
        foreign_test_expect(tally, frames != 0 && frames->sh_size != 0, "driver output retains unwind records", name);
        if (mode == 0 || mode == 4)
        {
            baseline[gc] = bytes;
            baseline_size[gc] = frames != 0 ? frames->sh_size : 0;
        }
        else if (mode == 2)
        {
            foreign_test_expect(tally, foreign_driver_test_same(baseline[0], bytes), "last disabling option gives the output without pooling", name);
        }
        else
        {
            foreign_test_expect(tally, frames != 0 && frames->sh_size < baseline_size[gc], "pooling removes duplicate CIE bytes", name);
            if (pooled[gc].pointer == 0)
            {
                pooled[gc] = bytes;
            }
            else
            {
                foreign_test_expect(tally, foreign_driver_test_same(pooled[gc], bytes), "option order and lane count preserve complete pooled output", name);
            }
        }
    }
}

// Frames whose bytes alone put the link's past what may leave a 32-bit reference out of reach, where the symbols that code
// reads through the GOT keep their slots: every lane must say so, from the same numbers. Each lane once added up the
// others' .eh_frame counts while those were being written (#6628), so that a lane that was done early relaxed its share
// of the symbols' loads, and the output's bytes changed from run to run. The last of the sections' lanes has the most to
// do here, since it interns every lane's CIEs before its own, and all of these are distinct. ThreadSanitizer sees such a
// race only in a build at -O1: at -O3 the sum is of vectors, which it doesn't follow.
static void foreign_driver_dedup_test_reach(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    enum
    {
        SYMBOLS = 512,
        SECTIONS = 2000,
        BYTES = SECTIONS * 8 * 24,
        ROUNDS = 4,
    };
    static const char frames[] =
        ".section .note.GNU-stack,\"\",@progbits\n.altmacro\n"
        ".macro load n\n.globl reach_\\n\n.type reach_\\n,@function\nreach_\\n:\nmov reach_\\n@GOTPCREL(%%rip),%%rax\nret\n.size reach_\\n,.-reach_\\n\n.endm\n"
        ".macro cies n\n.section .eh_frame,\"a\",@unwind,unique,\\n\n.p2align 3\n.rept 8\n.long 20,0\n.byte 1\n.asciz \"zR\"\n"
        ".byte 1,0x78,16,1,0x1b,12,7,0x80|(cie&127),0x80|((cie>>7)&127),(cie>>14)&127,0,0\n.set cie,cie+1\n.endr\n.endm\n"
        ".set at,0\n.set cie,0\n.text\n.rept %u\nload %%at\n.set at,at+1\n.endr\n.set at,0\n.rept %u\ncies %%at\n.set at,at+1\n.endr\n";
    static const char entry[] =
        ".section .note.GNU-stack,\"\",@progbits\n.text\n.globl _start\n_start:\nmov $42,%%edi\nmov $60,%%eax\nsyscall\n.bss\n.zero %llu\n";
    const uint64_t saved = arena->length;
    char text[2048];
    snprintf(text, sizeof(text), frames, (unsigned)SYMBOLS, (unsigned)SECTIONS);
    char* objects[4] = { 0 };
    objects[1] = foreign_driver_dedup_compile(tally, directory, "reach_frames", "", text, "s", BUSTER_TEST_CC, arena);
    // The program's zeros, which take no bytes of the file: with every CIE the sum is a sixteenth of their bytes past
    // the limit, less than any lane's share, and in the control as much below it.
    const uint64_t limit = BUSTER_EXECUTABLE_MAX_ADDRESS - BUSTER_EXECUTABLE_BASE - BUSTER_EXECUTABLE_FAR_SLACK;
    uint64_t slots[2] = { 0 };
    for (uint32_t past = 0; objects[1] != 0 && past < 2; past += 1)
    {
        char name[64];
        snprintf(name, sizeof(name), "reach_entry_%u", past);
        snprintf(text, sizeof(text), entry, (unsigned long long)(limit - BYTES + (past != 0 ? BYTES / 16 : -(BYTES / 16))));
        objects[0] = foreign_driver_dedup_compile(tally, directory, name, "", text, "s", BUSTER_TEST_CC, arena);
        objects[2] = (char*)"--lanes";
        String8 one = { 0 };
        for (uint32_t l = 0; objects[0] != 0 && l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            char lanes[16];
            snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
            objects[3] = lanes;
            for (uint32_t round = 0; round < (l == 0 ? 1 : ROUNDS); round += 1)
            {
                const uint64_t mark = arena->length;
                snprintf(name, sizeof(name), "dedup_reach_%u_lanes%u_%u", past, foreign_test_lanes[l], round);
                const String8 output = foreign_driver_test_invoke(tally, directory, name, "-o", objects, 4, true, 42, arena);
                if (l == 0)
                {
                    one = output;
                    const ExecutableTestImage image = executable_test_image_of(output, ET_EXEC);
                    const Elf64_Shdr* got = image.valid ? executable_test_section(&image, ".got") : 0;
                    slots[past] = got != 0 ? got->sh_size / 8 : 0;
                }
                else
                {
                    foreign_test_expect(tally, foreign_driver_test_same(one, output), "every lane has the same answer about the references' reach", name);
                    arena_pop_to(arena, mark);
                }
            }
        }
    }
    foreign_test_expect(tally, slots[0] < SYMBOLS && slots[1] >= SYMBOLS, "the frames' bytes decide whether the symbols keep their slots", 0);
    arena_pop_to(arena, saved);
}

bool foreign_driver_dedup_test(const char* directory, Arena* arena, ForeignTestSystem* system)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = { .check = "foreign command unwind deduplication" };
    foreign_driver_dedup_test_composition(&tally, directory, arena);
    foreign_driver_dedup_test_rules(&tally, directory, arena);
    foreign_driver_dedup_test_exceptions(&tally, directory, arena, system);
    foreign_driver_dedup_test_reach(&tally, directory, arena);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
