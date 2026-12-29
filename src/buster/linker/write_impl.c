// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Private executable writer bodies. linker/write.c includes these for DYNAMIC, EXECUTABLE, fuzz DRIVER and standalone
// users.
#include <buster/base.h>

static uint64_t executable_align(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// ---------------------------------------------------------------------------------------------------------------------
// Patching
//
// What the patch reads: the fixup columns, the symbols' references, sizes and GOT slots, and where the GOT is. Most
// fixups are CALL and PC32: S + A - P into 4 bytes, S being the target's reference. Vector compares of an atom's kinds,
// 64 at a time, find its others (any other kind, or a wide addend). An atom without them goes through
// executable_patch_pc32, a loop built for CALL and PC32 alone (0.37 ns a fixup in L1 on the 9700X, against 0.48 with a
// branch on the kind per fixup and 0.60 with a range check of each value). An atom with them goes through
// executable_patch_mixed, which takes each fixup by its kind, CALL and PC32 inline and the others through
// executable_patch_other, once each (docs/object-writer-and-linker.md, "Patching and writing", has the variants it was
// chosen over). Neither checks a CALL's or PC32's S + A - P: executable_write does that once for every fixup, from the
// largest addend, the image's size and the farthest absolute symbols, and runs every fixup through
// executable_patch_other when it can't rule out a value outside int32.

typedef struct ExecutablePatch ExecutablePatch;
struct ExecutablePatch
{
    const uint32_t* offsets;
    const SymbolId* targets;
    const int32_t* addends;
    const uint8_t* kinds;
    const int64_t* wide_addends;
    const uint32_t* reference;
    // Full addresses of the symbols whose image offset doesn't fit a signed 32-bit reference, for the 64-bit and
    // GOT-mediated fixups that can reach them; null when no symbol is far.
    const uint64_t* far_addresses;
    const uint32_t* got_slots;
    // The TLS pairs' slots (executable_pair_slot), by symbol and independently of initial-exec slots: a shared library's,
    // and a dynamic executable's for the descriptors that don't relax; null without pairs.
    const uint32_t* tlsgd_slots;
    uint64_t tlsld_slot;
    uint64_t tls_block;
    const uint64_t* sizes;
    // The image's base address (BUSTER_EXECUTABLE_BASE, or 0 for a dynamic PIE) and the GOT's image offset.
    uint64_t base;
    uint64_t got;
    // With the static runtime and in a dynamic PIE, the link's __tls_get_addr, or 0: each call of it that follows a
    // general- or local-dynamic access (executable_relaxed_call) is the access's, which its relaxation consumes
    // (executable_relax_tls); a dynamic PIE's other calls of it are an import's.
    SymbolId relaxed;
    // A dynamic executable's bitset of its dynamic symbols, whose general-dynamic accesses relax to initial-exec and
    // whose TLS descriptors take the loader's GOT slot, or 0.
    const uint64_t* imports;
    // A static executable's TLSDESC accesses all relax to local-exec (#5579).
    bool tlsdesc_local;
    // The bitset of the symbols that the GOT's loads and calls relax to (executable_relaxes), or 0 for none.
    const uint64_t* relaxable;
    // A position-dependent dynamic executable's bitset of its dynamic symbols, whose ABS64 fields take address 0, or 0:
    // the loader's relocation fills such a field in an atom it writes whatever the field holds, and one elsewhere is a
    // weak reference to nothing's (executable_is_refused refuses an import's), which GNU ld and lld leave at 0 there,
    // where a stub's address could stand for the symbol (executable_reduce_got). The canonical PLT entries among them
    // keep their stub's address in non-writable fields (#5555).
    uint64_t* canonical;
    const uint64_t* zero_abs64;
    // Whether every fixup goes through executable_patch_other, which checks each value's range.
    bool checked;
};

// A symbol that TLSGD and TLSDESC accesses both reach has two pairs, one after the other: the first is __tls_get_addr's,
// the second the descriptor's. Its slot has this bit.
#define BUSTER_EXECUTABLE_PAIR_BOTH (1u << 31)

// The first slot of the pair that an access of `kind` reads, from its symbol's ExecutablePatch.tlsgd_slots.
static uint64_t executable_pair_slot(uint32_t slot, uint8_t kind)
{
    const bool second = (slot & BUSTER_EXECUTABLE_PAIR_BOTH) != 0 && kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC;
    return (uint64_t)(slot & ~BUSTER_EXECUTABLE_PAIR_BOTH) + (second ? 2 : 0);
}

// S + A - P into each 4-byte field of fixups [begin, end) of an atom at image offset `address` whose bytes are `bytes`,
// taking every fixup as CALL or PC32.
static void executable_patch_pc32(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end)
{
    const uint32_t* offsets = patch->offsets;
    const SymbolId* targets = patch->targets;
    const int32_t* addends = patch->addends;
    const uint32_t* reference = patch->reference;
    FixupId i = begin;
    for (; i + 16 < end; i += 1)
    {
        _mm_prefetch((const char*)&reference[targets[i + 16]], _MM_HINT_T0);
        const uint32_t value = reference[targets[i]] + (uint32_t)addends[i] - (address + offsets[i]);
        memcpy(bytes + offsets[i], &value, sizeof(value));
    }
    for (; i < end; i += 1)
    {
        const uint32_t value = reference[targets[i]] + (uint32_t)addends[i] - (address + offsets[i]);
        memcpy(bytes + offsets[i], &value, sizeof(value));
    }
}

// The value of a symbol's reference as an address: the base plus the image offset, which can be negative (the image
// offset of address 0, for a weak symbol defined nowhere).
static int64_t executable_address(const ExecutablePatch* patch, SymbolId symbol)
{
    const uint64_t far = patch->far_addresses != 0 ? patch->far_addresses[symbol] : 0;
    return far != 0 ? (int64_t)far : (int64_t)patch->base + (int32_t)patch->reference[symbol];
}

// A general- or local-dynamic TLS access (a TLSGD or TLSLD fixup, `fixup`, of the fixups [begin, end) of an atom whose
// bytes are `bytes`) relaxed to local-exec, as GNU ld and lld relax them in an executable: whether it is one of the
// sequences they take, its call of __tls_get_addr (patch->relaxed) the next fixup, through the PLT or the GOT (a
// CALL_GOT fixup, or a GOTPCREL one, which GNU as 2.42 writes for the general-dynamic access's prefixed call), with
// the bytes they take. The general-dynamic access, 66 48 8d 3d <x@tlsgd> then 66 66 48 e8 <__tls_get_addr@plt> or
// 66 48 ff 15 <__tls_get_addr@gotpcrel>, 16 bytes, becomes mov %fs:0, %rax; lea x@tpoff(%rax), %rax (64 48 8b 04 25
// 00 00 00 00 48 8d 80 <x@tpoff>); the local-dynamic one, 48 8d 3d <x@tlsld> then e8 <...@plt> (12 bytes) or ff 15
// <...@gotpcrel> (13), mov %fs:0, %rax after three or four 0x66 prefixes, so that its DTPOFF32 fields, which then add
// to the thread pointer, hold offsets from it. The call's fixup patches nothing (executable_relaxed_call). In a dynamic
// PIE, a general-dynamic access to an import (patch->imports), whose offset from the thread pointer is the loader's to
// know, becomes initial-exec instead, as GNU ld and lld relax it: mov %fs:0, %rax; add x@gottpoff(%rip), %rax (64 48 8b
// 04 25 00 00 00 00 48 03 05 <x@gottpoff>), reading the import's GOT slot, which a TPOFF64 relocation fills. The atom is
// at image offset `address`.
static bool executable_relax_tls(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end, FixupId fixup)
{
    static const uint8_t gd_lea[4] = { 0x66, 0x48, 0x8d, 0x3d };
    static const uint8_t gd_plt[4] = { 0x66, 0x66, 0x48, 0xe8 };
    static const uint8_t gd_got[4] = { 0x66, 0x48, 0xff, 0x15 };
    static const uint8_t ld_lea[3] = { 0x48, 0x8d, 0x3d };
    static const uint8_t ld_plt[1] = { 0xe8 };
    static const uint8_t ld_got[2] = { 0xff, 0x15 };
    static const uint8_t gd_le[12] = { 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x80 };
    static const uint8_t gd_ie[12] = { 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0x48, 0x03, 0x05 };
    static const uint8_t ld_le[13] = { 0x66, 0x66, 0x66, 0x66, 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00 };
    const bool gd = (patch->kinds[fixup] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_TLSGD;
    const uint32_t offset = patch->offsets[fixup];
    const uint32_t lea_bytes = gd ? 4 : 3;
    const FixupId next = fixup + 1;
    const uint8_t next_kind = next < end ? patch->kinds[next] & BUSTER_LINK_FIXUP_KIND : 0;
    const bool plt = next_kind == BUSTER_LINK_FIXUP_CALL;
    const bool got = next_kind == BUSTER_LINK_FIXUP_CALL_GOT || next_kind == BUSTER_LINK_FIXUP_GOTPCREL;
    // The call's field after the access's: 8 bytes on for a general-dynamic one in either form, 5 or 6 for a
    // local-dynamic one.
    const uint32_t distance = gd ? 8 : (plt ? 5 : 6);
    const uint32_t call_bytes = gd ? 4 : (plt ? 1 : 2);
    const uint8_t* call_form = gd ? (plt ? gd_plt : gd_got) : (plt ? ld_plt : ld_got);
    const bool call = (plt || got) && patch->relaxed != 0 && patch->targets[next] == patch->relaxed && patch->offsets[next] == offset + distance &&
                      offset >= lea_bytes && (patch->kinds[fixup] & BUSTER_LINK_FIXUP_WIDE) == 0 && patch->addends[fixup] == -4;
    const bool matches = call && memcmp(bytes + offset - lea_bytes, gd ? gd_lea : ld_lea, lea_bytes) == 0 &&
                         memcmp(bytes + offset + distance - call_bytes, call_form, call_bytes) == 0;
    const SymbolId target = patch->targets[fixup];
    const bool imported = patch->imports != 0 && (patch->imports[target / 64] >> (target % 64) & 1) != 0;
    if (matches && gd)
    {
        // The import's G - P, from the end of the add's field 8 bytes on (both are in the image), or the thread-local's
        // offset from the thread pointer.
        const int32_t field = imported ? (int32_t)(patch->got + 8 * (uint64_t)patch->got_slots[target] - (address + offset + distance + 4))
                                       : (int32_t)patch->reference[target];
        memcpy(bytes + offset - lea_bytes, imported ? gd_ie : gd_le, sizeof(gd_le));
        memcpy(bytes + offset + distance, &field, sizeof(field));
    }
    else if (matches)
    {
        // Three prefixes before the PLT's form's 12 bytes, four before the GOT's 13.
        const uint32_t prefixes = plt ? 1 : 0;
        memcpy(bytes + offset - lea_bytes, ld_le + prefixes, sizeof(ld_le) - prefixes);
    }
    return matches && begin <= fixup;
}

// Whether a fixup, of kind `kind` with its BUSTER_LINK_FIXUP_WIDE bit and its addend column, relaxes to reach `target`
// directly: a CALL_GOT or a LOAD_GOT whose addend is -4, to a symbol of the image's that isn't an IFUNC
// (patch->relaxable), as GNU ld and lld relax them in an executable. lld's rule (its RelocScan::process and
// X86_64::adjustGotPcExpr) is a target that isn't preemptible, an IFUNC, absolute, thread-local or undefined, which in an
// executable is a symbol of relocation class RELATIVE (executable_relocation_class) that isn't an IFUNC: a load or call
// of one then needs no slot, and a static PIE needs it: its GOT's slots are relocated by the program's own startup
// (glibc's _dl_relocate_static_pie), which rcrt1.o's _start reaches by a call through __libc_start_main's slot, and
// libc.a's code before it reads others; both linkers' links without relaxation fault there. An output whose symbols can
// be preempted (-shared) leaves those out of the bitset too (executable_mark_relaxable).
static bool executable_relaxes(const ExecutablePatch* patch, uint8_t kind, int32_t addend, SymbolId target)
{
    const bool loads = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
    const bool far = patch->far_addresses != 0 && patch->far_addresses[target] != 0;
    return patch->relaxable != 0 && loads && addend == -4 && !far && (patch->relaxable[target / 64] >> (target % 64) & 1) != 0;
}

// Whether a relaxing CALL_GOT, its field at `offset` of `bytes`, is a jmp: ff 25, or e9 once relaxed (the forms
// executable_relax_got writes are taken for theirs too, so that a link written again relaxes alike).
static bool executable_got_jump(const uint8_t* bytes, uint32_t offset, uint8_t kind)
{
    const bool call_got = (kind & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_CALL_GOT;
    return call_got && (bytes[offset - 2] == 0xff ? bytes[offset - 1] == 0x25 : bytes[offset - 2] == 0xe9);
}

// Rewrites a relaxing CALL_GOT's or LOAD_GOT's instruction (executable_relaxes), its field at `offset` of `bytes`, to
// reach its target directly, with `field` the new form's rel32, as GNU ld and lld rewrite them: call [rip + slot]
// (ff 15) to addr32 call (67 e8), the same field; jmp [rip + slot] (ff 25) to jmp (e9) a byte earlier, its rel32 S + A
// - P + 1, and a nop after; mov r64 or r32, [rip + slot] (REX 8b) to lea (8d). The import and link_add_code_fixups give the
// kinds only these instructions, whose fields end them (executable_fixup_extent's bytes).
static void executable_relax_got(uint8_t* bytes, uint32_t offset, uint8_t kind, bool jump, uint32_t field)
{
    if ((kind & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_LOAD_GOT)
    {
        bytes[offset - 2] = 0x8d;
        memcpy(bytes + offset, &field, sizeof(field));
    }
    else if (jump)
    {
        bytes[offset - 2] = 0xe9;
        memcpy(bytes + offset - 1, &field, sizeof(field));
        bytes[offset + 3] = 0x90;
    }
    else
    {
        bytes[offset - 2] = 0x67;
        bytes[offset - 1] = 0xe8;
        memcpy(bytes + offset, &field, sizeof(field));
    }
}

// Whether a call of __tls_get_addr (patch->relaxed), fixup `fixup` of [begin, end), is a general- or local-dynamic
// access's, which executable_relax_tls relaxed with it: the fixup before it is the access's, which checked the call.
static bool executable_relaxed_call(const ExecutablePatch* patch, FixupId begin, FixupId fixup)
{
    const uint8_t previous = fixup > begin ? patch->kinds[fixup - 1] & BUSTER_LINK_FIXUP_KIND : 0;
    return previous == BUSTER_LINK_FIXUP_TLSGD || previous == BUSTER_LINK_FIXUP_TLSLD;
}

// Fixup `fixup` of an atom at image offset `address`, of any kind and either addend, among the atom's fixups [begin,
// end) that the patch takes (a TLS access's relaxation reads its call's): whether its value fits its field. The patch
// comes by value, so that once inlined its columns stay in registers across the stores to the bytes, which could alias
// anything.
BUSTER_INLINE bool executable_patch_other(ExecutablePatch patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end, FixupId fixup)
{
    const uint8_t kind = patch.kinds[fixup] & BUSTER_LINK_FIXUP_KIND;
    const SymbolId target = patch.targets[fixup];
    const int32_t addend_column = patch.addends[fixup];
    const uint32_t offset = patch.offsets[fixup];
    // A dynamic executable's local TLS descriptor access relaxes to local-exec (#5579) as lld and GNU ld do:
    // `lea x@tlsdesc(%rip), %rax; call *x@tlscall(%rax)` (48 8d 05 disp32; ff 10) becomes `mov $imm32, %rax;
    // xchg %ax, %ax` (48 c7 c0 imm32; 66 90), and a static executable's every one does. The module base's immediate
    // is 0; a TLS symbol's is its TPOFF.
    const bool tlsdesc_relaxing = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC &&
                                  (patch.tlsdesc_local || (patch.imports != 0 && (patch.imports[target / 64] >> (target % 64) & 1) == 0));
    const FixupId tlsdesc_next = fixup + 1;
    const bool tlsdesc_paired = !tlsdesc_relaxing ||
                                (offset >= 3 && tlsdesc_next < end && (patch.kinds[tlsdesc_next] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_TLSDESC_CALL &&
                                 patch.targets[tlsdesc_next] == target && patch.offsets[tlsdesc_next] == offset + 4 && bytes[offset - 3] == 0x48 &&
                                 bytes[offset - 2] == 0x8d && bytes[offset - 1] == 0x05 && bytes[offset + 4] == 0xff && bytes[offset + 5] == 0x10);
    const bool tlsdesc_relaxed = tlsdesc_relaxing && tlsdesc_paired;
    const int64_t addend = (patch.kinds[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0 ? patch.wide_addends[(uint32_t)addend_column] : addend_column;
    // P, S and G as addresses: P and G are in the image, below 2^31, and S is as executable_address gives it. P's sum is
    // modulo 2^32, since a run of an .eh_frame atom can have an `address` before the image (ExecutableFrameRun).
    const int64_t place = (int64_t)(patch.base + (uint32_t)(address + offset));
    const int64_t symbol = executable_address(&patch, target);
    const int64_t slot = (int64_t)(patch.base + patch.got) + 8 * (int64_t)patch.got_slots[target];
    const bool relaxes = executable_relaxes(&patch, patch.kinds[fixup], addend_column, target);
    const bool jump = relaxes && executable_got_jump(bytes, offset, kind);
    // The value modulo 2^64 (#4819): a wide addend is a crafted ELF's r_addend in full int64 range and a size is a
    // symbol's st_size, so symbol + addend can pass int64's end; every linker computes these additions modulo 2^64,
    // and the width 4 range tests below ask the same of the wrapped value, never of a signed sum.
    uint64_t value = 0;
    // The value's width and range: 8 bytes, 4 that must sign-extend to it, or 4 that must zero-extend to it.
    uint32_t width = 4;
    bool zero_extended = false;
    bool either_extended = false;
    switch (kind)
    {
        case BUSTER_LINK_FIXUP_CALL:
        case BUSTER_LINK_FIXUP_PC32:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_CALL_GOT:
        case BUSTER_LINK_FIXUP_LOAD_GOT:
            // A relaxing one's S + A - P, a jmp's from its end a byte nearer.
            value = relaxes ? (uint64_t)symbol + (uint64_t)addend - (uint64_t)place + (jump ? 1 : 0) : (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_GOTPCREL:
        case BUSTER_LINK_FIXUP_GOTTPOFF:
        case BUSTER_LINK_FIXUP_GOTPC32:
            value = (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_GOTPC64:
            value = (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_GOT64:
            // The slot's offset from the GOT's base, a link-time constant (#5581).
            value = 8 * (uint64_t)patch.got_slots[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_GOTOFF64:
        case BUSTER_LINK_FIXUP_PLTOFF64:
            // S (or its stub) measured from the GOT's base: patch.got is the base's offset in the image.
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)(patch.base + patch.got);
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_TPOFF32:
            // A TLS symbol's reference is its offset from the thread pointer.
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend;
            break;
        case BUSTER_LINK_FIXUP_ABS64:
        {
            const bool canonical = patch.canonical != 0 && (patch.canonical[target / 64] >> (target % 64) & 1) != 0;
            value = (uint64_t)(patch.zero_abs64 != 0 && (patch.zero_abs64[target / 64] >> (target % 64) & 1) != 0 && !canonical ? 0 : symbol) + (uint64_t)addend;
            width = 8;
            break;
        }
        case BUSTER_LINK_FIXUP_PC64:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_ABS32:
            value = (uint64_t)symbol + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_ABS32S:
            value = (uint64_t)symbol + (uint64_t)addend;
            break;
        case BUSTER_LINK_FIXUP_ABS8:
            value = (uint64_t)symbol + (uint64_t)addend;
            width = 1;
            either_extended = true;
            break;
        case BUSTER_LINK_FIXUP_ABS16:
            value = (uint64_t)symbol + (uint64_t)addend;
            width = 2;
            either_extended = true;
            break;
        case BUSTER_LINK_FIXUP_PC8:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 1;
            break;
        case BUSTER_LINK_FIXUP_PC16:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 2;
            break;
        case BUSTER_LINK_FIXUP_GOT32:
            value = 8 * (uint64_t)patch.got_slots[target] + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_SIZE32:
            value = patch.sizes[target] + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_SIZE64:
            value = patch.sizes[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_DTPOFF32:
            // A shared library keeps the module base; a relaxed executable uses the thread pointer.
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend + (uint64_t)patch.tls_block;
            break;
        case BUSTER_LINK_FIXUP_TPOFF64:
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_DTPOFF64:
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend + (uint64_t)patch.tls_block;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_TLSGD:
        case BUSTER_LINK_FIXUP_TLSLD:
        case BUSTER_LINK_FIXUP_GOTPC32_TLSDESC:
            // A relaxed descriptor's immediate is its symbol's thread-pointer offset or the module base's 0.
            value = tlsdesc_relaxing ? (uint64_t)patch.reference[target]
                    : patch.tlsgd_slots != 0 ? patch.base + patch.got + 8 * (kind == BUSTER_LINK_FIXUP_TLSLD ? patch.tlsld_slot : executable_pair_slot(patch.tlsgd_slots[target], kind)) +
                                                   (uint64_t)addend - (uint64_t)place
                                             : 0;
            break;
        case BUSTER_LINK_FIXUP_TLSDESC_CALL:
            // The access's call marker (#4944): no field of its own, patched nowhere.
            value = 0;
            break;
        default:
            // No other kind fits a field: link_check refuses kinds that don't exist, and TLSGD and TLSLD, relaxed with
            // their calls below, write their sequences' bytes.
            width = 0;
            break;
    }
    // A TLS access's relaxation, and its call, which writes nothing (the access did): in every executable, whose pairs
    // are only its descriptors'.
    const bool tls_access = (kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD) && (patch.tlsgd_slots == 0 || patch.imports != 0);
    const bool relaxed_call = !tls_access && patch.relaxed != 0 && target == patch.relaxed && executable_relaxed_call(&patch, begin, fixup);
    width = tls_access || relaxed_call ? 0 : width;
    const bool sequence = tls_access ? executable_relax_tls(&patch, bytes, address, begin, end, fixup) : relaxed_call;
    // Width 4 sign-extended fits exactly when the wrapped value passes int32's ends: +2^31 wraps the negative half
    // onto [0, 2^31), so one unsigned test covers both (#4819).
    const uint64_t limit = width == 1 ? 0xffu : width == 2 ? 0xffffu : (uint64_t)UINT32_MAX;
    const uint64_t half = width == 1 ? 0x80u : width == 2 ? 0x8000u : (uint64_t)0x80000000u;
    const bool fits = tlsdesc_paired && (sequence || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL || width == 8 || tlsdesc_relaxed ||
                                         (width != 0 && ((zero_extended ? value <= limit : value + half <= limit) || (either_extended && value + half <= limit))));
    // An unpaired TLSDESC access (a static image) has no descriptor to name: the value above is 0 for it, which
    // must fail the link rather than patch silently (#4944).
    const bool unpaired_tlsdesc = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC && patch.tlsgd_slots == 0 && !tlsdesc_relaxing;
    // A value that doesn't fit fails the link, and its field is zeroed over what executable_patch_pc32 wrote, so that
    // either path leaves the same bytes.
    value = fits && !unpaired_tlsdesc ? value : 0;
    if (sequence)
    {
        // The relaxation wrote the access's bytes, its call's among them.
    }
    else if (relaxes)
    {
        executable_relax_got(bytes, offset, kind, jump, (uint32_t)value);
    }
    else if (width == 8)
    {
        memcpy(bytes + offset, &value, 8);
    }
    else if (width == 1)
    {
        bytes[offset] = (uint8_t)value;
    }
    else if (width == 2)
    {
        const uint16_t narrow = (uint16_t)value;
        memcpy(bytes + offset, &narrow, 2);
    }
    else if (kind != BUSTER_LINK_FIXUP_TLSDESC_CALL)
    {
        const uint32_t narrow = (uint32_t)value;
        memcpy(bytes + offset, &narrow, 4);
    }
    if (tlsdesc_relaxed)
    {
        bytes[offset - 3] = 0x48;
        bytes[offset - 2] = 0xc7;
        bytes[offset - 1] = 0xc0;
        bytes[offset + 4] = 0x66;
        bytes[offset + 5] = 0x90;
    }
    return fits && !unpaired_tlsdesc;
}

// S + A (64-bit, image base plus signed 32-bit symbol reference) into each 8-byte field of ABS64 fixups [begin, end).
static void executable_patch_abs64(const ExecutablePatch* patch, uint8_t* bytes, FixupId begin, FixupId end)
{
    const uint32_t* offsets = patch->offsets;
    const SymbolId* targets = patch->targets;
    const int32_t* addends = patch->addends;
    const uint32_t* reference = patch->reference;
    const uint64_t base = patch->base;
    for (FixupId i = begin; i < end; i += 1)
    {
        if (i + 16 < end)
        {
            _mm_prefetch((const char*)&reference[targets[i + 16]], _MM_HINT_T0);
        }
        const uint64_t value = base + (uint64_t)(int64_t)(int32_t)reference[targets[i]] + (uint64_t)(int64_t)addends[i];
        memcpy(bytes + offsets[i], &value, sizeof(value));
    }
}

// Fixups [slice_begin, slice_end) of an atom whose full fixups are [atom_begin, atom_end) at image offset `address`,
// each by its kind, unchecked: CALL and PC32 inline, ABS64 and TPOFF32 inline, relaxing GOT loads/calls, and the rest
// through executable_patch_other with the atom's full bounds for TLS sequence detection. Returns the first failing
// fixup, or 0.
BUSTER_INLINE FixupId executable_patch_mixed(ExecutablePatch patch, uint8_t* bytes, uint32_t address, FixupId atom_begin, FixupId atom_end, FixupId slice_begin,
                                               FixupId slice_end)
{
    FixupId result = 0;
    const uint32_t got = (uint32_t)patch.got;
    for (FixupId i = slice_begin; i < slice_end; i += 1)
    {
        if (i + 16 < slice_end)
        {
            _mm_prefetch((const char*)&patch.reference[patch.targets[i + 16]], _MM_HINT_T0);
        }
        const uint8_t kind = patch.kinds[i];
        const uint32_t offset = patch.offsets[i];
        const SymbolId target = patch.targets[i];
        const int32_t addend = patch.addends[i];
        const bool relaxed = patch.relaxed != 0 && target == patch.relaxed;
        if (relaxed && executable_relaxed_call(&patch, atom_begin, i))
        {
            // The TLS access's relaxation consumed this call and wrote the whole sequence.
            continue;
        }
        if ((kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PC32) && !relaxed)
        {
            const uint32_t value = patch.reference[target] + (uint32_t)addend - (address + offset);
            memcpy(bytes + offset, &value, sizeof(value));
        }
        else if (executable_relaxes(&patch, kind, addend, target))
        {
            const bool jump = executable_got_jump(bytes, offset, kind);
            const uint32_t value = patch.reference[target] + (uint32_t)addend - (address + offset) + (jump ? 1u : 0u);
            executable_relax_got(bytes, offset, kind, jump, value);
        }
        else if ((kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_GOTTPOFF ||
                  kind == BUSTER_LINK_FIXUP_GOTPC32) && !relaxed)
        {
            const uint32_t value = got + 8 * patch.got_slots[target] + (uint32_t)addend - (address + offset);
            memcpy(bytes + offset, &value, sizeof(value));
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS64)
        {
            const bool canonical = patch.canonical != 0 && (patch.canonical[target / 64] >> (target % 64) & 1) != 0;
            const bool zero = patch.zero_abs64 != 0 && (patch.zero_abs64[target / 64] >> (target % 64) & 1) != 0 && !canonical;
            const uint64_t value = (zero ? 0u : patch.base + (uint64_t)(int64_t)(int32_t)patch.reference[target]) + (uint64_t)(int64_t)addend;
            memcpy(bytes + offset, &value, sizeof(value));
        }
        else if (kind == BUSTER_LINK_FIXUP_TPOFF32)
        {
            const int64_t tls = (int64_t)(int32_t)patch.reference[target] + addend;
            if (tls == (int32_t)tls)
            {
                const uint32_t value = (uint32_t)tls;
                memcpy(bytes + offset, &value, sizeof(value));
            }
            else
            {
                const bool fits = executable_patch_other(patch, bytes, address, atom_begin, atom_end, i);
                result = result == 0 && !fits ? i : result;
            }
        }
        else
        {
            const bool fits = executable_patch_other(patch, bytes, address, atom_begin, atom_end, i);
            result = result == 0 && !fits ? i : result;
        }
    }
    return result;
}

// Patches fixups [begin, end) of an atom at image offset `address`, all within `bytes`: each 64-fixup group through
// executable_patch_pc32 if all CALL/PC32, executable_patch_abs64 if all plain ABS64, run-split when sparse non-PC32
// and relaxed == 0, or executable_patch_mixed. Returns the first fixup whose value doesn't fit its field, or 0.
static FixupId executable_patch_range(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end)
{
    const ExecutablePatch local = *patch;
    FixupId result = 0;
    if (local.checked)
    {
        for (FixupId i = begin; i < end; i += 1)
        {
            const bool fits = executable_patch_other(local, bytes, address, begin, end, i);
            result = result == 0 && !fits ? i : result;
        }
    }
    else
    {
        const __m512i call_kind = _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL);
        const __m512i pc32_kind = _mm512_set1_epi8(BUSTER_LINK_FIXUP_PC32);
        const __m512i abs64_kind = _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS64);
        for (FixupId group = begin; group < end; group += 64)
        {
            const uint64_t count = end - group;
            const FixupId group_end = count >= 64 ? group + 64 : end;
            const __mmask64 valid = count >= 64 ? ~0ull : (1ull << count) - 1;
            const __m512i loaded = _mm512_maskz_loadu_epi8(valid, local.kinds + group);
            const __mmask64 pc32 = _mm512_cmpeq_epi8_mask(loaded, call_kind) | _mm512_cmpeq_epi8_mask(loaded, pc32_kind);
            const __mmask64 abs64 = _mm512_cmpeq_epi8_mask(loaded, abs64_kind);
            const uint8_t prev_kind = group > begin && local.relaxed != 0 ? (local.kinds[group - 1] & BUSTER_LINK_FIXUP_KIND) : 0;
            const bool tls_prev = prev_kind == BUSTER_LINK_FIXUP_TLSGD || prev_kind == BUSTER_LINK_FIXUP_TLSLD;
            const uint64_t other = (uint64_t)(valid & ~pc32);
            if (!tls_prev && other == 0)
            {
                executable_patch_pc32(&local, bytes, address, group, group_end);
            }
            else if (!tls_prev && local.zero_abs64 == 0 && (valid & ~abs64) == 0)
            {
                executable_patch_abs64(&local, bytes, group, group_end);
            }
            else if (!tls_prev && local.relaxed == 0 && (uint32_t)__builtin_popcountll(other) <= 16)
            {
                FixupId cur = group;
                for (uint64_t rem = other; rem != 0; rem &= rem - 1)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(rem);
                    if (cur < group + bit)
                    {
                        executable_patch_pc32(&local, bytes, address, cur, group + bit);
                    }
                    const FixupId failed = executable_patch_mixed(local, bytes, address, begin, end, group + bit, group + bit + 1);
                    result = result == 0 ? failed : result;
                    cur = group + bit + 1;
                }
                if (cur < group_end)
                {
                    executable_patch_pc32(&local, bytes, address, cur, group_end);
                }
            }
            else
            {
                const FixupId failed = executable_patch_mixed(local, bytes, address, begin, end, group, group_end);
                result = result == 0 ? failed : result;
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The file

// Multi-iovec fallback for executable_write_all so the 1-piece pwrite fast path avoids the 16 KB iovec stack array.
static int executable_write_all_many(int file, const struct iovec* pieces, uint64_t piece_count, uint64_t offset, bool sequential)
{
    // IOV_MAX on Linux.
    enum
    {
        MAX_PIECES = 1024,
    };
    struct iovec window[MAX_PIECES];
    uint64_t next = 0;
    uint64_t skip = 0;
    int result = 0;
    while (result == 0 && next < piece_count)
    {
        uint64_t count = 0;
        for (uint64_t i = next; i < piece_count && count < MAX_PIECES; i += 1)
        {
            const uint64_t from = i == next ? skip : 0;
            window[count].iov_base = (uint8_t*)pieces[i].iov_base + from;
            window[count].iov_len = pieces[i].iov_len - from;
            count += 1;
        }
        const ssize_t written = sequential ? writev(file, window, (int)count) : pwritev(file, window, (int)count, (off_t)offset);
        if (written < 0 && errno != EINTR)
        {
            result = errno;
        }
        else if (written == 0)
        {
            result = EIO;
        }
        else if (written > 0)
        {
            offset += (uint64_t)written;
            uint64_t left = (uint64_t)written;
            while (next < piece_count && left >= pieces[next].iov_len - skip)
            {
                left -= pieces[next].iov_len - skip;
                skip = 0;
                next += 1;
            }
            skip += left;
        }
    }
    return result;
}

// A write of the output: pieces from file offset `offset`, or with `sequential` at the file's position, all of them,
// resumed after short writes and signals. Returns 0, or the errno of the call that failed.
static int executable_write_all(int file, const struct iovec* pieces, uint64_t piece_count, uint64_t offset, bool sequential)
{
    int result = 0;
    if (piece_count == 1 && !sequential)
    {
        const uint8_t* bytes = (const uint8_t*)pieces[0].iov_base;
        const uint64_t total = pieces[0].iov_len;
        uint64_t done = 0;
        while (result == 0 && done < total)
        {
            const ssize_t written = pwrite(file, bytes + done, total - done, (off_t)(offset + done));
            if (written < 0 && errno != EINTR)
            {
                result = errno;
            }
            else if (written == 0)
            {
                result = EIO;
            }
            else if (written > 0)
            {
                done += (uint64_t)written;
            }
        }
    }
    else
    {
        result = executable_write_all_many(file, pieces, piece_count, offset, sequential);
    }
    return result;
}

// The output, open for writing: its descriptor, how it is being written, and for a renamed one the name it is written
// under. Paths are copied with a NUL for the system calls.
#define BUSTER_EXECUTABLE_PATH_BYTES 4096
// The name of the file written beside the output, in its directory: its own, since the output's may leave no room under
// NAME_MAX for a suffix. The prefix, the process id, a dash and 16 random hexadecimal digits: at most 46 bytes and a NUL.
// And how many random names to try before giving up.
#define BUSTER_EXECUTABLE_TEMPORARY_PREFIX ".buster-executable-"
#define BUSTER_EXECUTABLE_TEMPORARY_NAME_BYTES 48
#define BUSTER_EXECUTABLE_NAME_ATTEMPTS 16

typedef struct ExecutableFile ExecutableFile;
struct ExecutableFile
{
    int descriptor;
    ExecutableWrite write;
    // A normal shared-library output is published by rename, including its first creation.
    bool temporary;
    // The output's size and mode when it existed and is written in place.
    uint64_t old_size;
    uint32_t old_mode;
    // A MAP_SHARED writable mapping of the whole output (a multi-lane link's, ExecutableShared.mapped_output), which
    // executable_close unmaps: until then it holds the output open for writing, as its descriptor does.
    uint8_t* mapped;
    uint64_t mapped_size;
    char path[BUSTER_EXECUTABLE_PATH_BYTES];
    char written_path[BUSTER_EXECUTABLE_PATH_BYTES + BUSTER_EXECUTABLE_TEMPORARY_NAME_BYTES];
};

// Records a failed system call in the result.
static void executable_fail_file(ExecutableResult* result, const char* call, int error)
{
    if (result->error == EXECUTABLE_ERROR_NONE)
    {
        result->error = EXECUTABLE_ERROR_FILE;
        result->call = call;
        result->system_error = error;
    }
}

// Opens the output, by what lstat finds at its path: lstat opens nothing, which a FIFO would count as a reader or a
// writer, and needs no permission on the file.
//   - Without `replace`, a regular file with one link that this process's user owns is opened with O_RDWR and written in place.
//   - One that is running (ETXTBSY), has other links or another owner, and a symbolic link (replaced, not written
//     through) get a new file in the output's directory, under a random name of its own, renamed over them at the end.
//   - With `replace`, a normal output is always written beside its path and renamed over it: mapped libraries aren't
//     protected by ETXTBSY. A path with nothing there otherwise gets a new file, and a directory is an error.
//   - A file of another type (/dev/null, a FIFO) is opened once, with O_WRONLY, and written in order, as GNU ld and lld
//     write into one rather than replace it.
// fstat then checks what was opened, in case the path changed after lstat: a file opened in place that no longer
// qualifies, or a regular file opened as another type, is closed, and the output written beside it. Never O_TRUNC: on
// btrfs it costs 58 µs for 16 KB and 10 ms for 4 MB (docs/object-writer-and-linker.md, "The floors").
static bool executable_open(ExecutableFile* file, String8 path, bool replace, ExecutableResult* result)
{
    bool opened = path.length != 0 && path.length < BUSTER_EXECUTABLE_PATH_BYTES;
    file->descriptor = -1;
    file->write = EXECUTABLE_WRITE_NONE;
    file->temporary = false;
    file->mapped = 0;
    file->mapped_size = 0;
    if (!opened)
    {
        executable_fail_file(result, "the path", ENAMETOOLONG);
    }
    else
    {
        memcpy(file->path, path.pointer, path.length);
        file->path[path.length] = 0;
        memcpy(file->written_path, file->path, path.length + 1);
        struct stat found;
        const int found_error = lstat(file->path, &found) == 0 ? 0 : errno;
        const mode_t type = found_error == 0 ? found.st_mode & S_IFMT : 0;
        const bool special = type != 0 && type != S_IFREG && type != S_IFLNK && type != S_IFDIR;
        if (!replace && type == S_IFREG && found.st_nlink == 1 && found.st_uid == geteuid())
        {
            file->descriptor = open(file->path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        }
        else if (special)
        {
            // A FIFO's open waits for a reader.
            file->descriptor = open(file->path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NOCTTY);
        }
        const int open_error = file->descriptor < 0 ? errno : 0;
        struct stat status;
        const bool known = file->descriptor >= 0 && fstat(file->descriptor, &status) == 0;
        const bool regular = known && S_ISREG(status.st_mode);
        if (!special && regular && status.st_nlink == 1 && status.st_uid == geteuid())
        {
            file->write = EXECUTABLE_WRITE_IN_PLACE;
            file->old_size = (uint64_t)status.st_size;
            file->old_mode = (uint32_t)status.st_mode & 07777;
        }
        else if (special && file->descriptor >= 0 && !regular)
        {
            file->write = EXECUTABLE_WRITE_SEQUENTIAL;
        }
        else if (special && file->descriptor < 0)
        {
            executable_fail_file(result, "open", open_error);
            opened = false;
        }
        else if (type == S_IFDIR)
        {
            executable_fail_file(result, "open", EISDIR);
            opened = false;
        }
        else if (found_error != 0 && found_error != ENOENT)
        {
            executable_fail_file(result, "lstat", found_error);
            opened = false;
        }
        else
        {
            if (file->descriptor >= 0)
            {
                close(file->descriptor);
            }
            // The path itself when nothing is there and replacement isn't required, once; otherwise random names in
            // its directory, so that a file a killed link left doesn't block the next ones.
            const bool absent = found_error == ENOENT;
            file->temporary = !absent || replace;
            const char* slash = strrchr(file->path, '/');
            const uint64_t directory_bytes = slash != 0 ? (uint64_t)(slash - file->path) + 1 : 0;
            const uint32_t attempts = file->temporary ? BUSTER_EXECUTABLE_NAME_ATTEMPTS : 1;
            file->descriptor = -1;
            int create_error = EEXIST;
            for (uint32_t attempt = 0; file->descriptor < 0 && create_error == EEXIST && attempt < attempts; attempt += 1)
            {
                if (file->temporary)
                {
                    uint64_t random = 0;
                    if (getrandom(&random, sizeof(random), GRND_NONBLOCK) != (ssize_t)sizeof(random))
                    {
                        random = __rdtsc();
                    }
                    snprintf(file->written_path + directory_bytes, BUSTER_EXECUTABLE_TEMPORARY_NAME_BYTES, BUSTER_EXECUTABLE_TEMPORARY_PREFIX "%d-%016llx", (int)getpid(),
                             (unsigned long long)random);
                }
                file->descriptor = open(file->written_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0777);
                create_error = file->descriptor < 0 ? errno : 0;
            }
            file->write = absent ? EXECUTABLE_WRITE_CREATED : EXECUTABLE_WRITE_RENAMED;
            opened = file->descriptor >= 0;
            if (!opened)
            {
                executable_fail_file(result, "open", create_error);
                file->write = EXECUTABLE_WRITE_NONE;
            }
        }
    }
    return opened;
}

// Finishes the output: unmaps any shared output mapping first, then in place sets its size and mode if they changed;
// then closes it and, for a file written beside the output, renames it over the output. If the link failed (`keep`
// false), removes what was written instead, but for a file of another type, which was the user's. Returns whether it
// all succeeded.
//
// The mapping goes here even in a process that exits next (link-foreign's, #4273), which leaves its inputs' mappings to
// the exit: its reference to the file, opened for writing, keeps the output open for writing, so that an exec of the
// output fails with ETXTBSY until the address space is torn down (#5055). That can be after the linker's parent has
// seen it exit: whoever holds the last reference to the address space tears it down, such as a reader of the
// process's /proc/PID/stat as it exits, the exit helper (#1444) or the kernel's worker where it takes the teardown. A
// build that runs what it has just linked, as a configure check or a test does, must find the output closed.
static bool executable_close(ExecutableFile* file, uint64_t size, bool keep, ExecutableResult* result)
{
    bool kept = keep;
    if (file->mapped != 0)
    {
        munmap(file->mapped, file->mapped_size);
        file->mapped = 0;
        file->mapped_size = 0;
    }
    if (kept && file->write == EXECUTABLE_WRITE_IN_PLACE)
    {
        // umask can only be read by setting it, and no other thread creates files meanwhile.
        const mode_t mask = umask(0);
        umask(mask);
        const uint32_t mode = 0777 & ~(uint32_t)mask;
        if (file->old_size != size && ftruncate(file->descriptor, (off_t)size) != 0)
        {
            executable_fail_file(result, "ftruncate", errno);
            kept = false;
        }
        if (kept && file->old_mode != mode && fchmod(file->descriptor, mode) != 0)
        {
            executable_fail_file(result, "fchmod", errno);
            kept = false;
        }
    }
    if (close(file->descriptor) != 0 && kept)
    {
        executable_fail_file(result, "close", errno);
        kept = false;
    }
    if (kept && file->temporary && rename(file->written_path, file->path) != 0)
    {
        executable_fail_file(result, "rename", errno);
        kept = false;
    }
    if (!kept && file->write != EXECUTABLE_WRITE_SEQUENTIAL)
    {
        // A first shared publication is CREATED too: on failure remove only its temporary, never the destination.
        const char* removed = file->temporary ? file->written_path : file->path;
        unlink(removed);
    }
    file->descriptor = -1;
    return kept;
}

// ---------------------------------------------------------------------------------------------------------------------
// Layout
//
// The atoms are counted and placed by bucket: a class and an alignment, in the file's order. Classes go in their
// numbers' order (lld's), and within a class alignments go from the page's down to a byte, so that a bucket's atoms
// are placed by a prefix sum of their padded sizes. A function's alignment is at least 16, and the init and fini
// arrays' atoms all go in their class's bucket of 8, in id order.

static const uint32_t executable_section_types[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_INTERP] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_ABI_NOTE] = SHT_NOTE,
    [EXECUTABLE_SECTION_BUILD_ID] = SHT_NOTE,
    [EXECUTABLE_SECTION_INSERTED_NOTE ... EXECUTABLE_SECTION_GNU_PROPERTY - 1] = SHT_NOTE,
    [EXECUTABLE_SECTION_GNU_PROPERTY] = SHT_NOTE,
    [EXECUTABLE_SECTION_NOTE ... EXECUTABLE_SECTION_DYNSYM - 1] = SHT_NOTE,
    [EXECUTABLE_SECTION_DYNSYM] = SHT_DYNSYM,
    [EXECUTABLE_SECTION_VERSYM] = SHT_GNU_versym,
    [EXECUTABLE_SECTION_VERNEED] = SHT_GNU_verneed,
    [EXECUTABLE_SECTION_VERDEF] = SHT_GNU_verdef,
    [EXECUTABLE_SECTION_HASH] = SHT_HASH,
    [EXECUTABLE_SECTION_GNU_HASH] = SHT_GNU_HASH,
    [EXECUTABLE_SECTION_DYNSTR] = SHT_STRTAB,
    [EXECUTABLE_SECTION_RELA_DYN] = SHT_RELA,
    [EXECUTABLE_SECTION_RELR_DYN] = SHT_RELR,
    [EXECUTABLE_SECTION_RELA_IPLT] = SHT_RELA,
    [EXECUTABLE_SECTION_RODATA] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_EH_FRAME_HDR] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_EH_FRAME] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_BEFORE_TEXT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_TEXT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_AFTER_TEXT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_INIT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_FINI] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_PLT_GOT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_TDATA] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_TBSS] = SHT_NOBITS,
    [EXECUTABLE_SECTION_PREINIT_ARRAY] = SHT_PREINIT_ARRAY,
    [EXECUTABLE_SECTION_INIT_ARRAY] = SHT_INIT_ARRAY,
    [EXECUTABLE_SECTION_FINI_ARRAY] = SHT_FINI_ARRAY,
    [EXECUTABLE_SECTION_DATA_RELRO] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DYNAMIC] = SHT_DYNAMIC,
    [EXECUTABLE_SECTION_GOT] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_BEFORE_DATA] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DATA] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_AFTER_DATA] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_BSS] = SHT_NOBITS,
    [EXECUTABLE_SECTION_AFTER_BSS] = SHT_NOBITS,
    [EXECUTABLE_SECTION_DEBUG_INFO] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_ABBREV] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_LINE] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_ADDR] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_RNGLISTS] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_STR_OFFSETS] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_STR] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_LINE_STR] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_LOCLISTS] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_ARANGES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_RANGES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_LOC] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_FRAME] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_MACRO] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_MACINFO] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_NAMES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_TYPES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_PUBNAMES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_PUBTYPES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_GNU_PUBNAMES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_DEBUG_GNU_PUBTYPES] = SHT_PROGBITS,
    [EXECUTABLE_SECTION_SYMTAB] = SHT_SYMTAB,
    [EXECUTABLE_SECTION_STRTAB] = SHT_STRTAB,
    [EXECUTABLE_SECTION_RELA_RODATA ... EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = SHT_RELA,
};

static const uint64_t executable_section_flags[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_INTERP] = SHF_ALLOC,
    [EXECUTABLE_SECTION_ABI_NOTE] = SHF_ALLOC,
    [EXECUTABLE_SECTION_BUILD_ID] = SHF_ALLOC,
    [EXECUTABLE_SECTION_INSERTED_NOTE ... EXECUTABLE_SECTION_GNU_PROPERTY - 1] = SHF_ALLOC,
    [EXECUTABLE_SECTION_GNU_PROPERTY] = SHF_ALLOC,
    [EXECUTABLE_SECTION_NOTE ... EXECUTABLE_SECTION_DYNSYM - 1] = SHF_ALLOC,
    [EXECUTABLE_SECTION_DYNSYM] = SHF_ALLOC,
    [EXECUTABLE_SECTION_VERSYM] = SHF_ALLOC,
    [EXECUTABLE_SECTION_VERNEED] = SHF_ALLOC,
    [EXECUTABLE_SECTION_VERDEF] = SHF_ALLOC,
    [EXECUTABLE_SECTION_HASH] = SHF_ALLOC,
    [EXECUTABLE_SECTION_GNU_HASH] = SHF_ALLOC,
    [EXECUTABLE_SECTION_DYNSTR] = SHF_ALLOC,
    [EXECUTABLE_SECTION_RELA_DYN] = SHF_ALLOC,
    [EXECUTABLE_SECTION_RELR_DYN] = SHF_ALLOC,
    [EXECUTABLE_SECTION_RELA_IPLT] = SHF_ALLOC | SHF_INFO_LINK,
    [EXECUTABLE_SECTION_RODATA] = SHF_ALLOC,
    [EXECUTABLE_SECTION_EH_FRAME_HDR] = SHF_ALLOC,
    [EXECUTABLE_SECTION_EH_FRAME] = SHF_ALLOC,
    [EXECUTABLE_SECTION_BEFORE_TEXT] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_TEXT] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_AFTER_TEXT] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_INIT] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_FINI] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_PLT_GOT] = SHF_ALLOC | SHF_EXECINSTR,
    [EXECUTABLE_SECTION_TDATA] = SHF_ALLOC | SHF_WRITE | SHF_TLS,
    [EXECUTABLE_SECTION_TBSS] = SHF_ALLOC | SHF_WRITE | SHF_TLS,
    [EXECUTABLE_SECTION_PREINIT_ARRAY] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_INIT_ARRAY] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_FINI_ARRAY] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_DATA_RELRO] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_DYNAMIC] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_GOT] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_BEFORE_DATA] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_DATA] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_AFTER_DATA] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_BSS] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_AFTER_BSS] = SHF_ALLOC | SHF_WRITE,
    [EXECUTABLE_SECTION_RELA_RODATA ... EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = SHF_INFO_LINK,
};

// The linker's own sections: their alignments, their entries' size (sh_entsize) and the section whose index sh_link
// gives, and the class before whose atoms each goes in the file (BUSTER_LINK_CLASS_COUNT for a section of atoms).
static const uint64_t executable_linker_alignment[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_INTERP] = 1,
    [EXECUTABLE_SECTION_ABI_NOTE] = 4,
    [EXECUTABLE_SECTION_BUILD_ID] = 4,
    [EXECUTABLE_SECTION_GNU_PROPERTY] = 8,
    [EXECUTABLE_SECTION_DYNSYM] = 8,
    [EXECUTABLE_SECTION_VERSYM] = 2,
    [EXECUTABLE_SECTION_VERNEED] = 4,
    [EXECUTABLE_SECTION_VERDEF] = 8,
    [EXECUTABLE_SECTION_HASH] = 8,
    [EXECUTABLE_SECTION_GNU_HASH] = 8,
    [EXECUTABLE_SECTION_DYNSTR] = 1,
    [EXECUTABLE_SECTION_RELA_DYN] = 8,
    [EXECUTABLE_SECTION_RELR_DYN] = 8,
    [EXECUTABLE_SECTION_RELA_IPLT] = 8,
    [EXECUTABLE_SECTION_EH_FRAME_HDR] = 4,
    [EXECUTABLE_SECTION_PLT_GOT] = 8,
    [EXECUTABLE_SECTION_DYNAMIC] = 8,
    [EXECUTABLE_SECTION_GOT] = 8,
    [EXECUTABLE_SECTION_RELA_RODATA ... EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = 8,
};

static const uint64_t executable_section_entry_bytes[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_DYNSYM] = sizeof(Elf64_Sym),
    [EXECUTABLE_SECTION_VERSYM] = sizeof(Elf64_Half),
    [EXECUTABLE_SECTION_RELA_DYN] = sizeof(Elf64_Rela),
    [EXECUTABLE_SECTION_RELR_DYN] = sizeof(uint64_t),
    [EXECUTABLE_SECTION_RELA_IPLT] = sizeof(Elf64_Rela),
    [EXECUTABLE_SECTION_PLT_GOT] = BUSTER_EXECUTABLE_STUB_BYTES,
    [EXECUTABLE_SECTION_PREINIT_ARRAY] = 8,
    [EXECUTABLE_SECTION_INIT_ARRAY] = 8,
    [EXECUTABLE_SECTION_FINI_ARRAY] = 8,
    [EXECUTABLE_SECTION_DYNAMIC] = sizeof(Elf64_Dyn),
    [EXECUTABLE_SECTION_GOT] = 8,
    [EXECUTABLE_SECTION_SYMTAB] = sizeof(Elf64_Sym),
    [EXECUTABLE_SECTION_HASH] = sizeof(uint32_t),
    [EXECUTABLE_SECTION_RELA_RODATA ... EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = sizeof(Elf64_Rela),
};

// --emit-relocs: the rela section for a section that carries imported relocations (EXECUTABLE_SECTION_COUNT
// for one that never does), and its inverse.
static uint32_t executable_rela_section(uint32_t section)
{
    uint32_t result = EXECUTABLE_SECTION_COUNT;
    if (section >= EXECUTABLE_SECTION_DEBUG_INFO && section < EXECUTABLE_SECTION_SYMTAB)
    {
        result = EXECUTABLE_SECTION_RELA_DEBUG_INFO + (section - EXECUTABLE_SECTION_DEBUG_INFO);
    }
    else
    {
        switch (section)
        {
        case EXECUTABLE_SECTION_RODATA: result = EXECUTABLE_SECTION_RELA_RODATA; break;
        case EXECUTABLE_SECTION_EH_FRAME: result = EXECUTABLE_SECTION_RELA_EH_FRAME; break;
        case EXECUTABLE_SECTION_TEXT: result = EXECUTABLE_SECTION_RELA_TEXT; break;
        case EXECUTABLE_SECTION_INIT: result = EXECUTABLE_SECTION_RELA_INIT; break;
        case EXECUTABLE_SECTION_FINI: result = EXECUTABLE_SECTION_RELA_FINI; break;
        case EXECUTABLE_SECTION_TDATA: result = EXECUTABLE_SECTION_RELA_TDATA; break;
        case EXECUTABLE_SECTION_INIT_ARRAY: result = EXECUTABLE_SECTION_RELA_INIT_ARRAY; break;
        case EXECUTABLE_SECTION_FINI_ARRAY: result = EXECUTABLE_SECTION_RELA_FINI_ARRAY; break;
        case EXECUTABLE_SECTION_DATA_RELRO: result = EXECUTABLE_SECTION_RELA_DATA_RELRO; break;
        case EXECUTABLE_SECTION_DATA: result = EXECUTABLE_SECTION_RELA_DATA; break;
        default: break;
        }
    }
    return result;
}

static uint32_t executable_rela_target(uint32_t section)
{
    uint32_t result = EXECUTABLE_SECTION_COUNT;
    if (section >= EXECUTABLE_SECTION_RELA_DEBUG_INFO && section <= EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES)
    {
        result = EXECUTABLE_SECTION_DEBUG_INFO + (section - EXECUTABLE_SECTION_RELA_DEBUG_INFO);
    }
    else
    {
        switch (section)
        {
        case EXECUTABLE_SECTION_RELA_RODATA: result = EXECUTABLE_SECTION_RODATA; break;
        case EXECUTABLE_SECTION_RELA_EH_FRAME: result = EXECUTABLE_SECTION_EH_FRAME; break;
        case EXECUTABLE_SECTION_RELA_TEXT: result = EXECUTABLE_SECTION_TEXT; break;
        case EXECUTABLE_SECTION_RELA_INIT: result = EXECUTABLE_SECTION_INIT; break;
        case EXECUTABLE_SECTION_RELA_FINI: result = EXECUTABLE_SECTION_FINI; break;
        case EXECUTABLE_SECTION_RELA_TDATA: result = EXECUTABLE_SECTION_TDATA; break;
        case EXECUTABLE_SECTION_RELA_INIT_ARRAY: result = EXECUTABLE_SECTION_INIT_ARRAY; break;
        case EXECUTABLE_SECTION_RELA_FINI_ARRAY: result = EXECUTABLE_SECTION_FINI_ARRAY; break;
        case EXECUTABLE_SECTION_RELA_DATA_RELRO: result = EXECUTABLE_SECTION_DATA_RELRO; break;
        case EXECUTABLE_SECTION_RELA_DATA: result = EXECUTABLE_SECTION_DATA; break;
        default: break;
        }
    }
    return result;
}

static const uint8_t executable_section_links[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_DYNSYM] = EXECUTABLE_SECTION_DYNSTR,
    [EXECUTABLE_SECTION_VERSYM] = EXECUTABLE_SECTION_DYNSYM,
    [EXECUTABLE_SECTION_VERNEED] = EXECUTABLE_SECTION_DYNSTR,
    [EXECUTABLE_SECTION_VERDEF] = EXECUTABLE_SECTION_DYNSTR,
    [EXECUTABLE_SECTION_HASH] = EXECUTABLE_SECTION_DYNSYM,
    [EXECUTABLE_SECTION_GNU_HASH] = EXECUTABLE_SECTION_DYNSYM,
    [EXECUTABLE_SECTION_RELA_DYN] = EXECUTABLE_SECTION_DYNSYM,
    [EXECUTABLE_SECTION_DYNAMIC] = EXECUTABLE_SECTION_DYNSTR,
    [EXECUTABLE_SECTION_SYMTAB] = EXECUTABLE_SECTION_STRTAB,
    [EXECUTABLE_SECTION_RELA_RODATA ... EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = EXECUTABLE_SECTION_SYMTAB,
};

static const uint8_t executable_linker_before[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_INTERP] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_ABI_NOTE] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_BUILD_ID] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_INSERTED_NOTE ... EXECUTABLE_SECTION_GNU_PROPERTY - 1] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_GNU_PROPERTY] = BUSTER_LINK_CLASS_RODATA,
    // Atoms' (the note buckets'), which executable_lay_out places among the linker's sections before RODATA's.
    [EXECUTABLE_SECTION_NOTE ... EXECUTABLE_SECTION_DYNSYM - 1] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_DYNSYM] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_VERSYM] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_VERNEED] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_VERDEF] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_HASH] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_GNU_HASH] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_DYNSTR] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_RELA_DYN] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_RELR_DYN] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_RELA_IPLT] = BUSTER_LINK_CLASS_RODATA,
    [EXECUTABLE_SECTION_RODATA] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_EH_FRAME_HDR] = BUSTER_LINK_CLASS_EH_FRAME,
    [EXECUTABLE_SECTION_EH_FRAME] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_BEFORE_TEXT] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_TEXT] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_AFTER_TEXT] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_INIT] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_FINI] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_PLT_GOT] = BUSTER_LINK_CLASS_TDATA,
    [EXECUTABLE_SECTION_TDATA] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_TBSS] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_PREINIT_ARRAY] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_INIT_ARRAY] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_FINI_ARRAY] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_DATA_RELRO] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_DYNAMIC] = BUSTER_LINK_CLASS_DATA,
    [EXECUTABLE_SECTION_GOT] = BUSTER_LINK_CLASS_DATA,
    [EXECUTABLE_SECTION_BEFORE_DATA] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_DATA] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_AFTER_DATA] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_BSS] = BUSTER_LINK_CLASS_COUNT,
    [EXECUTABLE_SECTION_AFTER_BSS] = BUSTER_LINK_CLASS_COUNT,
};

#define BUSTER_EXECUTABLE_ALIGNMENTS (BUSTER_EXECUTABLE_PAGE_LOG2 + 1)
// One bucket per class past the ordinary alignments (#5029): atoms aligned past a page (to 2^21) go in
// their class's bucket after its ordinary ones, padded to the largest alignment, so a bucket index stays
// a byte (BUSTER_EXECUTABLE_BUCKETS below).
#define BUSTER_EXECUTABLE_BUCKET_STRIDE (BUSTER_EXECUTABLE_ALIGNMENTS + 1)
#define BUSTER_EXECUTABLE_NORMAL_BUCKETS ((BUSTER_LINK_CLASS_COUNT - 1) * BUSTER_EXECUTABLE_BUCKET_STRIDE)
// A .bss atom large enough to carry the image past the 32-bit references' reach goes after the ordinary .bss buckets,
// in a bucket per alignment of its own: it needs address space but no bytes, and the atoms before it (the runtime's, at
// ordinary sizes) must stay in that reach.
#define BUSTER_EXECUTABLE_OVERSIZED_BUCKETS BUSTER_EXECUTABLE_NORMAL_BUCKETS
// A read-only atom whose input section is a .note one goes in a note bucket, one per alignment after the oversized .bss
// ones (executable_bound_sections marks it), each the bytes of a note section of its own (executable_note_section).
// Every ordinary bucket's alignment is BUSTER_EXECUTABLE_PAGE_LOG2 less its index's remainder by
// BUSTER_EXECUTABLE_ALIGNMENTS, a class's big bucket's the largest alignment, and the last bucket's index
// plus one fits ExecutableShared.bound's byte.
// -dT's inserted note sections (#5033) have one bucket each, after the oversized .bss ones and before the
// note buckets, in script order (EXECUTABLE_SECTION_INSERTED_NOTE): executable_bound_sections marks them.
#define BUSTER_EXECUTABLE_INSERTED_BUCKETS BUSTER_EXECUTABLE_INSERTED_NOTES
#define BUSTER_EXECUTABLE_NOTE_BUCKETS (BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS + BUSTER_EXECUTABLE_INSERTED_BUCKETS)
// A non-alloc input section's run (#5199: __llvm_covfun and kin, executable_atom_is_nonalloc) goes in one bucket
// after the note buckets, which the layout places after every loaded segment: in the file, under its run's own
// section header, but at no address of the image and under no program header.
#define BUSTER_EXECUTABLE_NONALLOC_BUCKET (BUSTER_EXECUTABLE_NOTE_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS)
// A bucket per insertion point (ExecutableInsertPoint, #5848), which the layout places at its point.
#define BUSTER_EXECUTABLE_INSERT_BUCKETS (BUSTER_EXECUTABLE_NONALLOC_BUCKET + 1)
#define BUSTER_EXECUTABLE_BUCKETS (BUSTER_EXECUTABLE_INSERT_BUCKETS + EXECUTABLE_INSERT_COUNT)
_Static_assert(BUSTER_EXECUTABLE_BUCKETS <= UINT8_MAX, "a bucket plus one fits ExecutableShared.bound's byte");
#define BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2 3

// The section each class's atoms go to: in a static executable without the C runtime, EXECUTABLE_SECTION_COUNT for the
// runtime's classes (.init's and .fini's), which it doesn't have; in one with it (`crt`), or a dynamic PIE, every
// class's.
static const uint8_t executable_class_sections[BUSTER_LINK_CLASS_COUNT] = {
    [BUSTER_LINK_CLASS_NONE] = EXECUTABLE_SECTION_COUNT,
    [BUSTER_LINK_CLASS_RODATA] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_STRINGS] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_EH_FRAME] = EXECUTABLE_SECTION_EH_FRAME,
    [BUSTER_LINK_CLASS_TEXT] = EXECUTABLE_SECTION_TEXT,
    [BUSTER_LINK_CLASS_INIT] = EXECUTABLE_SECTION_COUNT,
    [BUSTER_LINK_CLASS_FINI] = EXECUTABLE_SECTION_COUNT,
    [BUSTER_LINK_CLASS_TDATA] = EXECUTABLE_SECTION_TDATA,
    [BUSTER_LINK_CLASS_TBSS] = EXECUTABLE_SECTION_TBSS,
    [BUSTER_LINK_CLASS_INIT_ARRAY] = EXECUTABLE_SECTION_INIT_ARRAY,
    [BUSTER_LINK_CLASS_FINI_ARRAY] = EXECUTABLE_SECTION_FINI_ARRAY,
    [BUSTER_LINK_CLASS_DATA_RELRO] = EXECUTABLE_SECTION_DATA_RELRO,
    [BUSTER_LINK_CLASS_DATA] = EXECUTABLE_SECTION_DATA,
    [BUSTER_LINK_CLASS_BSS] = EXECUTABLE_SECTION_BSS,
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = EXECUTABLE_SECTION_PREINIT_ARRAY,
};

static const uint8_t executable_crt_class_sections[BUSTER_LINK_CLASS_COUNT] = {
    [BUSTER_LINK_CLASS_NONE] = EXECUTABLE_SECTION_COUNT,
    [BUSTER_LINK_CLASS_RODATA] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_STRINGS] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_EH_FRAME] = EXECUTABLE_SECTION_EH_FRAME,
    [BUSTER_LINK_CLASS_TEXT] = EXECUTABLE_SECTION_TEXT,
    [BUSTER_LINK_CLASS_INIT] = EXECUTABLE_SECTION_INIT,
    [BUSTER_LINK_CLASS_FINI] = EXECUTABLE_SECTION_FINI,
    [BUSTER_LINK_CLASS_TDATA] = EXECUTABLE_SECTION_TDATA,
    [BUSTER_LINK_CLASS_TBSS] = EXECUTABLE_SECTION_TBSS,
    [BUSTER_LINK_CLASS_INIT_ARRAY] = EXECUTABLE_SECTION_INIT_ARRAY,
    [BUSTER_LINK_CLASS_FINI_ARRAY] = EXECUTABLE_SECTION_FINI_ARRAY,
    [BUSTER_LINK_CLASS_DATA_RELRO] = EXECUTABLE_SECTION_DATA_RELRO,
    [BUSTER_LINK_CLASS_DATA] = EXECUTABLE_SECTION_DATA,
    [BUSTER_LINK_CLASS_BSS] = EXECUTABLE_SECTION_BSS,
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = EXECUTABLE_SECTION_RODATA,
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = EXECUTABLE_SECTION_PREINIT_ARRAY,
};

static uint8_t executable_class_section(uint8_t class, bool crt)
{
    return crt ? executable_crt_class_sections[class] : executable_class_sections[class];
}

// The range of the image of each insertion point.
static const uint8_t executable_point_sections[EXECUTABLE_INSERT_COUNT] = {
    [EXECUTABLE_INSERT_BEFORE_TEXT] = EXECUTABLE_SECTION_BEFORE_TEXT,
    [EXECUTABLE_INSERT_AFTER_TEXT] = EXECUTABLE_SECTION_AFTER_TEXT,
    [EXECUTABLE_INSERT_BEFORE_DATA] = EXECUTABLE_SECTION_BEFORE_DATA,
    [EXECUTABLE_INSERT_AFTER_DATA] = EXECUTABLE_SECTION_AFTER_DATA,
    [EXECUTABLE_INSERT_AFTER_BSS] = EXECUTABLE_SECTION_AFTER_BSS,
};

// Whether a section is an insertion point's range, which has no header of its own.
static bool executable_section_is_point(uint32_t section)
{
    return section == EXECUTABLE_SECTION_BEFORE_TEXT || section == EXECUTABLE_SECTION_AFTER_TEXT || section == EXECUTABLE_SECTION_BEFORE_DATA ||
           section == EXECUTABLE_SECTION_AFTER_DATA || section == EXECUTABLE_SECTION_AFTER_BSS;
}

static bool executable_symbol_is_local(uint8_t flags);

// One imported fixup as --emit-relocs writes it: its rela section, whether it folds to its target section's
// symbol (a local target: the section symbol, the addend carrying the symbol's place in the section, to which the
// filler adds the fold's address delta), or keeps its symbol, the addend as written in the latter case. Dropped
// (no entry) is a PC-relative relocation folded to the field's own section, whose value no base can move, as
// GNU ld and lld drop it. Unsupported is what no entry can name: a field in a section with no rela section, or a
// local in an atom whose class has no section here.
typedef struct ExecutableRelaResolution ExecutableRelaResolution;
struct ExecutableRelaResolution
{
    bool drop;
    bool unsupported;
    bool folded;
    uint32_t rela_section;
    uint32_t target_section;
    int64_t addend;
};

static ExecutableRelaResolution executable_rela_resolve(const Link* link, bool crt, AtomId atom, FixupId fixup)
{
    ExecutableRelaResolution resolution = { 0 };
    const uint32_t field_section = executable_class_section(link->atoms.class[atom], crt);
    const SymbolId target = link->fixups.target[fixup];
    resolution.rela_section = executable_rela_section(field_section);
    resolution.target_section = EXECUTABLE_SECTION_COUNT;
    resolution.addend = link_fixup_addend(link, fixup);
    if (resolution.rela_section == EXECUTABLE_SECTION_COUNT)
    {
        resolution.unsupported = true;
    }
    else if (executable_symbol_is_local(link->symbols.flags[target]) && link->symbols.atom[target] != 0)
    {
        const AtomId target_atom = link->symbols.atom[target];
        const uint32_t target_section = executable_class_section(link->atoms.class[target_atom], crt);
        if (target_section == EXECUTABLE_SECTION_COUNT)
        {
            resolution.unsupported = true;
        }
        else
        {
            resolution.folded = true;
            resolution.target_section = target_section;
            resolution.addend += (int64_t)link->symbols.value[target];
            resolution.drop = target_section == field_section &&
                              link_fixup_kinds[link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND].pc_relative;
        }
    }
    return resolution;
}


// What the layout reads of a class, each a table of 16 bytes: the atoms' pass looks 16 atoms' classes up in one at once
// (executable_atom_block), and the helpers below index the same tables. A class's flags, without the C runtime and
// with it (`crt`): whether it has a section (executable_class_section); whether its atoms are entries of an array
// (.init_array's and .fini_array's); whether they keep their id order without padding between them, as fragments of one
// piece (.init's and .fini's with the C runtime, which run into each other, and .eh_frame's, whose records follow one
// another: each must start at a multiple of its own alignment where the ones before it end, but .eh_frame's at a
// multiple of 4, as its records' lengths are and lld writes them whatever their sections' alignment); whether they
// have no bytes (link_class_is_zero_fill); and whether a block of them alone is summed and scanned as one run
// (ExecutableAtomBlock.uniform): the classes whose alignment is their atoms' own, or for TEXT a function's at least.
#define BUSTER_EXECUTABLE_CLASS_SECTIONED 0x01
#define BUSTER_EXECUTABLE_CLASS_ARRAY 0x02
#define BUSTER_EXECUTABLE_CLASS_ORDERED 0x04
#define BUSTER_EXECUTABLE_CLASS_ZERO_FILL 0x08
#define BUSTER_EXECUTABLE_CLASS_RUN 0x10
#define BUSTER_EXECUTABLE_CLASS_PLAIN (BUSTER_EXECUTABLE_CLASS_SECTIONED | BUSTER_EXECUTABLE_CLASS_RUN)
#define BUSTER_EXECUTABLE_CLASS_ENTRIES (BUSTER_EXECUTABLE_CLASS_SECTIONED | BUSTER_EXECUTABLE_CLASS_ARRAY)
#define BUSTER_EXECUTABLE_CLASS_FRAGMENTS (BUSTER_EXECUTABLE_CLASS_SECTIONED | BUSTER_EXECUTABLE_CLASS_ORDERED)

_Static_assert(BUSTER_LINK_CLASS_COUNT <= 16, "a class indexes a table of 16 bytes");

static const uint8_t executable_class_flags[2][16] = {
    {
        [BUSTER_LINK_CLASS_RODATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_STRINGS] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_EH_FRAME] = BUSTER_EXECUTABLE_CLASS_FRAGMENTS,
        [BUSTER_LINK_CLASS_TEXT] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_TDATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_TBSS] = BUSTER_EXECUTABLE_CLASS_PLAIN | BUSTER_EXECUTABLE_CLASS_ZERO_FILL,
        [BUSTER_LINK_CLASS_INIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
        [BUSTER_LINK_CLASS_FINI_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
        [BUSTER_LINK_CLASS_DATA_RELRO] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_DATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_BSS] = BUSTER_EXECUTABLE_CLASS_PLAIN | BUSTER_EXECUTABLE_CLASS_ZERO_FILL,
        [BUSTER_LINK_CLASS_EXCEPT_TABLE] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_PREINIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
    },
    {
        [BUSTER_LINK_CLASS_RODATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_STRINGS] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_EH_FRAME] = BUSTER_EXECUTABLE_CLASS_FRAGMENTS,
        [BUSTER_LINK_CLASS_TEXT] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_INIT] = BUSTER_EXECUTABLE_CLASS_FRAGMENTS,
        [BUSTER_LINK_CLASS_FINI] = BUSTER_EXECUTABLE_CLASS_FRAGMENTS,
        [BUSTER_LINK_CLASS_TDATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_TBSS] = BUSTER_EXECUTABLE_CLASS_PLAIN | BUSTER_EXECUTABLE_CLASS_ZERO_FILL,
        [BUSTER_LINK_CLASS_INIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
        [BUSTER_LINK_CLASS_FINI_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
        [BUSTER_LINK_CLASS_DATA_RELRO] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_DATA] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_BSS] = BUSTER_EXECUTABLE_CLASS_PLAIN | BUSTER_EXECUTABLE_CLASS_ZERO_FILL,
        [BUSTER_LINK_CLASS_EXCEPT_TABLE] = BUSTER_EXECUTABLE_CLASS_PLAIN,
        [BUSTER_LINK_CLASS_PREINIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_ENTRIES,
    },
};

// The least and the most alignment an atom of a class has as its bucket has it: a function's at least for TEXT, an
// entry's and no other for the arrays, a byte's for the classes that keep id order (their atoms all go in one bucket),
// and its own up to a page's for every other.
static const uint8_t executable_class_least_log2[16] = {
    [BUSTER_LINK_CLASS_TEXT] = BUSTER_EXECUTABLE_FUNCTION_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_INIT_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_FINI_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
};

static const uint8_t executable_class_most_log2[16] = {
    [BUSTER_LINK_CLASS_RODATA] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_STRINGS] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_TEXT] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_TDATA] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_TBSS] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_INIT_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_FINI_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_DATA_RELRO] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_DATA] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_BSS] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2,
};

// A class's bucket of a byte's alignment, its last: executable_bucket's is this less the alignment.
#define BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(class) (((class) - 1) * BUSTER_EXECUTABLE_BUCKET_STRIDE + BUSTER_EXECUTABLE_ALIGNMENTS)

static const uint8_t executable_class_last_bucket[16] = {
    [BUSTER_LINK_CLASS_RODATA] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_RODATA),
    [BUSTER_LINK_CLASS_STRINGS] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_STRINGS),
    [BUSTER_LINK_CLASS_EH_FRAME] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_EH_FRAME),
    [BUSTER_LINK_CLASS_TEXT] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_TEXT),
    [BUSTER_LINK_CLASS_INIT] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_INIT),
    [BUSTER_LINK_CLASS_FINI] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_FINI),
    [BUSTER_LINK_CLASS_TDATA] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_TDATA),
    [BUSTER_LINK_CLASS_TBSS] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_TBSS),
    [BUSTER_LINK_CLASS_INIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_INIT_ARRAY),
    [BUSTER_LINK_CLASS_FINI_ARRAY] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_FINI_ARRAY),
    [BUSTER_LINK_CLASS_DATA_RELRO] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_DATA_RELRO),
    [BUSTER_LINK_CLASS_DATA] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_DATA),
    [BUSTER_LINK_CLASS_BSS] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_BSS),
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_EXCEPT_TABLE),
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_PREINIT_ARRAY),
};

// Whether a class's atoms keep their id order (BUSTER_EXECUTABLE_CLASS_ORDERED).
static bool executable_class_is_ordered(uint8_t class, bool crt)
{
    return (executable_class_flags[crt][class] & BUSTER_EXECUTABLE_CLASS_ORDERED) != 0;
}

// An atom's alignment as its bucket has it, from its class, alignment and size, or BUSTER_EXECUTABLE_ALIGNMENTS if it
// isn't one the layout takes: its class has no section, it is aligned past a page, or it is an array's and not
// entries (aligned to at most an entry, a multiple of 8 bytes).
static uint32_t executable_alignment_log2(uint8_t class, uint8_t alignment_log2, uint64_t size, bool crt)
{
    const uint8_t flags = executable_class_flags[crt][class];
    const bool entries = alignment_log2 <= BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2 && size % 8 == 0;
    const bool fits = alignment_log2 <= BUSTER_EXECUTABLE_PAGE_LOG2 || executable_class_most_log2[class] >= BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2;
    const bool taken = (flags & BUSTER_EXECUTABLE_CLASS_SECTIONED) != 0 &&
                       ((flags & BUSTER_EXECUTABLE_CLASS_ARRAY) != 0 ? entries : fits && alignment_log2 <= BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2);
    const uint32_t raised = alignment_log2 < executable_class_least_log2[class] ? executable_class_least_log2[class] : alignment_log2;
    const uint32_t result = raised > executable_class_most_log2[class] ? executable_class_most_log2[class] : raised;
    // Past a page, the class's big bucket takes the atom at the largest alignment (its padding is its own
    // alignment's in uniform runs, which past a page are none: see executable_atom_block's paged mask).
    return taken ? (result > BUSTER_EXECUTABLE_PAGE_LOG2 ? BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2 : result) : BUSTER_EXECUTABLE_ALIGNMENTS;
}

static uint32_t executable_bucket(uint8_t class, uint32_t alignment_log2)
{
    return (uint32_t)(class - 1) * BUSTER_EXECUTABLE_BUCKET_STRIDE +
           (alignment_log2 <= BUSTER_EXECUTABLE_PAGE_LOG2 ? BUSTER_EXECUTABLE_PAGE_LOG2 - alignment_log2 : BUSTER_EXECUTABLE_ALIGNMENTS);
}

// The note bucket of an alignment (BUSTER_EXECUTABLE_NOTE_BUCKETS).
static uint32_t executable_note_bucket(uint32_t alignment_log2)
{
    return BUSTER_EXECUTABLE_NOTE_BUCKETS + (BUSTER_EXECUTABLE_PAGE_LOG2 - alignment_log2);
}

// The note section of an alignment, its note bucket's, in the same order from a page's down.
static uint32_t executable_note_section(uint32_t alignment_log2)
{
    return EXECUTABLE_SECTION_NOTE + (BUSTER_EXECUTABLE_PAGE_LOG2 - alignment_log2);
}

_Static_assert(EXECUTABLE_SECTION_DYNSYM - EXECUTABLE_SECTION_NOTE == BUSTER_EXECUTABLE_ALIGNMENTS, "a note section per note bucket");

// Whether a .bss atom is large enough to place after the ordinary .bss buckets: one that by itself can carry the image
// past the 32-bit references' reach. Smaller atoms stay with the data, where the runtime's atoms keep their reach.
static bool executable_bss_oversized(uint64_t size)
{
    return size > BUSTER_EXECUTABLE_MAX_ADDRESS - BUSTER_EXECUTABLE_BASE;
}

// An atom's bucket: the ordinary one, or for a .bss atom large enough to carry the image past the references' reach, one
// of the oversized .bss buckets after every ordinary one, by its alignment.
// A bucket's alignment: its ordinary alignment, its class's big bucket's largest, an oversized .bss
// bucket's, or a note bucket's (#5029).
static uint32_t executable_bucket_alignment(uint32_t bucket)
{
    const uint32_t within = bucket % BUSTER_EXECUTABLE_BUCKET_STRIDE;
    uint32_t alignment = within == BUSTER_EXECUTABLE_ALIGNMENTS ? BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2 : BUSTER_EXECUTABLE_PAGE_LOG2 - within;
    if (bucket >= BUSTER_EXECUTABLE_NORMAL_BUCKETS && bucket < BUSTER_EXECUTABLE_NORMAL_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS)
    {
        alignment = BUSTER_EXECUTABLE_PAGE_LOG2 - (bucket - BUSTER_EXECUTABLE_NORMAL_BUCKETS);
    }
    else if (bucket >= BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS &&
             bucket < BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS + BUSTER_EXECUTABLE_INSERTED_BUCKETS)
    {
        // An inserted note section's bucket: one section's run, which the layout aligns to the section's own
        // alignment (ExecutableSectionGroups.inserted_note_log2), so the bucket needs no tail.
        alignment = 0;
    }
    else if (bucket >= BUSTER_EXECUTABLE_NONALLOC_BUCKET)
    {
        // The non-alloc runs' bucket and the insertion points': each run starts at its own alignment from the bucket's start, which the
        // layout aligns to the largest of them, so the bucket needs no tail.
        alignment = 0;
    }
    else if (bucket >= BUSTER_EXECUTABLE_NOTE_BUCKETS)
    {
        alignment = BUSTER_EXECUTABLE_PAGE_LOG2 - (bucket - BUSTER_EXECUTABLE_NOTE_BUCKETS);
    }
    return alignment;
}

static uint32_t executable_bucket_for(uint8_t class, uint32_t alignment_log2, uint64_t size)
{
    return class == BUSTER_LINK_CLASS_BSS && executable_bss_oversized(size) ? BUSTER_EXECUTABLE_NORMAL_BUCKETS + (BUSTER_EXECUTABLE_PAGE_LOG2 - alignment_log2)
                                                                           : executable_bucket(class, alignment_log2);
}

// The largest size an atom of `class` may have: zero-fill .bss atoms may need more address space than a 32-bit
// reference reaches, but no bytes, while .tbss still has to fit the TLS block. A non-zero-fill atom's bytes and the
// offsets code reaches in it fit int32.
static uint64_t executable_atom_limit(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_BSS ? BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES
           : class == BUSTER_LINK_CLASS_TBSS ? BUSTER_EXECUTABLE_MAX_TLS_BYTES
                                             : BUSTER_EXECUTABLE_MAX_ATOM_BYTES;
}

// Why an atom the layout refuses can't be placed, for EXECUTABLE_ERROR_LAYOUT: its cause and the value and limit it
// compares. The atom must have failed executable_alignment_log2 or the atom-size check.
static ExecutableCause executable_atom_layout_cause(const LinkAtoms* atoms, AtomId atom, bool crt, uint64_t* value, uint64_t* limit)
{
    const uint8_t class = atoms->class[atom];
    const uint64_t size = atoms->size[atom];
    const uint32_t alignment_log2 = atoms->alignment_log2[atom];
    ExecutableCause cause = EXECUTABLE_CAUSE_ATOM_TOO_LARGE;
    *value = size;
    *limit = executable_atom_limit(class);
    if (size > *limit)
    {
    }
    else if (class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY || class == BUSTER_LINK_CLASS_PREINIT_ARRAY)
    {
        *value = alignment_log2 <= BUSTER_LINK_MAX_ALIGNMENT_LOG2 ? 1ull << alignment_log2 : 0;
        *limit = 1ull << BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2;
        cause = EXECUTABLE_CAUSE_ATOM_ARRAY_ENTRY;
    }
    else if (executable_class_section(class, crt) == EXECUTABLE_SECTION_COUNT)
    {
        *value = class;
        *limit = BUSTER_LINK_CLASS_COUNT;
        cause = EXECUTABLE_CAUSE_ATOM_CLASS;
    }
    else
    {
        *value = alignment_log2 <= BUSTER_LINK_MAX_ALIGNMENT_LOG2 ? 1ull << alignment_log2 : 0;
        *limit = 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2;
        cause = EXECUTABLE_CAUSE_ATOM_ALIGNMENT;
    }
    return cause;
}

// Whether an atom's bytes go in the file, from its class and size: it has some, and isn't zero-fill.
static bool executable_in_file(uint8_t class, uint64_t size)
{
    return size != 0 && !link_class_is_zero_fill(class);
}

// Which prioritized atoms an array class's are among (ExecutableCounts.prioritized_bytes): 0 for .init_array's, 1 for
// .fini_array's.
static uint32_t executable_array_index(uint8_t class)
{
    return class == BUSTER_LINK_CLASS_FINI_ARRAY ? 1 : 0;
}

// The first of link->priorities' entries (from 1, in atom order) whose atom is `atom` or one after it, or the count: a
// binary search.
static uint32_t executable_first_priority(const LinkPriorities* priorities, AtomId atom)
{
    uint32_t low = 1;
    uint32_t high = priorities->count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        const bool before = priorities->atom[middle] < atom;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    return low > priorities->count ? priorities->count : low;
}

// The atoms' columns as the layout's blocks read them, in locals of the pass: the stores of a pass can't alias those,
// so each is loaded once. `flags` is the classes' flags for the kind of executable (executable_class_flags).
typedef struct ExecutableAtomColumns ExecutableAtomColumns;
struct ExecutableAtomColumns
{
    const uint8_t* class;
    const uint8_t* alignment_log2;
    const uint64_t* size;
    const uint8_t* bound;
    const uint32_t* bound_pad;
    const uint32_t* bound_tail;
    const uint64_t* slot_size;
    __m128i flags;
};

// Up to 16 atoms from `first` (the `lanes` of a block), as executable_count and executable_place take them, every lane
// classified at once from the classes' tables: `classes`, `flags` (their classes' of the tables), `alignments` and
// `sizes` (lanes 0 to 7 and 8 to 15) are the atoms' own, a masked-off lane's 0. `buckets` is each lane's bucket, a byte a
// lane, and `padded` its size padded to its alignment, as executable_alignment_log2 has that: those of an atom the
// layout takes, unless it is an oversized .bss atom or a bound one (`big` is the lanes of those that may be the first,
// or past executable_atom_limit; `marked` those of the second), which executable_atom_lanes tells apart. `in_file` is
// the lanes whose bytes are in the file (executable_in_file).
//
// `uniform` is whether the block is one run: every atom in the same bucket, `bucket`, of a class of
// BUSTER_EXECUTABLE_CLASS_RUN, aligned to a page at most, none `big` or bound: so the layout takes every one, each is
// at most BUSTER_EXECUTABLE_MAX_ATOM_BYTES and their sum can't wrap. The count and the placement take such a block's
// sum and prefix sums in vectors. In any other, each lane's bucket is its own load and store, since a gather and a
// scatter of 16 lanes cost more than those (docs/coding-style.md), from what executable_atom_lanes adds.
typedef struct ExecutableAtomBlock ExecutableAtomBlock;
struct ExecutableAtomBlock
{
    __m512i sizes[2];
    __m512i padded[2];
    __m128i classes;
    __m128i flags;
    __m128i alignments;
    __m128i buckets;
    uint32_t bucket;
    __mmask16 in_file;
    __mmask16 big;
    __mmask16 marked;
    bool uniform;
};

_Static_assert(BUSTER_EXECUTABLE_MAX_ADDRESS - BUSTER_EXECUTABLE_BASE < BUSTER_EXECUTABLE_MAX_ATOM_BYTES, "an atom past a size's limit is one of ExecutableAtomBlock.big");

static inline __attribute__((always_inline)) ExecutableAtomBlock executable_atom_block(const ExecutableAtomColumns* columns, AtomId first, __mmask16 lanes)
{
    const __m128i classes = _mm_maskz_loadu_epi8(lanes, columns->class + first);
    const __m128i alignments = _mm_maskz_loadu_epi8(lanes, columns->alignment_log2 + first);
    const __m512i sizes[2] = {
        _mm512_maskz_loadu_epi64((__mmask8)lanes, columns->size + first),
        _mm512_maskz_loadu_epi64((__mmask8)(lanes >> 8), columns->size + first + 8),
    };
    // Each lane's class's bytes of the tables. A masked-off lane's class is 0, which has no section and is no run's.
    const __m128i flags = _mm_shuffle_epi8(columns->flags, classes);
    const __m128i least = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)executable_class_least_log2), classes);
    const __m128i most = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)executable_class_most_log2), classes);
    const __m128i last = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)executable_class_last_bucket), classes);
    // executable_alignment_log2's alignment, at most a page's in every lane, and executable_bucket's bucket:
    // past a page the bucket is the class's last (its big bucket), the adjustment 0 instead of 1 + log2.
    const __m128i log2 = _mm_min_epu8(_mm_max_epu8(alignments, least), most);
    const __m128i past_page = _mm_cmpgt_epi8(log2, _mm_set1_epi8(BUSTER_EXECUTABLE_PAGE_LOG2));
    const __m128i adjustment = _mm_blendv_epi8(_mm_add_epi8(log2, _mm_set1_epi8(1)), _mm_setzero_si128(), past_page);
    const __m128i buckets = _mm_sub_epi8(last, adjustment);
    const uint32_t bucket = (uint32_t)_mm_cvtsi128_si32(buckets) & 0xff;
    const __mmask16 same = _mm_cmpeq_epi8_mask(buckets, _mm_set1_epi8((char)bucket));
    const __mmask16 run = _mm_test_epi8_mask(flags, _mm_set1_epi8(BUSTER_EXECUTABLE_CLASS_RUN));
    const __mmask16 zero_fill = _mm_test_epi8_mask(flags, _mm_set1_epi8(BUSTER_EXECUTABLE_CLASS_ZERO_FILL));
    const __mmask16 paged = _mm_cmple_epu8_mask(alignments, _mm_set1_epi8(BUSTER_EXECUTABLE_PAGE_LOG2));
    // The sizes' tests, a mask of 16 from the two halves'.
    const __m512i bss_largest = _mm512_set1_epi64((long long)(BUSTER_EXECUTABLE_MAX_ADDRESS - BUSTER_EXECUTABLE_BASE));
    const __mmask16 nonzero = (__mmask16)(_mm512_test_epi64_mask(sizes[0], sizes[0]) | (uint32_t)_mm512_test_epi64_mask(sizes[1], sizes[1]) << 8);
    const __mmask16 big = (__mmask16)(_mm512_cmpgt_epu64_mask(sizes[0], bss_largest) | (uint32_t)_mm512_cmpgt_epu64_mask(sizes[1], bss_largest) << 8);
    const __mmask16 marked = columns->bound != 0 ? _mm_test_epi8_mask(_mm_maskz_loadu_epi8(lanes, columns->bound + first), _mm_set1_epi8(-1)) : (__mmask16)0;
    ExecutableAtomBlock result = {
        .sizes = { sizes[0], sizes[1] },
        .classes = classes,
        .flags = flags,
        .alignments = alignments,
        .buckets = buckets,
        .bucket = bucket,
        .in_file = nonzero & (__mmask16)~zero_fill,
        .big = big,
        .marked = marked,
        .uniform = (run & paged & same) == lanes && (big | marked) == 0,
    };
    // executable_align's: the size plus the alignment less one, without the alignment's low bits.
    for (uint32_t half = 0; half < 2; half += 1)
    {
        const __m512i half_log2 = _mm512_cvtepu8_epi64(half == 0 ? log2 : _mm_bsrli_si128(log2, 8));
        const __m512i padded_log2 = _mm512_mask_blend_epi64(_mm512_cmpgt_epu64_mask(half_log2, _mm512_set1_epi64(BUSTER_EXECUTABLE_PAGE_LOG2)),
                                                            half_log2, _mm512_set1_epi64(BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2));
        const __m512i low = _mm512_sub_epi64(_mm512_sllv_epi64(_mm512_set1_epi64(1), padded_log2), _mm512_set1_epi64(1));
        const __m512i slot = columns->slot_size != 0 ? _mm512_maskz_loadu_epi64((__mmask8)(lanes >> (half * 8)), columns->slot_size + first + (uint64_t)half * 8) : _mm512_setzero_si512();
        const __m512i base_size = columns->slot_size != 0 ? _mm512_max_epu64(sizes[half], slot) : sizes[half];
        result.padded[half] = _mm512_andnot_si512(low, _mm512_add_epi64(base_size, low));
    }
    return result;
}

// What a block that isn't one run needs of its lanes besides: `refused`, the lanes of the atoms the layout doesn't take
// (executable_alignment_log2's, or larger than executable_atom_limit), whose other fields mean nothing; `buckets`, each
// lane's bucket with an oversized .bss atom's (executable_bucket_for) and a bound atom's, which its mark names;
// `padded`, what each lane adds to its bucket's addresses, the block's padded size or a bound atom's size or slot alone;
// `ordered`, the lanes of the classes that keep id order, and `eh_frame`, .eh_frame's among them.
typedef struct ExecutableAtomLanes ExecutableAtomLanes;
struct ExecutableAtomLanes
{
    __m512i padded[2];
    __m128i buckets;
    __mmask16 refused;
    __mmask16 ordered;
    __mmask16 eh_frame;
};

_Static_assert(BUSTER_EXECUTABLE_MAX_TLS_BYTES == BUSTER_EXECUTABLE_MAX_ATOM_BYTES, "executable_atom_lanes bounds a .tbss atom as every one that isn't .bss's");

static inline __attribute__((always_inline)) ExecutableAtomLanes executable_atom_lanes(const ExecutableAtomColumns* columns, const ExecutableAtomBlock* block, AtomId first, __mmask16 lanes)
{
    const __mmask16 sectioned = _mm_test_epi8_mask(block->flags, _mm_set1_epi8(BUSTER_EXECUTABLE_CLASS_SECTIONED));
    const __mmask16 array = _mm_test_epi8_mask(block->flags, _mm_set1_epi8(BUSTER_EXECUTABLE_CLASS_ARRAY));
    const __mmask16 ordered = _mm_test_epi8_mask(block->flags, _mm_set1_epi8(BUSTER_EXECUTABLE_CLASS_ORDERED));
    // executable_alignment_log2's refusals: an array's atom that isn't entries, another aligned past a page.
    const __m512i low_bits = _mm512_set1_epi64(7);
    const __mmask16 ragged = (__mmask16)(_mm512_test_epi64_mask(block->sizes[0], low_bits) | (uint32_t)_mm512_test_epi64_mask(block->sizes[1], low_bits) << 8);
    const __mmask16 entries = _mm_cmple_epu8_mask(block->alignments, _mm_set1_epi8(BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2)) & (__mmask16)~ragged;
    const __mmask16 paged = _mm_cmple_epu8_mask(block->alignments, _mm_set1_epi8(BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2));
    ExecutableAtomLanes result = {
        .padded = { block->padded[0], block->padded[1] },
        .buckets = block->buckets,
        .refused = lanes & (__mmask16)~(sectioned & ((array & entries) | ((__mmask16)~array & paged))),
        .ordered = ordered,
        .eh_frame = _mm_cmpeq_epi8_mask(block->classes, _mm_set1_epi8(BUSTER_LINK_CLASS_EH_FRAME)),
    };
    if (block->big != 0)
    {
        // executable_atom_limit's: .bss's limit is the zero-fill one, and its atoms past the references' reach go in
        // the oversized buckets.
        const __m512i largest = _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_MAX_ATOM_BYTES);
        const __m512i zero_fill_largest = _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES);
        const __mmask16 large = (__mmask16)(_mm512_cmpgt_epu64_mask(block->sizes[0], largest) | (uint32_t)_mm512_cmpgt_epu64_mask(block->sizes[1], largest) << 8);
        const __mmask16 huge = (__mmask16)(_mm512_cmpgt_epu64_mask(block->sizes[0], zero_fill_largest) | (uint32_t)_mm512_cmpgt_epu64_mask(block->sizes[1], zero_fill_largest) << 8);
        const __mmask16 bss = _mm_cmpeq_epi8_mask(block->classes, _mm_set1_epi8(BUSTER_LINK_CLASS_BSS));
        result.refused |= huge | (large & (__mmask16)~bss);
        result.buckets = _mm_mask_add_epi8(result.buckets, block->big & bss, result.buckets,
                                           _mm_set1_epi8((char)(BUSTER_EXECUTABLE_OVERSIZED_BUCKETS - BUSTER_EXECUTABLE_CLASS_LAST_BUCKET(BUSTER_LINK_CLASS_BSS) + BUSTER_EXECUTABLE_PAGE_LOG2)));
    }
    if (block->marked != 0)
    {
        // A bound atom's bucket is its mark's, and its place in it its own alignment's (ExecutableShared.bound_pad):
        // it adds its size alone, or its slot, as executable_atom_extent has it for the gaps.
        const __m128i marks = _mm_maskz_loadu_epi8(lanes, columns->bound + first);
        result.buckets = _mm_mask_sub_epi8(result.buckets, block->marked, marks, _mm_set1_epi8(1));
        for (uint32_t half = 0; half < 2; half += 1)
        {
            const __mmask8 marked = (__mmask8)(block->marked >> (8 * half));
            const __m512i extent = columns->slot_size != 0
                                       ? _mm512_mask_max_epu64(block->sizes[half], marked, block->sizes[half],
                                                               _mm512_maskz_loadu_epi64(marked, columns->slot_size + first + (uint64_t)half * 8))
                                       : block->sizes[half];
            result.padded[half] = _mm512_mask_mov_epi64(result.padded[half], marked, extent);
        }
    }
    return result;
}

// The bytes the layout reserves for an atom before any padding: its slot's (ExecutableOptions.slot_sizes, or null), or its
// own if they are more. The vector passes take the same maximum (executable_atom_block, executable_atom_lanes).
static uint64_t executable_atom_extent(const LinkAtoms* atoms, const uint64_t* slot_sizes, AtomId atom)
{
    const uint64_t size = atoms->size[atom];
    return slot_sizes != 0 && slot_sizes[atom] > size ? slot_sizes[atom] : size;
}

// The lanes of a block of up to 16 records from `first`, whose end is `end`.
static __mmask16 executable_block_lanes(uint64_t first, uint64_t end)
{
    const uint64_t left = end - first;
    return left >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << left) - 1);
}

// The inclusive prefix sums of 8 64-bit lanes: three shifted adds.
static __m512i executable_scan64(__m512i x)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i result = _mm512_add_epi64(x, _mm512_alignr_epi64(x, zero, 7));
    result = _mm512_add_epi64(result, _mm512_alignr_epi64(result, zero, 6));
    result = _mm512_add_epi64(result, _mm512_alignr_epi64(result, zero, 4));
    return result;
}

// The last of 8 64-bit lanes.
static uint64_t executable_last64(__m512i x)
{
    return (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_permutexvar_epi64(_mm512_set1_epi64(7), x)));
}

// A piece of the file: an atom's bytes, or bytes of the linker's own (atom 0), among them a producer's debug section's
// part (`part`: its index in ExecutableDebugSections.parts plus 1, 0 for any other piece), whose bytes are only read
// (an output written in order has the writer's copy of them: executable_debug_copies).
typedef struct ExecutablePiece ExecutablePiece;
struct ExecutablePiece
{
    uint64_t offset;
    uint64_t size;
    uint8_t* bytes;
    AtomId atom;
    uint32_t part;
};

_Static_assert(sizeof(ExecutablePiece) == 32, "four 64-bit lanes a piece, for executable_store_pieces");

// A CIE of an .eh_frame atom, `length` bytes from `offset` with its length field, and the fixups in it (see "Pooling
// CIEs"). `id` is the place of the first one like it among the link's distinct ones, `first` whether it is that one, and
// `dropped` whether its atom loses it.
typedef struct ExecutableCie ExecutableCie;
struct ExecutableCie
{
    AtomId atom;
    uint32_t offset;
    uint32_t length;
    FixupId fixup;
    uint32_t fixup_count;
    uint32_t hash;
    uint32_t id;
    bool first;
    bool dropped;
};

// A run of an .eh_frame atom's records that a link which pools its CIEs writes, a piece of the file: the atom's bytes
// from `from`, with their fixups and `fdes` FDEs. `address` is where the atom would start if all of it were where the run
// is, modulo 2^32, so that a field's address is the atom's rule, `address` plus its offset in the atom. `cies` are the
// atom's CIEs, to whose places the run's FDEs are pointed, or none for an atom that keeps them all; `marks` has a byte
// for each fixup of the run, 1 plus the CIE's index for an FDE's pc_begin and 0 for another, and is null if every one is
// an FDE's of the first CIE (executable_eh_frame).
typedef struct ExecutableFrameRun ExecutableFrameRun;
struct ExecutableFrameRun
{
    const uint8_t* marks;
    const ExecutableCie* cies;
    uint32_t cie_count;
    uint32_t address;
    uint32_t from;
    FixupId fixup;
    uint32_t fixup_count;
    uint32_t fdes;
};

// What a lane's share of the .eh_frame atoms has for the others, which read it after a sync: the CIEs of the share that
// are first of their like in it, in link order; how many CIEs its atoms of several have, each of which can split its
// atom; its atoms' bytes with every CIE; and whether its range of the symbols has an .eh_frame section's own symbol.
typedef struct ExecutableFrameShare ExecutableFrameShare;
struct ExecutableFrameShare
{
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) const ExecutableCie** distinct;
    uint32_t distinct_count;
    uint32_t atom_count;
    uint32_t splits;
    uint64_t bytes;
    bool section_symbols;
};

// The pooled CIEs of a link that asks for it (ExecutableOptions.pool_cies): whether each atom keeps all of its own, a
// byte each; the bitset of the symbols that are .eh_frame sections' own, each lane its range of words; the lanes' shares;
// the first of each kind of CIE's image offset, by its id; and .eh_frame's pieces' runs, from piece `piece` of the file,
// one each.
typedef struct ExecutableFramePool ExecutableFramePool;
struct ExecutableFramePool
{
    uint8_t* whole;
    uint64_t* sections;
    ExecutableFrameShare* shares;
    uint32_t* places;
    ExecutableFrameRun* runs;
    uint64_t piece;
    uint64_t piece_count;
    // Whether a lane's arena couldn't hold its part.
    bool failed;
};

// The run that piece `index` of the file is, or null for another section's and in a link that doesn't pool its CIEs.
static inline const ExecutableFrameRun* executable_piece_run(const ExecutableFramePool* pool, uint64_t index)
{
    return pool != 0 && index - pool->piece < pool->piece_count ? &pool->runs[index - pool->piece] : 0;
}

// The pieces of 8 atoms of a block (lanes 0 to 7 of their file offsets, sizes, bytes and ids, the ids zero-extended
// over the record's padding), stored from `placed` as records, two to a vector, interleaved by permutes: the first
// `count` of them.
static void executable_store_pieces(ExecutablePiece* placed, __m512i offsets, __m512i sizes, __m512i bytes, __m512i atoms, uint32_t count)
{
    const __m512i pairs_low = _mm512_setr_epi64(0, 8, 1, 9, 2, 10, 3, 11);
    const __m512i pairs_high = _mm512_setr_epi64(4, 12, 5, 13, 6, 14, 7, 15);
    const __m512i records_low = _mm512_setr_epi64(0, 1, 8, 9, 2, 3, 10, 11);
    const __m512i records_high = _mm512_setr_epi64(4, 5, 12, 13, 6, 7, 14, 15);
    const __m512i places[2] = {
        _mm512_permutex2var_epi64(offsets, pairs_low, sizes),
        _mm512_permutex2var_epi64(offsets, pairs_high, sizes),
    };
    const __m512i owners[2] = {
        _mm512_permutex2var_epi64(bytes, pairs_low, atoms),
        _mm512_permutex2var_epi64(bytes, pairs_high, atoms),
    };
    for (uint32_t pair = 0; 2 * pair < count; pair += 1)
    {
        const __m512i record = _mm512_permutex2var_epi64(places[pair / 2], pair % 2 == 0 ? records_low : records_high, owners[pair / 2]);
        const uint32_t records = count - 2 * pair >= 2 ? 2 : 1;
        _mm512_mask_storeu_epi64(placed + 2 * pair, (__mmask8)((1u << (4 * records)) - 1), record);
    }
}

// A section of the image: its image offset, file offset and size (in memory; in the file too, but for .tbss and
// .bss), and its alignment.
typedef struct ExecutableSectionLayout ExecutableSectionLayout;
struct ExecutableSectionLayout
{
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint64_t alignment;
};

// The segments, in program header order after PT_PHDR: R, RX, RELRO and RW.
typedef enum ExecutableSegment
{
    EXECUTABLE_SEGMENT_R,
    EXECUTABLE_SEGMENT_RX,
    EXECUTABLE_SEGMENT_RELRO,
    EXECUTABLE_SEGMENT_RW,
    EXECUTABLE_SEGMENTS,
} ExecutableSegment;

typedef struct ExecutableSegmentLayout ExecutableSegmentLayout;
struct ExecutableSegmentLayout
{
    uint64_t address;
    uint64_t offset;
    uint64_t file_size;
    uint64_t memory_size;
    // The largest alignment of the segment's sections (#5029): its PT_LOAD's p_align (at least a page's).
    uint64_t alignment;
};

// Program headers: PT_PHDR, a dynamic PIE's PT_INTERP, a PT_LOAD per segment with bytes, PT_TLS with TLS, a PIE's
// PT_DYNAMIC, PT_GNU_RELRO with a RELRO segment, PT_GNU_EH_FRAME with .eh_frame_hdr, PT_GNU_STACK, PT_GNU_PROPERTY and at
// most a PT_NOTE per note section (ExecutableLayout.note_starts, executable_write_headers).
#define BUSTER_EXECUTABLE_NOTE_SECTIONS (EXECUTABLE_SECTION_DYNSYM - EXECUTABLE_SECTION_ABI_NOTE)
_Static_assert(BUSTER_EXECUTABLE_NOTE_SECTIONS <= 32, "ExecutableLayout.note_starts has a bit per note section");
#define BUSTER_EXECUTABLE_MAX_PROGRAM_HEADERS (12 + BUSTER_EXECUTABLE_NOTE_SECTIONS)
// Section headers: the null one, the sections with bytes or memory, and .shstrtab.
// The kinds, the null and .shstrtab, and identifier-named runs' headers (#5069, at most this many).
#define BUSTER_EXECUTABLE_MAX_SECTION_HEADERS (EXECUTABLE_SECTION_COUNT + 2 + 256)

// What every lane computes alike from the counts: where the sections, the segments and each bucket go.
// Groups are numbered in encounter order so the stable layout is independent of hash collisions.
// Once the atoms have been placed, the two ids give a section's exact image bounds.
typedef struct ExecutableSectionGroup ExecutableSectionGroup;
struct ExecutableSectionGroup
{
    SymbolId symbol;
    AtomId first;
    AtomId last;
    uint8_t class;
    uint8_t alignment;
    // An identifier-named section's run (#5069), not a note section's: symbol is 0 for both, so this
    // tells them apart (the run takes its class's bucket, named after the section).
    bool named_run;
    // A link-order run (#5049), not a note section's: symbol is 0 for both, so this tells them apart.
    bool ordered_run;
    // A non-alloc section's run (#5199, executable_atom_is_nonalloc): in BUSTER_EXECUTABLE_NONALLOC_BUCKET, after the
    // loaded segments, its header without SHF_ALLOC or an address.
    bool nonalloc;
    // An inserted section's run (#5848), in its point's bucket: its start there and its size, from its first atom's
    // start to its last one's end.
    bool inserted;
    uint8_t point;
    uint64_t offset;
    uint64_t extent;
};

typedef struct ExecutableSectionGroups ExecutableSectionGroups;
struct ExecutableSectionGroups
{
    LinkSectionIndex index;
    String8* names;
    ExecutableSectionGroup* groups;
    uint32_t count;
    // The inserted sections among them, the first ones, which no name finds.
    uint32_t inserted_count;
    // The alignment of each -dT inserted note section (#5033), by slot from EXECUTABLE_SECTION_INSERTED_NOTE.
    uint8_t inserted_note_log2[BUSTER_EXECUTABLE_INSERTED_NOTES];
};

// The names the linker defines (executable_linker_names).
#define BUSTER_EXECUTABLE_LINKER_NAMES 23

typedef struct ExecutableLayout ExecutableLayout;
struct ExecutableLayout
{
    // Whether it has .dynamic (`dynamic`: a PIE, dynamic or static, or a position-dependent dynamic executable); whether
    // it is position independent (`pie`: a PIE, dynamic or static, at base 0 as ET_DYN, whose own symbols' addresses the
    // loader relocates; a position-dependent dynamic executable's are the link's, at BUSTER_EXECUTABLE_BASE as ET_EXEC);
    // whether it links the C runtime (`crt`: a dynamic image, or a static executable with it); whether it links the
    // static runtime (`runtime`: a static executable with the C runtime, or a static PIE, whose stubs are its IFUNCs');
    // and the image's base address.
    bool dynamic;
    bool pie;
    bool crt;
    bool runtime;
    bool has_notes;
    // -z execstack: PT_GNU_STACK carries PF_X (#5031), set by the caller from its options.
    bool executable_stack;
    uint64_t base;
    // -z max-page-size's value, or the usual page when unset (#5045): every PT_LOAD's alignment, and the
    // granularity segment starts and the RELRO end align to.
    uint64_t page_size;
    ExecutableSectionLayout sections[EXECUTABLE_SECTION_COUNT];
    // The range of the file whose gaps are filled with int3: .text and the insertion points around it.
    ExecutableSectionLayout code;
    // Whether some symbols' sections are runs apart from their classes' sections (executable_run_section).
    bool runs_apart;
    // Each section's index among the section headers, 0 for one without bytes or memory.
    uint32_t section_index[EXECUTABLE_SECTION_COUNT];
    ExecutableSegmentLayout segments[EXECUTABLE_SEGMENTS];
    bool has_segment[EXECUTABLE_SEGMENTS];
    uint32_t program_headers;
    uint64_t header_bytes;
    // The note sections, by section from EXECUTABLE_SECTION_ABI_NOTE, at which a PT_NOTE starts.
    uint32_t note_starts;
    // The TLS segment: its alignment, its memory size, and the thread pointer's offset from its start (the end of the
    // TLS block).
    uint64_t tls_alignment;
    uint64_t tls_size;
    uint64_t tls_block;
    // Each bucket's first image offset and first piece, summed over every lane: the bucket's start.
    uint64_t bucket_address[BUSTER_EXECUTABLE_BUCKETS];
    uint64_t bucket_piece[BUSTER_EXECUTABLE_BUCKETS];
    // What a file offset in the bucket's section is past its address there.
    uint64_t bucket_delta[BUSTER_EXECUTABLE_BUCKETS];
    const ExecutableSectionGroups* bound_sections;
    // The non-alloc runs' bucket (#5199): its atoms' addresses, from the image's end on, none of the image's, and their
    // extent; the first named run's section header index.
    uint64_t nonalloc_address;
    uint64_t nonalloc_size;
    uint32_t named_header_first;
    // Each of the linker's names' image offset, by its index among them: all 20 computed once a link, after the layout
    // (executable_linker_values), and each name's lookup takes its own (executable_linker_value).
    uint64_t linker_values[BUSTER_EXECUTABLE_LINKER_NAMES];
    // The note sections' names, by section from EXECUTABLE_SECTION_NOTE (ExecutableShared.note_names).
    String8 note_names[BUSTER_EXECUTABLE_ALIGNMENTS];
    // -dT's inserted note sections' names, by slot from EXECUTABLE_SECTION_INSERTED_NOTE (#5033), from the
    // options (executable_allocate); an empty slot lays out nothing.
    String8 inserted_names[BUSTER_EXECUTABLE_INSERTED_NOTES];
    // Where the prioritized init and fini array atoms start, by executable_array_index: their class's start in its
    // section, before its buckets; and their first pieces.
    uint64_t prioritized_address[2];
    uint64_t prioritized_piece[2];
    // The GOT's slots, and with the static runtime the first of its stubs' (after the GOT kinds'), one per stub in stub
    // order, which IRELATIVE relocations fill, and which the loads through the GOT of an IFUNC whose stub only calls
    // reach read too.
    uint64_t got_slots;
    uint64_t stub_slot;
    uint64_t tlsgd_slot;
    uint64_t tlsld_slot;
    // The pieces of the linker's own: the headers (piece 0), each of its sections with bytes (0 for one without), and
    // .shstrtab and the section headers (the last two).
    uint64_t section_piece[EXECUTABLE_SECTION_COUNT];
    uint64_t shstrtab_offset;
    uint64_t shstrtab_size;
    uint64_t section_headers_offset;
    uint32_t section_header_count;
    uint32_t symbol_local_count;
    // --emit-relocs: the section symbols .symtab starts with (0 without it, when .symtab holds no section symbols),
    // and whether the rela sections are written (ExecutableOptions.emit_relocs with a .symtab).
    uint32_t section_symbol_count;
    bool emit_relocs;
    // -z stack-size's value (0 for none): PT_GNU_STACK's p_memsz, set by the caller after the layout.
    uint64_t stack_size;
    uint64_t piece_count;
    uint64_t image_size;
    uint64_t file_size;
    uint64_t chunk_count;
    // Why executable_lay_out returned false, for EXECUTABLE_ERROR_LAYOUT without an atom.
    ExecutableCause failure_cause;
    uint64_t failure_value;
    uint64_t failure_limit;
};

// A section's name in this executable: the stubs of the static runtime (a static executable's with the C runtime, or a
// static PIE's) are its IFUNCs', .iplt, as lld names them.
static const char* executable_section_name(const ExecutableLayout* layout, uint32_t section)
{
    return layout->runtime && section == EXECUTABLE_SECTION_PLT_GOT ? ".iplt" : executable_section_names[section];
}

// A section's name as .shstrtab holds it: executable_section_name's, but a note section's, its atoms' input section's
// (ExecutableLayout.note_names), when it has one.
static String8 executable_section_label(const ExecutableLayout* layout, uint32_t section)
{
    const char* name = executable_section_name(layout, section);
    const bool note = section >= EXECUTABLE_SECTION_NOTE && section < EXECUTABLE_SECTION_DYNSYM && layout->note_names[section - EXECUTABLE_SECTION_NOTE].length != 0;
    const bool inserted = section >= EXECUTABLE_SECTION_INSERTED_NOTE && section < EXECUTABLE_SECTION_GNU_PROPERTY &&
                          layout->inserted_names[section - EXECUTABLE_SECTION_INSERTED_NOTE].length != 0;
    return inserted                        ? layout->inserted_names[section - EXECUTABLE_SECTION_INSERTED_NOTE]
           : note                          ? layout->note_names[section - EXECUTABLE_SECTION_NOTE]
                                           : (String8){ .pointer = (char*)name, .length = strlen(name) };
}

// The counts of one lane's atoms: per bucket, how many, their padded bytes and how many go in the file; per ordered
// class (executable_class_is_ordered), its atoms' largest alignment; the FDEs in its .eh_frame atoms; and the bytes
// and pieces of its prioritized init and fini array atoms (link->priorities), by executable_array_index, which no
// bucket counts (executable_place_prioritized places them).
typedef struct ExecutableCounts ExecutableCounts;
struct ExecutableCounts
{
    uint64_t bytes[BUSTER_EXECUTABLE_BUCKETS];
    uint64_t pieces[BUSTER_EXECUTABLE_BUCKETS];
    uint8_t ordered_log2[BUSTER_LINK_CLASS_COUNT];
    // The FDEs of the lane's .eh_frame atoms.
    uint64_t fdes;
    uint64_t prioritized_bytes[2];
    uint64_t prioritized_pieces[2];
};

// The build ID's descriptor bytes by its style (ExecutableOptions.build_id_style), 0 for no note.
static uint32_t executable_build_id_bytes(const ExecutableOptions* options)
{
    uint32_t result = BUSTER_EXECUTABLE_BUILD_ID_BYTES;
    if (options->build_id_style == BUSTER_EXECUTABLE_BUILD_ID_NONE)
    {
        result = 0;
    }
    else if (options->build_id_style == 1)
    {
        result = 20;
    }
    else if (options->build_id_style == 4 && options->build_id_length != 0)
    {
        result = options->build_id_length;
    }
    return result;
}

// The range whose gaps are int3s (ExecutableLayout.code), from the placed sections.
static void executable_code_layout(ExecutableLayout* layout)
{
    const ExecutableSectionLayout* text = &layout->sections[EXECUTABLE_SECTION_TEXT];
    const ExecutableSectionLayout* before = &layout->sections[EXECUTABLE_SECTION_BEFORE_TEXT];
    const ExecutableSectionLayout* after = &layout->sections[EXECUTABLE_SECTION_AFTER_TEXT];
    const uint64_t begin = before->size != 0 ? before->offset : text->offset;
    const uint64_t end = after->size != 0 ? after->offset + after->size : text->offset + text->size;
    layout->code = (ExecutableSectionLayout){ .offset = begin, .size = end - begin };
}

// Gives an insertion point's bucket its place in the image and its pieces theirs, from `piece` on: the next piece.
static uint64_t executable_lay_out_point(ExecutableLayout* layout, uint32_t point, const uint64_t* pieces, uint64_t piece)
{
    const uint32_t bucket = BUSTER_EXECUTABLE_INSERT_BUCKETS + point;
    const ExecutableSectionLayout* section = &layout->sections[executable_point_sections[point]];
    layout->bucket_address[bucket] = section->address;
    layout->bucket_piece[bucket] = piece;
    layout->bucket_delta[bucket] = section->offset - section->address;
    return piece + pieces[bucket];
}

// Places the sections, from every lane's counts, the GOT's slots and the sizes of the linker's other sections
// (`linker_bytes`, by section, or 0 for none: a static executable's without the C runtime): the buckets one after
// another within their sections, each section at its alignment, the oversized .bss buckets last, and the segments
// 4 KB-congruent from the next page. Returns false if the image reaches BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS or the TLS
// block is larger than BUSTER_EXECUTABLE_MAX_TLS_BYTES. An ordinary atom is at most BUSTER_EXECUTABLE_MAX_ATOM_BYTES
// and an oversized .bss atom at most BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES, so no sum of their sizes wraps without the
// checks below.
static bool executable_lay_out(ExecutableLayout* layout, const ExecutableCounts* counts, uint32_t lanes, uint64_t got_slots, bool dynamic, bool pie, bool crt,
                               bool runtime, const uint64_t* linker_bytes, const uint64_t* linker_alignments, const uint32_t* linker_pieces, const String8* note_names,
                               const String8* inserted_names, uint64_t page_size, uint64_t common_page_size, bool noseparate_code, bool no_relro, uint32_t build_id_bytes,
                               uint64_t image_base, bool has_image_base, uint64_t text_base, bool has_text_base, const LinkAtoms* atoms,
                               const ExecutableSectionGroups* bound_sections)
{
    *layout = (ExecutableLayout){ 0 };
    layout->bound_sections = bound_sections;
    memcpy(layout->note_names, note_names, sizeof(layout->note_names));
    memcpy(layout->inserted_names, inserted_names, sizeof(layout->inserted_names));
    layout->dynamic = dynamic;
    layout->pie = pie;
    layout->crt = crt;
    layout->runtime = runtime;
    layout->page_size = page_size != 0 ? page_size : BUSTER_EXECUTABLE_PAGE_BYTES;
    layout->base = has_text_base ? text_base & ~(layout->page_size - 1)
                                  : has_image_base ? image_base & ~(layout->page_size - 1)
                                                   : pie ? 0
                                                         : executable_align(BUSTER_EXECUTABLE_BASE, layout->page_size);
    uint64_t bytes[BUSTER_EXECUTABLE_BUCKETS] = { 0 };
    uint64_t pieces[BUSTER_EXECUTABLE_BUCKETS] = { 0 };
    uint8_t ordered_log2[BUSTER_LINK_CLASS_COUNT] = { 0 };
    uint64_t prioritized_bytes[2] = { 0 };
    uint64_t prioritized_pieces[2] = { 0 };
    bool overflow = false;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        for (uint32_t bucket = 0; bucket < BUSTER_EXECUTABLE_BUCKETS; bucket += 1)
        {
            uint64_t total = 0;
            overflow = __builtin_add_overflow(bytes[bucket], counts[lane].bytes[bucket], &total) || overflow;
            bytes[bucket] = total;
            pieces[bucket] += counts[lane].pieces[bucket];
        }
        for (uint32_t array = 0; array < 2; array += 1)
        {
            uint64_t total = 0;
            overflow = __builtin_add_overflow(prioritized_bytes[array], counts[lane].prioritized_bytes[array], &total) || overflow;
            prioritized_bytes[array] = total;
            prioritized_pieces[array] += counts[lane].prioritized_pieces[array];
        }
        for (uint8_t class = 0; class < BUSTER_LINK_CLASS_COUNT; class += 1)
        {
            ordered_log2[class] = counts[lane].ordered_log2[class] > ordered_log2[class] ? counts[lane].ordered_log2[class] : ordered_log2[class];
        }
    }
    // Each section's size and alignment: the linker's own from what they hold, and the others from their buckets'.
    uint64_t section_bytes[EXECUTABLE_SECTION_COUNT] = { 0 };
    uint64_t section_alignment[EXECUTABLE_SECTION_COUNT];
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        section_bytes[section] = linker_bytes != 0 ? linker_bytes[section] : 0;
        section_alignment[section] = section_bytes[section] != 0 && executable_linker_alignment[section] != 0 ? executable_linker_alignment[section] : 1;
    }
    section_bytes[EXECUTABLE_SECTION_BUILD_ID] = build_id_bytes != 0 ? sizeof(Elf64_Nhdr) + 4 + build_id_bytes : 0;
    section_alignment[EXECUTABLE_SECTION_BUILD_ID] = 4;
    section_bytes[EXECUTABLE_SECTION_GOT] = got_slots != 0 ? 8 * (got_slots + 1) : 0;
    section_alignment[EXECUTABLE_SECTION_GOT] = 8;
    // STRINGS follow RODATA in .rodata, at their own largest alignment, and EXCEPT_TABLE after them there (#4891):
    // each class's start in its section (`class_start`, 0 for a section's only class). An ordered class's alignment
    // is its atoms' largest, though they all go in its bucket of a byte. The init and fini arrays' prioritized atoms,
    // entries, come first in their sections.
    uint64_t class_start[BUSTER_LINK_CLASS_COUNT] = { 0 };
    for (uint8_t class = 1; class < BUSTER_LINK_CLASS_COUNT; class += 1)
    {
        const uint8_t section = executable_class_section(class, crt);
        const bool array = class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY;
        uint64_t class_alignment = 0;
        uint64_t class_bytes = array ? prioritized_bytes[executable_array_index(class)] : 0;
        for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; log2-- > 0;)
        {
            const uint32_t bucket = executable_bucket(class, log2);
            class_alignment = class_alignment == 0 && bytes[bucket] != 0 ? 1ull << log2 : class_alignment;
            uint64_t total = 0;
            overflow = __builtin_add_overflow(class_bytes, bytes[bucket], &total) || overflow;
            class_bytes = total;
        }
        {
            const uint32_t bucket = executable_bucket(class, BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2);
            if (bytes[bucket] != 0)
            {
                class_alignment = 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2;
                class_bytes = executable_align(class_bytes, 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2);
                uint64_t total = 0;
                overflow = __builtin_add_overflow(class_bytes, bytes[bucket], &total) || overflow;
                class_bytes = total;
            }
        }
        // The oversized .bss atoms follow the ordinary ones, largest alignment first, each bucket aligned as its atoms
        // require.
        for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; class == BUSTER_LINK_CLASS_BSS && log2-- > 0;)
        {
            const uint32_t bucket = BUSTER_EXECUTABLE_NORMAL_BUCKETS + (BUSTER_EXECUTABLE_PAGE_LOG2 - log2);
            if (bytes[bucket] != 0)
            {
                class_alignment = 1ull << log2 > class_alignment ? 1ull << log2 : class_alignment;
                class_bytes = executable_align(class_bytes, 1ull << log2);
                uint64_t total = 0;
                overflow = __builtin_add_overflow(class_bytes, bytes[bucket], &total) || overflow;
                class_bytes = total;
            }
        }
        class_alignment = class_alignment == 0 && class_bytes != 0 ? 1ull << BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2 : class_alignment;
        class_alignment = class_alignment != 0 && executable_class_is_ordered(class, crt) ? 1ull << ordered_log2[class] : class_alignment;
        if (class_alignment != 0 && section != EXECUTABLE_SECTION_COUNT)
        {
            const uint64_t start = executable_align(section_bytes[section], class_alignment);
            class_start[class] = start;
            uint64_t total = 0;
            overflow = __builtin_add_overflow(start, class_bytes, &total) || overflow;
            section_bytes[section] = total;
            section_alignment[section] = class_alignment > section_alignment[section] ? class_alignment : section_alignment[section];
        }
    }
    section_alignment[EXECUTABLE_SECTION_TEXT] = section_alignment[EXECUTABLE_SECTION_TEXT] < 16 ? 16 : section_alignment[EXECUTABLE_SECTION_TEXT];
    // The note sections, each its bucket's bytes at its alignment.
    for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; log2-- > 0;)
    {
        const uint32_t section = executable_note_section(log2);
        section_bytes[section] = bytes[executable_note_bucket(log2)];
        section_alignment[section] = section_bytes[section] != 0 ? 1ull << log2 : 1;
    }
    // -dT's inserted note sections (#5033), each its bucket's bytes at its input sections' largest alignment, after the
    // build ID's note and before the property note.
    for (uint32_t slot = 0; slot < BUSTER_EXECUTABLE_INSERTED_NOTES; slot += 1)
    {
        const uint32_t section = EXECUTABLE_SECTION_INSERTED_NOTE + slot;
        const uint32_t bucket = BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS + slot;
        section_bytes[section] = inserted_names[slot].length != 0 ? bytes[bucket] : 0;
        section_alignment[section] = section_bytes[section] != 0 ? 1ull << bound_sections->inserted_note_log2[slot] : 1;
    }
    // Each run of note sections of one alignment has a PT_NOTE, as GNU ld and lld give it: a reader steps from note to
    // note by the segment's alignment, so a gap a larger one makes can't be inside. The property note has its own.
    uint64_t note_alignment = 0;
    for (uint32_t section = EXECUTABLE_SECTION_ABI_NOTE; section < EXECUTABLE_SECTION_DYNSYM; section += 1)
    {
        const bool property = section == EXECUTABLE_SECTION_GNU_PROPERTY;
        const bool present = section_bytes[section] != 0;
        const bool starts = present && (property || section_alignment[section] != note_alignment);
        layout->note_starts |= starts ? 1u << (section - EXECUTABLE_SECTION_ABI_NOTE) : 0;
        note_alignment = !present ? note_alignment : property ? 0 : section_alignment[section];
    }
    // The insertion points (#5848), each its bucket's bytes at its runs' largest alignment. An empty one before .text or
    // .data has that section's, so that the segment starts where it would without the point.
    for (uint32_t point = 0; point < EXECUTABLE_INSERT_COUNT; point += 1)
    {
        section_bytes[executable_point_sections[point]] = bytes[BUSTER_EXECUTABLE_INSERT_BUCKETS + point];
    }
    for (uint32_t g = 0; bound_sections != 0 && bound_sections->inserted_count != 0 && g < bound_sections->count; g += 1)
    {
        const ExecutableSectionGroup* group = &bound_sections->groups[g];
        const uint8_t section = executable_point_sections[group->inserted ? group->point : 0];
        const uint64_t alignment = 1ull << group->alignment;
        section_alignment[section] = group->inserted && group->first != 0 && alignment > section_alignment[section] ? alignment : section_alignment[section];
        layout->runs_apart = layout->runs_apart || group->inserted;
    }
    section_alignment[EXECUTABLE_SECTION_BEFORE_TEXT] = section_bytes[EXECUTABLE_SECTION_BEFORE_TEXT] != 0 ? section_alignment[EXECUTABLE_SECTION_BEFORE_TEXT]
                                                                                                           : section_alignment[EXECUTABLE_SECTION_TEXT];
    section_alignment[EXECUTABLE_SECTION_BEFORE_DATA] = section_bytes[EXECUTABLE_SECTION_BEFORE_DATA] != 0 ? section_alignment[EXECUTABLE_SECTION_BEFORE_DATA]
                                                                                                           : section_alignment[EXECUTABLE_SECTION_DATA];
    // The TLS segment starts at its whole alignment, so that offsets in it are offsets in the TLS block, whose start the
    // program aligns to it: its p_vaddr is a multiple of p_align, and the block's distance below the thread pointer,
    // align_up(p_memsz + f, p_align) - f for p_vaddr's remainder f (docs/object-writer-and-linker.md, "Layout"), is
    // p_memsz rounded up.
    layout->tls_alignment = section_alignment[EXECUTABLE_SECTION_TDATA] > section_alignment[EXECUTABLE_SECTION_TBSS] ? section_alignment[EXECUTABLE_SECTION_TDATA]
                                                                                                                      : section_alignment[EXECUTABLE_SECTION_TBSS];
    section_alignment[EXECUTABLE_SECTION_TDATA] = layout->tls_alignment;

    // Which segments have anything, and so the program headers.
    const bool has_tls = section_bytes[EXECUTABLE_SECTION_TDATA] + section_bytes[EXECUTABLE_SECTION_TBSS] != 0;
    layout->has_segment[EXECUTABLE_SEGMENT_R] = true;
    layout->has_segment[EXECUTABLE_SEGMENT_RX] = section_bytes[EXECUTABLE_SECTION_TEXT] + section_bytes[EXECUTABLE_SECTION_INIT] + section_bytes[EXECUTABLE_SECTION_FINI] +
                                                     section_bytes[EXECUTABLE_SECTION_PLT_GOT] + section_bytes[EXECUTABLE_SECTION_BEFORE_TEXT] +
                                                     section_bytes[EXECUTABLE_SECTION_AFTER_TEXT] !=
                                                 0;
    const bool relro_bytes = section_bytes[EXECUTABLE_SECTION_TDATA] + section_bytes[EXECUTABLE_SECTION_PREINIT_ARRAY] + section_bytes[EXECUTABLE_SECTION_INIT_ARRAY] +
                             section_bytes[EXECUTABLE_SECTION_FINI_ARRAY] + section_bytes[EXECUTABLE_SECTION_DATA_RELRO] +
                             section_bytes[EXECUTABLE_SECTION_DYNAMIC] + section_bytes[EXECUTABLE_SECTION_GOT] != 0;
    layout->has_segment[EXECUTABLE_SEGMENT_RELRO] = !no_relro && relro_bytes;
    const bool rw_bytes = section_bytes[EXECUTABLE_SECTION_DATA] + section_bytes[EXECUTABLE_SECTION_BSS] + section_bytes[EXECUTABLE_SECTION_BEFORE_DATA] +
                              section_bytes[EXECUTABLE_SECTION_AFTER_DATA] + section_bytes[EXECUTABLE_SECTION_AFTER_BSS] !=
                          0;
    layout->has_segment[EXECUTABLE_SEGMENT_RW] = rw_bytes || (no_relro && relro_bytes);
    layout->program_headers = 3 + (uint32_t)__builtin_popcount(layout->note_starts) + (has_tls ? 1 : 0) + (layout->has_segment[EXECUTABLE_SEGMENT_RELRO] ? 1 : 0) + (dynamic ? 1 : 0) +
                              (section_bytes[EXECUTABLE_SECTION_INTERP] != 0 ? 1 : 0) + (section_bytes[EXECUTABLE_SECTION_EH_FRAME_HDR] != 0 ? 1 : 0) +
                              (section_bytes[EXECUTABLE_SECTION_GNU_PROPERTY] != 0 ? 1 : 0);
    for (uint32_t segment = EXECUTABLE_SEGMENT_RX; segment < EXECUTABLE_SEGMENTS; segment += 1)
    {
        layout->program_headers += layout->has_segment[segment] ? 1 : 0;
    }
    layout->header_bytes = sizeof(Elf64_Ehdr) + layout->program_headers * sizeof(Elf64_Phdr);

    // The sections, each segment starting on the page after the last one's end at its offset's place in a page.
    static const uint8_t first_sections[EXECUTABLE_SEGMENTS] = {
        EXECUTABLE_SECTION_INTERP,
        EXECUTABLE_SECTION_BEFORE_TEXT,
        EXECUTABLE_SECTION_TDATA,
        EXECUTABLE_SECTION_BEFORE_DATA,
    };
    uint64_t offset = layout->header_bytes;
    uint64_t address = layout->header_bytes;
    uint32_t segment = EXECUTABLE_SEGMENT_R;
    layout->segments[EXECUTABLE_SEGMENT_R] = (ExecutableSegmentLayout){ 0 };
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_DEBUG_INFO; section += 1)
    {
        // An absent segment (-z norelro's RELRO) is stepped over: the current segment closes at its boundary,
        // and the next present segment opens here, so the absent segment's sections ride in it from this section.
        if (segment + 2 < EXECUTABLE_SEGMENTS && section == first_sections[segment + 1] && !layout->has_segment[segment + 1] &&
            layout->has_segment[segment + 2])
        {
            ExecutableSegmentLayout* previous = &layout->segments[segment];
            previous->file_size = offset - previous->offset;
            previous->memory_size = address - previous->address;
            segment += 2;
            offset = executable_align(offset, layout->page_size);
            address = executable_align(address, layout->page_size);
            offset = layout->has_segment[segment] ? address : offset;
            layout->segments[segment].address = executable_align(address, section_alignment[section]);
            layout->segments[segment].offset = executable_align(offset, section_alignment[section]);
        }
        else if (segment + 1 < EXECUTABLE_SEGMENTS && section == first_sections[segment + 1])
        {
            ExecutableSegmentLayout* previous = &layout->segments[segment];
            previous->file_size = offset - previous->offset;
            previous->memory_size = address - previous->address;
            segment += 1;
            if (no_relro && segment == EXECUTABLE_SEGMENT_RELRO)
            {
                // -z norelro (#5034): the RELRO span rides in the RW segment instead.
                segment += 1;
            }
            // -z noseparate-code (#5034 tranche 2): file offsets stay compact (the next segment's first file page
            // is the one the previous ended in, as GNU ld compacts them) while virtual addresses advance by the
            // page size; otherwise each segment starts at a new page (#5045), both tracks aligned to the page
            // size, or a fresh common page when -z common-page-size asks for a larger one.
            if (noseparate_code)
            {
                address = executable_align(address, BUSTER_EXECUTABLE_PAGE_BYTES) + (offset & (BUSTER_EXECUTABLE_PAGE_BYTES - 1));
            }
            else
            {
                const uint64_t alignment = common_page_size > layout->page_size ? common_page_size : layout->page_size;
                offset = executable_align(offset, alignment);
                address = executable_align(address, alignment);
            }
            // Keep one mapping base for every loaded segment. perf/libdw identifies a module by map.start-pgoff;
            // compact file offsets with distinct virtual pages make it report overlapping modules while unwinding.
            // The gaps are page multiples, so virtual addresses and their page congruence stay unchanged.
            // -z noseparate-code asks for the compact offsets anyway (the tracks then differ by page multiples).
            offset = !noseparate_code && layout->has_segment[segment] ? address : offset;
            layout->segments[segment].address = executable_align(address, section_alignment[section]);
            layout->segments[segment].offset = executable_align(offset, section_alignment[section]);
        }
        // A section without bits has the file offset where its bytes would start, as lld gives it, and takes none.
        const bool no_bits = section == EXECUTABLE_SECTION_TBSS || section == EXECUTABLE_SECTION_BSS || section == EXECUTABLE_SECTION_AFTER_BSS;
        ExecutableSectionLayout* placed = &layout->sections[section];
        placed->alignment = section_alignment[section];
        placed->size = section_bytes[section];
        if (placed->size != 0 && section_alignment[section] > layout->segments[segment].alignment)
        {
            layout->segments[segment].alignment = section_alignment[section];
        }
        placed->offset = no_bits ? offset : executable_align(offset, section_alignment[section]);
        placed->address = executable_align(address, section_alignment[section]);
        if (section == EXECUTABLE_SECTION_TBSS)
        {
            // After .tdata in the TLS segment, but taking no address space: .init_array starts where .tbss does.
            placed->address = executable_align(layout->sections[EXECUTABLE_SECTION_TDATA].address + layout->sections[EXECUTABLE_SECTION_TDATA].size,
                                               section_alignment[section]);
        }
        else
        {
            offset = no_bits ? offset : placed->offset + placed->size;
            address = placed->address + placed->size;
        }
    }
    ExecutableSegmentLayout* last = &layout->segments[segment];
    last->file_size = layout->sections[EXECUTABLE_SECTION_BSS].offset - last->offset;
    last->memory_size = address - last->address;
    executable_code_layout(layout);
    // RELRO's memory runs to its page's end, so that PT_GNU_RELRO protects all of it.
    ExecutableSegmentLayout* relro = &layout->segments[EXECUTABLE_SEGMENT_RELRO];
    relro->memory_size = executable_align(relro->address + relro->memory_size, layout->page_size) - relro->address;
    for (uint32_t loaded = 0; loaded < EXECUTABLE_SEGMENTS; loaded += 1)
    {
        const uint64_t end = layout->segments[loaded].address + layout->segments[loaded].memory_size;
        layout->image_size = layout->has_segment[loaded] && end > layout->image_size ? end : layout->image_size;
    }

    // The TLS segment: .tdata's start, and its size with .tbss's.
    const ExecutableSectionLayout* tdata = &layout->sections[EXECUTABLE_SECTION_TDATA];
    const ExecutableSectionLayout* tbss = &layout->sections[EXECUTABLE_SECTION_TBSS];
    layout->tls_size = tbss->size != 0 ? tbss->address + tbss->size - tdata->address : tdata->size;
    layout->tls_block = executable_align(layout->tls_size, layout->tls_alignment);
    const bool tls_fits = layout->tls_block <= BUSTER_EXECUTABLE_MAX_TLS_BYTES;

    // The pieces in file order: the headers, then before each class's buckets the linker's sections that come before
    // them, each bucket's start being its class's start in its section and then the buckets before it. The linker's
    // sections, in section order, come before classes that don't decrease, so one pass over the sections goes along with
    // the classes (passing the sections of atoms, which have no pieces of the linker's).
    uint64_t piece = 1;
    uint32_t linker = 0;
    for (uint8_t class = 1; class < BUSTER_LINK_CLASS_COUNT; class += 1)
    {
        while (linker < EXECUTABLE_SECTION_COUNT && (executable_linker_before[linker] == BUSTER_LINK_CLASS_COUNT || executable_linker_before[linker] <= class))
        {
            // A note section's bucket, among the linker's sections before RODATA's buckets; an inserted
            // note section's (#5033) likewise, in its slot's bucket before the property note's place.
            if (linker >= EXECUTABLE_SECTION_INSERTED_NOTE && linker < EXECUTABLE_SECTION_DYNSYM && linker != EXECUTABLE_SECTION_GNU_PROPERTY)
            {
                const uint32_t bucket = linker < EXECUTABLE_SECTION_GNU_PROPERTY ? BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS +
                                                                                      (linker - EXECUTABLE_SECTION_INSERTED_NOTE)
                                                                                  : BUSTER_EXECUTABLE_NOTE_BUCKETS + (linker - EXECUTABLE_SECTION_NOTE);
                layout->bucket_address[bucket] = layout->sections[linker].address;
                layout->bucket_piece[bucket] = piece;
                layout->bucket_delta[bucket] = layout->sections[linker].offset - layout->sections[linker].address;
                piece += pieces[bucket];
            }
            const bool here = executable_linker_before[linker] == class && layout->sections[linker].size != 0;
            layout->section_piece[linker] = here ? piece : layout->section_piece[linker];
            piece += here ? 1 : 0;
            linker += 1;
        }
        // The insertion points' pieces, in file order around their classes' (below).
        piece = class == BUSTER_LINK_CLASS_TEXT   ? executable_lay_out_point(layout, EXECUTABLE_INSERT_BEFORE_TEXT, pieces, piece)
                : class == BUSTER_LINK_CLASS_DATA ? executable_lay_out_point(layout, EXECUTABLE_INSERT_BEFORE_DATA, pieces, piece)
                                                  : piece;
        const uint8_t section = executable_class_section(class, crt);
        uint64_t cursor = section != EXECUTABLE_SECTION_COUNT ? layout->sections[section].address + class_start[class] : 0;
        const uint64_t delta = section != EXECUTABLE_SECTION_COUNT ? layout->sections[section].offset - layout->sections[section].address : 0;
        if (class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY)
        {
            const uint32_t array = executable_array_index(class);
            layout->prioritized_address[array] = cursor;
            layout->prioritized_piece[array] = piece;
            cursor += prioritized_bytes[array];
            piece += prioritized_pieces[array];
        }
        for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; class != BUSTER_LINK_CLASS_EXCEPT_TABLE && class != BUSTER_LINK_CLASS_PREINIT_ARRAY && log2-- > 0;)
        {
            const uint32_t bucket = executable_bucket(class, log2);
            cursor = bytes[bucket] != 0 ? executable_align(cursor, executable_class_is_ordered(class, crt) ? 1ull << ordered_log2[class] : 1ull << log2) : cursor;
            layout->bucket_address[bucket] = cursor;
            layout->bucket_piece[bucket] = piece;
            layout->bucket_delta[bucket] = delta;
            cursor += bytes[bucket];
            piece += pieces[bucket];
        }
        if (class != BUSTER_LINK_CLASS_EXCEPT_TABLE)
        {
            const uint32_t bucket = executable_bucket(class, BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2);
            cursor = bytes[bucket] != 0 ? executable_align(cursor, 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2) : cursor;
            layout->bucket_address[bucket] = cursor;
            layout->bucket_piece[bucket] = piece;
            layout->bucket_delta[bucket] = delta;
            cursor += bytes[bucket];
            piece += pieces[bucket];
        }
        for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; class == BUSTER_LINK_CLASS_BSS && log2-- > 0;)
        {
            const uint32_t bucket = BUSTER_EXECUTABLE_NORMAL_BUCKETS + (BUSTER_EXECUTABLE_PAGE_LOG2 - log2);
            cursor = bytes[bucket] != 0 ? executable_align(cursor, 1ull << log2) : cursor;
            layout->bucket_address[bucket] = cursor;
            layout->bucket_piece[bucket] = piece;
            layout->bucket_delta[bucket] = delta;
            cursor += bytes[bucket];
            piece += pieces[bucket];
        }
        piece = class == BUSTER_LINK_CLASS_TEXT   ? executable_lay_out_point(layout, EXECUTABLE_INSERT_AFTER_TEXT, pieces, piece)
                : class == BUSTER_LINK_CLASS_DATA ? executable_lay_out_point(layout, EXECUTABLE_INSERT_AFTER_DATA, pieces, piece)
                : class == BUSTER_LINK_CLASS_BSS  ? executable_lay_out_point(layout, EXECUTABLE_INSERT_AFTER_BSS, pieces, piece)
                                                  : piece;
        // PREINIT_ARRAY's class is last but its section sits before .init_array (#5027), so its buckets are placed
        // with TBSS's (in file order), not at their class above: piece indices must follow file offsets. With no
        // such atoms every bucket is empty and no piece is taken, as at their class before.
        if (class == BUSTER_LINK_CLASS_TBSS)
        {
            const uint8_t preinit_section = EXECUTABLE_SECTION_PREINIT_ARRAY;
            uint64_t preinit_cursor = layout->sections[preinit_section].address;
            const uint64_t preinit_delta = layout->sections[preinit_section].offset - layout->sections[preinit_section].address;
            for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; log2-- > 0;)
            {
                const uint32_t bucket = executable_bucket(BUSTER_LINK_CLASS_PREINIT_ARRAY, log2);
                preinit_cursor = bytes[bucket] != 0 ? executable_align(preinit_cursor, 1ull << log2) : preinit_cursor;
                layout->bucket_address[bucket] = preinit_cursor;
                layout->bucket_piece[bucket] = piece;
                layout->bucket_delta[bucket] = preinit_delta;
                preinit_cursor += bytes[bucket];
                piece += pieces[bucket];
            }
        }
        // EXCEPT_TABLE's atoms are in .rodata after STRINGS' (#4891), so their buckets are placed with STRINGS'
        // (in file order), not at their class above: at their class they place nothing. With no such atoms every
        // bucket is empty and no piece is taken, as at their class before.
        if (class == BUSTER_LINK_CLASS_STRINGS)
        {
            const uint8_t except_section = executable_class_section(BUSTER_LINK_CLASS_EXCEPT_TABLE, crt);
            uint64_t except_cursor = except_section != EXECUTABLE_SECTION_COUNT ? layout->sections[except_section].address + class_start[BUSTER_LINK_CLASS_EXCEPT_TABLE] : 0;
            const uint64_t except_delta = except_section != EXECUTABLE_SECTION_COUNT ? layout->sections[except_section].offset - layout->sections[except_section].address : 0;
            for (uint32_t log2 = BUSTER_EXECUTABLE_PAGE_LOG2 + 1; log2-- > 0;)
            {
                const uint32_t bucket = executable_bucket(BUSTER_LINK_CLASS_EXCEPT_TABLE, log2);
                except_cursor = bytes[bucket] != 0 ? executable_align(except_cursor, 1ull << log2) : except_cursor;
                layout->bucket_address[bucket] = except_cursor;
                layout->bucket_piece[bucket] = piece;
                layout->bucket_delta[bucket] = except_delta;
                except_cursor += bytes[bucket];
                piece += pieces[bucket];
            }
            {
                const uint32_t bucket = executable_bucket(BUSTER_LINK_CLASS_EXCEPT_TABLE, BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2);
                except_cursor = bytes[bucket] != 0 ? executable_align(except_cursor, 1ull << BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2) : except_cursor;
                layout->bucket_address[bucket] = except_cursor;
                layout->bucket_piece[bucket] = piece;
                layout->bucket_delta[bucket] = except_delta;
                piece += pieces[bucket];
            }
        }
    }
    layout->got_slots = got_slots;
    // The non-alloc runs (#5199): their bucket's bytes after every loaded segment, at the largest of their alignments,
    // as pieces before the debug sections'. Their addresses follow the image's end, where no segment maps them, so that
    // an address says which atoms are theirs; the section headers and the symbols give them none.
    {
        const uint32_t bucket = BUSTER_EXECUTABLE_NONALLOC_BUCKET;
        uint64_t alignment = 1;
        for (uint32_t g = 0; bound_sections != 0 && g < bound_sections->count; g += 1)
        {
            const ExecutableSectionGroup* group = &bound_sections->groups[g];
            alignment = group->nonalloc && 1ull << group->alignment > alignment ? 1ull << group->alignment : alignment;
        }
        offset = bytes[bucket] != 0 ? executable_align(offset, alignment) : offset;
        layout->nonalloc_address = executable_align(layout->image_size, alignment);
        layout->nonalloc_size = bytes[bucket];
        layout->runs_apart = layout->runs_apart || bytes[bucket] != 0;
        layout->bucket_address[bucket] = layout->nonalloc_address;
        layout->bucket_piece[bucket] = piece;
        layout->bucket_delta[bucket] = offset - layout->nonalloc_address;
        piece += pieces[bucket];
        offset += bytes[bucket];
    }
    // Debug bytes are ordinary pieces after every loaded segment. Their section addresses and flags remain zero;
    // they do not extend the image, the TLS block, _edata or any program header.
    for (uint32_t section = EXECUTABLE_SECTION_DEBUG_INFO; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        ExecutableSectionLayout* placed = &layout->sections[section];
        // A producer's debug section at its alignment (ExecutableDebugSections.alignments).
        placed->alignment = section == EXECUTABLE_SECTION_SYMTAB ? 8 : linker_alignments[section] > 1 ? linker_alignments[section] : 1;
        placed->offset = executable_align(offset, placed->alignment);
        placed->size = section_bytes[section];
        // A producer's debug section is its parts' pieces (ExecutableDebugSections.parts), one after another.
        const uint64_t section_pieces = placed->size == 0 ? 0 : linker_pieces != 0 && linker_pieces[section] != 0 ? linker_pieces[section] : 1;
        layout->section_piece[section] = section_pieces != 0 ? piece : 0;
        piece += section_pieces;
        offset = placed->size != 0 ? placed->offset + placed->size : offset;
    }
    // .shstrtab: a NUL, then the names of the sections with a size and its own, each with its NUL.
    layout->shstrtab_size = 1 + sizeof(".shstrtab");
    layout->section_header_count = 2;
    layout->has_notes = false;
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const bool present = layout->sections[section].size != 0 && !executable_section_is_point(section);
        if (present && section >= EXECUTABLE_SECTION_NOTE && section < EXECUTABLE_SECTION_DYNSYM)
        {
            layout->has_notes = true;
        }
        layout->section_index[section] = present ? layout->section_header_count - 1 : 0;
        layout->section_header_count += present ? 1 : 0;
        layout->shstrtab_size += present ? executable_section_label(layout, section).length + 1 : 0;
    }
    // Identifier-named runs (#5069) get their own section headers after the kinds': room for their names.
    layout->named_header_first = layout->section_header_count - 1;
    if (layout->bound_sections != 0)
    {
        for (uint32_t g = 0; g < layout->bound_sections->count; g += 1)
        {
            const ExecutableSectionGroup* group = &layout->bound_sections->groups[g];
            if (!group->named_run)
            {
                continue;
            }
            uint64_t extent = group->extent;
            for (AtomId member = group->first; !group->inserted && member <= group->last; member += 1)
            {
                extent += atoms->size[member];
            }
            if (extent != 0)
            {
                layout->section_header_count += 1;
                layout->shstrtab_size += layout->bound_sections->names[g].length + 1;
            }
        }
    }
    layout->shstrtab_offset = offset;
    layout->section_headers_offset = executable_align(offset + layout->shstrtab_size, 8);
    layout->file_size = layout->section_headers_offset + layout->section_header_count * sizeof(Elf64_Shdr);
    layout->piece_count = piece + 2;
    layout->chunk_count = (layout->file_size + BUSTER_EXECUTABLE_CHUNK_BYTES - 1) / BUSTER_EXECUTABLE_CHUNK_BYTES;
    // -Ttext (#5034): every address above is base-relative, and the read-only segment's sections sit at page
    // multiples, so the base that puts .text at text_base is exact; the checks below use it. A text_base below
    // .text's own offset fails as an image too large, valued at that offset against text_base.
    const uint64_t text_offset = layout->sections[EXECUTABLE_SECTION_TEXT].address;
    const bool text_fits = !has_text_base || text_base >= text_offset;
    if (has_text_base && text_fits)
    {
        layout->base = text_base - text_offset;
    }
    const bool image_fits = !overflow && layout->base <= BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS && layout->image_size <= BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS - layout->base;
    const bool names_fit = layout->shstrtab_size <= BUSTER_EXECUTABLE_SHSTRTAB_BYTES &&
                           layout->section_header_count <= BUSTER_EXECUTABLE_MAX_SECTION_HEADERS;
    layout->failure_cause = !text_fits || !image_fits ? EXECUTABLE_CAUSE_IMAGE_TOO_LARGE
                            : tls_fits                ? (names_fit ? EXECUTABLE_CAUSE_NONE : EXECUTABLE_CAUSE_SECTION_NAMES_TOO_LARGE)
                                                      : EXECUTABLE_CAUSE_TLS_TOO_LARGE;
    layout->failure_value = !text_fits    ? text_offset
                            : !image_fits ? (overflow ? UINT64_MAX : layout->base + layout->image_size)
                                          : (tls_fits ? layout->shstrtab_size : layout->tls_block);
    layout->failure_limit = !text_fits    ? text_base
                            : !image_fits ? BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS
                                          : (tls_fits ? BUSTER_EXECUTABLE_SHSTRTAB_BYTES : BUSTER_EXECUTABLE_MAX_TLS_BYTES);
    return text_fits && image_fits && tls_fits && names_fit;
}

// A named run's extent once its atoms are placed (#5069): from its first atom's address to its last's end, the gaps
// its members' alignments leave inside it included; 0 for a run of no bytes.
static uint64_t executable_run_extent(const LinkAtoms* atoms, const ExecutableSectionGroup* group)
{
    uint64_t sizes = 0;
    for (AtomId member = group->first; !group->inserted && group->first != 0 && member <= group->last; member += 1)
    {
        sizes += atoms->size[member];
    }
    return group->inserted ? group->extent : sizes != 0 ? atoms->address[group->last] + atoms->size[group->last] - atoms->address[group->first] : 0;
}

// Whether image offset `address` is a non-alloc run's or an insertion point's, whose symbols' section is the run's.
static bool executable_run_is_apart(const ExecutableLayout* layout, uint64_t address)
{
    bool result = address >= layout->nonalloc_address && address - layout->nonalloc_address < layout->nonalloc_size;
    for (uint32_t point = 0; point < EXECUTABLE_INSERT_COUNT; point += 1)
    {
        // Its end too, where an atom of no bytes may be.
        const ExecutableSectionLayout* section = &layout->sections[executable_point_sections[point]];
        result = result || (section->size != 0 && address >= section->address && address - section->address <= section->size);
    }
    return result;
}

// The section header index of the non-alloc run (#5199) or inserted section (#5848) that holds `atom`, by its id, since
// a run's atoms follow one another (an address at a run's end may be the next atom's); and in `start` what its symbols'
// values are less: a non-alloc run's first address, 0 for a section with an address. SHN_UNDEF for an atom of neither.
// The named runs' headers follow the kinds' in group order (executable_write_headers), each with bytes.
static __attribute__((noinline)) uint16_t executable_run_section(const ExecutableLayout* layout, const LinkAtoms* atoms, AtomId atom, uint64_t* start)
{
    uint16_t result = SHN_UNDEF;
    uint32_t index = layout->named_header_first;
    const ExecutableSectionGroups* sections = layout->bound_sections;
    for (uint32_t g = 0; sections != 0 && result == SHN_UNDEF && g < sections->count; g += 1)
    {
        const ExecutableSectionGroup* group = &sections->groups[g];
        const uint64_t extent = group->named_run ? executable_run_extent(atoms, group) : 0;
        if (extent != 0 && (group->nonalloc || group->inserted) && atom >= group->first && atom <= group->last)
        {
            result = (uint16_t)index;
            *start = group->nonalloc ? atoms->address[group->first] : 0;
        }
        index += extent != 0 ? 1 : 0;
    }
    return result;
}

// The output section of an atom of `class` at image offset `address`: its class's (executable_class_section's, with
// `crt`), but a note section for a note atom, a read-only one inside it.
static uint8_t executable_atom_section(const ExecutableLayout* layout, uint8_t class, uint64_t address, bool crt)
{
    uint8_t result = executable_class_section(class, crt);
    for (uint32_t section = EXECUTABLE_SECTION_NOTE; layout->has_notes && class == BUSTER_LINK_CLASS_RODATA && section < EXECUTABLE_SECTION_DYNSYM; section += 1)
    {
        const ExecutableSectionLayout* notes = &layout->sections[section];
        const bool inside = notes->size != 0 && address >= notes->address && address - notes->address < notes->size;
        result = inside ? (uint8_t)section : result;
    }
    return result;
}

// The file offset of an image offset in a section: sections keep their offset's place in a page.
static uint64_t executable_file_offset(const ExecutableLayout* layout, uint32_t section, uint64_t address)
{
    return layout->sections[section].offset + (address - layout->sections[section].address);
}

// ---------------------------------------------------------------------------------------------------------------------
// Headers

// The bytes of the linker's own pieces: the ELF header and program headers, the build ID's note, the section headers'
// string table and the section headers.
typedef struct ExecutableHeaders ExecutableHeaders;
struct ExecutableHeaders
{
    uint8_t headers[sizeof(Elf64_Ehdr) + BUSTER_EXECUTABLE_MAX_PROGRAM_HEADERS * sizeof(Elf64_Phdr)];
    uint8_t note[BUSTER_EXECUTABLE_NOTE_MAX_BYTES];
    char shstrtab[BUSTER_EXECUTABLE_SHSTRTAB_BYTES];
    Elf64_Shdr section_headers[BUSTER_EXECUTABLE_MAX_SECTION_HEADERS];
};

static Elf64_Phdr executable_program_header(const ExecutableLayout* layout, uint32_t type, uint32_t flags, uint64_t offset, uint64_t address, uint64_t file_size, uint64_t memory_size,
                                            uint64_t alignment)
{
    Elf64_Phdr result = {
        .p_type = type,
        .p_flags = flags,
        .p_offset = offset,
        .p_vaddr = layout->base + address,
        .p_paddr = layout->base + address,
        .p_filesz = file_size,
        .p_memsz = memory_size,
        .p_align = alignment,
    };
    return result;
}

// The headers, in lld's order of program headers: PT_PHDR, a dynamic PIE's PT_INTERP, the PT_LOADs, PT_TLS, a PIE's
// PT_DYNAMIC, PT_GNU_RELRO, PT_GNU_EH_FRAME, PT_GNU_STACK (executable only under -z execstack) and PT_NOTE (the ABI note and the build ID's,
// which follow each other). The note's hash stays zero until the build ID is known. `verneed_records` is
// .gnu.version_r's count of entries, its sh_info.
static void executable_write_headers(ExecutableHeaders* headers, const ExecutableLayout* layout, const Link* link, uint64_t entry, uint32_t verneed_records, uint32_t verdef_records)
{
    memset(headers, 0, sizeof(*headers));
    const Elf64_Ehdr header = {
        .e_ident = {
            ELFMAG0,
            ELFMAG1,
            ELFMAG2,
            ELFMAG3,
            ELFCLASS64,
            ELFDATA2LSB,
            EV_CURRENT,
            ELFOSABI_NONE,
        },
        .e_type = layout->pie ? ET_DYN : ET_EXEC,
        .e_machine = EM_X86_64,
        .e_version = EV_CURRENT,
        .e_entry = layout->base + entry,
        .e_phoff = sizeof(Elf64_Ehdr),
        .e_shoff = layout->section_headers_offset,
        .e_flags = 0,
        .e_ehsize = sizeof(Elf64_Ehdr),
        .e_phentsize = sizeof(Elf64_Phdr),
        .e_phnum = (uint16_t)layout->program_headers,
        .e_shentsize = sizeof(Elf64_Shdr),
        .e_shnum = (uint16_t)layout->section_header_count,
        .e_shstrndx = (uint16_t)(layout->section_header_count - 1),
    };
    memcpy(headers->headers, &header, sizeof(header));

    static const uint32_t load_flags[EXECUTABLE_SEGMENTS] = {
        PF_R,
        PF_R | PF_X,
        PF_R | PF_W,
        PF_R | PF_W,
    };
    Elf64_Phdr program[BUSTER_EXECUTABLE_MAX_PROGRAM_HEADERS];
    uint32_t count = 0;
    const uint64_t program_bytes = layout->program_headers * sizeof(Elf64_Phdr);
    program[count] = executable_program_header(layout, PT_PHDR, PF_R, sizeof(Elf64_Ehdr), sizeof(Elf64_Ehdr), program_bytes, program_bytes, 8);
    count += 1;
    const ExecutableSectionLayout* interp = &layout->sections[EXECUTABLE_SECTION_INTERP];
    if (interp->size != 0)
    {
        program[count] = executable_program_header(layout, PT_INTERP, PF_R, interp->offset, interp->address, interp->size, interp->size, 1);
        count += 1;
    }
    for (uint32_t segment = 0; segment < EXECUTABLE_SEGMENTS; segment += 1)
    {
        const ExecutableSegmentLayout* placed = &layout->segments[segment];
        if (layout->has_segment[segment])
        {
            program[count] = executable_program_header(layout, PT_LOAD, load_flags[segment], placed->offset, placed->address, placed->file_size, placed->memory_size,
                                                       placed->alignment > layout->page_size ? placed->alignment : layout->page_size);
            count += 1;
        }
    }
    const ExecutableSectionLayout* tdata = &layout->sections[EXECUTABLE_SECTION_TDATA];
    if (layout->tls_size != 0)
    {
        program[count] = executable_program_header(layout, PT_TLS, PF_R, tdata->offset, tdata->address, tdata->size, layout->tls_size, layout->tls_alignment);
        count += 1;
    }
    const ExecutableSectionLayout* dynamic = &layout->sections[EXECUTABLE_SECTION_DYNAMIC];
    if (layout->dynamic)
    {
        program[count] = executable_program_header(layout, PT_DYNAMIC, PF_R | PF_W, dynamic->offset, dynamic->address, dynamic->size, dynamic->size, 8);
        count += 1;
    }
    if (layout->has_segment[EXECUTABLE_SEGMENT_RELRO])
    {
        const ExecutableSegmentLayout* relro = &layout->segments[EXECUTABLE_SEGMENT_RELRO];
        program[count] = executable_program_header(layout, PT_GNU_RELRO, PF_R, relro->offset, relro->address, relro->file_size, relro->memory_size, 1);
        count += 1;
    }
    const ExecutableSectionLayout* eh_frame_hdr = &layout->sections[EXECUTABLE_SECTION_EH_FRAME_HDR];
    if (eh_frame_hdr->size != 0)
    {
        program[count] = executable_program_header(layout, PT_GNU_EH_FRAME, PF_R, eh_frame_hdr->offset, eh_frame_hdr->address, eh_frame_hdr->size, eh_frame_hdr->size, 4);
        count += 1;
    }
    program[count] = (Elf64_Phdr){
        .p_type = PT_GNU_STACK,
        .p_flags = (uint32_t)(PF_R | PF_W | (layout->executable_stack ? PF_X : 0)),
        // -z stack-size's value, or 0 for the loader's default.
        .p_memsz = layout->stack_size,
    };
    count += 1;
    // A PT_NOTE per run of note sections of one alignment (executable_lay_out), from the run's first section to its last,
    // and after the merged property note's (#5024) the PT_GNU_PROPERTY over the same bytes.
    for (uint32_t starts = layout->note_starts; starts != 0; starts &= starts - 1)
    {
        const uint32_t first = EXECUTABLE_SECTION_ABI_NOTE + (uint32_t)__builtin_ctz(starts);
        const uint32_t rest = starts & (starts - 1);
        const uint32_t next = rest != 0 ? EXECUTABLE_SECTION_ABI_NOTE + (uint32_t)__builtin_ctz(rest) : EXECUTABLE_SECTION_DYNSYM;
        const ExecutableSectionLayout* placed = &layout->sections[first];
        uint64_t end = placed->offset;
        for (uint32_t section = first; section < next; section += 1)
        {
            const ExecutableSectionLayout* member = &layout->sections[section];
            end = member->size != 0 ? member->offset + member->size : end;
        }
        const uint64_t size = end - placed->offset;
        program[count] = executable_program_header(layout, PT_NOTE, PF_R, placed->offset, placed->address, size, size, placed->alignment);
        count += 1;
        if (first == EXECUTABLE_SECTION_GNU_PROPERTY)
        {
            program[count] = executable_program_header(layout, PT_GNU_PROPERTY, PF_R, placed->offset, placed->address, size, size, placed->alignment);
            count += 1;
        }
    }
    memcpy(headers->headers + sizeof(Elf64_Ehdr), program, count * sizeof(Elf64_Phdr));

    const Elf64_Nhdr note_header = {
        .n_namesz = 4,
        .n_descsz = (uint32_t)(layout->sections[EXECUTABLE_SECTION_BUILD_ID].size - sizeof(Elf64_Nhdr) - 4),
        .n_type = NT_GNU_BUILD_ID,
    };
    memcpy(headers->note, &note_header, sizeof(note_header));
    memcpy(headers->note + sizeof(note_header), "GNU", 4);

    // The section headers: the null one, every section with a size, and .shstrtab, whose names it holds. .dynsym's info
    // is its first global symbol's index, and .gnu.version_r's its one library's entry.
    uint32_t name = 1;
    uint32_t index = 1;
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const ExecutableSectionLayout* placed = &layout->sections[section];
        if (placed->size != 0 && !executable_section_is_point(section))
        {
            const String8 section_name = executable_section_label(layout, section);
            const uint32_t length = (uint32_t)section_name.length;
            memcpy(headers->shstrtab + name, section_name.pointer, length);
            headers->shstrtab[name + length] = 0;
            const uint8_t linked = executable_section_links[section];
            headers->section_headers[index] = (Elf64_Shdr){
                .sh_name = name,
                .sh_type = executable_section_types[section],
                .sh_flags = executable_section_flags[section],
                .sh_addr = (executable_section_flags[section] & SHF_ALLOC) != 0 ? layout->base + placed->address : 0,
                .sh_offset = placed->offset,
                .sh_size = placed->size,
                .sh_link = linked != 0 ? layout->section_index[linked] : 0,
                // .dynsym's first global symbol (only the null symbol is local), .gnu.version_r's entries (one per
                // library with a needed version, which readelf -V reads it for) and .rela.iplt's section.
                .sh_info = section == EXECUTABLE_SECTION_DYNSYM        ? 1
                           : section == EXECUTABLE_SECTION_SYMTAB      ? 1 + layout->symbol_local_count
                           : section == EXECUTABLE_SECTION_VERNEED     ? verneed_records
                           : section == EXECUTABLE_SECTION_VERDEF     ? verdef_records
                           : section == EXECUTABLE_SECTION_RELA_IPLT ? layout->section_index[EXECUTABLE_SECTION_GOT]
                           : executable_rela_target(section) != EXECUTABLE_SECTION_COUNT
                                                                       ? layout->section_index[executable_rela_target(section)]
                                                                       : 0,
                .sh_addralign = placed->alignment,
                .sh_entsize = executable_section_entry_bytes[section],
            };
            name += length + 1;
            index += 1;
        }
    }
    // Identifier-named runs' own section headers (#5069), overlapping their class sections' bytes.
    if (layout->bound_sections != 0)
    {
        for (uint32_t g = 0; g < layout->bound_sections->count; g += 1)
        {
            const ExecutableSectionGroup* group = &layout->bound_sections->groups[g];
            if (!group->named_run)
            {
                continue;
            }
            const uint64_t extent = executable_run_extent(&link->atoms, group);
            if (extent == 0)
            {
                continue;
            }
            const String8 group_name = layout->bound_sections->names[g];
            const uint32_t length = (uint32_t)group_name.length;
            memcpy(headers->shstrtab + name, group_name.pointer, length);
            headers->shstrtab[name + length] = 0;
            const uint8_t kind = group->inserted ? executable_point_sections[group->point] : executable_class_section(group->class, layout->crt);
            // A non-alloc run (#5199) keeps its input section's flags but those a link resolves (its group's, and
            // SHF_ALLOC, which it hasn't), at its bucket's file offset; another, its class section's flags, at the
            // file offset of its image offset there.
            const uint64_t flags = group->nonalloc ? link->atoms.flags[group->first] & ~(uint64_t)(SHF_GROUP | SHF_ALLOC) : executable_section_flags[kind];
            const uint64_t first = link->atoms.address[group->first];
            const uint64_t file_offset = group->nonalloc ? first + layout->bucket_delta[BUSTER_EXECUTABLE_NONALLOC_BUCKET]
                                                         : executable_file_offset(layout, kind, first);
            headers->section_headers[index] = (Elf64_Shdr){
                .sh_name = name,
                .sh_type = group->nonalloc ? SHT_PROGBITS : executable_section_types[kind],
                .sh_flags = flags,
                .sh_addr = (flags & SHF_ALLOC) != 0 ? layout->base + first : 0,
                .sh_offset = kind == EXECUTABLE_SECTION_AFTER_BSS ? layout->sections[kind].offset : file_offset,
                .sh_size = extent,
                .sh_addralign = 1ull << group->alignment,
                .sh_entsize = link->atoms.entsize[group->first],
            };
            name += length + 1;
            index += 1;
        }
    }
    const char shstrtab_name[] = ".shstrtab";
    memcpy(headers->shstrtab + name, shstrtab_name, sizeof(shstrtab_name));
    headers->section_headers[index] = (Elf64_Shdr){
        .sh_name = name,
        .sh_type = SHT_STRTAB,
        .sh_offset = layout->shstrtab_offset,
        .sh_size = layout->shstrtab_size,
        .sh_addralign = 1,
    };
}

// ---------------------------------------------------------------------------------------------------------------------
// Chunks

// The first piece that ends after `offset`, or piece_count: pieces are in file order and don't overlap.
static uint64_t executable_piece_after(const ExecutablePiece* pieces, uint64_t piece_count, uint64_t offset)
{
    uint64_t low = 0;
    uint64_t high = piece_count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        if (pieces[middle].offset + pieces[middle].size > offset)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return low;
}

// The first of an atom's fixups [begin, end) whose field starts at or after `offset` in the atom.
static FixupId executable_fixup_at(const uint32_t* offsets, FixupId begin, FixupId end, uint64_t offset)
{
    FixupId low = begin;
    FixupId high = end;
    while (low < high)
    {
        const FixupId middle = low + (high - low) / 2;
        if (offsets[middle] >= offset)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return low;
}

// The bytes of an atom that fixup `fixup` (of the atom's fixups up to `end`) patches, [*start, *finish): its field, or for
// a general- or local-dynamic TLS access, the whole sequence its relaxation rewrites, from its lea (4 or 3 bytes before
// its field) to the end of its call's field, the next fixup's (executable_relax_tls); and for a CALL_GOT or LOAD_GOT,
// the 2 bytes before its field too, which its relaxation may rewrite (executable_relax_got).
static void executable_fixup_extent(const Link* link, FixupId fixup, FixupId end, uint64_t* start, uint64_t* finish)
{
    const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
    const uint64_t offset = link->fixups.offset[fixup];
    const bool tls_access = kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD;
    const bool tlsdesc_access = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC;
    const bool relaxing = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
    const uint64_t before = tls_access ? (kind == BUSTER_LINK_FIXUP_TLSGD ? 4 : 3) : tlsdesc_access ? 3 : relaxing ? 2 : 0;
    const bool paired_call = (tls_access || tlsdesc_access) && fixup + 1 < end &&
                             (link->fixups.kind[fixup + 1] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_TLSDESC_CALL;
    const uint64_t call_end = tls_access && fixup + 1 < end ? (uint64_t)link->fixups.offset[fixup + 1] + 4
                              : tlsdesc_access && paired_call   ? (uint64_t)link->fixups.offset[fixup + 1] + 2
                                                                 : offset + 4;
    *start = offset >= before ? offset - before : offset;
    *finish = tls_access || tlsdesc_access ? (call_end > offset + 4 ? call_end : offset + 4) : offset + link_fixup_kinds[kind].width;
}

// Where the chunk boundary for `nominal` (a multiple of BUSTER_EXECUTABLE_CHUNK_BYTES) is: there, unless it falls
// inside an atom. An atom of at most a chunk ends the chunk at its end; a larger one is cut there, unless what a fixup
// patches crosses it (executable_fixup_extent: the field before it, or a TLS access's sequence or a relaxing load's or
// call's instruction, which may start before its field), and then at that end. No field crosses an atom's end, and the
// linker's pieces have none. A run of an .eh_frame atom's records (`pool`) is cut the same way, an FDE's CIE pointer,
// the 4 bytes before its pc_begin, on the same side as that.
static uint64_t executable_chunk_boundary(const Link* link, const ExecutableFramePool* pool, const ExecutablePiece* pieces, uint64_t piece_count, uint64_t nominal)
{
    const uint64_t index = executable_piece_after(pieces, piece_count, nominal);
    uint64_t result = nominal;
    if (index < piece_count && pieces[index].atom != 0 && pieces[index].offset < nominal)
    {
        const ExecutablePiece* piece = &pieces[index];
        const AtomId atom = piece->atom;
        if (piece->size <= BUSTER_EXECUTABLE_CHUNK_BYTES)
        {
            result = piece->offset + piece->size;
        }
        else
        {
            // The field before the cut, if any: the last one that starts before it; and the one after it, whose TLS
            // sequence may start before it.
            const ExecutableFrameRun* run = executable_piece_run(pool, index);
            const uint64_t atom_start = piece->offset - (run != 0 ? run->from : 0);
            const uint64_t cut = nominal - atom_start;
            const FixupId begin = run != 0 ? run->fixup : link->atoms.fixup_begin[atom];
            const FixupId end = begin + (run != 0 ? run->fixup_count : link->atoms.fixup_count[atom]);
            const FixupId after = executable_fixup_at(link->fixups.offset, begin, end, cut);
            uint64_t start = 0;
            uint64_t finish = 0;
            if (after > begin)
            {
                executable_fixup_extent(link, after - 1, end, &start, &finish);
                result = finish > cut ? atom_start + finish : nominal;
            }
            if (after < end)
            {
                executable_fixup_extent(link, after, end, &start, &finish);
                start -= run != 0 ? BUSTER_EXECUTABLE_CIE_POINTER_BYTES : 0;
                result = start < cut && finish > result - atom_start ? atom_start + finish : result;
            }
        }
    }
    return result;
}

// Points the FDEs whose pc_begins are fixups [first, last) of a run to the places of their CIEs: each CIE pointer, the 4
// bytes before its pc_begin in `bytes` (the atom's start, as the run has it), is its own address less its CIE's. The
// values are computed 16 at a time, by the marks' permute of the atom's CIEs' places, and stored one by one.
static void executable_point_fdes(const Link* link, const ExecutableFramePool* pool, const ExecutableFrameRun* run, uint8_t* bytes, FixupId first, FixupId last)
{
    _Static_assert(BUSTER_EXECUTABLE_EH_FRAME_CIES <= 16, "an atom's CIEs' places fit sixteen 32-bit lanes");
    const uint32_t* offsets = link->fixups.offset;
    const FixupId run_first = run->fixup;
    const uint8_t* marks = run->marks;
    const uint32_t cie_count = run->cie_count;
    _Alignas(64) uint32_t place_of[16] = { 0 };
    for (uint32_t c = 0; c < cie_count; c += 1)
    {
        place_of[c] = pool->places[run->cies[c].id];
    }
    const __m512i places = _mm512_load_si512(place_of);
    const __m512i address = _mm512_set1_epi32((int32_t)run->address);
    const __m128i one = _mm_set1_epi8(1);
    for (FixupId group = first; group < last; group += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, last - group < 16 ? last - group : 16);
        const __m512i fields = _mm512_sub_epi32(_mm512_maskz_loadu_epi32(lanes, offsets + group), _mm512_set1_epi32(BUSTER_EXECUTABLE_CIE_POINTER_BYTES));
        const __m128i marked = marks != 0 ? _mm_maskz_loadu_epi8(lanes, marks + (group - run_first)) : _mm_maskz_mov_epi8(lanes, one);
        const __m512i cies = _mm512_permutexvar_epi32(_mm512_cvtepi8_epi32(_mm_sub_epi8(marked, one)), places);
        _Alignas(64) uint32_t field[16];
        _Alignas(64) uint32_t pointer[16];
        _mm512_store_si512(field, fields);
        _mm512_store_si512(pointer, _mm512_sub_epi32(_mm512_add_epi32(address, fields), cies));
        for (uint32_t left = _mm_test_epi8_mask(marked, marked); left != 0; left &= left - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(left);
            memcpy(bytes + field[lane], &pointer[lane], sizeof(pointer[lane]));
        }
    }
}

// Patches a run of an .eh_frame atom's records, `piece` of the file, whose bytes start at `placed`: the fixups whose
// fields are in [begin, end) of the file, and with those of the FDEs' pc_begins their CIE pointers. Returns the first
// fixup whose value doesn't fit, or 0. Out of line: only a link that pools its CIEs has runs.
static __attribute__((noinline)) FixupId executable_patch_run(const Link* link, const ExecutablePatch* patch, const ExecutableFramePool* pool, const ExecutableFrameRun* run,
                                                              const ExecutablePiece* piece, uint8_t* placed, uint64_t begin, uint64_t end)
{
    const uint64_t from = run->from;
    uint8_t* bytes = (uint8_t*)((uintptr_t)placed - from);
    FixupId first = run->fixup;
    FixupId last = first + run->fixup_count;
    if (piece->offset < begin)
    {
        first = executable_fixup_at(link->fixups.offset, first, last, from + begin - piece->offset);
    }
    if (piece->offset + piece->size > end)
    {
        last = executable_fixup_at(link->fixups.offset, first, last, from + end - piece->offset);
    }
    if (run->cie_count != 0)
    {
        executable_point_fdes(link, pool, run, bytes, first, last);
    }
    return executable_patch_range(patch, bytes, run->address, first, last);
}

// Patches the fixups whose fields are in [begin, end) of the file. Returns the smallest fixup whose value doesn't fit,
// or 0.
static FixupId executable_patch_chunk(const Link* link, const ExecutablePatch* patch, const ExecutableFramePool* pool, const ExecutablePiece* pieces, uint64_t piece_count,
                                      uint64_t begin, uint64_t end)
{
    FixupId result = 0;
    for (uint64_t i = executable_piece_after(pieces, piece_count, begin); i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        const AtomId atom = piece->atom;
        const ExecutableFrameRun* run = executable_piece_run(pool, i);
        if (run != 0)
        {
            const FixupId failed = executable_patch_run(link, patch, pool, run, piece, piece->bytes, begin, end);
            result = failed != 0 && (result == 0 || failed < result) ? failed : result;
        }
        else if (atom != 0 && link->atoms.fixup_count[atom] != 0)
        {
            FixupId first = link->atoms.fixup_begin[atom];
            FixupId last = first + link->atoms.fixup_count[atom];
            // An atom cut by the chunk's boundaries: the fixups whose fields start in the chunk, which end there too.
            if (piece->offset < begin)
            {
                first = executable_fixup_at(link->fixups.offset, first, last, begin - piece->offset);
            }
            if (piece->offset + piece->size > end)
            {
                last = executable_fixup_at(link->fixups.offset, first, last, end - piece->offset);
            }
            const FixupId failed = executable_patch_range(patch, link->atoms.bytes[atom], (uint32_t)link->atoms.address[atom], first, last);
            // The smallest, which file order doesn't give: buckets put larger alignments first.
            result = failed != 0 && (result == 0 || failed < result) ? failed : result;
        }
    }
    return result;
}

// Inline AVX-512 copy avoiding glibc memcpy dispatch for <= 4096-byte atom pieces and small debug tiles.
static inline void executable_copy_small(void* dst, const void* src, uint64_t length)
{
    uint8_t* destination = (uint8_t*)dst;
    const uint8_t* source = (const uint8_t*)src;
    if (length <= 64)
    {
        if (length != 0)
        {
            const __mmask64 lanes = _bzhi_u64(UINT64_MAX, (uint32_t)length);
            _mm512_mask_storeu_epi8(destination, lanes, _mm512_maskz_loadu_epi8(lanes, source));
        }
    }
    else if (length <= 4096)
    {
        uint64_t offset = 0;
        while (offset + 64 < length)
        {
            _mm512_storeu_si512((void*)(destination + offset), _mm512_loadu_si512(source + offset));
            offset += 64;
        }
        _mm512_storeu_si512((void*)(destination + length - 64), _mm512_loadu_si512(source + length - 64));
    }
    else
    {
        memcpy(destination, source, length);
    }
}

// The bytes of [begin, end) of the file into `staged`, starting from `piece_start`, as executable_chunk_runs gives them
// (the pieces' bytes and the gaps' fill: int3 for a gap that starts in .text, zeros for another), with the fixups
// whose fields are in it patched there, as executable_patch_chunk patches them in place.
static FixupId executable_stage_chunk(const Link* link, const ExecutableLayout* layout, const ExecutablePatch* patch, const ExecutableFramePool* pool, const ExecutablePiece* pieces,
                                      uint64_t piece_count, uint64_t piece_start, uint64_t begin, uint64_t end, uint8_t* staged)
{
    const ExecutableSectionLayout* text = &layout->code;
    FixupId result = 0;
    uint64_t cursor = begin;
    for (uint64_t i = piece_start; i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        const uint64_t from = piece->offset > begin ? piece->offset : begin;
        const uint64_t to = piece->offset + piece->size < end ? piece->offset + piece->size : end;
        if (from != cursor)
        {
            const bool in_text = cursor >= text->offset && cursor < text->offset + text->size;
            memset(staged + (cursor - begin), in_text ? BUSTER_EXECUTABLE_INT3 : 0, from - cursor);
        }
        executable_copy_small(staged + (from - begin), piece->bytes + (from - piece->offset), to - from);
        cursor = to;
        const AtomId atom = piece->atom;
        if (atom != 0 && link->atoms.fixup_count[atom] != 0)
        {
            // The atom's start in the staged bytes, before them for an atom the chunk cuts: its patched fields are all
            // in the chunk.
            uint8_t* bytes = (uint8_t*)(uintptr_t)((uintptr_t)staged + piece->offset - begin);
            const ExecutableFrameRun* run = executable_piece_run(pool, i);
            FixupId failed = 0;
            if (run != 0)
            {
                failed = executable_patch_run(link, patch, pool, run, piece, bytes, begin, end);
            }
            else
            {
                FixupId first = link->atoms.fixup_begin[atom];
                FixupId last = first + link->atoms.fixup_count[atom];
                if (piece->offset < begin)
                {
                    first = executable_fixup_at(link->fixups.offset, first, last, begin - piece->offset);
                }
                if (piece->offset + piece->size > end)
                {
                    last = executable_fixup_at(link->fixups.offset, first, last, end - piece->offset);
                }
                failed = executable_patch_range(patch, bytes, (uint32_t)link->atoms.address[atom], first, last);
            }
            result = failed != 0 && (result == 0 || failed < result) ? failed : result;
        }
    }
    const bool in_text = cursor >= text->offset && cursor < text->offset + text->size;
    memset(staged + (cursor - begin), in_text ? BUSTER_EXECUTABLE_INT3 : 0, end - cursor);
    return result;
}

// Fill for the gaps between pieces: int3 in .text, zeros elsewhere.
#define BUSTER_EXECUTABLE_FILL_BYTES 4096
static const uint8_t executable_zeros[BUSTER_EXECUTABLE_FILL_BYTES] = { 0 };
static const uint8_t executable_int3s[BUSTER_EXECUTABLE_FILL_BYTES] = { [0 ... BUSTER_EXECUTABLE_FILL_BYTES - 1] = BUSTER_EXECUTABLE_INT3 };

// Adds a run of `size` bytes from `bytes` to runs[*count], merged with the run before it when they are adjacent in
// memory.
static void executable_add_run(struct iovec* runs, uint64_t* count, const uint8_t* bytes, uint64_t size)
{
    struct iovec* previous = *count != 0 ? &runs[*count - 1] : 0;
    if (previous != 0 && (const uint8_t*)previous->iov_base + previous->iov_len == bytes)
    {
        previous->iov_len += size;
    }
    else if (size != 0)
    {
        runs[*count] = (struct iovec){
            .iov_base = (void*)bytes,
            .iov_len = size,
        };
        *count += 1;
    }
}

static void executable_add_gap(struct iovec* runs, uint64_t* count, const ExecutableLayout* layout, uint64_t offset, uint64_t size)
{
    const ExecutableSectionLayout* text = &layout->code;
    const bool in_text = offset >= text->offset && offset < text->offset + text->size;
    const uint8_t* fill = in_text ? executable_int3s : executable_zeros;
    for (uint64_t done = 0; done < size; done += BUSTER_EXECUTABLE_FILL_BYTES)
    {
        const uint64_t part = size - done < BUSTER_EXECUTABLE_FILL_BYTES ? size - done : BUSTER_EXECUTABLE_FILL_BYTES;
        // Fill buffers repeat: a merge would read past one, so each part is a run of its own.
        runs[*count] = (struct iovec){
            .iov_base = (void*)fill,
            .iov_len = part,
        };
        *count += part != 0 ? 1 : 0;
    }
}

// The most runs that [begin, end) of the file can need, given the first piece touching it (`piece_start`): two per piece
// in it (its gap and its bytes), the gap after the last, and the gaps' parts past a fill buffer.
static uint64_t executable_run_capacity(const ExecutablePiece* pieces, uint64_t piece_count, uint64_t piece_start, uint64_t begin, uint64_t end)
{
    uint64_t last = piece_start;
    while (last < piece_count && pieces[last].offset < end)
    {
        last += 1;
    }
    return 2 * (last - piece_start + 1) + 1 + (end - begin) / BUSTER_EXECUTABLE_FILL_BYTES;
}

// The bytes of [begin, end) of the file, starting from `piece_start`, as runs: the pieces' bytes and the gaps' fill, in
// file order. Returns how many; runs has room for executable_run_capacity of them.
static uint64_t executable_chunk_runs(const ExecutableLayout* layout, const ExecutablePiece* pieces, uint64_t piece_count, uint64_t piece_start, uint64_t begin, uint64_t end,
                                      struct iovec* runs)
{
    uint64_t count = 0;
    uint64_t cursor = begin;
    for (uint64_t i = piece_start; i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        const uint64_t from = piece->offset > begin ? piece->offset : begin;
        const uint64_t to = piece->offset + piece->size < end ? piece->offset + piece->size : end;
        executable_add_gap(runs, &count, layout, cursor, from - cursor);
        executable_add_run(runs, &count, piece->bytes + (from - piece->offset), to - from);
        cursor = to;
    }
    executable_add_gap(runs, &count, layout, cursor, end - cursor);
    return count;
}

// ---------------------------------------------------------------------------------------------------------------------
// Unwind tables
//
// .eh_frame holds its atoms' records one after another (executable_class_is_ordered), and .eh_frame_hdr indexes their
// FDEs, so that an unwinder looks a return address up in its table rather than walk the records: the LSB's format,
// which lld writes with --eh-frame-hdr. An atom's records must be ones the header can index: CIEs whose augmentation is
// 'z' and 'R', 'P', 'L' or 'S', with 'R''s FDE pointers pc-relative sdata4, as GCC and clang give every x86-64 one; and
// FDEs that point back to one of them in the same atom, each with its pc_begin a PC32 fixup's field, which gives the
// function's address (S + A). A zero length ends the records, as crtendS.o's terminator does. An atom with others fails
// the link (EXECUTABLE_ERROR_UNWIND), and so does one with an FDE whose function is farther from the header than an
// int32 reaches, which GNU ld and lld refuse too.
//   - The count, before the layout, by lanes that share the .eh_frame atoms by cost, their runs in id order
//     (executable_count_frames): each atom's FDEs from its fixups, 16 at a time, each a candidate 8 bytes before its
//     field, whose length and CIE pointer are loaded for all 16 before any is compared, since no candidate's place
//     depends on another's as a walk's next record does on its last (executable_eh_frame_fdes). An atom the candidates
//     don't describe (its records laid out otherwise, or other fixups among them) goes to the exact walk, record by
//     record, which leaves which of the atom's fixups are its FDEs', a byte each (executable_eh_frame_walk): it stays
//     for the count of such atoms, measured against five vector forms of it (#3454) and seven more (#4477). Both
//     check an atom's CIEs after their loops, each lane parsing only a CIE whose bytes differ from the last two it
//     found indexable (executable_cie_known, #5018).
//   - The table, once every symbol's reference is known: each lane the entries of its share's FDEs, in .eh_frame's
//     order, every atom's from its fixups' columns alone, 16 fixups at a time, an atom the walk read by the marks it
//     left (executable_eh_frame_entries), and an atom with an entry outside int32 failing (executable_eh_frame_table);
//     then lane 0 checks that they are sorted by initial location, 16 at a time, as they are when the functions'
//     addresses go in the order of their FDEs, as in a link of a compiler's objects without cold parts (a static
//     executable's libc has them, each function's two FDEs together); only if they aren't does it sort them
//     (executable_eh_frame_sort).

// The CIEs a lane's count found indexable lately, by their bytes, whole records of at most 64 (`totals` has each one's
// bytes, 0 for none, and `widths` its FDE pointer width, 4 or 8): a CIE the same as one of them, length and all, is
// indexable with the same FDE width too, since executable_cie_fde_width reads only the record's bytes, and a link's
// CIEs are a few compilers' copies, the same in every object (#5018). And the CIEs of the atom the walk read last:
// their count, and unless they are more than BUSTER_EXECUTABLE_EH_FRAME_CIES, their offsets in it. `out_of_memory`
// records an arena failure while growing the overflow CIE index on an atom with more than BUSTER_EXECUTABLE_EH_FRAME_CIES CIEs.
typedef struct ExecutableCieCache ExecutableCieCache;
struct ExecutableCieCache
{
    __m512i records[2];
    _Alignas(64) uint64_t walked_cies[BUSTER_EXECUTABLE_EH_FRAME_CIES];
    uint32_t totals[2];
    uint32_t next;
    uint32_t walked_count;
    uint8_t widths[2];
    bool out_of_memory;
};

// The FDE pointer width (4 or 8) of the CIE at `cie`, of `length` bytes past its length field and within the atom, if
// the header can index it, or 0 otherwise: by `cache`, a register's compare an entry, or else by its parse, which
// `cache` then keeps if indexable. Out of line: the walk and the vector path ask once a CIE, which would otherwise
// cost the hot loops their registers.
static __attribute__((noinline)) uint32_t executable_cie_known_width(ExecutableCieCache* cache, const uint8_t* bytes, uint64_t cie, uint32_t length)
{
    const uint64_t total = (uint64_t)length + 4;
    const bool whole = total <= 64;
    const __m512i record = _mm512_maskz_loadu_epi8(whole ? _bzhi_u64(~0ull, (uint32_t)total) : 0, bytes + cie);
    const bool hit0 = whole && cache->totals[0] == total && _mm512_cmpneq_epi8_mask(record, cache->records[0]) == 0;
    const bool hit1 = !hit0 && whole && cache->totals[1] == total && _mm512_cmpneq_epi8_mask(record, cache->records[1]) == 0;
    const uint32_t width = hit0 ? cache->widths[0] : hit1 ? cache->widths[1] : executable_cie_fde_width(bytes, cie, length);
    if (width != 0 && !hit0 && !hit1 && whole)
    {
        cache->records[cache->next] = record;
        cache->totals[cache->next] = (uint32_t)total;
        cache->widths[cache->next] = (uint8_t)width;
        cache->next ^= 1;
    }
    return width;
}

static bool executable_cie_known(ExecutableCieCache* cache, const uint8_t* bytes, uint64_t cie, uint32_t length)
{
    return executable_cie_known_width(cache, bytes, cie, length) != 0;
}

// Lazily allocated sorted index of validated CIEs past the first BUSTER_EXECUTABLE_EH_FRAME_CIES held in the walk's
// vector register (#6597). Each entry encodes `(offset << 1) | (width == 8)` in strictly ascending record order, so
// the most recent overflow CIE is matched in O(1) and any earlier back-reference in O(log K) without rereading earlier
// .eh_frame records.
typedef struct ExecutableCieOverflow ExecutableCieOverflow;
struct ExecutableCieOverflow
{
    Scratch scratch;
    uint64_t* entries;
    uint32_t count;
    uint32_t capacity;
};

static __attribute__((noinline)) bool executable_cie_overflow_push(ExecutableCieOverflow* overflow, uint64_t offset, uint32_t width)
{
    bool ok = offset < (UINT64_C(1) << 63);
    if (ok && overflow->count == overflow->capacity)
    {
        if (overflow->scratch.arena == 0)
        {
            overflow->scratch = scratch_begin(0);
        }
        const uint32_t capacity = overflow->capacity;
        const uint32_t added = capacity == 0 ? 64u : capacity <= UINT32_MAX / 2 ? capacity : 0;
        uint64_t* more = added != 0 ? BUSTER_ARENA_PUSH_ARRAY(overflow->scratch.arena, uint64_t, added) : 0;
        if (more == 0)
        {
            ok = false;
        }
        else if (capacity == 0)
        {
            overflow->entries = more;
            overflow->capacity = added;
        }
        else if (more == overflow->entries + capacity)
        {
            overflow->capacity = capacity + added;
        }
        else
        {
            ok = false;
        }
    }
    if (ok)
    {
        overflow->entries[overflow->count] = (offset << 1) | (uint64_t)(width == 8 ? 1u : 0u);
        overflow->count += 1;
    }
    return ok;
}

static __attribute__((noinline)) uint32_t executable_cie_overflow_width(const ExecutableCieOverflow* overflow, uint64_t pointed)
{
    const uint32_t count = overflow->count;
    const uint64_t* entries = overflow->entries;
    uint32_t width = 0;
    if (count != 0)
    {
        const uint64_t last_entry = entries[count - 1];
        const uint64_t last_offset = last_entry >> 1;
        if (pointed == last_offset)
        {
            width = (last_entry & 1u) != 0 ? 8u : 4u;
        }
        else if (pointed >= (entries[0] >> 1) && pointed < last_offset)
        {
            // pointed < last_offset < 2^63, so shifting by 1 cannot overflow.
            const uint64_t target = pointed << 1;
            const uint64_t target_hi = target | 1u;
            uint32_t low = 0;
            uint32_t span = count - 1;
            while (span > 8)
            {
                const uint32_t half = span / 2;
                const uint32_t mid = low + half;
                low = entries[mid] <= target_hi ? mid : low;
                span -= half;
            }
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, span);
            const __m512i group = _mm512_maskz_loadu_epi64(lanes, entries + low);
            const __m512i offsets = _mm512_and_si512(group, _mm512_set1_epi64(~1ll));
            const uint32_t hit = _mm512_mask_cmpeq_epi64_mask(lanes, offsets, _mm512_set1_epi64((int64_t)target));
            if (hit != 0)
            {
                const uint32_t at = low + _tzcnt_u32(hit);
                width = (entries[at] & 1u) != 0 ? 8u : 4u;
            }
        }
    }
    return width;
}

// Walks the records of an .eh_frame atom once by their lengths, keeping the first eight CIE offsets in one vector
// register and spilling any additional validated CIEs lazily into an ascending overflow index. Returns how many FDEs
// the header can index, or UINT32_MAX for a refused record (or OOM, with `cache->out_of_memory` set). `marks` takes
// which of the atom's fixups are its FDEs' pc_begins', a byte a fixup, for executable_eh_frame_entries: 0 for the
// others, and for those 1 plus their CIE's index among the atom's, for executable_point_fdes, or more than
// BUSTER_EXECUTABLE_EH_FRAME_CIES for a CIE past the vector's. It has room for one byte past them (a failed FDE's mark
// may go there). The fixups' columns are taken from the atom's first, so that the loop keeps one index for them and
// the marks. Each CIE is validated once when met (executable_cie_known_width, with the lane's `cache`). Out of line:
// an atom of one CIE and its FDEs, as most are, doesn't pass here, and its count would otherwise pay for this loop's
// registers.
static __attribute__((noinline)) uint32_t executable_eh_frame_walk(const Link* link, AtomId atom, uint8_t* marks, ExecutableCieCache* cache)
{
    _Static_assert(BUSTER_EXECUTABLE_EH_FRAME_CIES <= 8, "CIE offsets fit eight 64-bit lanes");
    const uint8_t* bytes = link->atoms.bytes[atom];
    const uint64_t size = link->atoms.size[atom];
    const uint32_t* fixup_offsets = link->fixups.offset + link->atoms.fixup_begin[atom];
    const uint8_t* fixup_kinds = link->fixups.kind + link->atoms.fixup_begin[atom];
    const uint32_t fixups_end = link->atoms.fixup_count[atom];
    cache->out_of_memory = false;
    uint32_t fixup = 0;
    for (uint32_t i = 0; i < fixups_end; i += 64)
    {
        const uint32_t left = fixups_end - i < 64 ? fixups_end - i : 64;
        _mm512_mask_storeu_epi8(marks + i, _bzhi_u64(~0ull, left), _mm512_setzero_si512());
    }
    __m512i cies = _mm512_setzero_si512();
    uint64_t cie_widths = 0;
    ExecutableCieOverflow overflow = { 0 };
    uint32_t cie_count = 0;
    uint64_t offset = 0;
    uint32_t count = 0;
    bool valid = bytes != 0 || size == 0;
    while (valid && size - offset >= 8)
    {
        uint64_t head;
        memcpy(&head, bytes + offset, sizeof(head));
        const uint32_t length = (uint32_t)head;
        const uint32_t id = (uint32_t)(head >> 32);
        if (length == 0)
        {
            offset = size;
        }
        else if (length < 4 || (uint64_t)length > size - offset - 4)
        {
            valid = false;
        }
        else
        {
            if (id == 0)
            {
                const uint32_t width = executable_cie_known_width(cache, bytes, offset, length);
                valid = width != 0;
                if (valid)
                {
                    if (cie_count < BUSTER_EXECUTABLE_EH_FRAME_CIES)
                    {
                        cies = _mm512_mask_set1_epi64(cies, (__mmask8)(1u << cie_count), (int64_t)offset);
                        cie_widths |= (uint64_t)width << (8 * cie_count);
                    }
                    else if (!executable_cie_overflow_push(&overflow, offset, width))
                    {
                        cache->out_of_memory = true;
                        valid = false;
                    }
                    cie_count += 1;
                }
            }
            else
            {
                // Only lanes set by an earlier CIE can match the pointer. An underflow cannot match a preceding offset.
                const __mmask8 known_cies = (__mmask8)(cie_count < BUSTER_EXECUTABLE_EH_FRAME_CIES ? (1u << cie_count) - 1 : 0xff);
                const uint64_t pointed_offset = offset + 4 >= (uint64_t)id ? offset + 4 - (uint64_t)id : UINT64_MAX;
                const __m512i pointed = _mm512_set1_epi64((int64_t)pointed_offset);
                const uint32_t pointed_lane = _mm512_mask_cmpeq_epi64_mask(known_cies, cies, pointed);
                const uint32_t lane = _tzcnt_u32(pointed_lane);
                uint32_t width = pointed_lane != 0 ? (uint32_t)((cie_widths >> (8 * lane)) & 0xff) : 0;
                if (pointed_lane == 0 && cie_count > BUSTER_EXECUTABLE_EH_FRAME_CIES)
                {
                    width = executable_cie_overflow_width(&overflow, pointed_offset);
                }
                const uint8_t fde_kind = width == 8 ? BUSTER_LINK_FIXUP_PC64 : BUSTER_LINK_FIXUP_PC32;
                const uint32_t minimum = 4 + 2 * width;
                const uint64_t field = offset + 8;
                while (fixup < fixups_end && fixup_offsets[fixup] < field)
                {
                    fixup += 1;
                }
                valid = width != 0 && length >= minimum && fixup < fixups_end && fixup_offsets[fixup] == field &&
                        (fixup_kinds[fixup] & BUSTER_LINK_FIXUP_KIND) == fde_kind;
                // An FDE that failed marks a fixup that isn't its own, or the byte after the atom's, which nothing
                // then reads. No lane of the vector's counts as 32.
                marks[fixup] = (uint8_t)(lane + 1);
                // If this FDE failed, neither cursor is used again. The next valid field is after the one just used.
                count += 1;
                fixup += 1;
            }
            offset += 4 + (uint64_t)length;
        }
    }
    // The short tail can contain only a zero-length terminator, which needs no CIE pointer.
    valid = valid && (offset == size || (size - offset >= 4 && executable_load32(bytes + offset) == 0));
    _mm512_store_si512(cache->walked_cies, cies);
    if (overflow.scratch.arena != 0)
    {
        scratch_end(overflow.scratch);
    }
    cache->walked_count = cie_count;
    return valid ? count : UINT32_MAX;
}

// The FDEs of an .eh_frame atom that is a CIE then FDEs pointing back to it, and perhaps a terminator, each FDE with
// its pc_begin a fixup's field (PC32, or PC64 for a pc-relative sdata8 CIE, of an addend in the column) and nothing else fixed up: their count, or UINT32_MAX
// for an atom that isn't, which the exact walk then reads. 16 fixups at a time, each a candidate FDE 8 bytes before its
// field: the candidates' lengths and CIE pointers are gathered, 8 bytes each from those inside the atom, then compared
// 16 at a time: each must start where the one before it ends (the first
// where the CIE does, the one before a group's first in the last group's last lane), point back to the CIE, and be long
// enough for pc_begin and the range; and the last must end at the atom's end or its terminator's start, so none ends
// past it: the one after an FDE that did would start past its field's candidate. The CIE is checked last
// (executable_cie_known, with the lane's `cache`), so that an atom left to the walk is checked there alone.
static uint32_t executable_eh_frame_fdes(const Link* link, AtomId atom, ExecutableCieCache* cache)
{
    const uint8_t* bytes = link->atoms.bytes[atom];
    const uint64_t size = link->atoms.size[atom];
    const LinkFixups* fixups = &link->fixups;
    const FixupId first = link->atoms.fixup_begin[atom];
    const uint32_t count = link->atoms.fixup_count[atom];
    const uint32_t cie_length = bytes != 0 && size >= 8 ? executable_load32(bytes) : 0;
    const bool cie_ok = bytes != 0 && size >= 8 && size <= BUSTER_EXECUTABLE_MAX_ATOM_BYTES && executable_load32(bytes + 4) == 0 &&
                        cie_length >= 4 && (uint64_t)cie_length <= size - 4;
    const uint32_t cie_width = cie_ok ? executable_cie_fde_width(bytes, 0, cie_length) : 0;
    bool valid = cie_ok && (cie_width == 4 || cie_width == 8);
    const uint8_t fde_kind = cie_width == 8 ? BUSTER_LINK_FIXUP_PC64 : BUSTER_LINK_FIXUP_PC32;
    const __m512i minimum_fde = _mm512_set1_epi32((int32_t)(4 + 2 * (cie_width != 0 ? cie_width : 4)));
    const __m512i size_vector = _mm512_set1_epi32((int32_t)size);
    const __m512i evens = _mm512_set_epi32(30, 28, 26, 24, 22, 20, 18, 16, 14, 12, 10, 8, 6, 4, 2, 0);
    const __m512i odds = _mm512_set_epi32(31, 29, 27, 25, 23, 21, 19, 17, 15, 13, 11, 9, 7, 5, 3, 1);
    // The last group's ends, whose last lane the next group's first FDE must start at.
    __m512i last_ends = _mm512_set1_epi32((int32_t)(cie_length + 4));
    uint32_t last = 15;
    for (uint32_t i = 0; valid && i < count; i += 16)
    {
        const uint32_t n = count - i < 16 ? count - i : 16;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, n);
        const __m512i offsets = _mm512_maskz_loadu_epi32(lanes, fixups->offset + first + i);
        const __m512i kinds = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, fixups->kind + first + i));
        const __m512i starts = _mm512_sub_epi32(offsets, _mm512_set1_epi32(8));
        // Each candidate's 12 bytes, its length, CIE pointer and pc_begin, within the atom.
        const __mmask16 inside = _mm512_mask_cmpge_epu32_mask(lanes, offsets, _mm512_set1_epi32(8)) &
                                 _mm512_mask_cmple_epu32_mask(lanes, _mm512_add_epi32(offsets, _mm512_set1_epi32(4)), size_vector);
        valid = inside == lanes && _mm512_mask_cmpneq_epi32_mask(lanes, kinds, _mm512_set1_epi32(fde_kind)) == 0;
        // The heads, gathered from the candidates inside the atom: a group's few loads don't wait on stores to the stack
        // and a vector load of them that can't forward.
        const __m512i heads_low = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), (__mmask8)inside, _mm512_castsi512_si256(starts), bytes, 1);
        // A group of eight or fewer gathers no second half: a gather issues its loads' work whatever its mask.
        const __m512i heads_high = inside >> 8 != 0 ? _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), (__mmask8)(inside >> 8), _mm512_extracti64x4_epi64(starts, 1), bytes, 1)
                                                    : _mm512_setzero_si512();
        // The lengths are the heads' low halves, the CIE pointers their high ones.
        const __m512i lengths = _mm512_permutex2var_epi32(heads_low, evens, heads_high);
        const __m512i pointers = _mm512_permutex2var_epi32(heads_low, odds, heads_high);
        // Lengths within the atom first, so that the ends fit 32 bits.
        const __mmask16 sized = _mm512_mask_cmpge_epu32_mask(lanes, lengths, minimum_fde) & _mm512_mask_cmple_epu32_mask(lanes, lengths, size_vector);
        const __m512i ends = _mm512_add_epi32(_mm512_add_epi32(starts, _mm512_set1_epi32(4)), lengths);
        const __m512i before = _mm512_alignr_epi32(ends, last_ends, 15);
        const __mmask16 placed = _mm512_mask_cmpeq_epi32_mask(lanes, starts, before);
        const __mmask16 pointing = _mm512_mask_cmpeq_epi32_mask(lanes, pointers, _mm512_add_epi32(starts, _mm512_set1_epi32(4)));
        valid = valid && (sized & placed & pointing) == lanes;
        last_ends = ends;
        last = n - 1;
    }
    const uint64_t last_end = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(_mm512_permutexvar_epi32(_mm512_set1_epi32((int32_t)last), last_ends)));
    valid = valid && (last_end == size || (last_end + 4 == size && executable_load32(bytes + size - 4) == 0)) && executable_cie_known(cache, bytes, 0, cie_length);
    return valid ? count : UINT32_MAX;
}

// Four of a column's values, those at `index`, in a register's lanes.
static inline __attribute__((always_inline)) __m128i executable_eh_frame_four(const uint32_t* column, const uint32_t* index)
{
    __m128i four = _mm_cvtsi32_si128((int32_t)column[index[0]]);
    four = _mm_insert_epi32(four, (int32_t)column[index[1]], 1);
    four = _mm_insert_epi32(four, (int32_t)column[index[2]], 2);
    return _mm_insert_epi32(four, (int32_t)column[index[3]], 3);
}

// The table entries of up to 16 FDEs from their pc_begins' fixups: each its target's reference (`references_of`, by
// symbol) plus its addend, and its own address, 8 bytes before its field's, from the header at image offset `header` for
// the atom at `address`; `wide` are those whose addend is a wide one's index. False if one doesn't fit, which is checked
// in 64 bits: the reference less the header, offset by 2^31, plus the addend must be below 2^32.
static inline __attribute__((always_inline)) bool executable_eh_frame_group_entries(const Link* link, const uint32_t* references_of, __m512i offsets, __m512i targets, __m512i addends, __mmask16 wide, uint32_t n,
                                                                                    int32_t* place, uint64_t header, uint64_t address)
{
    const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, n);
    const __m512i bias = _mm512_set1_epi64(0x80000000ll - (int64_t)header);
    const __m512i limit = _mm512_set1_epi64(1ll << 32);
    const __m512i from_header = _mm512_set1_epi32((int32_t)(address - 8 - header));
    const __m512i low_order = _mm512_set_epi32(23, 7, 22, 6, 21, 5, 20, 4, 19, 3, 18, 2, 17, 1, 16, 0);
    const __m512i high_order = _mm512_set_epi32(31, 15, 30, 14, 29, 13, 28, 12, 27, 11, 26, 10, 25, 9, 24, 8);
    // The targets' references, each a load put into its lane in a register: stored a lane at a time and loaded
    // together, the load would wait for the stores to commit, a group at a time. The targets are stored together, on
    // a cache line's boundary, which forwards each to its load. They go four at a time, as many fours as the group
    // has: a lane past `n` in the last has target 0, the null symbol's.
    _Alignas(64) uint32_t target_of[16];
    _mm512_store_si512(target_of, targets);
    __m256i references_low = _mm256_zextsi128_si256(executable_eh_frame_four(references_of, target_of));
    __m256i references_high = _mm256_setzero_si256();
    if (n > 4)
    {
        references_low = _mm256_inserti128_si256(references_low, executable_eh_frame_four(references_of, target_of + 4), 1);
    }
    if (n > 8)
    {
        references_high = _mm256_zextsi128_si256(executable_eh_frame_four(references_of, target_of + 8));
    }
    if (n > 12)
    {
        references_high = _mm256_inserti128_si256(references_high, executable_eh_frame_four(references_of, target_of + 12), 1);
    }
    const __m512i references = _mm512_inserti64x4(_mm512_castsi256_si512(references_low), references_high, 1);
    __m512i addends_low = _mm512_cvtepi32_epi64(_mm512_castsi512_si256(addends));
    __m512i addends_high = _mm512_cvtepi32_epi64(_mm512_extracti64x4_epi64(addends, 1));
    if (wide != 0)
    {
        // A wide addend, which no compiler's unwind table has: gathered by its index, and its low half the entry's.
        addends_low = _mm512_mask_i32gather_epi64(addends_low, (__mmask8)wide, _mm512_castsi512_si256(addends), link->fixups.wide_addends, sizeof(int64_t));
        addends_high = _mm512_mask_i32gather_epi64(addends_high, (__mmask8)(wide >> 8), _mm512_extracti64x4_epi64(addends, 1), link->fixups.wide_addends, sizeof(int64_t));
        addends = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(addends_low)), _mm512_cvtepi64_epi32(addends_high), 1);
    }
    const __m512i wide_low = _mm512_add_epi64(_mm512_add_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(references)), addends_low), bias);
    const __m512i wide_high = _mm512_add_epi64(_mm512_add_epi64(_mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(references, 1)), addends_high), bias);
    const __mmask16 outside = (__mmask16)(_mm512_cmpge_epu64_mask(wide_low, limit) | (uint32_t)_mm512_cmpge_epu64_mask(wide_high, limit) << 8);
    const __m512i initial = _mm512_sub_epi32(_mm512_add_epi32(references, addends), _mm512_set1_epi32((int32_t)header));
    const __m512i fde = _mm512_add_epi32(offsets, from_header);
    const __m512i low = _mm512_permutex2var_epi32(initial, low_order, fde);
    const __m512i high = _mm512_permutex2var_epi32(initial, high_order, fde);
    const uint32_t words = 2 * n;
    _mm512_mask_storeu_epi32(place, (__mmask16)_bzhi_u32(0xffff, words), low);
    _mm512_mask_storeu_epi32(place + 16, (__mmask16)_bzhi_u32(0xffff, words > 16 ? words - 16 : 0), high);
    return (outside & lanes) == 0;
}

// An .eh_frame atom's FDEs the header can index: their count, or UINT32_MAX for an atom with a record it can't. By the
// vector path, which reads an atom of a CIE and its FDEs from its fixups (*plain); or, if the atom isn't that, by the
// walk, which leaves the FDEs' fixups in `marks`, with room for a byte for each of the atom's fixups and one more.
// `cache` holds the CIEs the lane found indexable (executable_cie_known).
static uint32_t executable_eh_frame(const Link* link, AtomId atom, uint8_t* marks, bool* plain, ExecutableCieCache* cache)
{
    const uint32_t vector = executable_eh_frame_fdes(link, atom, cache);
    *plain = vector != UINT32_MAX;
    return vector != UINT32_MAX ? vector : executable_eh_frame_walk(link, atom, marks, cache);
}

// The table entries of `count` FDEs of an atom, as executable_eh_frame counted them, from the columns of the atom's
// `fixup_count` fixups from `first` (all of them, or a run's of its records) and the symbols' `references` alone, 16
// fixups at a time: the FDEs' fixups are every one of a plain atom's, and otherwise the ones with `marks`, which
// executable_eh_frame left, compressed together, a wide addend among them noted. False if an entry doesn't fit. Inlined
// into the fixed layout's executable_eh_frame_entries (link->symbols.reference) and the scripted layout's fill (its own
// column, executable_script_eh_frame_references).
static inline __attribute__((always_inline)) bool executable_eh_frame_entries_from(const Link* link, const uint32_t* references, FixupId first, uint32_t fixup_count, uint32_t count,
                                                                                   const uint8_t* marks, int32_t* entries, uint64_t header, uint64_t address)
{
    const LinkFixups* fixups = &link->fixups;
    uint32_t written = 0;
    bool fits = true;
    for (uint32_t i = 0; fits && written < count; i += 16)
    {
        const uint32_t n = fixup_count - i < 16 ? fixup_count - i : 16;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, n);
        __m512i offsets = _mm512_maskz_loadu_epi32(lanes, fixups->offset + first + i);
        __m512i targets = _mm512_maskz_loadu_epi32(lanes, fixups->target + first + i);
        __m512i addends = _mm512_maskz_loadu_epi32(lanes, fixups->addend + first + i);
        uint32_t fdes = n;
        __mmask16 wide = 0;
        if (marks != 0)
        {
            const __m128i marked = _mm_maskz_loadu_epi8(lanes, marks + i);
            const __mmask16 accepted = _mm_test_epi8_mask(marked, marked);
            const __m512i kinds = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(lanes, fixups->kind + first + i));
            wide = (__mmask16)_pext_u32(_mm512_test_epi32_mask(kinds, _mm512_set1_epi32(BUSTER_LINK_FIXUP_WIDE)), accepted);
            offsets = _mm512_maskz_compress_epi32(accepted, offsets);
            targets = _mm512_maskz_compress_epi32(accepted, targets);
            addends = _mm512_maskz_compress_epi32(accepted, addends);
            fdes = (uint32_t)__builtin_popcount(accepted);
        }
        fits = executable_eh_frame_group_entries(link, references, offsets, targets, addends, wide, fdes, entries + 2 * (uint64_t)written, header, address);
        written += fdes;
    }
    return fits;
}

// The fixed layout's table entries of FDEs of an atom (executable_eh_frame_entries_from), by link->symbols.reference: a
// function of its own, as it was before the scripted layout shared its body (#5201).
static __attribute__((noinline)) bool executable_eh_frame_entries(const Link* link, FixupId first, uint32_t fixup_count, uint32_t count, const uint8_t* marks, int32_t* entries,
                                                                  uint64_t header, uint64_t address)
{
    return executable_eh_frame_entries_from(link, link->symbols.reference, first, fixup_count, count, marks, entries, header, address);
}

// ---------------------------------------------------------------------------------------------------------------------
// Writing

// A lane's first failure in a phase: the error, and the smallest atom, symbol or fixup it was about.
typedef struct ExecutableLaneError ExecutableLaneError;
struct ExecutableLaneError
{
    // On a line of its own, since each lane writes its own.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) ExecutableError error;
    AtomId atom;
    SymbolId symbol;
    FixupId fixup;
    // The specific cause, and the value and limit it compares (ExecutableCause).
    ExecutableCause cause;
    uint64_t value;
    uint64_t limit;
    // For EXECUTABLE_ERROR_FILE: the write's errno.
    int system_error;
};

// A dynamic PIE's counts of one lane, each from its range of what it says: the GOT's words' stubs, and their slots that
// the loader relocates, RELATIVE, SYMBOLIC and TPOFF; the symbols' undefined .dynsym entries (the SYMBOLIC ones without
// a definition) and their names' bytes with NULs; the fixups' ABS64 ones, their ABS32 and ABS32S ones, and the others
// to a dynamic symbol or address 0 that can't reach it (executable_check_direct); the ABS64 fixups of the atoms the
// loader writes, and of those the ones .rela.dyn relocates, RELATIVE and otherwise; the relocations .relr.dyn holds
// (the GOT's and the fixups') with its words, and the GOT's words among them; and once the layout is known, the RELR
// words of its range of the pieces before the GOT's piece and after it. A static executable with the C runtime has the
// stubs too, its IFUNCs', and its IRELATIVE relocations, the slots of its IFUNCs in the lane's range of the GOT's
// words.
typedef struct ExecutableDynamicCounts ExecutableDynamicCounts;
struct ExecutableDynamicCounts
{
    // On a line of its own, since each lane writes its own.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint64_t stubs;
    uint64_t irelatives;
    // The IFUNCs with resolvers in the lane's range of the symbols' words (executable_mark_ifuncs), and the stubs of them
    // among its stubs, which go first in the stubs' section, each with a slot of its own after the GOT kinds'.
    uint64_t ifuncs;
    uint64_t ifunc_stubs;
    // A static executable's and a dynamic PIE's general- and local-dynamic TLS accesses (TLSGD and TLSLD fixups), and
    // the calls that must be theirs: all fixups to an undefined static __tls_get_addr, otherwise only those that
    // follow an access (executable_relaxed_call's rule). A definition may also have ordinary calls and references.
    uint64_t tls_accesses;
    uint64_t relaxed_calls;
    // A shared library's initial-exec accesses (GOTTPOFF fixups), with which it needs static TLS (DF_STATIC_TLS).
    uint64_t initial_exec;
    uint64_t tlsld_accesses;
    uint64_t tlsgd_pairs;
    uint64_t tlsgd_relocations;
    uint64_t got_relative;
    uint64_t got_symbolic;
    // A shared library's GOT slots of its own thread-locals, which TPOFF64 relocations without a symbol fill.
    uint64_t got_tpoff;
    uint64_t symbols;
    uint64_t name_bytes;
    SymbolId unknown_version;
    uint64_t abs64_fixups;
    // A position-dependent executable's ABS64 fixups to dynamic symbols (executable_count's).
    uint64_t abs64_dynamic;
    uint64_t absolute32;
    uint64_t refused;
    uint64_t abs64_written;
    uint64_t abs64_relative;
    uint64_t abs64_symbolic;
    // The ABS64 fixups in text atoms a dynamic relocation rewrites (-z notext's DT_TEXTREL).
    uint64_t text_relocations;
    uint64_t relr_relocations;
    uint64_t relr_words;
    uint64_t got_relr_words;
    uint64_t relr_before_got;
    uint64_t relr_after_got;
};

// What every lane computes alike of a dynamic PIE from the lanes' counts, before the layout: the totals, the versions
// the imports need, and the sizes of the linker's sections.
typedef struct ExecutableDynamicTotals ExecutableDynamicTotals;
struct ExecutableDynamicTotals
{
    uint64_t stubs;
    // The IFUNCs' stubs among them, the first ones.
    uint64_t ifunc_stubs;
    // .dynsym's undefined entries (after the null one) and its exports, and .dynstr's offsets of the exports' names,
    // the library's and the versions'.
    uint64_t undefined;
    uint64_t exports;
    uint64_t export_names;
    // Each needed library's name in .dynstr.
    uint64_t* needed_names;
    uint32_t library_count;
    uint64_t version_names;
    // A shared library's soname in .dynstr (DT_SONAME), or 0 for none.
    uint64_t soname_name;
    uint64_t runpath_name;
    bool old_dtags;
    bool bind_now;
    bool origin;
    // -Bsymbolic's mode (#5033): 0 none, 1 functions, 2 non-weak functions, 3 all.
    uint32_t symbolic;
    uint32_t flags_1;
    bool has_gnu_hash;
    bool has_hash;
    uint64_t hash_buckets;
    uint64_t got_relative;
    uint64_t got_symbolic;
    uint64_t got_tpoff;
    uint64_t abs64_relative;
    uint64_t tlsgd_pairs;
    uint64_t tlsgd_relocations;
    bool tlsld;
    uint64_t abs64_symbolic;
    uint64_t relr_relocations;
    uint64_t relr_words;
    // With the static runtime, the IRELATIVE relocations: a static executable's, in .rela.iplt, and a static PIE's, in
    // .rela.dyn after the others.
    uint64_t irelatives;
    // A dynamic PIE's copy relocations (ExecutableDynamic.copies), last in .rela.dyn.
    uint64_t copies;
    // The needed versions, each library's, and the libraries with one (.gnu.version_r's entries).
    uint64_t versions;
    uint64_t* library_versions;
    uint64_t verneed_files;
    // .gnu.version_d's entries and .dynstr bytes of the libraries' version names (#5025).
    uint32_t version_defs;
    uint64_t version_name_bytes;
    uint64_t buckets;
    uint64_t bloom_words;
    uint32_t dynamic_entries;
    // Whether the output is a shared library, which has no DT_DEBUG (and, without -z origin, no DT_FLAGS_1), as lld
    // writes one; and whether it needs static TLS, for its initial-exec accesses (DF_STATIC_TLS in DT_FLAGS).
    bool shared;
    // Whether the image is position independent (DF_1_PIE): a PIE's, dynamic or static, but not a shared library's or a
    // position-dependent executable's.
    bool pie;
    bool static_tls;
    // Whether a text atom's ABS64 fixup takes a dynamic relocation (-z notext's DT_TEXTREL).
    bool textrel;
    bool has_init_array;
    bool has_fini_array;
    bool has_preinit_array;
    bool has_init;
    bool has_fini;
    uint64_t linker_bytes[EXECUTABLE_SECTION_COUNT];
    // A producer's debug sections' alignments (ExecutableDebugSections.alignments); 0 elsewhere.
    uint64_t linker_alignments[EXECUTABLE_SECTION_COUNT];
    // A producer's debug sections' parts, each a piece (ExecutableDebugSections.part_begin); 0 elsewhere, for a section
    // that is one piece.
    uint32_t linker_pieces[EXECUTABLE_SECTION_COUNT];
};

// What the lanes share, which lane 0 allocates from its scratch arena and broadcasts. Each lane writes its own row of
// the per-lane arrays, and its own range of the others.
typedef struct ExecutableShared ExecutableShared;
typedef struct ExecutableSymbolCounts ExecutableSymbolCounts;
struct ExecutableSymbolCounts
{
    uint64_t name_bytes;
    uint32_t locals;
    uint32_t tls_classes;
    uint64_t padding[6];
};

struct ExecutableShared
{
    ExecutableCounts* counts;
    // A cache line a lane, where the placement stores the piece's record of an atom with no bytes in the file: its
    // lane loop stores every atom's, and only the place differs (executable_place).
    ExecutablePiece* unfiled;
    // Whether the executable links the C runtime (a PIE, or a static executable with it: ExecutableLayout.crt); whether it links the static runtime (a static
    // executable with the C runtime, or a static PIE: ExecutableLayout.runtime); and which symbols are dynamic, its
    // scope (BUSTER_EXECUTABLE_SCOPE_*: none, a dynamic PIE's or a shared library's). Every executable's bitset of the
    // symbols that the GOT's loads and calls relax to (executable_relaxes), relaxable_bits, words_per_lane words: the
    // RELATIVE ones but the IFUNCs. A PIE's (0 for a static executable): the bitsets of the symbols by relocation class
    // (the dynamic ones, SYMBOLIC, the RELATIVE ones and a shared library's TPOFF ones), words_per_lane words, each
    // lane writing its range of words; each lane's part of the filters; the lanes' counts; each lane's bitset of the
    // symbols that have stubs (words_per_lane words each, reduced into row 0 as the GOT's are); each lane's bitset of
    // the library's version indices that its imports need (version_words words of indices below version_limit each),
    // and lane 0's numbers for them in the executable (from 2, 0 for an index no import needs); and with RELR, the RELR
    // words of each atom the loader writes (executable_class_is_written; the others' are never read), with
    // BUSTER_EXECUTABLE_RELR_DENSE and BUSTER_EXECUTABLE_RELR_RELA. With the static runtime, the filters, the counts
    // and the stubs' bitsets too, for its IFUNCs, whose bitset (words_per_lane words) is ifunc_bits; each lane's bitset
    // of the IFUNCs that a fixup reaches other than through the GOT or by a call (words_per_lane words each), whose
    // stubs then stand for their addresses, as lld's canonical PLT entries do; and after the reduction, the bitset of
    // the IFUNCs whose stubs only calls reach, whose loads through the GOT read their stubs' slots, as lld's read their
    // .got.plt entries (executable_reduce_got): they have no slot of their own.
    bool crt;
    bool runtime;
    // Whether the executable takes the IFUNCs it defines (an IFUNC with a resolver: executable_is_ifunc), with a stub
    // that its calls reach and that stands for its address when anything else takes it, and IRELATIVE relocations: with
    // the static runtime, a dynamic PIE (lld's .iplt beside its .plt), and a shared library (#5026).
    bool ifuncs;
    // --hash-style (ExecutableOptions.hash_style): which hash tables .dynamic names.
    uint8_t hash_style;
    bool no_eh_frame_hdr;
    uint8_t scope;
    // Whether the image is position independent (ExecutableLayout.pie): a dynamic image's but a position-dependent
    // executable's (ExecutableDynamic.position_dependent), whose RELATIVE symbols, the image's, need no relocation:
    // executable_slots_of_class and executable_abs64_class give them none, and executable_check_direct and
    // executable_is_refused take the fields a PIE refuses for the loader's moving them. Then RELR is off too.
    bool pie;
    uint32_t symbolic_mode;
    const uint64_t* dynamic_list_bits;
    uint64_t dynamic_list_words;
    bool relr;
    // Whether -z notext was given: text atoms' ABS64 fixups take dynamic relocations (DT_TEXTREL).
    bool notext;
    // Whether the executable relaxes its general- and local-dynamic TLS accesses (with the static runtime, and a dynamic
    // PIE), and its __tls_get_addr (ExecutableRuntime.tls_get_addr, ExecutableDynamic.tls_get_addr), or 0.
    bool relaxes_tls;
    SymbolId relaxed;
    // ExecutableOptions.debug_sections, whose parts are the pieces of their sections, and for a link whose parts have
    // relocations: each symbol's address as a debug section's reference holds it, without the addend
    // (executable_debug_addresses).
    const ExecutableDebugSections* debug_sections;
    uint64_t* debug_addresses;
    // Where the producer's debug sections are in the file, from the first's start to the last's end (executable_prepare):
    // a chunk with bytes there is staged.
    uint64_t debug_begin;
    uint64_t debug_end;
    uint64_t* ifunc_bits;
    uint64_t* dynamic_bits;
    uint64_t* relative_bits;
    uint64_t* tpoff_bits;
    uint64_t* relaxable_bits;
    uint64_t* canonical_marks;
    // The imported functions a position-dependent executable reaches by address (#4950, #5555), one bit per symbol:
    // they are exported in .gnu.hash as undefined symbols with their stubs' addresses as values. Scanned from the
    // fixups at setup (ABS64 only in non-writable atoms, which take the stub; a writable ABS64 takes R_X86_64_64).
    uint64_t* canonical_bits;
    uint64_t* stub_slot_marks;
    // Each lane's part of the filters, filter_words words: a PIE's of the symbols outside the image
    // (BUSTER_EXECUTABLE_FILTER_WORDS words), and with the static runtime, from word ifunc_filter, its IFUNCs' by two
    // hashes (twice as many).
    uint32_t* filters;
    uint32_t filter_words;
    uint32_t ifunc_filter;
    uint32_t* relr_words;
    ExecutableDynamicCounts* dynamic_counts;
    uint64_t* stub_marks;
    uint64_t* versions_used;
    uint64_t version_words;
    uint32_t version_limit;
    uint16_t* version_numbers;
    // A PIE's exports (ExecutableDynamic.exports), each lane its range of them: their GNU hashes, each lane's count of
    // them in each of .gnu.hash's `buckets` (`buckets` words a lane) and of their names' bytes with NULs
    // (executable_hash_exports); then each one's place among .dynsym's exports, and each bucket's first place
    // (buckets + 1 words, the last the exports' count: executable_place_exports).
    uint32_t buckets;
    uint32_t* export_hashes;
    uint32_t* bucket_counts;
    uint64_t* export_name_bytes;
    uint32_t* export_places;
    uint32_t* bucket_starts;
    // Once the layout is known, the bytes of the linker's sections (its pieces'): the note's and the GOT's, and a
    // dynamic PIE's others.
    uint8_t* section_bytes[EXECUTABLE_SECTION_COUNT];
    // The lanes' first failures, a row per phase: lane i's in phase p at [p * lanes + i]. A phase writes only its own
    // row, so a lane that has started the next phase never changes what another still reads of the last one.
    ExecutableLaneError* errors;
    // Each lane's bitset of the symbols that a GOT kind targets, words_per_lane words each; after the reduction, row 0
    // holds them all. Then each lane's count of them in its range of words, and its largest addend magnitude. The
    // targets of the loads and calls that may relax are each lane's bitset of candidates (relax_marks), which the
    // reduction marks but for the relaxable ones.
    uint64_t* got_marks;
    // Each lane marks a shared library's TLSGD targets, then the word reduction merges row 0. The layout
    // expands these marks and the next ones into tlsgd_slots (symbols.count uint32_t values, zero for unmarked symbols).
    // Pairs follow ordinary GOT slots in symbol order; a single TLSLD pair follows them. No fixup or symbol is reordered,
    // each lane owns complete words, and the arrays live until executable_write returns. Masked tails use logical counts.
    uint64_t* tlsgd_marks;
    // The targets of the GOTPC32_TLSDESC fixups that don't relax (#4944), a dynamic executable's too: their pairs take
    // one R_X86_64_TLSDESC relocation each, where a TLSGD pair takes its DTPMOD64 (and DTPOFF64 for a dynamic symbol). A
    // symbol in both has two pairs (BUSTER_EXECUTABLE_PAIR_BOTH).
    uint64_t* tlsdesc_marks;
    uint32_t* tlsgd_slots;
    // Each atom's new id, by its old one, where executable_bound_sections reordered the atoms, or null.
    const AtomId* moved_atoms;
    // The linker's _GLOBAL_OFFSET_TABLE_, or 0, which the lane whose symbols have it sets before the count.
    SymbolId got_base;
    // Whether a fixup is a TLSDESC access's, which the lanes look for before the count, and set atomically.
    bool tlsdesc;
    // A position-dependent dynamic executable's: each lane's bitset of the weak references to nothing (dynamic symbols
    // that aren't imports) that a fixup reaches other than through the GOT, by a call or by an ABS64 (words_per_lane
    // words each, reduced into row 0 as the GOT's are), which such a fixup takes at address 0, as GNU ld and lld
    // resolve it in an executable: a call of one reaches address 0 too, without a stub (executable_reduce_got), so that
    // the symbol's reference is address 0's wherever it is taken (executable_check_direct). Null otherwise.
    uint64_t* zero_marks;
    uint64_t* relax_marks;
    uint64_t words_per_lane;
    uint64_t* got_counts;
    uint64_t* addend_magnitudes;
    // A position-dependent executable's, static or dynamic: the lowest and highest reference of an absolute symbol in
    // each lane's range of the symbols (two per lane, INT64_MAX and INT64_MIN without one), which the patch's range proof
    // takes in (a PIE refuses the fixups it would be about: executable_refuses_absolute).
    int64_t* absolute_bounds;
    ExecutablePiece* pieces;
    // Allocated by lane 0 once the layout is known: the GOT's bytes, the chunks' boundaries (chunk_count + 1) and their
    // hashes, the parts' boundaries, and each lane's order of the parts.
    uint8_t* got;
    // Full addresses of the symbols whose image offset doesn't fit a signed 32-bit reference, or null: filled before
    // the symbols' phase and read by GOT slots, dynamic relocations and the patch.
    uint64_t* far_addresses;
    // Whether any absolute symbol stands farther than int32 from the base (#5021): far_addresses is
    // allocated then, and every fixup goes through the checked patch.
    bool far_absolutes;
    uint64_t* boundaries;
    uint8_t* hashes;
    uint64_t* part_boundaries;
    uint32_t* orders;
    // Whether the output is written in order, which lane 0 does at the end, rather than chunk by chunk.
    bool sequential;
    // When non-null, a MAP_SHARED PROT_READ|PROT_WRITE mapping of the whole output file so multi-lane chunks write
    // disjoint page-aligned regions directly without kernel i_rwsem contention from concurrent pwritev calls.
    uint8_t* mapped_output;
    uint64_t mapped_existing;
    // For each atom of a bound section's run or a note section's, its bucket + 1 (0 for every other atom, and for the
    // whole link without a note atom or a bound run of more than one atom): the count and the placement place a marked
    // atom where its own alignment puts it inside the run, and not in the bucket its class's alone would give it
    // (executable_bound_sections).
    const uint8_t* bound;
    // For each marked atom, the alignment gap before it inside its run (0 for the run's first member): precomputed
    // where the run's order is known, since the bucket's own atoms keep its offset a multiple of its alignment's —
    // the run's largest member's — so the gaps are the same in the count's byte totals and the placement's addresses.
    const uint32_t* bound_pad;
    // For a bucket's last marked atom, the padding after it that the bucket's extent needs to stay a multiple of its
    // alignment's, as every other atom's padded size keeps it: layout accounting only — __stop is the member's end.
    const uint32_t* bound_tail;
    ExecutableSectionGroups bound_sections;
    // Each note section's name, by section from EXECUTABLE_SECTION_NOTE: the input section of its first note group
    // (executable_bound_sections), or none.
    String8 note_names[BUSTER_EXECUTABLE_ALIGNMENTS];
    // Each inserted note section's name, by slot from EXECUTABLE_SECTION_INSERTED_NOTE (#5033), from the
    // options (ExecutableShared.inserted_names); an empty slot is no section.
    String8 inserted_names[BUSTER_EXECUTABLE_INSERTED_NOTES];
    ExecutableSymbolCounts* symbol_counts;
    ExecutableHeaders headers;
    // ExecutableOptions.slot_sizes and atom_places, which executable_bound_sections reorders and fills.
    uint64_t* slot_sizes;
    AtomId* atom_places;
    // With ExecutableOptions.pool_cies, .eh_frame's pooled CIEs, whose atoms the frames' lanes count and place; or null.
    ExecutableFramePool* frame_pool;
};

static void executable_lane_fail(ExecutableLaneError* error, ExecutableError kind, AtomId atom, SymbolId symbol, FixupId fixup)
{
    if (error->error == EXECUTABLE_ERROR_NONE)
    {
        *error = (ExecutableLaneError){
            .error = kind,
            .atom = atom,
            .symbol = symbol,
            .fixup = fixup,
        };
    }
}

// Records this lane's first failure, with its specific cause and the value and limit it compares.
static void executable_lane_fail_detail(ExecutableLaneError* error, ExecutableError kind, ExecutableCause cause, uint64_t value, uint64_t limit, AtomId atom, SymbolId symbol,
                                        FixupId fixup)
{
    if (error->error == EXECUTABLE_ERROR_NONE)
    {
        *error = (ExecutableLaneError){
            .error = kind,
            .atom = atom,
            .symbol = symbol,
            .fixup = fixup,
            .cause = cause,
            .value = value,
            .limit = limit,
        };
    }
}

// Adds a run's bytes and pieces to its bucket's counts, failing the phase if their sum would wrap. A run is flushed
// when the bucket changes, and the largest run is bounded by the atom limit unless a zero-fill atom extends it; a
// wrapped sum would make the layout place the image at the wrong address.
static void executable_count_run(ExecutableCounts* counts, ExecutableLaneError* error, uint32_t bucket, uint64_t bytes, uint64_t pieces)
{
    uint64_t total = 0;
    if (__builtin_add_overflow(counts->bytes[bucket], bytes, &total))
    {
        executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, EXECUTABLE_CAUSE_ATOM_TOTAL_TOO_LARGE, UINT64_MAX, BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES, 0, 0, 0);
    }
    else
    {
        counts->bytes[bucket] = total;
        counts->pieces[bucket] += pieces;
    }
}

// This lane's error slot in a phase's row.
static ExecutableLaneError* executable_error(ExecutableShared* shared, ExecutablePhase phase, uint32_t lane, uint32_t lanes)
{
    return &shared->errors[(uint64_t)phase * lanes + lane];
}

// Whether any lane failed in a phase, after the sync that ends it: every lane gets the same answer, since no lane writes
// that row any more.
static bool executable_any_failed(const ExecutableShared* shared, ExecutablePhase phase, uint32_t lanes)
{
    bool result = false;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        result = result || shared->errors[(uint64_t)phase * lanes + lane].error != EXECUTABLE_ERROR_NONE;
    }
    return result;
}

// Whether a symbol's name is `text`: what the tests look symbols up by.
static BUSTER_MAYBE_UNUSED bool executable_named(const Link* link, SymbolId symbol, const char* text)
{
    const NameId name = link->symbols.name[symbol];
    const uint64_t length = strlen(text);
    return name != 0 && link->names.length[name] == length && memcmp(link->names.bytes[name], text, length) == 0;
}

// Whether a symbol is thread-local: by its atom's class, or for a symbol without an atom (a weak one defined nowhere)
// by its type.
static bool executable_is_tls(const Link* link, SymbolId symbol)
{
    const AtomId atom = link->symbols.atom[symbol];
    return atom != 0 ? link_class_is_tls(link->atoms.class[atom]) : (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
}

// The names the linker defines (BUSTER_LINK_SOURCE_LINKER), each one's image offset in the layout's linker_values (by
// its index here), as GNU ld defines them: the init and fini arrays' bounds and the GOT's _GLOBAL_OFFSET_TABLE_ (step
// 4's executables have them, and a dynamic PIE); .dynamic's address (_DYNAMIC), which binding gives the PIEs; and,
// which binding gives every executable with the C runtime (runtime_linker_names), including a dynamic PIE, the ELF
// header's address and the image's start, the preinit array's bounds (where .init_array starts, the empty
// .preinit_array coinciding with it as GNU ld defines them), the text's end (the RX segment's), the end of the sections with bytes in the file (lld's _edata) and
// .bss's start, and the image's end; and a static executable alone, .rela.iplt's IRELATIVE relocations' bounds; and
// __dso_handle, the image's start, as lld defines it. Each name is a row of 32 bytes, zeros after it, which a symbol's
// name is compared with whole (executable_linker_index), two rows at once: a last one without a name fills the pair.
#define BUSTER_EXECUTABLE_LINKER_NAME_BYTES 32
#define BUSTER_EXECUTABLE_LINKER_NAME_PAIRS ((BUSTER_EXECUTABLE_LINKER_NAMES + 1) / 2)
static const char executable_linker_names[2 * BUSTER_EXECUTABLE_LINKER_NAME_PAIRS][BUSTER_EXECUTABLE_LINKER_NAME_BYTES] = {
    "_GLOBAL_OFFSET_TABLE_",
    "__init_array_start",
    "__init_array_end",
    "__fini_array_start",
    "__fini_array_end",
    "_DYNAMIC",
    "__ehdr_start",
    "__executable_start",
    "__preinit_array_start",
    "__preinit_array_end",
    "__rela_iplt_start",
    "__rela_iplt_end",
    "_etext",
    "etext",
    "__etext",
    "_edata",
    "edata",
    "__bss_start",
    "_end",
    "end",
    "__data_start",
    "data_start",
    "__dso_handle",
};

// The linker's names' values, in the layout's linker_values: once a link, after its layout, all together.
static void executable_linker_values(ExecutableLayout* layout)
{
    const ExecutableSectionLayout* preinit = &layout->sections[EXECUTABLE_SECTION_PREINIT_ARRAY];
    const ExecutableSectionLayout* init = &layout->sections[EXECUTABLE_SECTION_INIT_ARRAY];
    const ExecutableSectionLayout* fini = &layout->sections[EXECUTABLE_SECTION_FINI_ARRAY];
    const ExecutableSectionLayout* irelative = &layout->sections[EXECUTABLE_SECTION_RELA_IPLT];
    const ExecutableSegmentLayout* text = &layout->segments[EXECUTABLE_SEGMENT_RX];
    uint64_t data_end = 0;
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const ExecutableSectionLayout* placed = &layout->sections[section];
        const bool bytes = placed->size != 0 && executable_section_types[section] != SHT_NOBITS && (executable_section_flags[section] & SHF_ALLOC) != 0;
        data_end = bytes && placed->address + placed->size > data_end ? placed->address + placed->size : data_end;
    }
    const uint64_t text_end = layout->has_segment[EXECUTABLE_SEGMENT_RX] ? text->address + text->memory_size : layout->header_bytes;
    const uint64_t computed[] = {
        layout->sections[EXECUTABLE_SECTION_GOT].address,
        init->address,
        init->address + init->size,
        fini->address,
        fini->address + fini->size,
        layout->sections[EXECUTABLE_SECTION_DYNAMIC].address,
        0,
        0,
        preinit->address,
        preinit->address + preinit->size,
        irelative->address,
        irelative->address + irelative->size,
        text_end,
        text_end,
        text_end,
        data_end,
        data_end,
        layout->sections[EXECUTABLE_SECTION_BSS].address,
        layout->image_size,
        layout->image_size,
        // __data_start/data_start (#4906): the .data section's start.
        layout->sections[EXECUTABLE_SECTION_DATA].address,
        layout->sections[EXECUTABLE_SECTION_DATA].address,
        0,
    };
    _Static_assert(BUSTER_ARRAY_LENGTH(computed) == BUSTER_EXECUTABLE_LINKER_NAMES, "a value per name");
    memcpy(layout->linker_values, computed, sizeof(computed));
}

// The index of `symbol` among executable_linker_names, or their count: a linker-defined symbol's name. The name's
// first 32 bytes, zeros after them as a row has after its name, against the rows two a vector: the name is that of a
// row whose four 64-bit lanes are its own, if the row's name is as long.
static uint32_t executable_linker_index(const Link* link, SymbolId symbol)
{
    _Static_assert(BUSTER_ARRAY_LENGTH(executable_linker_names) <= 32, "a bit a row");
    const NameId name = link->symbols.name[symbol];
    const uint32_t length = name != 0 ? link->names.length[name] : 0;
    const uint32_t loaded = length < BUSTER_EXECUTABLE_LINKER_NAME_BYTES ? length : BUSTER_EXECUTABLE_LINKER_NAME_BYTES;
    const __m512i text = _mm512_broadcast_i64x4(_mm256_maskz_loadu_epi8((__mmask32)_bzhi_u64(0xffffffffull, loaded), link->names.bytes[name]));
    uint32_t equal = 0;
    for (uint32_t pair = 0; pair < BUSTER_EXECUTABLE_LINKER_NAME_PAIRS; pair += 1)
    {
        const uint32_t lanes = _mm512_cmpeq_epi64_mask(text, _mm512_loadu_si512(executable_linker_names[2 * pair]));
        equal |= (uint32_t)((lanes & 0x0f) == 0x0f) << (2 * pair) | (uint32_t)((lanes & 0xf0) == 0xf0) << (2 * pair + 1);
    }
    // The row that fills the last pair is no name's, not even the empty one's.
    equal &= (1u << BUSTER_EXECUTABLE_LINKER_NAMES) - 1;
    // The first such row, or row 0 for none; a name of 32 bytes or more is no row's, which have a zero at least.
    const uint32_t row = equal != 0 ? (uint32_t)__builtin_ctz(equal) : 0;
    const __m256i row_bytes = _mm256_loadu_si256((const __m256i*)executable_linker_names[row]);
    const uint32_t row_length = (uint32_t)__builtin_popcount(_mm256_test_epi8_mask(row_bytes, row_bytes));
    return equal != 0 && length == row_length ? row : BUSTER_EXECUTABLE_LINKER_NAMES;
}

// Exchanges two atoms' records, every column of LinkAtoms together.
static void executable_swap_atoms(Link* link, AtomId a, AtomId b)
{
    LinkAtoms* atoms = &link->atoms;
    const uint8_t class = atoms->class[a];
    const uint8_t alignment = atoms->alignment_log2[a];
    const uint32_t unit = atoms->unit[a];
    const uint64_t size = atoms->size[a];
    const String8 section = atoms->section[a];
    uint8_t* bytes = atoms->bytes[a];
    const FixupId fixup_begin = atoms->fixup_begin[a];
    const uint32_t fixup_count = atoms->fixup_count[a];
    const uint64_t address = atoms->address[a];
    // The ELF fields too, which a named run's header reads from its first atom (its flags and entry size).
    const uint32_t type = atoms->type[a];
    const uint64_t entsize = atoms->entsize[a];
    const uint64_t flags = atoms->flags[a];
    atoms->type[a] = atoms->type[b];
    atoms->entsize[a] = atoms->entsize[b];
    atoms->flags[a] = atoms->flags[b];
    atoms->type[b] = type;
    atoms->entsize[b] = entsize;
    atoms->flags[b] = flags;
    atoms->class[a] = atoms->class[b];
    atoms->alignment_log2[a] = atoms->alignment_log2[b];
    atoms->unit[a] = atoms->unit[b];
    atoms->size[a] = atoms->size[b];
    atoms->section[a] = atoms->section[b];
    atoms->bytes[a] = atoms->bytes[b];
    atoms->fixup_begin[a] = atoms->fixup_begin[b];
    atoms->fixup_count[a] = atoms->fixup_count[b];
    atoms->address[a] = atoms->address[b];
    atoms->class[b] = class;
    atoms->alignment_log2[b] = alignment;
    atoms->unit[b] = unit;
    atoms->size[b] = size;
    atoms->section[b] = section;
    atoms->bytes[b] = bytes;
    atoms->fixup_begin[b] = fixup_begin;
    atoms->fixup_count[b] = fixup_count;
    atoms->address[b] = address;
}

// Intern a bound name or note section. Bound names are C identifiers and note names begin with ".note".
static uint32_t executable_section_group(ExecutableSectionGroups* groups, String8 name, SymbolId symbol)
{
    uint32_t* slot = link_section_slot(&groups->index, name);
    if (*slot == 0)
    {
        groups->names[groups->count] = name;
        groups->groups[groups->count] = (ExecutableSectionGroup){ .symbol = symbol };
        groups->count += 1;
        *slot = groups->count;
    }
    return *slot;
}

// Count potential bounds before allocating. On the second pass intern the suffixes in symbol order.
// An absent section has no first atom and is diagnosed in resolution. A link without bounds only scans
// source bytes and the few names actually supplied by the linker.
static uint32_t executable_bound_symbols(const Link* link, ExecutableSectionGroups* groups)
{
    uint32_t count = 0;
    for (uint64_t first = 1; first < link->symbols.count; first += 64)
    {
        const uint64_t left = link->symbols.count - first;
        const __mmask64 lanes = left >= 64 ? UINT64_MAX : (UINT64_C(1) << left) - 1;
        const __m512i sources = _mm512_maskz_loadu_epi8(lanes, link->symbols.source + first);
        uint64_t symbols = _mm512_mask_cmpeq_epi8_mask(lanes, sources, _mm512_set1_epi8(BUSTER_LINK_SOURCE_LINKER));
        for (; symbols != 0; symbols &= symbols - 1)
        {
            const SymbolId symbol = (SymbolId)(first + __builtin_ctzll(symbols));
            const String8 suffix = link_bound_suffix(link, link->symbols.name[symbol], NULL);
            if (suffix.length != 0)
            {
                count += 1;
                if (groups != NULL)
                {
                    executable_section_group(groups, suffix, symbol);
                }
            }
        }
    }
    return count;
}

// Whether an atom goes in a note section (executable_note_section): a read-only one with bytes whose input section is
// a .note one, as file-scope asm's `.section .note.NAME,"a",@note` makes, which lld gives an SHT_NOTE output section of
// that name and a PT_NOTE (#1848). The importer drops foreign objects' SHT_NOTE sections and a C definition can't be
// placed in one, so only an assembler's atoms are notes (the one here went in #5383); the name, not the input type, decides, as clang's does for a
// section it names.
// Whether an atom is a non-alloc input section's (#5199): a read-only one of a PROGBITS section without SHF_ALLOC, which
// a foreign link keeps because a symbol defines in it or tools read it by name (foreign_link_nonalloc_needed: LLVM's
// __llvm_covfun and __llvm_covmap). An atom whose type no importer recorded (0) is an allocated one. One with
// relocations stays in its class's section, where they resolve as an allocated atom's: the layout has no form for a
// field of a non-alloc section whose target's address a loader relocates.
static bool executable_atom_is_nonalloc(const LinkAtoms* atoms, AtomId atom)
{
    return atoms->class[atom] == BUSTER_LINK_CLASS_RODATA && atoms->type[atom] == SHT_PROGBITS && (atoms->flags[atom] & SHF_ALLOC) == 0 &&
           atoms->fixup_count[atom] == 0;
}

static bool executable_atom_is_note(const LinkAtoms* atoms, AtomId atom)
{
    const String8 section = atoms->section[atom];
    return atoms->class[atom] == BUSTER_LINK_CLASS_RODATA && atoms->size[atom] != 0 && section.length >= 5 && memcmp(section.pointer, ".note", 5) == 0 &&
           !executable_atom_is_nonalloc(atoms, atom);
}

// The link's note atoms (executable_atom_is_note): their count. The class bytes are compared 64 at a time, so that only
// a read-only atom's section name is read, and a link without read-only atoms reads none.
static uint32_t executable_note_atoms(const LinkAtoms* atoms)
{
    uint32_t count = 0;
    for (AtomId block = 1; block < atoms->count; block += 64)
    {
        const uint32_t left = atoms->count - block;
        const __mmask64 lanes = left >= 64 ? ~(__mmask64)0 : (((__mmask64)1 << left) - 1);
        const __m512i classes = _mm512_maskz_loadu_epi8(lanes, atoms->class + block);
        uint64_t rodata = _mm512_mask_cmpeq_epi8_mask(lanes, classes, _mm512_set1_epi8(BUSTER_LINK_CLASS_RODATA));
        while (rodata != 0)
        {
            const AtomId atom = block + (AtomId)__builtin_ctzll(rodata);
            count += executable_atom_is_note(atoms, atom) ? 1 : 0;
            rodata &= rodata - 1;
        }
    }
    return count;
}

// The output section name a plain class's unnamed atoms group under in a link-order link (#5049): conversion
// names only kept (non-standard) sections on their atoms, so a standard section's atoms group under their
// class's name instead; empty for classes with no such name (ordered, arrays and strings keep their handling).
static String8 executable_class_section_name(uint8_t class)
{
    String8 result = { 0 };
    if (class == BUSTER_LINK_CLASS_RODATA)
    {
        result = (String8){ .pointer = ".rodata", .length = 7 };
    }
    else if (class == BUSTER_LINK_CLASS_TEXT)
    {
        result = (String8){ .pointer = ".text", .length = 5 };
    }
    else if (class == BUSTER_LINK_CLASS_TDATA)
    {
        result = (String8){ .pointer = ".tdata", .length = 6 };
    }
    else if (class == BUSTER_LINK_CLASS_TBSS)
    {
        result = (String8){ .pointer = ".tbss", .length = 5 };
    }
    else if (class == BUSTER_LINK_CLASS_DATA_RELRO)
    {
        result = (String8){ .pointer = ".data.rel.ro", .length = 12 };
    }
    else if (class == BUSTER_LINK_CLASS_DATA)
    {
        result = (String8){ .pointer = ".data", .length = 5 };
    }
    else if (class == BUSTER_LINK_CLASS_BSS)
    {
        result = (String8){ .pointer = ".bss", .length = 4 };
    }
    else if (class == BUSTER_LINK_CLASS_EXCEPT_TABLE)
    {
        result = (String8){ .pointer = ".gcc_except_table", .length = 17 };
    }
    return result;
}

// The atom's bucket in the layout: a bound section's member's, the group's (so that the run the section's atoms make
// is the bucket's last), or another atom's own, from its class and alignment (the largest the placement takes).
static uint32_t executable_bound_bucket(const LinkAtoms* atoms, AtomId atom, const uint32_t* group_of, const uint32_t* group_bucket, bool crt)
{
    const uint32_t group = group_of[atom];
    const uint32_t log2 = executable_alignment_log2(atoms->class[atom], atoms->alignment_log2[atom], atoms->size[atom], crt);
    return group != 0                      ? group_bucket[group - 1]
         : log2 < BUSTER_EXECUTABLE_ALIGNMENTS ? executable_bucket_for(atoms->class[atom], log2, atoms->size[atom])
                                               : BUSTER_EXECUTABLE_BUCKETS;
}

// A priority belongs to an init or fini array atom. Each class occupies one bucket, both retain input
// order within their bucket, and init precedes fini. Compact the remapped entries in that order: there are a few,
// so each moves with its atom.
static void executable_remap_priorities(LinkPriorities* priorities, const AtomId* new_id, AtomId init_end, AtomId* fini_atoms, LinkPriorityRef* fini_priorities)
{
    uint32_t init = 1;
    uint32_t fini = 0;
    for (uint32_t entry = 1; entry < priorities->count; entry += 1)
    {
        const AtomId atom = new_id[priorities->atom[entry]];
        const LinkPriorityRef priority = priorities->priority[entry];
        if (atom < init_end)
        {
            priorities->atom[init] = atom;
            priorities->priority[init] = priority;
            init += 1;
        }
        else
        {
            fini_atoms[fini] = atom;
            fini_priorities[fini] = priority;
            fini += 1;
        }
    }
    if (fini != 0)
    {
        memcpy(priorities->atom + init, fini_atoms, (uint64_t)fini * sizeof(*fini_atoms));
        memcpy(priorities->priority + init, fini_priorities, (uint64_t)fini * sizeof(*fini_priorities));
    }
}

static void executable_sort_ranks(uint64_t* keys, uint32_t* values, uint64_t* spare_keys, uint32_t* spare_values, uint32_t count);

// The atoms from 1 in a placement's order: those with a rank by it, then the others, each set in id order where ranks
// agree. The ranked ones are found 8 at a time and radix-sorted. Null without scratch room.
static __attribute__((noinline)) uint32_t* executable_rank_order(const ExecutablePlacement* placement, uint32_t count, Arena* arena)
{
    uint32_t* result = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count + 8);
    uint32_t* others = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)count + 8);
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 2 * (uint64_t)count + 8);
    uint32_t* spare = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
    if (result != 0 && others != 0 && keys != 0 && spare != 0)
    {
        const __m256i ordinals = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
        uint32_t ranked = 0;
        uint32_t unranked = 0;
        for (uint32_t first = 1; first < count; first += 8)
        {
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, count - first < 8 ? count - first : 8);
            const __m512i ranks = _mm512_maskz_loadu_epi64(lanes, placement->rank + first);
            const __m256i atoms = _mm256_add_epi32(ordinals, _mm256_set1_epi32((int)first));
            const __mmask8 with = _mm512_mask_test_epi64_mask(lanes, ranks, ranks);
            const __mmask8 without = lanes & (__mmask8)~with;
            _mm512_storeu_si512(keys + ranked, _mm512_maskz_compress_epi64(with, ranks));
            _mm256_storeu_si256((__m256i*)(result + 1 + ranked), _mm256_maskz_compress_epi32(with, atoms));
            _mm256_storeu_si256((__m256i*)(others + unranked), _mm256_maskz_compress_epi32(without, atoms));
            ranked += (uint32_t)__builtin_popcount(with);
            unranked += (uint32_t)__builtin_popcount(without);
        }
        executable_sort_ranks(keys, result + 1, keys + count, spare, ranked);
        memcpy(result + 1 + ranked, others, (uint64_t)unranked * sizeof(*others));
        result[0] = 0;
    }
    return result != 0 && others != 0 && keys != 0 && spare != 0 ? result : 0;
}

// SHF_LINK_ORDER's order (Link.order_links): the atoms with a linked atom, counted 16 at a time.
static uint32_t executable_ordered_atoms(const AtomId* links, uint32_t count)
{
    uint32_t result = 0;
    for (uint32_t first = 0; links != 0 && first < count; first += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count - first < 16 ? count - first : 16);
        const __m512i linked = _mm512_maskz_loadu_epi32(lanes, links + first);
        result += (uint32_t)__builtin_popcount(_mm512_test_epi32_mask(linked, linked));
    }
    return result;
}

// A stable LSD radix sort of `count` keys with their values, 8 bits a pass, which skips the bytes in which no two keys
// differ (the keys' OR against their AND, 8 a vector): the sorted records end in keys and values.
static void executable_sort_ranks(uint64_t* keys, uint32_t* values, uint64_t* spare_keys, uint32_t* spare_values, uint32_t count)
{
    __m512i any = _mm512_setzero_si512();
    __m512i all = _mm512_set1_epi64(-1);
    for (uint32_t first = 0; first < count; first += 8)
    {
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, count - first < 8 ? count - first : 8);
        any = _mm512_or_si512(any, _mm512_maskz_loadu_epi64(lanes, keys + first));
        all = _mm512_and_si512(all, _mm512_mask_loadu_epi64(_mm512_set1_epi64(-1), lanes, keys + first));
    }
    const uint64_t varying = (uint64_t)_mm512_reduce_or_epi64(any) ^ (uint64_t)_mm512_reduce_and_epi64(all);
    uint64_t* from_keys = keys;
    uint32_t* from_values = values;
    uint64_t* to_keys = spare_keys;
    uint32_t* to_values = spare_values;
    for (uint32_t pass = 0; pass < 8; pass += 1)
    {
        const uint32_t shift = 8 * pass;
        if (((varying >> shift) & 0xff) != 0)
        {
            uint32_t starts[257] = { 0 };
            for (uint32_t i = 0; i < count; i += 1)
            {
                starts[((from_keys[i] >> shift) & 0xff) + 1] += 1;
            }
            for (uint32_t digit = 0; digit < 256; digit += 1)
            {
                starts[digit + 1] += starts[digit];
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                const uint32_t at = starts[(from_keys[i] >> shift) & 0xff]++;
                to_keys[at] = from_keys[i];
                to_values[at] = from_values[i];
            }
            uint64_t* keys_swap = from_keys;
            uint32_t* values_swap = from_values;
            from_keys = to_keys;
            from_values = to_values;
            to_keys = keys_swap;
            to_values = values_swap;
        }
    }
    if (from_keys != keys)
    {
        memcpy(keys, from_keys, (uint64_t)count * sizeof(*keys));
        memcpy(values, from_values, (uint64_t)count * sizeof(*values));
    }
}

// Lane 0, inside executable_bound_sections once `order` holds the atom that comes to each place (place order is
// address order within a bucket, and a run's atoms are its bucket's last): the gABI's SHF_LINK_ORDER rule, as GNU ld
// and lld apply it to an output section. The `ordered` atoms with a linked atom (Link.order_links) of one set — a
// bound section's run (`group_of`), or else one bucket's other such atoms — keep the places they have, and take them in
// the order of their linked atoms' addresses: by the linked atom's output section (a note bucket's own), its bucket
// (each class's in the section in class order, largest alignment first) and its place, a stable radix sort of those
// ranks, then a stable counting sort of the records by set, whose k-th atom goes to the set's k-th place. Atoms of one
// linked atom keep their order. A linked atom that is itself ordered so is ranked at its place before this pass.
// False without scratch room.
static bool executable_link_order(const Link* link, uint32_t* order, const uint32_t* buckets, const uint32_t* group_of, uint32_t group_count, bool crt, uint32_t ordered,
                                  Arena* arena)
{
    const LinkAtoms* atoms = &link->atoms;
    const AtomId* links = link->order_links;
    const uint32_t count = atoms->count;
    const uint64_t sets = (uint64_t)group_count + 1 + BUSTER_EXECUTABLE_BUCKETS;
    uint32_t* place = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 2 * (uint64_t)ordered);
    uint32_t* values = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, 2 * (uint64_t)ordered);
    uint32_t* set_of = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, ordered);
    uint32_t* slots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, ordered);
    uint32_t* placed = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, ordered);
    uint32_t* starts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, sets + 1);
    uint32_t* begins = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, sets + 1);
    const bool fits = place != 0 && keys != 0 && values != 0 && set_of != 0 && slots != 0 && placed != 0 && starts != 0 && begins != 0 && sets < UINT32_MAX;
    if (fits)
    {
        const __m512i ordinals = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        // Each atom's place, the inverse of `order` (whose place 0 is no atom's), 16 a scatter.
        place[0] = 0;
        for (uint32_t first = 1; first < count; first += 16)
        {
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count - first < 16 ? count - first : 16);
            const __m512i olds = _mm512_maskz_loadu_epi32(lanes, order + first);
            _mm512_mask_i32scatter_epi32(place, lanes, olds, _mm512_add_epi32(ordinals, _mm512_set1_epi32((int)first)), sizeof(uint32_t));
        }
        // The records in place order: the ordered atoms found 16 places at a time by their gathered links.
        uint32_t n = 0;
        for (uint32_t first = 1; first < count; first += 16)
        {
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count - first < 16 ? count - first : 16);
            const __m512i olds = _mm512_maskz_loadu_epi32(lanes, order + first);
            const __m512i linked = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, olds, links, sizeof(AtomId));
            uint32_t found = _mm512_mask_test_epi32_mask(lanes, linked, linked) & _mm512_mask_cmplt_epu32_mask(lanes, linked, _mm512_set1_epi32((int)count));
            for (; found != 0 && n < ordered; found &= found - 1)
            {
                const uint32_t at = first + (uint32_t)__builtin_ctz(found);
                const AtomId atom = order[at];
                const AtomId target = links[atom];
                const uint32_t bucket = buckets[target];
                const bool note = bucket >= BUSTER_EXECUTABLE_NOTE_BUCKETS && bucket < BUSTER_EXECUTABLE_NONALLOC_BUCKET;
                const uint32_t section = note                                         ? EXECUTABLE_SECTION_NOTE + (bucket - BUSTER_EXECUTABLE_NOTE_BUCKETS)
                                         : bucket == BUSTER_EXECUTABLE_NONALLOC_BUCKET ? EXECUTABLE_SECTION_COUNT
                                         : bucket >= BUSTER_EXECUTABLE_INSERT_BUCKETS  ? executable_point_sections[bucket - BUSTER_EXECUTABLE_INSERT_BUCKETS]
                                                                                      : executable_class_section(atoms->class[target], crt);
                keys[n] = (uint64_t)section << 40 | (uint64_t)bucket << 32 | place[target];
                values[n] = n;
                set_of[n] = group_of[atom] != 0 ? group_of[atom] : group_count + 1 + buckets[atom];
                slots[n] = at;
                n += 1;
            }
        }
        executable_sort_ranks(keys, values, keys + ordered, values + ordered, n);
        memset(starts, 0, (sets + 1) * sizeof(*starts));
        for (uint32_t r = 0; r < n; r += 1)
        {
            starts[set_of[r] + 1] += 1;
        }
        for (uint64_t set = 0; set < sets; set += 1)
        {
            starts[set + 1] += starts[set];
        }
        memcpy(begins, starts, (sets + 1) * sizeof(*begins));
        // Each set's atoms in rank order, then its places in place order (the records' own) take them.
        for (uint32_t i = 0; i < n; i += 1)
        {
            const uint32_t r = values[i];
            placed[starts[set_of[r]]++] = order[slots[r]];
        }
        for (uint32_t r = 0; r < n; r += 1)
        {
            order[slots[r]] = placed[begins[set_of[r]]++];
        }
    }
    return fits;
}

// The first atom at or after `atom` with a section name, or the atoms' count: eight at a time, a String8 being a pointer
// and its length, which each vector's odd words are. Most links name few atoms.
static AtomId executable_next_named(const LinkAtoms* atoms, AtomId atom)
{
    _Static_assert(sizeof(String8) == 16 && offsetof(String8, length) == 8, "the lengths are the odd words");
    uint32_t lengths = 0;
    AtomId first = atom;
    while (lengths == 0 && first < atoms->count)
    {
        const uint32_t left = atoms->count - first;
        const uint32_t words = _bzhi_u32(0xffff, 2 * (left < 8 ? left : 8));
        const __m512i low = _mm512_maskz_loadu_epi64((__mmask8)words, atoms->section + first);
        const __m512i high = _mm512_maskz_loadu_epi64((__mmask8)(words >> 8), atoms->section + first + 4);
        lengths = (_mm512_test_epi64_mask(low, low) | (uint32_t)_mm512_test_epi64_mask(high, high) << 8) & 0xaaaa;
        first += lengths != 0 ? (uint32_t)__builtin_ctz(lengths) / 2 : 8;
    }
    return first < atoms->count ? first : atoms->count;
}

// Lane 0 before the counts: makes each input section a __start_ or __stop_ reference bounds one run of the layout, so
// that the two names bracket exactly its atoms, as one output section's do in GNU ld and lld; without this, the atoms
// of a named section of a class and alignment would be one bucket's, but a non-section atom of the same bucket between
// them would fall inside the bounds. The atoms are sorted by section, then by bucket (executable_swap_atoms), each
// bucket keeping its other atoms' order and then each section's, so that every section is contiguous at its bucket's
// end and no other atom is between its atoms. A section's atoms keep their own alignments, as the members of a GNU ld
// section do (each pre-aligned where it goes, the padding inside the bounds, not after them); the bucket the run takes
// is its largest member alignment's, and shared->bound records it per atom for the count and the placement, which
// place a bound atom at the first aligned address after the one before it and count its size (its slot's, where
// ExecutableOptions.slot_sizes gives it a larger one), not its padded size.
// This is idempotent: a second write makes the same order from the same records. A section of atoms of more than one
// class — a thread-local one and one that isn't, or an ordered class's, which the order of the runtime's arrays or the
// unwind records makes — can't be one run of one output section, and fails EXECUTABLE_ERROR_UNSUPPORTED with one of
// the bound symbols' names; an atom the layout will refuse leaves the order as it is, for the count to report it.
// The note atoms (executable_atom_is_note) are runs the same way, one per input section and even of one atom, in the
// note buckets (BUSTER_EXECUTABLE_NOTE_BUCKETS) by their largest alignment: each bucket is a note section, named in
// shared->note_names after its first section. Sections of one largest alignment but different names share it, as no
// fixed section table has room for every name; their notes stay whole, and a PT_NOTE covers them. A link without note
// atoms or bound sections of more than one atom keeps its order and no marks. False without scratch room.
// An ExecutablePlacement (#5848) adds runs, one per inserted section in its point's bucket, and an order: the sorts below
// start from the atoms in rank order rather than in id order, so that every run and bucket has its ranked atoms first.
static bool executable_bound_sections(Link* link, bool crt, Arena* arena, ExecutableShared* shared, ExecutableResult* result, bool link_order,
                                      const ExecutablePlacement* placement)
{
    LinkAtoms* atoms = &link->atoms;
    const uint32_t notes = executable_note_atoms(atoms);
    const uint32_t bounds = executable_bound_symbols(link, NULL);
    // Identifier-named sections (#5069: __llvm_covfun and kin) are runs too, emitted under their names:
    // room for a group per distinct name when any atom carries one; a link-order link (#5049) groups
    // every named section likewise.
    // A non-alloc section's atoms (#5199) are runs whatever their names.
    bool has_identifier = false;
    for (AtomId atom = executable_next_named(atoms, 1); !has_identifier && atom < atoms->count; atom = executable_next_named(atoms, atom + 1))
    {
        const String8 named = atoms->section[atom];
        has_identifier = named.length != 0 && atoms->size[atom] != 0 &&
                         ((named.pointer[0] != '.' && !executable_atom_is_note(atoms, atom)) || executable_atom_is_nonalloc(atoms, atom));
    }
    const uint32_t inserted_count = placement != 0 ? placement->section_count : 0;
    const uint64_t candidates = (link_order || placement != 0 ? atoms->count : (uint64_t)bounds + notes + (has_identifier ? atoms->count : 0)) + inserted_count;
    // The atoms SHF_LINK_ORDER orders (executable_link_order), which make the order below too.
    const uint32_t ordered = executable_ordered_atoms(link->order_links, atoms->count);
    ExecutableSectionGroups* sections = &shared->bound_sections;
    uint32_t* group_of = NULL;
    bool fits = candidates < UINT32_MAX;
    bool runs = ordered != 0 || link_order || placement != 0;
    if (fits && (candidates != 0 || ordered != 0))
    {
        sections->names = BUSTER_ARENA_PUSH_ARRAY(arena, String8, candidates + 1);
        sections->groups = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableSectionGroup, candidates + 1);
        sections->index = link_section_index(arena, sections->names, (uint32_t)candidates + 1);
        group_of = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        fits = sections->names != NULL && sections->groups != NULL && sections->index.slots != NULL && group_of != NULL;
    }
    for (uint32_t i = 0; fits && i < inserted_count; i += 1)
    {
        const ExecutableInserted* inserted = &placement->sections[i];
        sections->names[i] = inserted->name;
        sections->groups[i] = (ExecutableSectionGroup){ .alignment = inserted->alignment_log2, .named_run = true, .inserted = true, .point = inserted->point };
        sections->count = i + 1;
        sections->inserted_count = i + 1;
    }
    if (fits && (candidates != 0 || ordered != 0))
    {
        if (bounds != 0)
        {
            executable_bound_symbols(link, sections);
        }
        // An atom without a section name is in no group, unless the link keeps its input order. Anything else that groups
        // atoms by more than their names has to visit every atom too: a placement's sections hold its scripts' gaps and
        // labels, which have no name (#5848).
        const bool every_atom = link_order || placement != 0;
        // The group of each class's unnamed atoms, once one has asked for it: they are most of a link's.
        uint32_t class_group[BUSTER_LINK_CLASS_COUNT] = { 0 };
        memset(group_of, 0, (uint64_t)atoms->count * sizeof(*group_of));
        for (AtomId atom = every_atom ? 1 : executable_next_named(atoms, 1); atom < atoms->count; atom = every_atom ? atom + 1 : executable_next_named(atoms, atom + 1))
        {
            String8 name = atoms->section[atom];
            const bool note = notes != 0 && executable_atom_is_note(atoms, atom);
            // An ordinary atom with a .note spelling stays in its own class. Only identifier names can be bound:
            // a __start_pointed one's by its symbol, any other named section's (#5069) as its own run; unless
            // the link keeps its input order (#5049), where every named section is a run: classes whose order
            // is semantic (ordered, arrays, merged strings) and oversized .bss atoms stay ungrouped. A standard
            // section's atoms are unnamed (only kept names are set), so they group under their class's canonical
            // name instead (#5049's .data end-label case).
            const uint8_t atom_class = atoms->class[atom];
            const bool unnamed = name.length == 0 && link_order && !note;
            if (unnamed)
            {
                name = executable_class_section_name(atom_class);
            }
            const bool nonalloc = has_identifier && name.length != 0 && executable_atom_is_nonalloc(atoms, atom);
            const bool identifier = has_identifier && !note && name.length != 0 && (name.pointer[0] != '.' || nonalloc) && atoms->size[atom] != 0 &&
                                    atom_class != BUSTER_LINK_CLASS_NONE && atom_class < BUSTER_LINK_CLASS_COUNT &&
                                    !executable_class_is_ordered(atom_class, crt) && atom_class != BUSTER_LINK_CLASS_INIT_ARRAY &&
                                    atom_class != BUSTER_LINK_CLASS_FINI_ARRAY && atom_class != BUSTER_LINK_CLASS_STRINGS &&
                                    !(atom_class == BUSTER_LINK_CLASS_BSS && executable_bss_oversized(atoms->size[atom]));
            const bool forced = link_order && !note && name.length != 0 && atom_class != BUSTER_LINK_CLASS_NONE &&
                                atom_class < BUSTER_LINK_CLASS_COUNT && !executable_class_is_ordered(atom_class, crt) &&
                                atom_class != BUSTER_LINK_CLASS_INIT_ARRAY && atom_class != BUSTER_LINK_CLASS_FINI_ARRAY &&
                                atom_class != BUSTER_LINK_CLASS_STRINGS &&
                                !(atom_class == BUSTER_LINK_CLASS_BSS && executable_bss_oversized(atoms->size[atom]));
            const bool placed = inserted_count != 0 && placement->section_of[atom] != 0;
            const bool of_class = unnamed && forced && !placed;
            const uint32_t id = placed ? placement->section_of[atom] :
                                of_class && class_group[atom_class] != 0 ? class_group[atom_class] :
                                note ? executable_section_group(sections, name, 0) :
                                identifier || forced ? executable_section_group(sections, name, 0) :
                                bounds != 0 && name.length != 0 && name.pointer[0] != '.' ? *link_section_slot(&sections->index, name) : 0;
            group_of[atom] = id;
            if (of_class)
            {
                class_group[atom_class] = id;
            }
            if (name.length >= 3 && memcmp(name.pointer, "fb_", 3) == 0)
            {
            }
            if (id != 0)
            {
                ExecutableSectionGroup* group = &sections->groups[id - 1];
                const uint8_t class = atoms->class[atom];
                if (link_order && group->class != 0 && group->class != class)
                {
                    // One name in two classes: the later atoms stay ungrouped (their bucket's order), never an error.
                    group_of[atom] = 0;
                    continue;
                }
                const bool known = class != BUSTER_LINK_CLASS_NONE && class < BUSTER_LINK_CLASS_COUNT;
                const uint32_t log2 = known ? executable_alignment_log2(class, atoms->alignment_log2[atom], atoms->size[atom], crt) : 0;
                // One name's atoms, allocated and not, can't be one run: the first atom's kind is the run's.
                const bool mixed = group->first != 0 && group->nonalloc != nonalloc;
                group->nonalloc = group->first == 0 ? nonalloc : group->nonalloc;
                group->first = group->first == 0 ? atom : group->first;
                group->last = atom;
                group->class = group->class == 0 ? class : group->class;
                group->named_run = group->named_run || identifier;
                group->ordered_run = group->ordered_run || forced;
                group->alignment = (link_order || identifier ? log2 <= BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2 : log2 < BUSTER_EXECUTABLE_ALIGNMENTS) &&
                                           log2 > group->alignment
                                       ? (uint8_t)log2
                                       : group->alignment;
                runs |= group->first != atom || note || identifier;
                // One run must fit one unordered bucket. Keep the first conflicting atom for the diagnostic.
                const bool conflict = mixed || (known && class != group->class) || executable_class_is_ordered(class, crt) ||
                                      class == BUSTER_LINK_CLASS_INIT_ARRAY || class == BUSTER_LINK_CLASS_FINI_ARRAY || class == BUSTER_LINK_CLASS_PREINIT_ARRAY ||
                                      (class == BUSTER_LINK_CLASS_BSS && executable_bss_oversized(atoms->size[atom]));
                if (conflict && result->error == EXECUTABLE_ERROR_NONE)
                {

                    result->error = EXECUTABLE_ERROR_UNSUPPORTED;
                    result->cause = EXECUTABLE_CAUSE_UNSUPPORTED_BOUND;
                    result->symbol = group->symbol;
                    result->atom = atom;
                }
            }
        }
    }
    const uint32_t group_count = sections->count;
    bool orderable = fits && runs && result->error == EXECUTABLE_ERROR_NONE;
    if (orderable)
    {
        // An atom the layout refuses isn't one of these buckets: leave the order as it is, for the count to report
        // the atom, rather than sort past it.
        for (AtomId atom = 1; orderable && atom < atoms->count; atom += 1)
        {
            const uint8_t class = atoms->class[atom];
            const bool known = class != BUSTER_LINK_CLASS_NONE && class < BUSTER_LINK_CLASS_COUNT;
            const uint32_t log2 = known ? executable_alignment_log2(class, atoms->alignment_log2[atom], atoms->size[atom], crt) : BUSTER_EXECUTABLE_ALIGNMENTS;
            orderable = known && (log2 < BUSTER_EXECUTABLE_ALIGNMENTS || (link_order && log2 > BUSTER_EXECUTABLE_ALIGNMENTS && log2 <= BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2)) &&
                          atoms->size[atom] <= executable_atom_limit(class);
        }
    }
    if (orderable)
    {
        const uint32_t keys = group_count + 1 > BUSTER_EXECUTABLE_BUCKETS ? group_count + 1 : BUSTER_EXECUTABLE_BUCKETS;
        uint32_t* by_group = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        uint32_t* current = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        uint32_t* buckets = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        LinkPriorityRef* fini_priorities = BUSTER_ARENA_PUSH_ARRAY(arena, LinkPriorityRef, link->priorities.count);
        uint32_t* group_bucket = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, group_count);
        uint32_t* starts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, keys);
        uint8_t* bound = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, atoms->count);
        uint32_t* bound_pad = bound != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count) : 0;
        uint32_t* bound_tail = bound_pad != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count) : 0;
        uint64_t* group_end = bound_tail != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, BUSTER_EXECUTABLE_BUCKETS) : 0;
        AtomId* last_marked = group_end != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, BUSTER_EXECUTABLE_BUCKETS) : 0;
        uint32_t* last_group = last_marked != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, BUSTER_EXECUTABLE_BUCKETS) : 0;
        fits = by_group != 0 && order != 0 && current != 0 && buckets != 0 && fini_priorities != 0 && group_bucket != 0 && starts != 0 && bound != 0 &&
               bound_pad != 0 && bound_tail != 0 && group_end != 0 && last_marked != 0 && last_group != 0;
        if (fits)
        {
            for (uint32_t g = 0; g < group_count; g += 1)
            {
                const ExecutableSectionGroup group = sections->groups[g];
                if (group.first == 0)
                {
                    continue;
                }
                const bool is_note = group.symbol == 0 && !group.named_run && !group.ordered_run;
                // A -dT inserted section's group (#5033) goes in its slot's bucket, not a note bucket.
                uint32_t inserted_slot = BUSTER_EXECUTABLE_INSERTED_NOTES;
                for (uint32_t slot = 0; slot < BUSTER_EXECUTABLE_INSERTED_NOTES; slot += 1)
                {
                    if (shared->inserted_names[slot].length != 0 && shared->inserted_names[slot].length == sections->names[g].length &&
                        memcmp(shared->inserted_names[slot].pointer, sections->names[g].pointer, sections->names[g].length) == 0)
                    {
                        inserted_slot = slot;
                    }
                }
                group_bucket[g] = group.inserted ? BUSTER_EXECUTABLE_INSERT_BUCKETS + group.point
                                : inserted_slot < BUSTER_EXECUTABLE_INSERTED_NOTES ? BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS + inserted_slot
                                : group.nonalloc                              ? BUSTER_EXECUTABLE_NONALLOC_BUCKET
                                : is_note                                     ? executable_note_bucket(group.alignment)
                                                                            : executable_bucket(group.class, group.alignment);
                const uint32_t note = is_note && inserted_slot == BUSTER_EXECUTABLE_INSERTED_NOTES
                                          ? executable_note_section(group.alignment) - EXECUTABLE_SECTION_NOTE
                                          : BUSTER_EXECUTABLE_ALIGNMENTS;
                if (inserted_slot < BUSTER_EXECUTABLE_INSERTED_NOTES)
                {
                    sections->inserted_note_log2[inserted_slot] = group.alignment;
                }
                if (note < BUSTER_EXECUTABLE_ALIGNMENTS && shared->note_names[note].length == 0)
                {
                    shared->note_names[note] = sections->names[g];
                }
            }
            for (AtomId atom = 1; atom < atoms->count; atom += 1)
            {
                // A single bound atom already occupies its own run. Note sections still need their special bucket.
                if (group_of[atom] != 0)
                {
                    const ExecutableSectionGroup* group = &sections->groups[group_of[atom] - 1];
                    if (group->first == group->last && group->symbol != 0 && !group->nonalloc)
                    {
                        group_of[atom] = 0;
                    }
                }
                buckets[atom] = executable_bound_bucket(atoms, atom, group_of, group_bucket, crt);
            }
            // A stable counting sort by section, then one by bucket: each bucket's atoms are its others' in id order,
            // then each section's in the sections' order.
            memset(starts, 0, (uint64_t)keys * sizeof(*starts));
            for (AtomId atom = 1; atom < atoms->count; atom += 1)
            {
                starts[group_of[atom]] += 1;
            }
            uint32_t position = 1;
            for (uint32_t g = 0; g <= group_count; g += 1)
            {
                const uint32_t count = starts[g];
                starts[g] = position;
                position += count;
            }
            // Which rank order comes before, with a placement.
            const uint32_t* ranked = placement != 0 ? executable_rank_order(placement, atoms->count, arena) : 0;
            fits = placement == 0 || ranked != 0;
            for (AtomId i = 1; fits && i < atoms->count; i += 1)
            {
                const AtomId atom = ranked != 0 ? ranked[i] : i;
                by_group[starts[group_of[atom]]++] = atom;
            }
            memset(starts, 0, (uint64_t)BUSTER_EXECUTABLE_BUCKETS * sizeof(*starts));
            for (AtomId i = 1; fits && i < atoms->count; i += 1)
            {
                starts[buckets[by_group[i]]] += 1;
            }
            position = 1;
            for (uint32_t b = 0; b < BUSTER_EXECUTABLE_BUCKETS; b += 1)
            {
                const uint32_t count = starts[b];
                starts[b] = position;
                position += count;
            }
            for (AtomId i = 1; fits && i < atoms->count; i += 1)
            {
                const AtomId atom = by_group[i];
                order[starts[buckets[atom]]++] = atom;
            }
            // The SHF_LINK_ORDER atoms' places, once every other atom's is known.
            fits = fits && (ordered == 0 || executable_link_order(link, order, buckets, group_of, group_count, crt, ordered, arena));
        }
        AtomId* links = fits && ordered != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, atoms->count) : 0;
        fits = fits && (ordered == 0 || links != 0);
        if (fits)
        {
            // order[p] is the atom that comes to place p; by_group is the atom's place, current the place's atom.
            for (AtomId p = 0; p < atoms->count; p += 1)
            {
                by_group[p] = p;
                current[p] = p;
                bound[p] = 0;
                bound_pad[p] = 0;
                bound_tail[p] = 0;
            }
            for (AtomId p = 1; p < atoms->count; p += 1)
            {
                const AtomId old = order[p];
                const AtomId q = by_group[old];
                bound[p] = group_of[old] != 0 ? (uint8_t)(group_bucket[group_of[old] - 1] + 1) : 0;
                if (q != p)
                {
                    const AtomId other = current[p];
                    executable_swap_atoms(link, p, q);
                    if (shared->slot_sizes != 0)
                    {
                        const uint64_t slot = shared->slot_sizes[p];
                        shared->slot_sizes[p] = shared->slot_sizes[q];
                        shared->slot_sizes[q] = slot;
                    }
                    current[p] = old;
                    current[q] = other;
                    by_group[old] = p;
                    by_group[other] = q;
                }
            }
            // A marked atom's gap before it inside its run, which its own alignment makes as the run stands in its
            // bucket: the bucket's atoms before the run (the other atoms of its bucket, then the other sections' runs
            // in it) may leave the run's start short of a member's alignment, so the gaps are the bucket offsets'
            // here, where the whole order is known, rather than the count's or the placement's again — each marked
            // atom's is then a fixed count the lanes can add wherever the atom's range falls.
            memset(group_end, 0, (uint64_t)BUSTER_EXECUTABLE_BUCKETS * sizeof(*group_end));
            memset(last_marked, 0, (uint64_t)BUSTER_EXECUTABLE_BUCKETS * sizeof(*last_marked));
            memset(last_group, 0, (uint64_t)BUSTER_EXECUTABLE_BUCKETS * sizeof(*last_group));
            for (AtomId p = 1; p < atoms->count; p += 1)
            {
                const uint32_t log2 = executable_alignment_log2(atoms->class[p], atoms->alignment_log2[p], atoms->size[p], crt);
                if (bound[p] != 0)
                {
                    const uint32_t b = bound[p] - 1;
                    const uint32_t g = group_of[order[p]];
                    // A run's first member starts at the section's largest member alignment, the output section's
                    // alignment GNU ld and lld give it; a member inside it, at its own.
                    const uint32_t want = last_group[b] == g ? log2 : sections->groups[g - 1].alignment;
                    const uint64_t aligned = executable_align(group_end[b], 1ull << want);
                    bound_pad[p] = (uint32_t)(aligned - group_end[b]);
                    group_end[b] = aligned + executable_atom_extent(atoms, shared->slot_sizes, p);
                    // An inserted section ends at its last atom's bytes, not at its slot's end.
                    ExecutableSectionGroup* run = &sections->groups[g - 1];
                    run->offset = last_group[b] == g ? run->offset : aligned;
                    run->extent = run->inserted ? aligned + atoms->size[p] - run->offset : 0;
                    last_marked[b] = p;
                    last_group[b] = g;
                }
                else
                {
                    // The layout adds the atom's padded size: the bucket's offset stays a multiple of its alignment's.
                    group_end[executable_bucket_for(atoms->class[p], log2, atoms->size[p])] +=
                        executable_align(executable_atom_extent(atoms, shared->slot_sizes, p), 1ull << log2);
                }
            }
            // Each bucket's extent ends a multiple of its alignment's, as a whole bucket of unpadded atoms' would: the
            // last marked atom's count takes the tail the runs' sizes leave, which no address has (the placement's
            // next bucket starts at the layout's, not the run's end).
            for (uint32_t b = 0; b < BUSTER_EXECUTABLE_BUCKETS; b += 1)
            {
                if (last_marked[b] != 0)
                {
                    bound_tail[last_marked[b]] = (uint32_t)(executable_align(group_end[b], 1ull << executable_bucket_alignment(b)) - group_end[b]);
                }
            }
            for (uint32_t g = 0; g < group_count; g += 1)
            {
                ExecutableSectionGroup* group = &sections->groups[g];
                group->first = by_group[group->first];
                group->last = by_group[group->last];
            }
            // SHF_LINK_ORDER and a placement's ranks may have moved a run's first or last atom inside it: the run's ends are
            // its places' least and greatest, the last writes of a pass down and of one up.
            const bool moved = ordered != 0 || placement != 0;
            for (AtomId p = atoms->count; moved && p-- > 1;)
            {
                if (group_of[order[p]] != 0)
                {
                    sections->groups[group_of[order[p]] - 1].first = p;
                }
            }
            for (AtomId p = 1; moved && p < atoms->count; p += 1)
            {
                if (group_of[order[p]] != 0)
                {
                    sections->groups[group_of[order[p]] - 1].last = p;
                }
            }
            // The lanes give the symbols their atoms' new ids (executable_move_symbols).
            shared->moved_atoms = by_group;
            if (shared->atom_places != 0)
            {
                memcpy(shared->atom_places, by_group, (uint64_t)atoms->count * sizeof(*by_group));
            }
            // The linked atoms' column follows its atoms to their places, and names the linked atoms' new ids.
            for (uint32_t first = 0; links != 0 && first < atoms->count; first += 16)
            {
                const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, atoms->count - first < 16 ? atoms->count - first : 16);
                const __m512i olds = _mm512_maskz_loadu_epi32(lanes & (first == 0 ? 0xfffe : 0xffff), order + first);
                const __m512i linked = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, olds, link->order_links, sizeof(AtomId));
                const __m512i moved = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), _mm512_test_epi32_mask(linked, linked), linked, by_group, sizeof(AtomId));
                _mm512_mask_storeu_epi32(links + first, lanes, moved);
            }
            if (links != 0)
            {
                memcpy(link->order_links, links, (uint64_t)atoms->count * sizeof(*links));
            }
            // The scatter advanced each bucket cursor to its exclusive end. The permutation and bucket scratch are free.
            const uint32_t init_bucket = executable_bucket(BUSTER_LINK_CLASS_INIT_ARRAY, BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2);
            executable_remap_priorities(&link->priorities, by_group, starts[init_bucket], current, fini_priorities);
            shared->bound = bound;
            shared->bound_pad = bound_pad;
            shared->bound_tail = bound_tail;
        }
    }
    return fits;
}

// Gives this lane's share of the symbols the ids that executable_bound_sections gave their atoms, 16 symbols at a time.
// Atom 0, no atom, is its own place.
static void executable_move_symbols(Link* link, const AtomId* places)
{
    const Range64 range = lane_range(link->symbols.count);
    for (uint64_t first = range.begin; first < range.end; first += 16)
    {
        const uint64_t left = range.end - first;
        const __mmask16 loaded = (__mmask16)_bzhi_u32(0xffff, left < 16 ? (uint32_t)left : 16);
        const __m512i old = _mm512_maskz_loadu_epi32(loaded, link->symbols.atom + first);
        _mm512_mask_storeu_epi32(link->symbols.atom + first, loaded, _mm512_i32gather_epi32(old, (const void*)places, sizeof(*places)));
    }
}

// Whether a symbol is the gnu2 TLS module base the linker defines at the start of the TLS segment (#5579). Its
// value is 0 in the TLS segment, its symbol table entry is an absolute local TLS symbol, and its TLSDESC access
// relaxes to local-exec in an executable.
static bool executable_is_tls_module_base(const Link* link, SymbolId symbol)
{
    static const char name[] = "_TLS_MODULE_BASE_";
    const NameId named = link->symbols.name[symbol];
    return link->symbols.source[symbol] == BUSTER_LINK_SOURCE_LINKER &&
           (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS && named != 0 &&
           link->names.length[named] == sizeof(name) - 1 && memcmp(link->names.bytes[named], name, sizeof(name) - 1) == 0;
}

// A bound section's atoms retain their relative order and occupy one run. Read its endpoints after
// every lane has placed its atoms, including the unpadded size of the final member for __stop.
static bool executable_linker_value(const Link* link, const ExecutableLayout* layout, SymbolId symbol, uint64_t* value)
{
    bool found = false;
    bool stop = false;
    const String8 suffix = link_bound_suffix(link, link->symbols.name[symbol], &stop);
    if (suffix.length != 0)
    {
        const ExecutableSectionGroups* sections = layout->bound_sections;
        const uint32_t id = sections->index.slots != NULL ? *link_section_slot(&sections->index, suffix) : 0;
        found = id != 0 && sections->groups[id - 1].first != 0;
        if (found)
        {
            const ExecutableSectionGroup group = sections->groups[id - 1];
            *value = stop ? link->atoms.address[group.last] + link->atoms.size[group.last] : link->atoms.address[group.first];
        }
    }
    else
    {
        if (executable_is_tls_module_base(link, symbol))
        {
            found = true;
            *value = 0;
        }
        else
        {
            const uint32_t index = executable_linker_index(link, symbol);
            found = index < BUSTER_EXECUTABLE_LINKER_NAMES;
            if (found)
            {
                *value = layout->linker_values[index];
            }
        }
    }
    return found;
}

// Which of a PIE's symbols are dynamic, its scope (ExecutableShared.scope): none in a static PIE (nor in a static
// executable); in a dynamic PIE, its imports and its weak references to nothing of default visibility, which a library
// may define; in a shared library, those, its strong references to nothing of default visibility, which -shared leaves
// to the loader (lld's -z undefs), and its global and weak definitions of default visibility, in an atom or absolute,
// which an object before it in the loader's order may preempt, as lld's computeIsPreemptible takes them without
// -Bsymbolic: the preemptible ones.
#define BUSTER_EXECUTABLE_SCOPE_STATIC 0
#define BUSTER_EXECUTABLE_SCOPE_IMPORTS 1
#define BUSTER_EXECUTABLE_SCOPE_SHARED 2

// A PIE's relocation class of a symbol: what its address needs when the program loads. Nothing for a TLS symbol (its
// offset from the thread pointer is the executable's to know), a weak reference to nothing that isn't dynamic (address
// 0) or an absolute symbol (its value wherever the image loads, as GNU ld and lld leave it); RELATIVE for a symbol of
// the image's, to which the load address adds; SYMBOLIC for a dynamic symbol (the scope's), which the loader looks up
// in .dynsym: the imports and references to nothing are its undefined entries, and a shared library's preemptible
// definitions its exports; and TPOFF for a shared library's own thread-local that isn't preemptible, whose offset from
// the thread pointer is the loader's to know once it places the library's TLS block: its GOT slot gets a TPOFF64
// relocation without a symbol, whose addend is its offset in the TLS segment, as lld writes it. A static PIE has no
// dynamic symbols: no library can define a weak reference to nothing, which is address 0, as GNU ld and lld leave it
// there; and a symbol of a shared library, which binding against the static runtime never makes, has no class
// (executable_resolve_mixed refuses it).
#define BUSTER_EXECUTABLE_RELOCATION_NONE 0
#define BUSTER_EXECUTABLE_RELOCATION_RELATIVE 1
#define BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC 2
#define BUSTER_EXECUTABLE_RELOCATION_TPOFF 3

static uint8_t executable_relocation_class(const Link* link, SymbolId symbol, uint8_t scope, uint32_t symbolic_mode,
                                           const uint64_t* dynamic_list_bits, uint64_t dynamic_list_words)
{
    const LinkSymbols* symbols = &link->symbols;
    const uint8_t flags = symbols->flags[symbol];
    const uint8_t source = symbols->source[symbol];
    const bool tls = executable_is_tls(link, symbol);
    const bool nowhere = source == BUSTER_LINK_SOURCE_NONE && symbols->atom[symbol] == 0;
    const bool weak = (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK;
    const bool local = (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
    const bool visible = (flags & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_DEFAULT;
    const bool named = symbols->name[symbol] != 0;
    const bool shared = source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
    const bool absolute = source == BUSTER_LINK_SOURCE_ABSOLUTE;
    const bool library = scope == BUSTER_EXECUTABLE_SCOPE_SHARED;
    // -Bsymbolic (#5171) and --dynamic-list (#6639) bind defined symbols locally: mode 1 functions, 2 non-weak
    // functions, 3 all, 4 all except those marked in `dynamic_list_bits`. Modes 1..2 with `dynamic_list_bits`
    // keep marked symbols preemptible too. A reference to nothing stays the loader's to bind in every mode, as
    // in the bitsets (executable_mark_all).
    const bool function = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
    const uint64_t word = symbol / 64;
    const bool listed = dynamic_list_bits != 0 && word < dynamic_list_words && ((dynamic_list_bits[word] >> (symbol % 64)) & 1) != 0;
    const bool symbolic_bound = !listed && (symbolic_mode >= 3 || (function && (symbolic_mode == 1 || (symbolic_mode == 2 && !weak))));
    const bool preemptible = library && !local && visible && named && (nowhere || (!symbolic_bound && (symbols->atom[symbol] != 0 || absolute)));
    uint8_t result = BUSTER_EXECUTABLE_RELOCATION_RELATIVE;
    if (scope != BUSTER_EXECUTABLE_SCOPE_STATIC && (shared || preemptible || (nowhere && weak && visible && !tls && named)))
    {
        result = BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC;
    }
    else if (library && tls && symbols->atom[symbol] != 0)
    {
        result = BUSTER_EXECUTABLE_RELOCATION_TPOFF;
    }
    else if (tls || nowhere || shared || absolute)
    {
        result = BUSTER_EXECUTABLE_RELOCATION_NONE;
    }
    return result;
}

// Whether a symbol of a PIE's is defined: in an atom, or absolute. A dynamic one that is (executable_relocation_class)
// is a shared library's preemptible definition, an export with an entry of its own in .dynsym; the others are .dynsym's
// undefined entries.
static bool executable_is_defined(const Link* link, SymbolId symbol)
{
    return link->symbols.atom[symbol] != 0 || link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE;
}

// Whether a dynamic PIE refuses a fixup of `kind` to an absolute symbol: one measured from its field (CALL, PC8 to PC64)
// or from the GOT (GOTOFF64, PLTOFF64), which no load address makes right, since the loader moves the field and the GOT
// and not the symbol. GNU ld and lld refuse them too. They take a CALL and a PLTOFF64 to a shared library's preemptible
// absolute symbol, through its stub; here it has none, since a symbol with a stub is exported at the stub's reference
// (executable_resolve_mixed).
static bool executable_refuses_absolute(uint8_t kind)
{
    return kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 ||
           kind == BUSTER_LINK_FIXUP_PC8 || kind == BUSTER_LINK_FIXUP_PC16 || kind == BUSTER_LINK_FIXUP_GOTOFF64 ||
           kind == BUSTER_LINK_FIXUP_PLTOFF64;
}

// Whether a PIE's symbol is at address 0 wherever the image loads: a weak reference to nothing that isn't dynamic or
// thread-local (relocation class NONE), as hidden ones are, and every one in a static PIE. Its reference is address 0's
// image offset, right for an absolute field, which no relocation then changes, but not for a field measured from where
// it is: the loader moves the field, and not address 0.
static bool executable_is_absolute_zero(const Link* link, SymbolId symbol, uint8_t scope)
{
    const bool weak = (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK;
    return weak && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE && link->symbols.atom[symbol] == 0 && !executable_is_tls(link, symbol) &&
           executable_relocation_class(link, symbol, scope, 0, 0, 0) == BUSTER_EXECUTABLE_RELOCATION_NONE;
}

// Whether the loader writes a class's atoms, so that a dynamic relocation can patch them: those of the RELRO and RW
// segments with bytes. A table of 64 bytes, so that 64 atoms' classes look it up at once.
static const uint8_t executable_written_classes[64] __attribute__((aligned(64))) = {
    [BUSTER_LINK_CLASS_TDATA] = 1,
    [BUSTER_LINK_CLASS_INIT_ARRAY] = 1,
    [BUSTER_LINK_CLASS_FINI_ARRAY] = 1,
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = 1,
    [BUSTER_LINK_CLASS_DATA_RELRO] = 1,
    [BUSTER_LINK_CLASS_DATA] = 1,
};

static bool executable_class_is_written(uint8_t class)
{
    return class < BUSTER_LINK_CLASS_COUNT && executable_written_classes[class] != 0;
}

// Whether a fixup's kind reads its target's GOT slot.
static bool executable_kind_reads_got(uint8_t kind)
{
    return kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_GOTTPOFF ||
           kind == BUSTER_LINK_FIXUP_GOTPC32 || kind == BUSTER_LINK_FIXUP_GOT64 || kind == BUSTER_LINK_FIXUP_GOTPC64 || kind == BUSTER_LINK_FIXUP_GOT32 ||
           kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC;
}

// Whether `target` is the linker's _GLOBAL_OFFSET_TABLE_: its value is the GOT's base, so a GOT form against it
// names the base itself (slot offset 0) and takes no slot of its own (#4948's GOTPC32 and GOTPC64).
static bool executable_is_got_base(const Link* link, SymbolId target)
{
    static const char name[] = "_GLOBAL_OFFSET_TABLE_";
    const NameId symbol_name = link->symbols.name[target];
    return link->symbols.source[target] == BUSTER_LINK_SOURCE_LINKER && symbol_name != 0 &&
           link->names.length[symbol_name] == sizeof(name) - 1 && memcmp(link->names.bytes[symbol_name], name, sizeof(name) - 1) == 0;
}

// A dynamic PIE's filter of the symbols that the image doesn't define (sources NONE, RUNTIME_SHARED and ABSOLUTE: weak
// references to nothing, imports and absolute symbols): a bit per hash of each, BUSTER_EXECUTABLE_FILTER_WORDS 32-bit
// words in two registers, so that 16 fixups' targets are tested at once without a load ("permutes as table lookups" in
// docs/object-writer-and-linker.md). A clear bit means that the image defines the target, so that no fixup to it needs
// a stub or is refused, and an ABS64 to it is RELATIVE. A set bit can be another symbol's (about the share of the 1,024 bits that are
// set: a few hundredths with tens of such symbols), which the exact check tells apart. A static executable's filter of
// its IFUNCs (with the C runtime) has a second hash, its bits in two registers of their own, and takes a target for an
// IFUNC only if both its bits are set: its symbols are the joined members' IFUNCs, more than a PIE's outside the image,
// and one hash took a 46th of a static link's targets for them on the 9700X (39,664 of the 1.81 million that don't read
// a GOT slot, in a link of 37 IFUNCs that 258 of them reach), both hashes 1,613.
#define BUSTER_EXECUTABLE_FILTER_WORDS 32
#define BUSTER_EXECUTABLE_FILTER_MULTIPLIER 0x9e3779b1u
#define BUSTER_EXECUTABLE_FILTER_SECOND_MULTIPLIER 0x85ebca6bu

typedef struct ExecutableFilter ExecutableFilter;
struct ExecutableFilter
{
    __m512i low;
    __m512i high;
    // The second hash's, zeros but for a static executable's IFUNCs.
    __m512i second_low;
    __m512i second_high;
};

static uint32_t executable_filter_bit(uint32_t symbol)
{
    return (symbol * BUSTER_EXECUTABLE_FILTER_MULTIPLIER) >> 22;
}

static uint32_t executable_filter_second_bit(uint32_t symbol)
{
    return (symbol * BUSTER_EXECUTABLE_FILTER_SECOND_MULTIPLIER) >> 22;
}

// Of the targets in `lanes`, those whose bits are set.
static __mmask16 executable_filter_test(const ExecutableFilter* filter, __m512i targets, __mmask16 lanes)
{
    const __m512i bits = _mm512_srli_epi32(_mm512_mullo_epi32(targets, _mm512_set1_epi32((int)BUSTER_EXECUTABLE_FILTER_MULTIPLIER)), 22);
    const __m512i words = _mm512_permutex2var_epi32(filter->low, _mm512_srli_epi32(bits, 5), filter->high);
    const __m512i shifted = _mm512_srlv_epi32(words, _mm512_and_si512(bits, _mm512_set1_epi32(31)));
    return _mm512_mask_test_epi32_mask(lanes, shifted, _mm512_set1_epi32(1));
}

// Of the targets in `lanes`, those whose bits are set by both hashes: a static executable's IFUNC filter's test.
static __mmask16 executable_filter_test_both(const ExecutableFilter* filter, __m512i targets, __mmask16 lanes)
{
    const __mmask16 first = executable_filter_test(filter, targets, lanes);
    const __m512i bits = _mm512_srli_epi32(_mm512_mullo_epi32(targets, _mm512_set1_epi32((int)BUSTER_EXECUTABLE_FILTER_SECOND_MULTIPLIER)), 22);
    const __m512i words = _mm512_permutex2var_epi32(filter->second_low, _mm512_srli_epi32(bits, 5), filter->second_high);
    const __m512i shifted = _mm512_srlv_epi32(words, _mm512_and_si512(bits, _mm512_set1_epi32(31)));
    return _mm512_mask_test_epi32_mask(first, shifted, _mm512_set1_epi32(1));
}

// The lanes' parts of a filter, together: the BUSTER_EXECUTABLE_FILTER_WORDS words from word `first` of each lane's
// part, and with `both`, the second hash's after them.
static ExecutableFilter executable_filter(const ExecutableShared* shared, uint32_t lanes, uint32_t first, bool both)
{
    ExecutableFilter result = {
        .low = _mm512_setzero_si512(),
        .high = _mm512_setzero_si512(),
        .second_low = _mm512_setzero_si512(),
        .second_high = _mm512_setzero_si512(),
    };
    for (uint32_t lane = 0; shared->filters != 0 && lane < lanes; lane += 1)
    {
        const uint32_t* part = shared->filters + shared->filter_words * lane + first;
        result.low = _mm512_or_si512(result.low, _mm512_load_si512(part));
        result.high = _mm512_or_si512(result.high, _mm512_load_si512(part + 16));
        if (both)
        {
            result.second_low = _mm512_or_si512(result.second_low, _mm512_load_si512(part + BUSTER_EXECUTABLE_FILTER_WORDS));
            result.second_high = _mm512_or_si512(result.second_high, _mm512_load_si512(part + BUSTER_EXECUTABLE_FILTER_WORDS + 16));
        }
    }
    return result;
}

static bool executable_bit(const uint64_t* bits, uint64_t index)
{
    return (bits[index / 64] >> (index % 64) & 1) != 0;
}

// Whether an executable's TLSDESC access to `target` relaxes to local-exec, which is executable_patch_other's rule: in a
// dynamic executable every target but an import does, and in a static executable every one (#5579). A weak reference to
// nothing is one of them: its offset from the thread pointer is 0, as a relaxed TLSGD access to it has it.
static bool executable_tlsdesc_relaxes(const ExecutableShared* shared, SymbolId target)
{
    const bool imported = shared->dynamic_bits != 0 && executable_bit(shared->dynamic_bits, target);
    return shared->scope != BUSTER_EXECUTABLE_SCOPE_SHARED && !imported;
}

// What a dynamic symbol, found in this lane's range, adds to its counts: its .dynsym entry, its name's bytes and the
// version an import needs.
static void executable_count_dynamic_symbol(const Link* link, ExecutableShared* shared, uint32_t lane, SymbolId symbol)
{
    const LinkSymbols* symbols = &link->symbols;
    ExecutableDynamicCounts* counts = &shared->dynamic_counts[lane];
    const bool imported = symbols->source[symbol] == BUSTER_LINK_SOURCE_RUNTIME_SHARED || symbols->source[symbol] == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
    const uint16_t version = imported ? symbols->version[symbol] : 0;
    // A canonical PLT entry's symbol is an export in .gnu.hash (#4950, #5553), counted with the exports rather than
    // as one of .dynsym's undefined entries.
    const bool canonical = shared->canonical_bits != 0 && executable_bit(shared->canonical_bits, symbol);
    counts->symbols += canonical ? 0 : 1;
    counts->name_bytes += canonical ? 0 : (uint64_t)link->names.length[symbols->name[symbol]] + 1;
    if (!canonical && version < shared->version_limit)
    {
        shared->versions_used[lane * shared->version_words + version / 64] |= 1ull << (version % 64);
    }
    if (!canonical && version > VER_NDX_GLOBAL && (version >= shared->version_limit || shared->version_numbers[version] == 0) && counts->unknown_version == 0)
    {
        counts->unknown_version = symbol;
    }
}

// A PIE's symbols, 64 at a time over this lane's range of words of the bitsets: the SYMBOLIC, RELATIVE and TPOFF ones
// (executable_relocation_class's), each set of bits a word of its bitset; this lane's part of the filter of the
// symbols the image doesn't define, or that a library may preempt; what the undefined dynamic ones (.dynsym's undefined
// entries: the preemptible definitions are exports) add to its counts, one at a time; and their dynamic indices
// zeroed, which the exports' and the undefined ones' get later (executable_number_exports and executable_resolve). The
// classes are lane masks over the source and flags columns, which link_check makes enough: a symbol of source NONE,
// RUNTIME_SHARED, FOREIGN_SHARED, LINKER or ABSOLUTE has no atom, and every other one an atom; and a TLS symbol is one
// by its type, its atom's class's. Only the words with a candidate for a dynamic symbol read the names (whether it has
// one): in a dynamic PIE, a weak reference to nothing of default visibility, and in a shared library, a global or weak
// symbol of default visibility.
// Fuses executable_mark_ifuncs, executable_mark_symbols, and executable_mark_relaxable into one pass over each lane's
// symbol words: populates IFUNC bits/filter, dynamic/relative/TPOFF bitsets/filter, and relaxable symbol bits.
static void executable_mark_all(Link* link, ExecutableShared* shared, uint32_t lane, bool dynamic)
{
    LinkSymbols* symbols = &link->symbols;
    uint32_t* filter = dynamic ? shared->filters + shared->filter_words * lane : 0;
    if (filter != 0)
    {
        memset(filter, 0, BUSTER_EXECUTABLE_FILTER_WORDS * sizeof(uint32_t));
        memset(shared->versions_used + lane * shared->version_words, 0, shared->version_words * sizeof(uint64_t));
    }
    uint32_t* ifunc_filter = shared->ifuncs ? shared->filters + shared->filter_words * lane + shared->ifunc_filter : 0;
    if (ifunc_filter != 0)
    {
        memset(ifunc_filter, 0, 2 * BUSTER_EXECUTABLE_FILTER_WORDS * sizeof(uint32_t));
    }
    const bool library = dynamic && shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED;
    const __m512i v_ifunc = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_IFUNC);
    const __m512i v_function = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_FUNCTION);
    const __m512i v_tls = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TLS);
    const __m512i v_type_mask = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TYPE);
    const __m512i v_rt_shared = _mm512_set1_epi8(BUSTER_LINK_SOURCE_RUNTIME_SHARED);
    const __m512i v_fg_shared = _mm512_set1_epi8(BUSTER_LINK_SOURCE_FOREIGN_SHARED);
    const __m512i v_none = _mm512_set1_epi8(BUSTER_LINK_SOURCE_NONE);
    const __m512i v_abs = _mm512_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE);
    const __m512i v_linker = _mm512_set1_epi8(BUSTER_LINK_SOURCE_LINKER);
    const __m512i v_bind_mask = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_BINDING);
    const __m512i v_weak = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_WEAK);
    const __m512i v_local = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_LOCAL);
    const __m512i v_vis_mask = _mm512_set1_epi8((char)BUSTER_LINK_SYMBOL_VISIBILITY);
    const __m512i v_default = _mm512_set1_epi8(BUSTER_LINK_SYMBOL_DEFAULT);
    const __m512i v_zero = _mm512_setzero_si512();
    uint64_t marked = 0;
    const Range64 words = lane_range(shared->words_per_lane);
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        const uint64_t first = 64 * word;
        const uint64_t count = symbols->count > first ? symbols->count - first : 0;
        // Symbol 0 is none.
        const __mmask64 valid = (count >= 64 ? ~0ull : (1ull << count) - 1) & (word == 0 ? ~1ull : ~0ull);
        const __m512i flags = _mm512_maskz_loadu_epi8(valid, symbols->flags + first);
        const __m512i source = _mm512_maskz_loadu_epi8(valid, symbols->source + first);
        const __m512i types = _mm512_and_si512(flags, v_type_mask);
        const uint64_t import = _mm512_mask_cmpeq_epi8_mask(valid, source, v_rt_shared) | _mm512_mask_cmpeq_epi8_mask(valid, source, v_fg_shared);
        const uint64_t nowhere = _mm512_mask_cmpeq_epi8_mask(valid, source, v_none);
        const uint64_t absolute = _mm512_mask_cmpeq_epi8_mask(valid, source, v_abs);
        const uint64_t tls = _mm512_cmpeq_epi8_mask(types, v_tls);
        // The GOT base's symbol, which the count's marks for its fixups are taken from again (executable_reduce_got).
        for (uint64_t linker = _mm512_mask_cmpeq_epi8_mask(valid, source, v_linker); linker != 0; linker &= linker - 1)
        {
            const SymbolId symbol = (SymbolId)(first + (uint64_t)__builtin_ctzll(linker));
            if (executable_is_got_base(link, symbol))
            {
                __atomic_store_n(&shared->got_base, symbol, __ATOMIC_RELAXED);
            }
        }
        uint64_t ifuncs = 0;
        if (shared->ifuncs)
        {
            const uint64_t typed = _mm512_mask_cmpeq_epi8_mask(valid, types, v_ifunc);
            for (uint32_t part = 0; typed != 0 && part < 4; part += 1)
            {
                const __mmask16 lanes = (__mmask16)(typed >> (16 * part));
                const __m512i atoms = _mm512_maskz_loadu_epi32(lanes, symbols->atom + first + 16 * part);
                ifuncs |= (uint64_t)_mm512_mask_cmpneq_epi32_mask(lanes, atoms, v_zero) << (16 * part);
            }
            shared->ifunc_bits[word] = ifuncs;
            marked += (uint64_t)__builtin_popcountll(ifuncs);
            for (uint64_t left = ifuncs; left != 0; left &= left - 1)
            {
                const uint32_t symbol = (uint32_t)(first + (uint64_t)__builtin_ctzll(left));
                const uint32_t bit = executable_filter_bit(symbol);
                const uint32_t second = executable_filter_second_bit(symbol);
                ifunc_filter[bit / 32] |= 1u << (bit % 32);
                ifunc_filter[BUSTER_EXECUTABLE_FILTER_WORDS + second / 32] |= 1u << (second % 32);
            }
        }
        uint64_t relative = 0;
        if (dynamic)
        {
            const uint64_t elsewhere = _mm512_mask_cmpeq_epi8_mask(valid, source, v_linker);
            const __m512i binding = _mm512_and_si512(flags, v_bind_mask);
            const uint64_t weak = _mm512_cmpeq_epi8_mask(binding, v_weak);
            const uint64_t local = _mm512_cmpeq_epi8_mask(binding, v_local);
            const uint64_t visible = _mm512_cmpeq_epi8_mask(_mm512_and_si512(flags, v_vis_mask), v_default);
            const uint64_t candidates = shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS ? nowhere & weak & visible & ~tls
                                        : library                                     ? valid & visible & ~local & ~import & ~elsewhere
                                                                                      : 0;
            uint64_t named = 0;
            for (uint32_t part = 0; candidates != 0 && part < 4; part += 1)
            {
                const __mmask16 lanes = (__mmask16)(candidates >> (16 * part));
                const __m512i names = _mm512_maskz_loadu_epi32(lanes, symbols->name + first + 16 * part);
                named |= (uint64_t)_mm512_mask_cmpneq_epi32_mask(lanes, names, v_zero) << (16 * part);
            }
            uint64_t dyn = shared->scope != BUSTER_EXECUTABLE_SCOPE_STATIC ? import | (candidates & named) : 0;
            if (shared->symbolic_mode != 0)
            {
                // -Bsymbolic (#5171) and --dynamic-list (#6639): defined symbols of the asked kind leave the
                // dynamic set unless exempted by `dynamic_list_bits`, matching executable_relocation_class;
                // visibility stays the winner's.
                const uint64_t defined = dyn & ~import & ~nowhere;
                const uint64_t function = _mm512_cmpeq_epi8_mask(types, v_function);
                const uint64_t listed = shared->dynamic_list_bits != 0 && word < shared->dynamic_list_words ? shared->dynamic_list_bits[word] : 0;
                const uint64_t kind_mask = shared->symbolic_mode >= 3 ? ~0ull : shared->symbolic_mode == 1 ? function : function & ~weak;
                dyn &= ~(defined & kind_mask & ~listed);
            }
            relative = valid & ~import & ~tls & ~nowhere & ~absolute & ~dyn;
            const uint64_t tpoff = library ? valid & tls & ~import & ~nowhere & ~absolute & ~elsewhere & ~dyn : 0;
            const uint64_t outside = import | nowhere | absolute | dyn;
            const uint64_t undefined = dyn & (import | nowhere);
            shared->dynamic_bits[word] = dyn;
            shared->relative_bits[word] = relative;
            shared->tpoff_bits[word] = tpoff;
            for (uint64_t left = undefined; left != 0; left &= left - 1)
            {
                executable_count_dynamic_symbol(link, shared, lane, (SymbolId)(first + (uint64_t)__builtin_ctzll(left)));
            }
            for (uint32_t part = 0; part < 4; part += 1)
            {
                const uint64_t from = first + 16 * part;
                const __mmask16 lanes = from < symbols->count ? (__mmask16)(symbols->count - from >= 16 ? 0xffff : (1u << (symbols->count - from)) - 1) : 0;
                _mm512_mask_storeu_epi32(symbols->dynamic_index + from, lanes, v_zero);
            }
            for (uint64_t left = outside; left != 0; left &= left - 1)
            {
                const uint32_t symbol = (uint32_t)(first + (uint64_t)__builtin_ctzll(left));
                const uint32_t bit = executable_filter_bit(symbol);
                filter[bit / 32] |= 1u << (bit % 32);
                if (ifunc_filter != 0)
                {
                    const uint32_t second = executable_filter_second_bit(symbol);
                    ifunc_filter[bit / 32] |= 1u << (bit % 32);
                    ifunc_filter[BUSTER_EXECUTABLE_FILTER_WORDS + second / 32] |= 1u << (second % 32);
                }
            }
        }
        else
        {
            relative = valid & ~import & ~nowhere & ~absolute & ~tls;
        }
        if (!shared->ifuncs)
        {
            const uint64_t ifunc_typed = _mm512_mask_cmpeq_epi8_mask(relative, types, v_ifunc);
            for (uint32_t part = 0; ifunc_typed != 0 && part < 4; part += 1)
            {
                const __mmask16 lanes = (__mmask16)(ifunc_typed >> (16 * part));
                const __m512i atoms = _mm512_maskz_loadu_epi32(lanes, symbols->atom + first + 16 * part);
                ifuncs |= (uint64_t)_mm512_mask_cmpneq_epi32_mask(lanes, atoms, v_zero) << (16 * part);
            }
        }
        shared->relaxable_bits[word] = relative & ~ifuncs;
    }
    if (shared->ifuncs)
    {
        shared->dynamic_counts[lane].ifuncs = marked;
    }
}

// A PIE's fixup that doesn't read a GOT slot and isn't ABS64, whose target the filter says
// may be outside the image. A CALL to a dynamic symbol goes to the symbol's stub, which reads its GOT slot: the stub is
// marked in this lane's bitset, and executable_reduce_got marks its slot. A dynamic PIE's general-dynamic access
// (TLSGD) to a dynamic symbol relaxes to initial-exec, which reads the symbol's GOT slot (a TPOFF64 relocation fills
// it): the slot is marked. Any other kind
// of fixup to a dynamic symbol can't be relocated (lld refuses it too: the code isn't position-independent), and nor
// can a PC32 or PC64 to address 0 (executable_is_absolute_zero) or a CALL, PC32 or PC64 to an absolute symbol
// (executable_refuses_absolute); they are only counted here, and executable_check_relocations reports them. A CALL to
// address 0 is patched, as GNU ld and lld patch it: whatever it reaches, the program can only call it after checking
// that the symbol has an address. Most of the filter's hits are the image's symbols, whose bit in the RELATIVE bitset
// ends the check before their columns are read. A position-dependent executable (ExecutableShared.pie false) refuses
// only what needs the loader there, a fixup of another kind to an import (a copy or a canonical PLT entry, which the
// writer doesn't make): no field moves, so address 0 and an absolute symbol are reached as a static executable reaches
// them, and a PC32, PC64, ABS32 or ABS32S to a weak reference to nothing takes it at address 0, as GNU ld and lld
// resolve it, its bit marked in this lane's row of zero_marks.
static void executable_check_direct(const Link* link, ExecutableShared* shared, uint32_t lane, FixupId fixup, uint64_t* refused)
{
    const SymbolId target = link->fixups.target[fixup];
    const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
    // A TLSDESC_CALL marker (#4944) reaches its symbol's descriptor pair alone: no slot, stub or refusal.
    if (kind != BUSTER_LINK_FIXUP_TLSDESC_CALL && !executable_bit(shared->relative_bits, target))
    {
        const bool call = kind == BUSTER_LINK_FIXUP_CALL;
        const bool relative = kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_PC8 || kind == BUSTER_LINK_FIXUP_PC16;
        const bool dynamic = executable_bit(shared->dynamic_bits, target);
        const bool absolute = link->symbols.source[target] == BUSTER_LINK_SOURCE_ABSOLUTE;
        const bool module_kind = kind == BUSTER_LINK_FIXUP_DTPOFF32 || kind == BUSTER_LINK_FIXUP_DTPOFF64;
        const bool module_offset = shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED && module_kind && link->symbols.atom[target] != 0;
        const bool missing_module_offset = shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED && module_kind && link->symbols.atom[target] == 0;
        // A shared library's count leaves its TLSGD fixups out, and a static PIE has no dynamic symbols. Only a PIE
        // that relaxes its accesses (ExecutableShared.relaxes_tls) takes one to an import: without __tls_get_addr
        // named, the access is refused here, as before #515, rather than once the patch can't relax it.
        const bool initial_exec = dynamic && kind == BUSTER_LINK_FIXUP_TLSGD && shared->relaxes_tls;
        const uint8_t source = link->symbols.source[target];
        const bool import = source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
        const bool addressed = relative || kind == BUSTER_LINK_FIXUP_ABS32 || kind == BUSTER_LINK_FIXUP_ABS32S || kind == BUSTER_LINK_FIXUP_ABS8 ||
                               kind == BUSTER_LINK_FIXUP_ABS16;
        const bool zero = !shared->pie && dynamic && !import && addressed;
        const uint64_t word = lane * shared->words_per_lane + target / 64;
        // A position-dependent executable's address-taken imported function takes a canonical PLT entry, as a
        // call's stub does, and is exported at it (#4950).
        const bool canonical = !shared->pie && addressed && import &&
                               (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
        // A dynamic symbol's stub reads its GOT slot, which executable_reduce_got marks for each stub that stays.
        // A PLTOFF64 fixup names the stub itself (#4948), so it marks one and is not refused for reaching it.
        const bool pltoff = kind == BUSTER_LINK_FIXUP_PLTOFF64;
        const uint64_t bit = dynamic && (call || canonical || pltoff) ? 1ull << (target % 64) : 0;
        if (canonical && shared->canonical_marks != 0)
        {
            shared->canonical_marks[word] |= 1ull << (target % 64);
        }
        shared->got_marks[word] |= initial_exec ? 1ull << (target % 64) : 0;
        shared->stub_marks[word] |= bit;
        if (zero)
        {
            shared->zero_marks[word] |= 1ull << (target % 64);
        }
        const bool loaded = shared->pie || import;
        *refused += (dynamic && !call && !canonical && !pltoff && !module_offset && !initial_exec && loaded) ||
                            (shared->pie && relative && !dynamic && executable_is_absolute_zero(link, target, shared->scope)) ||
                            (shared->pie && absolute && executable_refuses_absolute(kind)) || missing_module_offset
                        ? 1
                        : 0;
    }
}

// Whether an executable's symbol is an IFUNC with a resolver, the code at it: of the type and defined in an atom.
// A weak IFUNC defined nowhere has none, and is address 0, as any weak symbol defined nowhere is (cc -static's links
// leave its GOT slot 0). The bitsets' definition (executable_mark_all); benchmark-executable's relaxation uses it.
static BUSTER_MAYBE_UNUSED bool executable_is_ifunc(const Link* link, SymbolId symbol)
{
    return (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_IFUNC && link->symbols.atom[symbol] != 0;
}

// The fixup that doesn't read a GOT slot of an executable that defines IFUNCs, whose target the filter says
// may be an IFUNC: an IFUNC that such a fixup reaches gets a stub, which calls reach it through, and which
// jumps through a slot of its own after the GOT kinds', which an IRELATIVE relocation fills at startup (or the loader's,
// in a dynamic PIE). A fixup that isn't a call (`canonical`:
// one that takes the address, or the size) makes the stub stand for the IFUNC's address everywhere, as lld's canonical
// PLT entry does, so that &f is the same however it is taken: its GOT slot, if it has one, holds the stub's address. Its
// bit is marked in this lane's bitset of the stubs, and then of those, for an IFUNC by its bit.
static void executable_mark_ifunc_target(const Link* link, ExecutableShared* shared, uint32_t lane, SymbolId target, bool canonical)
{
    const bool ifunc = executable_bit(shared->ifunc_bits, target);
    const uint64_t word = lane * shared->words_per_lane + target / 64;
    const uint64_t bit = ifunc ? 1ull << (target % 64) : 0;
    shared->stub_marks[word] |= bit;
    shared->canonical_marks[word] |= canonical ? bit : 0;
}

// Of a word of the GOT's marks, the IFUNCs' slots that IRELATIVE relocations fill: those of IFUNCs without a stub (one
// with a stub that stands for its address has the stub's address there, as every reference to it has, and one whose
// stub only calls reach reads the stub's slot: executable_reduce_got). From the bitsets.
static uint64_t executable_ifunc_slots(const Link* link, const ExecutableShared* shared, uint64_t word, uint64_t marks)
{
    uint64_t result = 0;
    result = marks & shared->ifunc_bits[word];
    return result & ~shared->stub_marks[word];
}

// A lane's share of the .eh_frame atoms (executable_count_frames): in id order, each atom and its FDEs' count, with
// BUSTER_EXECUTABLE_FRAMES_WALKED for one that the exact walk read, whose FDEs' fixups are then in `marks`, a byte for
// each of the atom's fixups and one more, the walked atoms' bytes one after another. In a link that pools its CIEs, also
// `cies`, the share's, atom after atom, `cie_counts` of each atom's (0 for one whose CIEs aren't pooled), `pieces`, how
// many pieces each atom is.
#define BUSTER_EXECUTABLE_FRAMES_WALKED 0x80000000u

typedef struct ExecutableFrames ExecutableFrames;
struct ExecutableFrames
{
    AtomId* atoms;
    uint32_t* fdes;
    uint8_t* marks;
    ExecutableCie* cies;
    uint8_t* cie_counts;
    uint8_t* pieces;
    uint32_t count;
    uint32_t cie_count;
};

// ---------------------------------------------------------------------------------------------------------------------
// Pooling CIEs
//
// Every object repeats the few CIEs its compiler gives its FDEs. With ExecutableOptions.pool_cies (--dedup-unwind), of
// those that are alike, the same bytes and the same fixups, the first in link order stays and the others go, as lld, mold
// and GNU ld have it, and the FDEs of a CIE that goes point to the one that stays. The link itself isn't changed: what
// each atom loses is the layout's to leave out and the patch's to point past (#5846).
//   - Counting, each lane keeps its share of the .eh_frame atoms' CIEs, whose places both readers know, and interns them
//     by a hash of their bytes and fixups (executable_frame_cies, executable_share_cies). The atoms that must keep all
//     of theirs are marked in `whole`: one that a symbol names a place in, or that a fixup reaches through its section's
//     symbol, whose offsets would no longer be the atom's (executable_frame_symbols, executable_frame_references); and in
//     a position-independent output one with an ABS64, which the loader relocates at the atom's address.
//   - After the count's sync each lane interns the distinct CIEs of the lanes up to its own, in their order, which gives
//     the first of each kind the same id in every lane; and so knows which of its own go, and its atoms' bytes and pieces,
//     which are .eh_frame's counts for the layout (executable_pool_frames). No other lane reads those before the next
//     sync: executable_reduce_got, which follows without one, has the shares' bytes instead (#6628). The count and the
//     placement of the other atoms leave .eh_frame's out: the shares are in id order, as .eh_frame's atoms are, so a
//     lane's start after the lanes' before it.
//   - An atom that loses a CIE is placed as runs of whole records (ExecutableFrameRun, executable_place_frames), each with
//     the address the atom would have if all of it were there: its fields' addresses, and its FDEs' in .eh_frame_hdr, are
//     then the atom's rule as anywhere else. .eh_frame_hdr has as many entries as without pooling.
//   - The patch gives each FDE of such an atom its distance to its CIE's place, which the lane that placed the CIE has
//     left in `places` (executable_point_fdes).
// An atom of more CIEs than the walk's vector holds, or with one whose length isn't a multiple of 4, keeps them, and
// none of the others point to them.

// Interned CIEs: the distinct ones in the order they came, and a hash table of their places plus 1.
typedef struct ExecutableCieSet ExecutableCieSet;
struct ExecutableCieSet
{
    const ExecutableCie** known;
    uint32_t* slots;
    uint32_t mask;
    uint32_t count;
};

// A set with room for `most` CIEs, its table at most half full; its arrays are null if the arena can't hold them.
static ExecutableCieSet executable_cie_set(Arena* arena, uint32_t most)
{
    uint32_t slots = 2;
    while (slots < 2 * (uint64_t)most && slots < 1u << 31)
    {
        slots *= 2;
    }
    ExecutableCieSet result = {
        .known = BUSTER_ARENA_PUSH_ARRAY(arena, const ExecutableCie*, (uint64_t)most + 1),
        .slots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, slots),
        .mask = slots - 1,
    };
    if (result.slots != 0)
    {
        memset(result.slots, 0, (uint64_t)slots * sizeof(*result.slots));
    }
    return result;
}

// Whether two CIEs are alike: the same bytes, and the same fixups at the same places in them. A wide addend compares by
// its value: its place in the link's column is storage.
static bool executable_cie_equal(const Link* link, const ExecutableCie* a, const ExecutableCie* b)
{
    const uint32_t length = a->length;
    const uint8_t* a_bytes = link->atoms.bytes[a->atom] + a->offset;
    const uint8_t* b_bytes = link->atoms.bytes[b->atom] + b->offset;
    bool equal = length == b->length && a->fixup_count == b->fixup_count;
    for (uint32_t at = 0; equal && at < length; at += 64)
    {
        const __mmask64 lanes = _bzhi_u64(~0ull, length - at < 64 ? length - at : 64);
        equal = _mm512_cmpneq_epi8_mask(_mm512_maskz_loadu_epi8(lanes, a_bytes + at), _mm512_maskz_loadu_epi8(lanes, b_bytes + at)) == 0;
    }
    for (uint32_t f = 0; equal && f < a->fixup_count; f += 1)
    {
        const FixupId left = a->fixup + f;
        const FixupId right = b->fixup + f;
        equal = link->fixups.offset[left] - a->offset == link->fixups.offset[right] - b->offset && link->fixups.target[left] == link->fixups.target[right] &&
                (link->fixups.kind[left] & BUSTER_LINK_FIXUP_KIND) == (link->fixups.kind[right] & BUSTER_LINK_FIXUP_KIND) &&
                link_fixup_addend(link, left) == link_fixup_addend(link, right);
    }
    return equal;
}

// A CIE's hash: of its first 64 bytes, all of any compiler's, its length and its fixups' targets.
static uint32_t executable_cie_hash(const Link* link, const ExecutableCie* cie)
{
    const uint32_t first = cie->length < 64 ? cie->length : 64;
    _Alignas(64) uint64_t words[8];
    _mm512_store_si512(words, _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, first), link->atoms.bytes[cie->atom] + cie->offset));
    uint64_t hash = cie->length;
    for (uint32_t w = 0; w < BUSTER_ARRAY_LENGTH(words); w += 1)
    {
        hash = _mm_crc32_u64(hash, words[w]);
    }
    for (uint32_t f = 0; f < cie->fixup_count; f += 1)
    {
        hash = _mm_crc32_u64(hash, link->fixups.target[cie->fixup + f]);
    }
    return (uint32_t)hash;
}

// The place in the set of the CIE like `cie`, which joins it if there is none.
static uint32_t executable_cie_intern(const Link* link, ExecutableCieSet* set, const ExecutableCie* cie)
{
    uint32_t slot = cie->hash & set->mask;
    uint32_t held = set->slots[slot];
    while (held != 0 && (set->known[held - 1]->hash != cie->hash || !executable_cie_equal(link, set->known[held - 1], cie)))
    {
        slot = (slot + 1) & set->mask;
        held = set->slots[slot];
    }
    if (held == 0)
    {
        set->known[set->count] = cie;
        set->count += 1;
        held = set->count;
        set->slots[slot] = held;
    }
    return held - 1;
}

// Marks an atom as one that keeps its CIEs. Lanes may mark the same one.
static void executable_frame_keep(ExecutableFramePool* pool, AtomId atom)
{
    __atomic_store_n(&pool->whole[atom], 1, __ATOMIC_RELAXED);
}

// Adds the CIEs of an atom this lane counted, the last of `frames`, to them: its first record if the vector path read it
// (`plain`), or those the walk left in `cache`. None if one of them can't go, or they are more than those. Returns false
// if the arena has no room for them. Nothing else is pushed on it between two atoms, so that they are one array.
static __attribute__((noinline)) bool executable_frame_cies(const Link* link, ExecutableShared* shared, ExecutableFrames* frames, AtomId atom, bool plain, const ExecutableCieCache* cache,
                                                            Arena* arena)
{
    const uint8_t* bytes = link->atoms.bytes[atom];
    const FixupId begin = link->atoms.fixup_begin[atom];
    const FixupId end = begin + link->atoms.fixup_count[atom];
    uint32_t count = plain ? 1 : cache->walked_count <= BUSTER_EXECUTABLE_EH_FRAME_CIES ? cache->walked_count : 0;
    for (uint32_t c = 0; !plain && c < count; c += 1)
    {
        count = executable_load32(bytes + cache->walked_cies[c]) % 4 == 0 ? count : 0;
    }
    count = plain && executable_load32(bytes) % 4 != 0 ? 0 : count;
    ExecutableCie* cies = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableCie, count);
    const bool room = cies != 0;
    frames->cies = frames->cie_count == 0 ? cies : frames->cies;
    for (uint32_t c = 0; room && c < count; c += 1)
    {
        const uint32_t offset = plain ? 0 : (uint32_t)cache->walked_cies[c];
        const uint32_t length = executable_load32(bytes + offset) + 4;
        // The vector path's atom has no fixup but its FDEs'.
        const FixupId first = plain ? begin : executable_fixup_at(link->fixups.offset, begin, end, offset);
        const FixupId last = plain ? begin : executable_fixup_at(link->fixups.offset, first, end, (uint64_t)offset + length);
        cies[c] = (ExecutableCie){
            .atom = atom,
            .offset = offset,
            .length = length,
            .fixup = first,
            .fixup_count = last - first,
        };
        cies[c].hash = executable_cie_hash(link, &cies[c]);
    }
    if (room)
    {
        frames->cie_counts[frames->count] = (uint8_t)count;
        frames->cie_count += count;
    }
    if (shared->pie && !plain)
    {
        bool relocated = false;
        for (FixupId group = begin; !relocated && group < end; group += 64)
        {
            const __mmask64 lanes = _bzhi_u64(~0ull, end - group < 64 ? end - group : 64);
            const __m512i kinds = _mm512_and_si512(_mm512_maskz_loadu_epi8(lanes, link->fixups.kind + group), _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND));
            relocated = _mm512_mask_cmpeq_epi8_mask(lanes, kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS64)) != 0;
        }
        if (relocated)
        {
            executable_frame_keep(shared->frame_pool, atom);
        }
    }
    return room;
}

// Interns the CIEs of this lane's share, each of which gets the place of the first like it as its id, and leaves the
// distinct ones for the other lanes. Returns false if the arena has no room.
static bool executable_share_cies(const Link* link, ExecutableFrames* frames, ExecutableFrameShare* share, Arena* arena)
{
    ExecutableCieSet set = executable_cie_set(arena, frames->cie_count);
    const bool room = set.known != 0 && set.slots != 0;
    for (uint32_t c = 0; room && c < frames->cie_count; c += 1)
    {
        ExecutableCie* cie = &frames->cies[c];
        const uint32_t before = set.count;
        cie->id = executable_cie_intern(link, &set, cie);
        cie->first = set.count != before;
    }
    uint32_t splits = 0;
    uint64_t bytes = 0;
    for (uint32_t f = 0; room && f < frames->count; f += 1)
    {
        splits += frames->cie_counts[f] > 1 ? frames->cie_counts[f] : 0;
        bytes += link->atoms.size[frames->atoms[f]];
    }
    share->distinct = set.known;
    share->distinct_count = room ? set.count : 0;
    share->atom_count = frames->count;
    share->splits = splits;
    share->bytes = bytes;
    return room;
}

// The lanes of `atoms` that are .eh_frame's, by the bitset `frame_atoms`, atom 1 its first bit; atom 0, none, isn't.
static __mmask16 executable_frame_lanes(const uint64_t* frame_atoms, __mmask16 lanes, __m512i atoms)
{
    const __mmask16 defined = _mm512_mask_test_epi32_mask(lanes, atoms, atoms);
    const __m512i bits = _mm512_sub_epi32(atoms, _mm512_set1_epi32(1));
    const __m512i words = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), defined, _mm512_srli_epi32(bits, 5), frame_atoms, sizeof(uint32_t));
    return _mm512_mask_test_epi32_mask(defined, words, _mm512_sllv_epi32(_mm512_set1_epi32(1), _mm512_and_si512(bits, _mm512_set1_epi32(31))));
}

// This lane's words of the symbols: each .eh_frame atom that one names a place in, or has a size there, keeps its CIEs.
// A section's own symbol is there in any object of an older GNU as, referenced or not: those go in pool->sections, for
// executable_frame_references, unless their atom has no bytes, as crtbeginT.o's in every static link, and so no CIE.
// Returns whether there is one.
static bool executable_frame_symbols(const Link* link, ExecutableFramePool* pool, const uint64_t* frame_atoms, uint64_t words)
{
    const LinkSymbols* symbols = &link->symbols;
    const Range64 range = lane_range(words);
    uint64_t any = 0;
    for (uint64_t word = range.begin; word < range.end; word += 1)
    {
        const uint64_t begin = 64 * word;
        const uint64_t end = symbols->count - begin < 64 ? symbols->count : begin + 64;
        uint64_t sections = 0;
        for (uint64_t first = begin; first < end; first += 16)
        {
            const __mmask16 lanes = executable_block_lanes(first, end);
            for (uint32_t left = executable_frame_lanes(frame_atoms, lanes, _mm512_maskz_loadu_epi32(lanes, symbols->atom + first)); left != 0; left &= left - 1)
            {
                const uint64_t symbol = first + (uint64_t)__builtin_ctz(left);
                const AtomId atom = symbols->atom[symbol];
                const bool section = symbols->name[symbol] == 0 && symbols->value[symbol] == 0 && symbols->size[symbol] == 0;
                if (!section)
                {
                    executable_frame_keep(pool, atom);
                }
                sections |= (uint64_t)(section && link->atoms.size[atom] != 0) << (symbol - begin);
            }
        }
        pool->sections[word] = sections;
        any |= sections;
    }
    return any != 0;
}

// This lane's range of the fixups, in a link with .eh_frame sections' own symbols (pool->sections): each .eh_frame atom
// that a fixup reaches through one keeps its CIEs.
static void executable_frame_references(const Link* link, ExecutableFramePool* pool)
{
    const Range64 range = lane_range(link->fixups.count);
    const uint32_t* target_of = link->fixups.target;
    const uint64_t* sections = pool->sections;
    for (uint64_t first = range.begin; first < range.end; first += 16)
    {
        const __mmask16 lanes = executable_block_lanes(first, range.end);
        const __m512i targets = _mm512_maskz_loadu_epi32(lanes, target_of + first);
        const __m512i words = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, _mm512_srli_epi32(targets, 5), sections, sizeof(uint32_t));
        const __m512i bits = _mm512_sllv_epi32(_mm512_set1_epi32(1), _mm512_and_si512(targets, _mm512_set1_epi32(31)));
        for (uint32_t left = _mm512_mask_test_epi32_mask(lanes, words, bits); left != 0; left &= left - 1)
        {
            executable_frame_keep(pool, link->symbols.atom[target_of[first + (uint64_t)__builtin_ctz(left)]]);
        }
    }
}

// The most pieces a link has whose atoms are a piece each: theirs, and the linker's, the headers, its sections',
// .shstrtab, the section headers and a producer's debug sections' parts.
static uint64_t executable_piece_room(const Link* link, const ExecutableDebugSections* debug)
{
    const uint64_t debug_parts = debug != 0 ? debug->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] : 0;
    return (uint64_t)link->atoms.count + EXECUTABLE_SECTION_COUNT + 3 + debug_parts;
}

// Once every lane has counted: which CIEs of this lane's share go, and from that the share's bytes and pieces, which are
// .eh_frame's of this lane's counts; and lane 0 the arrays that the lanes' placement fills. A lane whose arena is full
// fails in `error` and sets pool->failed, which every lane reads after the next sync.
static void executable_pool_frames(const Link* link, ExecutableShared* shared, ExecutableFrames* frames, uint32_t lane, uint32_t lanes, Arena* arena, ExecutableLaneError* error)
{
    ExecutableFramePool* pool = shared->frame_pool;
    const ExecutableFrameShare* shares = pool->shares;
    uint64_t before = 0;
    uint64_t distinct = 0;
    uint64_t atoms = 0;
    uint64_t splits = 0;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        before += other <= lane ? shares[other].distinct_count : 0;
        distinct += shares[other].distinct_count;
        atoms += shares[other].atom_count;
        splits += shares[other].splits;
    }
    // The ids of the share's distinct CIEs, by their places in it, with bit 31 for one that no lane before has.
    ExecutableCieSet set = executable_cie_set(arena, (uint32_t)before);
    uint32_t* ids = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)shares[lane].distinct_count + 1);
    bool room = set.known != 0 && set.slots != 0 && ids != 0;
    for (uint32_t other = 0; room && other <= lane; other += 1)
    {
        for (uint32_t c = 0; c < shares[other].distinct_count; c += 1)
        {
            const uint32_t known = set.count;
            const uint32_t id = executable_cie_intern(link, &set, shares[other].distinct[c]);
            if (other == lane)
            {
                ids[c] = id | (set.count != known ? 1u << 31 : 0);
            }
        }
    }
    uint64_t bytes = 0;
    uint64_t pieces = 0;
    ExecutableCie* cies = frames->cies;
    for (uint32_t f = 0; room && f < frames->count; f += 1)
    {
        const AtomId atom = frames->atoms[f];
        const uint64_t size = link->atoms.size[atom];
        const bool whole = pool->whole[atom] != 0;
        uint64_t written = 0;
        uint64_t cursor = 0;
        uint32_t runs = 0;
        for (uint32_t c = 0; c < frames->cie_counts[f]; c += 1)
        {
            ExecutableCie* cie = &cies[c];
            const uint32_t id = ids[cie->id];
            cie->first = cie->first && id >> 31 != 0;
            cie->id = id & ~(1u << 31);
            cie->dropped = !whole && !cie->first;
            if (cie->dropped)
            {
                runs += cie->offset != cursor ? 1 : 0;
                written += cie->offset - cursor;
                cursor = (uint64_t)cie->offset + cie->length;
            }
        }
        cies += frames->cie_counts[f];
        runs += cursor != size ? 1 : 0;
        written += size - cursor;
        frames->pieces[f] = (uint8_t)runs;
        bytes += written;
        pieces += runs;
    }
    const uint32_t bucket = executable_bucket(BUSTER_LINK_CLASS_EH_FRAME, 0);
    shared->counts[lane].bytes[bucket] = bytes;
    shared->counts[lane].pieces[bucket] = pieces;
    if (lane == 0)
    {
        pool->places = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, distinct + 1);
        pool->runs = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableFrameRun, atoms + splits + 1);
        room = room && pool->places != 0 && pool->runs != 0;
        if (room && splits != 0)
        {
            // The link's pieces are allocated for one an atom.
            const ExecutableDebugSections* debug = shared->debug_sections;
            shared->pieces = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutablePiece, executable_piece_room(link, debug) + splits);
            room = shared->pieces != 0;
        }
    }
    if (!room)
    {
        executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        __atomic_store_n(&pool->failed, true, __ATOMIC_RELAXED);
    }
}

// The .eh_frame atoms 64 at a time from `group`: a bit each, by a compare of their classes.
static uint64_t executable_frame_atoms(const LinkAtoms* atoms, AtomId group)
{
    const uint64_t left = atoms->count - group;
    const __mmask64 valid = left >= 64 ? ~0ull : (1ull << left) - 1;
    return _mm512_mask_cmpeq_epi8_mask(valid, _mm512_maskz_loadu_epi8(valid, atoms->class + group), _mm512_set1_epi8(BUSTER_LINK_CLASS_EH_FRAME));
}

// Each lane's share of the .eh_frame atoms' FDEs in one scan over the atoms: pass 1 collects the .eh_frame atoms into a
// scratch list and returns immediately when none exist; otherwise pass 2 evaluates each atom assigned to `lane`. In a
// link that pools its CIEs, also the share's CIEs, and this lane's range of the symbols that keep an atom's.
static void executable_count_frames(const Link* link, ExecutableShared* shared, uint32_t lane, uint32_t lanes, ExecutableFrames* frames, Arena* arena, ExecutableLaneError* error)
{
    const LinkAtoms* atoms = &link->atoms;
    ExecutableFramePool* pool = shared->frame_pool;
    uint64_t* frame_atoms = pool != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, atoms->count / 64 + 1) : 0;
    uint64_t total = 0;
    uint64_t atom_count = 0;
    Scratch scratch = { 0 };
    AtomId* found_list = 0;
    bool scratch_ok = pool == 0 || frame_atoms != 0;
    if (pool != 0)
    {
        pool->shares[lane] = (ExecutableFrameShare){ 0 };
    }
    for (AtomId group = 1; scratch_ok && group < atoms->count; group += 64)
    {
        uint64_t found = executable_frame_atoms(atoms, group);
        if (pool != 0)
        {
            frame_atoms[group / 64] = found;
        }
        if (found != 0)
        {
            if (found_list == 0)
            {
                scratch = scratch_begin(arena);
                found_list = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, AtomId, atoms->count);
                scratch_ok = found_list != 0;
            }
            for (; scratch_ok && found != 0; found &= found - 1)
            {
                const AtomId atom = group + (AtomId)__builtin_ctzll(found);
                total += (uint64_t)atoms->fixup_count[atom] + 1;
                found_list[atom_count] = atom;
                atom_count += 1;
            }
        }
    }
    if (!scratch_ok)
    {
        executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        *frames = (ExecutableFrames){ 0 };
        shared->counts[lane].fdes = 0;
    }
    else if (atom_count == 0)
    {
        *frames = (ExecutableFrames){ 0 };
        shared->counts[lane].fdes = 0;
    }
    else
    {
        *frames = (ExecutableFrames){
            .atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, atom_count),
            .fdes = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atom_count),
            // A byte for each fixup of each atom and one more: the total.
            .marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, total + 1),
            .cie_counts = pool != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, atom_count) : 0,
            .pieces = pool != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, atom_count) : 0,
        };
        bool room = frames->atoms != 0 && frames->fdes != 0 && frames->marks != 0 && (pool == 0 || (frames->cie_counts != 0 && frames->pieces != 0));
        if (!room)
        {
            executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        uint64_t before = 0;
        uint64_t fdes = 0;
        uint64_t marks = 0;
        // The CIEs this lane finds indexable, which its later atoms' copies need no parse for.
        ExecutableCieCache cache = { 0 };
        for (uint64_t i = 0; room && i < atom_count; i += 1)
        {
            const AtomId atom = found_list[i];
            const uint64_t cost = (uint64_t)atoms->fixup_count[atom] + 1;
            // The lane whose share of twice the total holds twice the midpoint.
            const uint64_t owner = (2 * before + cost) * lanes / (2 * total);
            before += cost;
            if (owner == lane)
            {
                bool plain = false;
                const uint32_t count = executable_eh_frame(link, atom, frames->marks + marks, &plain, &cache);
                marks += plain ? 0 : (uint64_t)atoms->fixup_count[atom] + 1;
                if (count == UINT32_MAX)
                {
                    if (cache.out_of_memory)
                    {
                        room = false;
                        executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                    }
                    else
                    {
                        const uint64_t size = link->atoms.size[atom];
                        const bool too_large = size > BUSTER_EXECUTABLE_MAX_ATOM_BYTES;
                        executable_lane_fail_detail(error, EXECUTABLE_ERROR_UNWIND,
                                                    too_large ? EXECUTABLE_CAUSE_UNWIND_ATOM_TOO_LARGE : EXECUTABLE_CAUSE_UNWIND_ATOM_MALFORMED, size,
                                                    BUSTER_EXECUTABLE_MAX_ATOM_BYTES, atom, 0, 0);
                    }
                }
                else if (pool != 0 && !executable_frame_cies(link, shared, frames, atom, plain, &cache, arena))
                {
                    room = false;
                    executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                }
                frames->atoms[frames->count] = atom;
                frames->fdes[frames->count] = (count != UINT32_MAX ? count : 0) | (plain ? 0 : BUSTER_EXECUTABLE_FRAMES_WALKED);
                frames->count += 1;
                fdes += count != UINT32_MAX ? count : 0;
            }
        }
        shared->counts[lane].fdes = fdes;
        // An atom refused above, or one past a full arena, leaves its CIEs' count unset: the link fails.
        if (pool != 0 && error->error == EXECUTABLE_ERROR_NONE)
        {
            if (!executable_share_cies(link, frames, &pool->shares[lane], arena))
            {
                executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
            }
            pool->shares[lane].section_symbols = executable_frame_symbols(link, pool, frame_atoms, shared->words_per_lane);
        }
    }
    if (scratch.arena != 0)
    {
        scratch_end(scratch);
    }
}

// A pass's columns of the atoms (ExecutableAtomColumns), for an executable with the C runtime's sections (`crt`) or without.
static ExecutableAtomColumns executable_atom_columns(const LinkAtoms* atoms, const ExecutableShared* shared, bool crt)
{
    return (ExecutableAtomColumns){
        .class = atoms->class,
        .alignment_log2 = atoms->alignment_log2,
        .size = atoms->size,
        .bound = shared->bound,
        .bound_pad = shared->bound_pad,
        .bound_tail = shared->bound_tail,
        .slot_size = shared->slot_sizes,
        .flags = _mm_loadu_si128((const __m128i*)executable_class_flags[crt]),
    };
}

// The lanes of a block of the count's that aren't a plain atom's add (`block` is its first atom): the atoms the layout
// refuses, whose cause this finds; the prioritized ones, whose entries count by array (executable_place_prioritized
// places them); an atom at which its bucket's bytes wrapped; and .init's and .fini's atoms, whose largest alignment
// their section takes. Out of line: few blocks have any, and the calls here would cost the blocks' loop its registers.
static __attribute__((noinline, cold)) void executable_count_others(const LinkAtoms* atoms, ExecutableCounts* counts, bool crt, AtomId block, uint32_t refused, uint32_t prioritized, uint32_t wrapped,
                                                              uint32_t ordered, ExecutableLaneError* error)
{
    for (uint32_t left = refused | prioritized | wrapped | ordered; left != 0; left &= left - 1)
    {
        const uint32_t lane = left & (0 - left);
        const AtomId atom = block + (uint32_t)__builtin_ctz(left);
        const uint8_t class = atoms->class[atom];
        const uint64_t size = atoms->size[atom];
        if ((refused & lane) != 0)
        {
            uint64_t value = 0;
            uint64_t limit = 0;
            const ExecutableCause cause = executable_atom_layout_cause(atoms, atom, crt, &value, &limit);
            executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, cause, value, limit, atom, 0, 0);
        }
        else if ((prioritized & lane) != 0)
        {
            // Entries, which executable_alignment_log2 took: no padding.
            counts->prioritized_bytes[executable_array_index(class)] += size;
            counts->prioritized_pieces[executable_array_index(class)] += executable_in_file(class, size) ? 1 : 0;
        }
        else if ((wrapped & lane) != 0)
        {
            executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, EXECUTABLE_CAUSE_ATOM_TOTAL_TOO_LARGE, UINT64_MAX, BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES, atom, 0, 0);
        }
        else if (atoms->alignment_log2[atom] > counts->ordered_log2[class])
        {
            counts->ordered_log2[class] = atoms->alignment_log2[atom];
        }
    }
}

// Counts this lane's atoms per bucket, and each ordered class's largest alignment, into `counts`, which are zero.
// Failures go to `error`. Out of line: executable_count's pass over the fixups keeps its registers.
static __attribute__((noinline)) void executable_count_atoms(const Link* link, const ExecutableShared* shared, ExecutableCounts* counts, ExecutableLaneError* error)
{
    const LinkAtoms* atoms = &link->atoms;
    // 16 atoms a block (executable_atom_block). One that is a run of one bucket, as a link's atoms sorted by bucket
    // are, adds its padded sizes and pieces at once to the run's, which are in registers: in the counts, each block's
    // add would wait for the last one's store. In any other, each lane adds its own to its bucket's counts, whose
    // lanes are of several buckets (4 to 13 in a block of a link with libc), so few adds wait for one another.
    const bool crt = shared->crt;
    const ExecutableAtomColumns columns = executable_atom_columns(atoms, shared, crt);
    // The atoms whose bytes others count: .eh_frame's, by its frames' shares, in a link that pools its CIEs.
    const __mmask16 pooled = shared->frame_pool != 0 ? 0xffff : 0;
    uint32_t run = 0;
    uint64_t run_bytes = 0;
    uint64_t run_pieces = 0;
    __m128i eh_frame_log2 = _mm_setzero_si128();
    const Range64 atom_range = lane_range(atoms->count - 1);
    const AtomId atom_end = (AtomId)atom_range.end + 1;
    // The range's prioritized atoms, in atom order: entries of an array, which no run has.
    const LinkPriorities* priorities = &link->priorities;
    uint32_t priority = executable_first_priority(priorities, (AtomId)atom_range.begin + 1);
    for (AtomId block = (AtomId)atom_range.begin + 1; block < atom_end; block += 16)
    {
        const AtomId block_end = atom_end - block > 16 ? block + 16 : atom_end;
        const __mmask16 lanes = executable_block_lanes(block, atom_end);
        const ExecutableAtomBlock taken = executable_atom_block(&columns, block, lanes);
        if (taken.uniform)
        {
            if (taken.bucket != run)
            {
                executable_count_run(counts, error, run, run_bytes, run_pieces);
                run = taken.bucket;
                run_bytes = 0;
                run_pieces = 0;
            }
            run_bytes += (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(taken.padded[0], taken.padded[1]));
            run_pieces += (uint64_t)__builtin_popcount(taken.in_file);
        }
        else
        {
            if ((run_bytes | run_pieces) != 0)
            {
                executable_count_run(counts, error, run, run_bytes, run_pieces);
                run_bytes = 0;
                run_pieces = 0;
            }
            const ExecutableAtomLanes mixed = executable_atom_lanes(&columns, &taken, block, lanes);
            uint32_t prioritized = 0;
            for (; priority < priorities->count && priorities->atom[priority] < block_end; priority += 1)
            {
                prioritized |= 1u << (priorities->atom[priority] - block);
            }
            // A bound section's atom starts where its own alignment puts it inside the run — the gaps before and,
            // for the bucket's last one, after it are executable_bound_sections' — and they count with its size.
            __m512i added[2] = { mixed.padded[0], mixed.padded[1] };
            if (taken.marked != 0)
            {
                for (uint32_t half = 0; half < 2; half += 1)
                {
                    const __mmask8 marked = (__mmask8)(taken.marked >> (8 * half));
                    const __m512i before = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(marked, columns.bound_pad + block + 8 * half));
                    const __m512i after = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(marked, columns.bound_tail + block + 8 * half));
                    added[half] = _mm512_add_epi64(added[half], _mm512_add_epi64(before, after));
                }
            }
            uint8_t lane_bucket[16];
            uint64_t lane_added[16];
            _mm_storeu_si128((__m128i*)lane_bucket, mixed.buckets);
            _mm512_storeu_si512(lane_added, added[0]);
            _mm512_storeu_si512(lane_added + 8, added[1]);
            const uint32_t counted = lanes & ~(mixed.refused | prioritized);
            // An atom is bounded before its padding is added, so only a bucket's total can wrap.
            uint32_t wrapped = 0;
            for (uint32_t left = counted & ~(uint32_t)(mixed.eh_frame & pooled); left != 0; left &= left - 1)
            {
                const uint32_t index = (uint32_t)__builtin_ctz(left);
                const uint32_t bucket = lane_bucket[index];
                const uint64_t before = counts->bytes[bucket];
                const uint64_t total = before + lane_added[index];
                wrapped |= (uint32_t)(total < before) << index;
                counts->bytes[bucket] = total;
                counts->pieces[bucket] += (taken.in_file >> index) & 1;
            }
            eh_frame_log2 = _mm_mask_max_epu8(eh_frame_log2, (__mmask16)(mixed.eh_frame & counted), eh_frame_log2, taken.alignments);
            const uint32_t ordered = (uint32_t)(mixed.ordered & ~mixed.eh_frame) & counted;
            if ((mixed.refused | prioritized | wrapped | ordered) != 0)
            {
                executable_count_others(atoms, counts, crt, block, mixed.refused, prioritized, wrapped, ordered, error);
            }
        }
    }
    executable_count_run(counts, error, run, run_bytes, run_pieces);
    counts->ordered_log2[BUSTER_LINK_CLASS_EH_FRAME] = _mm_reduce_max_epu8(eh_frame_log2);
}

// Counts this lane's atoms per bucket (and each ordered class's largest alignment), and marks in its bitset the targets
// of the GOT kinds among its fixups, whose largest addend magnitude it records, but those of the loads and calls that
// may relax (executable_relax_got), which are candidates in a row of their own (relax_marks). For a PIE, after
// executable_mark_symbols, it also counts its ABS64 fixups and its ABS32 and ABS32S ones, and tests the targets of the
// others against `filter`, 16 at a time, sending those it passes to executable_check_direct. In an executable that defines IFUNCs (`ifuncs`), after executable_mark_ifuncs, it tests the
// targets of the fixups that don't read a slot against `ifunc_filter` for the IFUNCs' stubs, telling the calls from the
// others; a PIE tests both kinds of target against `ifunc_filter` alone, which has its symbols outside the image too.
// With the static runtime, and in a dynamic PIE, it counts the TLS accesses. Each 16 targets are loaded once for every
// test. Failures go to `error`.
static void executable_count(Link* link, ExecutableShared* shared, uint32_t lane, bool dynamic, bool ifuncs, const ExecutableFilter* filter,
                             const ExecutableFilter* ifunc_filter, ExecutableLaneError* error)
{
    ExecutableCounts* counts = &shared->counts[lane];
    memset(counts, 0, sizeof(*counts));
    executable_count_atoms(link, shared, counts, error);

    const LinkFixups* fixups = &link->fixups;
    uint64_t* marks = shared->got_marks + lane * shared->words_per_lane;
    memset(marks, 0, shared->words_per_lane * sizeof(*marks));
    // The candidates, whose targets get slots unless they relax.
    uint64_t* candidates = shared->relax_marks + lane * shared->words_per_lane;
    memset(candidates, 0, shared->words_per_lane * sizeof(*candidates));
    uint64_t* tlsgd_marks = shared->tlsgd_marks != 0 ? shared->tlsgd_marks + lane * shared->words_per_lane : 0;
    uint64_t* tlsdesc_marks = shared->tlsdesc_marks != 0 ? shared->tlsdesc_marks + lane * shared->words_per_lane : 0;
    if (tlsgd_marks != 0)
    {
        memset(tlsgd_marks, 0, shared->words_per_lane * sizeof(*tlsgd_marks));
        memset(tlsdesc_marks, 0, shared->words_per_lane * sizeof(*tlsdesc_marks));
    }
    if (dynamic || shared->runtime)
    {
        memset(shared->stub_marks + lane * shared->words_per_lane, 0, shared->words_per_lane * sizeof(uint64_t));
    }
    if (shared->zero_marks != 0)
    {
        memset(shared->zero_marks + lane * shared->words_per_lane, 0, shared->words_per_lane * sizeof(uint64_t));
    }
    if (shared->canonical_marks != 0)
    {
        memset(shared->canonical_marks + lane * shared->words_per_lane, 0, shared->words_per_lane * sizeof(uint64_t));
    }
    // A PIE that defines IFUNCs tests its targets against the IFUNCs' filter alone (executable_mark_symbols put the
    // symbols outside the image in it too).
    const bool combined = dynamic && ifuncs;
    // 64 fixups at a time: a compare of their kinds finds the GOT kinds' (CALL_GOT, LOAD_GOT and GOTPCREL are 2 to 4,
    // and GOTTPOFF), whose targets get their bits one at a time, and the addend column's magnitudes go into a maximum.
    // A CALL_GOT or LOAD_GOT whose addend is -4 relaxes when its target is relaxable, and is only a candidate for a slot:
    // compares of the kinds' bytes (a wide addend's has BUSTER_LINK_FIXUP_WIDE) and of the addends find them.
    // Masked loads stay within the columns.
    const Range64 fixup_range = lane_range(fixups->count - 1);
    const FixupId end = (FixupId)fixup_range.end + 1;
    const bool undefined_relaxed = shared->runtime && shared->relaxed != 0 && !executable_is_defined(link, shared->relaxed);
    __m512i largest = _mm512_setzero_si512();
    uint64_t abs64 = 0;
    uint64_t abs64_dynamic = 0;
    uint64_t absolute32 = 0;
    uint64_t refused = 0;
    uint64_t tls_accesses = 0;
    uint64_t relaxed_calls = 0;
    uint64_t initial_exec = 0;
    uint64_t tlsld_accesses = 0;
    for (FixupId group = (FixupId)fixup_range.begin + 1; group < end; group += 64)
    {
        const uint64_t count = end - group;
        const __mmask64 valid = count >= 64 ? ~0ull : (1ull << count) - 1;
        const __m512i bytes = _mm512_maskz_loadu_epi8(valid, fixups->kind + group);
        const __m512i kinds = _mm512_and_si512(bytes, _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND));
        const __mmask64 slot_reads = _mm512_cmple_epu8_mask(_mm512_sub_epi8(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL_GOT)), _mm512_set1_epi8(2));
        const uint64_t through_got = valid & (slot_reads | _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTTPOFF)) |
                                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPC32)) |
                                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOT64)) |
                                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPC64)) |
                                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOT32)));
        uint64_t minus_four = 0;
        for (uint32_t part = 0; part < 4; part += 1)
        {
            const __mmask16 lanes = (__mmask16)(valid >> (16 * part));
            const __m512i addends = _mm512_maskz_loadu_epi32(lanes, fixups->addend + group + 16 * part);
            largest = _mm512_max_epu32(largest, _mm512_abs_epi32(addends));
            minus_four |= (uint64_t)_mm512_mask_cmpeq_epi32_mask(lanes, addends, _mm512_set1_epi32(-4)) << (16 * part);
        }
        const uint64_t relaxing = through_got & minus_four &
                                  (_mm512_cmpeq_epi8_mask(bytes, _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL_GOT)) |
                                   _mm512_cmpeq_epi8_mask(bytes, _mm512_set1_epi8(BUSTER_LINK_FIXUP_LOAD_GOT)));
        // The fixups to __tls_get_addr, and of them the TLS accesses' calls, which the fixup before each is the access's
        // (executable_relaxed_call's rule; fixup 0, before the first group, is no access): the relaxation consumes those,
        // which read no slot and reach no stub. Other references belong to the loader's function in a dynamic PIE or
        // to the input's definition in a static link. Only an undefined static symbol requires every reference consumed.
        uint64_t to_relaxed = 0;
        __m512i cached_targets[4];
        const __m512i relaxed_target = _mm512_set1_epi32((int)shared->relaxed);
        for (uint32_t part = 0; shared->relaxed != 0 && part < 4; part += 1)
        {
            const __mmask16 lanes = (__mmask16)(valid >> (16 * part));
            const __m512i targets = _mm512_maskz_loadu_epi32(lanes, fixups->target + group + 16 * part);
            cached_targets[part] = targets;
            to_relaxed |= (uint64_t)_mm512_mask_cmpeq_epi32_mask(lanes, targets, relaxed_target) << (16 * part);
        }
        const __m512i previous = _mm512_and_si512(_mm512_maskz_loadu_epi8(to_relaxed != 0 ? valid : 0, fixups->kind + group - 1), _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND));
        const uint64_t consumed = to_relaxed & (_mm512_cmpeq_epi8_mask(previous, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSGD)) |
                                                _mm512_cmpeq_epi8_mask(previous, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSLD)));
        relaxed_calls += (uint64_t)__builtin_popcountll(undefined_relaxed ? to_relaxed : consumed);
        // Their targets get their bits in this lane's row of the candidates, the others' in its marks, one at a time;
        // executable_reduce_got marks the candidates whose targets don't relax, a word of symbols at a time.
        for (uint64_t got = through_got & ~consumed; got != 0; got &= got - 1)
        {
            const uint64_t bit = (uint64_t)__builtin_ctzll(got);
            const SymbolId target = fixups->target[group + (FixupId)bit];
            uint64_t* row = (relaxing >> bit & 1) != 0 ? candidates : marks;
            // _GLOBAL_OFFSET_TABLE_ names the GOT's base itself (slot offset 0), which has no slot (#4948): the
            // reduction clears its bit, rather than each fixup reading its target's source here.
            row[target / 64] |= 1ull << (target % 64);
        }
        // A PIE's ABS64, ABS32 and ABS32S fixups counted, and its direct ones (neither through the GOT nor ABS64) to
        // be tested against the filter of the symbols outside the image; the static runtime's TLS accesses counted by a
        // compare of the kinds, and its direct ones (not through the GOT) to be tested against its IFUNCs' filter, the
        // calls among them told from the others. Each 16 targets are loaded once for every test that takes them: a
        // static PIE takes both. A position-dependent executable's ABS32 and ABS32S need no relocation (its direct
        // fixups' test refuses those to imports), and its ABS64 fixups are tested against the filter too, counting
        // those to dynamic symbols, which executable_check_relocations compares with those executable_classify finds in
        // the atoms the loader writes: only the others, in its text, can be refused.
        uint64_t pie_direct = 0;
        uint64_t fixed_abs64 = 0;
        uint64_t ifunc_direct = 0;
        uint64_t calls = 0;
        if (dynamic)
        {
            const uint64_t abs64_mask = valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS64));
            const uint64_t absolute32_mask =
                valid & (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS32)) | _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS32S)) |
                       _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS8)) | _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_ABS16)));
            abs64 += (uint64_t)__builtin_popcountll(abs64_mask);
            absolute32 += shared->pie ? (uint64_t)__builtin_popcountll(absolute32_mask) : 0;
            pie_direct = valid & ~(through_got | abs64_mask | consumed);
            fixed_abs64 = shared->pie ? 0 : abs64_mask;
        }
        if (shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED)
        {
            // General-dynamic accesses share a pair per symbol, independently of initial-exec's slots. All local-
            // dynamic accesses share one module pair. Only local-exec is impossible in a shared library.
            const uint64_t gd = valid & (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSGD)) |
                                         _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPC32_TLSDESC)));
            const uint64_t ld = valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSLD));
            const uint64_t refused_kinds = valid & (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TPOFF32)) |
                                                    _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TPOFF64)));
            for (uint64_t left = gd; left != 0; left &= left - 1)
            {
                const FixupId at = group + (FixupId)__builtin_ctzll(left);
                const SymbolId target = fixups->target[at];
                uint64_t* row = (fixups->kind[at] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC ? tlsdesc_marks : tlsgd_marks;
                row[target / 64] |= 1ull << (target % 64);
                // A hidden undefined weak TLS symbol has neither an image module nor a dynamic lookup. Giving it
                // this image's module pair would turn an absent definition into an unrelated TLS address. The
                // linker's module base (#5579) is neither dynamic nor absent.
                refused += link->symbols.atom[target] == 0 && !executable_bit(shared->dynamic_bits, target) &&
                                   !executable_is_tls_module_base(link, target)
                               ? 1
                               : 0;
            }
            tlsld_accesses += (uint64_t)__builtin_popcountll(ld);
            pie_direct &= ~(gd | ld);
            refused += (uint64_t)__builtin_popcountll(refused_kinds);
            initial_exec += (uint64_t)__builtin_popcountll(valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTTPOFF)));
        }
        if (shared->tlsgd_marks != 0 && shared->scope != BUSTER_EXECUTABLE_SCOPE_SHARED)
        {
            // A dynamic executable's descriptor pairs (#4944), marked as a shared library's are: unrelaxed, through the
            // loader's resolver. Its TLSGD accesses have none: they relax, as in a link without a descriptor.
            const uint64_t descriptors = valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPC32_TLSDESC));
            for (uint64_t left = descriptors; left != 0; left &= left - 1)
            {
                const SymbolId target = fixups->target[group + (FixupId)__builtin_ctzll(left)];
                tlsdesc_marks[target / 64] |= executable_tlsdesc_relaxes(shared, target) ? 0 : 1ull << (target % 64);
            }
            pie_direct &= ~descriptors;
        }
        // A TLSDESC access with no descriptor pairs relaxes to local-exec in a static executable, and otherwise (a
        // static image without a relocator that processes R_X86_64_TLSDESC) is refused here so the relocation walk
        // reports it (#4944, #5579).
        if (shared->tlsgd_slots == 0)
        {
            const uint64_t desc = valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_GOTPC32_TLSDESC));
            for (uint64_t left = desc; left != 0; left &= left - 1)
            {
                const FixupId at = group + (FixupId)__builtin_ctzll(left);
                const SymbolId target = fixups->target[at];
                refused += executable_tlsdesc_relaxes(shared, target) ? 0 : 1;
            }
        }
        if (shared->relaxes_tls)
        {
            const uint64_t accesses = valid & (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSGD)) |
                                               _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_TLSLD)));
            tls_accesses += (uint64_t)__builtin_popcountll(accesses);
        }
        if (ifuncs)
        {
            ifunc_direct = valid & ~through_got;
            calls = valid & _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(BUSTER_LINK_FIXUP_CALL));
        }
        // The filters' hits are told apart by executable_check_direct and executable_mark_ifunc_target.
        const uint64_t tested = pie_direct | fixed_abs64 | ifunc_direct;
        for (uint32_t part = 0; tested != 0 && part < 4; part += 1)
        {
            const __mmask16 lanes = (__mmask16)(tested >> (16 * part));
            const __m512i targets = shared->relaxed != 0 ? cached_targets[part] : _mm512_maskz_loadu_epi32(lanes, fixups->target + group + 16 * part);
            const __mmask16 pie_lanes = (__mmask16)(pie_direct >> (16 * part));
            const __mmask16 abs64_lanes = (__mmask16)(fixed_abs64 >> (16 * part));
            const __mmask16 outside_lanes = pie_lanes | abs64_lanes;
            const __mmask16 ifunc_lanes = (__mmask16)(ifunc_direct >> (16 * part));
            // A PIE's targets against the IFUNCs' filter alone when it defines IFUNCs, which has the symbols outside the
            // image too (executable_mark_symbols): one test of two hashes for both checks. In a static PIE, with the
            // filter of one hash, a 33rd of the targets hit the bits of its 55 symbols outside the image (49,000 of 1.6
            // million for 180,000 workers on the 9700X), and the count took 2.0 ms where it takes 1.56.
            const uint32_t shared_hits = combined && (outside_lanes | ifunc_lanes) != 0 ? executable_filter_test_both(ifunc_filter, targets, outside_lanes | ifunc_lanes) : 0;
            const uint32_t outside_hits = combined ? shared_hits & outside_lanes : outside_lanes != 0 ? executable_filter_test(filter, targets, outside_lanes) : 0;
            for (uint32_t hits = outside_hits & pie_lanes; hits != 0; hits &= hits - 1)
            {
                executable_check_direct(link, shared, lane, group + 16 * part + (FixupId)__builtin_ctz(hits), &refused);
            }
            for (uint32_t hits = outside_hits & abs64_lanes; hits != 0; hits &= hits - 1)
            {
                const SymbolId target = fixups->target[group + 16 * part + (FixupId)__builtin_ctz(hits)];
                const bool dynamic_target = executable_bit(shared->dynamic_bits, target);
                abs64_dynamic += dynamic_target ? 1 : 0;
                // A position-dependent executable's ABS64 to an imported function takes a canonical PLT entry
                // (#5555): mark its stub and canonical bit as executable_check_direct marks the shorter fields'.
                if (dynamic_target && shared->canonical_bits != 0 && executable_bit(shared->canonical_bits, target))
                {
                    const uint64_t word = lane * shared->words_per_lane + target / 64;
                    const uint64_t bit = 1ull << (target % 64);
                    shared->stub_marks[word] |= bit;
                    if (shared->canonical_marks != 0)
                    {
                        shared->canonical_marks[word] |= bit;
                    }
                }
            }
            const uint32_t ifunc_hits = combined ? shared_hits & ifunc_lanes : ifunc_lanes != 0 ? executable_filter_test_both(ifunc_filter, targets, ifunc_lanes) : 0;
            for (uint32_t hits = ifunc_hits; hits != 0; hits &= hits - 1)
            {
                const uint32_t index = 16 * part + (uint32_t)__builtin_ctz(hits);
                executable_mark_ifunc_target(link, shared, lane, fixups->target[group + index], (calls >> index & 1) == 0);
            }
        }
    }
    // INT32_MIN's absolute value reads as 2^31, unsigned.
    shared->addend_magnitudes[lane] = _mm512_reduce_max_epu32(largest);
    if (shared->relaxes_tls)
    {
        // An undefined static __tls_get_addr gets no slot or stub: every reference must belong to an access. A
        // definition's ordinary references keep their slots, as a dynamic PIE's import does.
        const uint64_t relaxed = undefined_relaxed ? 1ull << (shared->relaxed % 64) : 0;
        marks[shared->relaxed / 64] &= ~relaxed;
        candidates[shared->relaxed / 64] &= ~relaxed;
        if (dynamic)
        {
            shared->stub_marks[lane * shared->words_per_lane + shared->relaxed / 64] &= ~relaxed;
        }
        shared->dynamic_counts[lane].tls_accesses = tls_accesses;
        shared->dynamic_counts[lane].relaxed_calls = relaxed_calls;
    }
    if (dynamic)
    {
        ExecutableDynamicCounts* dynamic_counts = &shared->dynamic_counts[lane];
        dynamic_counts->abs64_fixups = abs64;
        dynamic_counts->abs64_dynamic = abs64_dynamic;
        dynamic_counts->absolute32 = absolute32;
        dynamic_counts->refused = refused;
        dynamic_counts->initial_exec = initial_exec;
        dynamic_counts->tlsld_accesses = tlsld_accesses;
    }
}

// Of a word of the GOT's marks, the symbols whose slots a PIE relocates by class (RELATIVE, SYMBOLIC or TPOFF): from
// the bitsets; none RELATIVE in a position-dependent executable. In
// a PIE that takes IFUNCs, the slots of the IFUNCs without stubs, which IRELATIVE relocations fill
// (executable_ifunc_slots), aren't RELATIVE: an IFUNC with a stub has the stub's address in its slot, which is.
static uint64_t executable_slots_of_class(const Link* link, const ExecutableShared* shared, uint64_t word, uint64_t marks, uint8_t class)
{
    uint64_t result = 0;
    if (class == BUSTER_EXECUTABLE_RELOCATION_RELATIVE && !shared->pie)
    {
        // A position-dependent executable's slots hold the image's addresses as the link has them.
    }
    else
    {
        result = marks & (class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC ? shared->dynamic_bits[word]
                          : class == BUSTER_EXECUTABLE_RELOCATION_TPOFF  ? shared->tpoff_bits[word]
                                                                          : shared->relative_bits[word]);
    }
    const uint64_t irelative = shared->ifuncs && class == BUSTER_EXECUTABLE_RELOCATION_RELATIVE ? executable_ifunc_slots(link, shared, word, marks) : 0;
    return result & ~irelative;
}

// Of a word of the candidates for slots (ExecutableShared.relax_marks), those whose targets don't relax: from the bitset
// of the relaxable symbols. With
// `far_possible` (the counts may put the image past the 32-bit references' reach, so that a GOT kind's target may be
// far), none relaxes before the layout, and each has a slot the far check can fill.
static uint64_t executable_unrelaxed(const Link* link, const ExecutableShared* shared, bool far_possible, uint64_t word, uint64_t candidates)
{
    uint64_t result = 0;
    if (far_possible)
    {
        result = candidates;
    }
    else
    {
        result = candidates & ~shared->relaxable_bits[word];
    }
    return result;
}

// ORs every lane's bitset into lane 0's, over this lane's range of words, and counts the slots there, the candidates
// whose targets don't relax among them (executable_unrelaxed); for a dynamic PIE, the same of the stubs' bitsets, and
// the GOT slots' relocations, RELATIVE, SYMBOLIC and a shared library's TPOFF, the RELATIVE ones .relr.dyn's with RELR;
// in an executable that takes IFUNCs (with the static runtime, or a dynamic PIE), the same of the stubs' bitsets, the
// IFUNCs' stubs among them, the IFUNCs whose stubs only calls reach, whose loads through the GOT read their stubs' slots
// and which then have none of their own, and the IFUNCs' slots, which IRELATIVE relocations fill.
static void executable_reduce_got(const Link* link, ExecutableShared* shared, uint32_t lane, uint32_t lanes)
{
    const Range64 words = lane_range(shared->words_per_lane);
    // Every lane computes the same answer from what no lane writes after the count phase's sync: each keeps its own,
    // rather than all of them writing one shared flag at once. In a link that pools its CIEs .eh_frame's counts aren't
    // that, since each lane may still be writing its own (executable_pool_frames). The atoms' bytes with every CIE, which
    // the shares have had since that sync, stand for them: never fewer than the output's.
    const ExecutableFramePool* pool = shared->frame_pool;
    const uint32_t frames = executable_bucket(BUSTER_LINK_CLASS_EH_FRAME, 0);
    uint64_t total = 0;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        const uint64_t* bytes = shared->counts[other].bytes;
        for (uint32_t bucket = 0; bucket < frames; bucket += 1)
        {
            total += bytes[bucket];
        }
        for (uint32_t bucket = frames + 1; bucket < BUSTER_EXECUTABLE_BUCKETS; bucket += 1)
        {
            total += bytes[bucket];
        }
        total += pool != 0 ? pool->shares[other].bytes : bytes[frames];
    }
    const bool far_possible = total > BUSTER_EXECUTABLE_MAX_ADDRESS - BUSTER_EXECUTABLE_BASE - BUSTER_EXECUTABLE_FAR_SLACK;
    const bool dynamic = shared->dynamic_bits != 0;
    const bool stubbed = dynamic || shared->runtime;
    const bool relr_slots = dynamic && shared->relr;
    uint64_t count = 0;
    uint64_t stubs = 0;
    uint64_t ifunc_stubs = 0;
    uint64_t irelatives = 0;
    uint64_t relative = 0;
    uint64_t symbolic = 0;
    uint64_t tpoff = 0;
    uint64_t tlsgd_pairs = 0;
    uint64_t tlsgd_relocations = 0;
    uint64_t relr_relocations = 0;
    uint64_t relr_words = 0;
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        uint64_t marks = 0;
        uint64_t stub_marks = 0;
        uint64_t candidates = 0;
        uint64_t canonical = 0;
        uint64_t gd = 0;
        uint64_t tlsdesc = 0;
        uint64_t zero = 0;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            marks |= shared->got_marks[other * shared->words_per_lane + word];
            stub_marks |= stubbed ? shared->stub_marks[other * shared->words_per_lane + word] : 0;
            candidates |= shared->relax_marks[other * shared->words_per_lane + word];
            canonical |= shared->canonical_marks != 0 ? shared->canonical_marks[other * shared->words_per_lane + word] : 0;
            gd |= shared->tlsgd_marks != 0 ? shared->tlsgd_marks[other * shared->words_per_lane + word] : 0;
            tlsdesc |= shared->tlsdesc_marks != 0 ? shared->tlsdesc_marks[other * shared->words_per_lane + word] : 0;
            zero |= shared->zero_marks != 0 ? shared->zero_marks[other * shared->words_per_lane + word] : 0;
        }
        const uint64_t got_base = shared->got_base != 0 && shared->got_base / 64 == word ? 1ull << (shared->got_base % 64) : 0;
        marks &= ~got_base;
        candidates &= ~got_base;
        // A weak reference to nothing that a position-dependent executable's field takes at address 0 has no stub (nor its
        // slot, but for a GOT kind's): its calls reach address 0 too, as GNU ld resolves them, so that it has one address
        // however it is taken. A dynamic symbol's stub that stays reads its slot.
        stub_marks &= ~zero;
        if (shared->zero_marks != 0)
        {
            shared->zero_marks[word] = zero;
        }
        marks |= shared->dynamic_bits != 0 ? stub_marks & shared->dynamic_bits[word] : 0;
        marks |= candidates != 0 ? executable_unrelaxed(link, shared, far_possible, word, candidates) : 0;
        // An IFUNC whose stub only calls reach reads the stub's slot through the GOT, as lld's reads its .got.plt entry:
        // nothing takes the stub for the IFUNC's address, so every load through the GOT may get the IFUNC's code, which
        // the stub's slot holds once its IRELATIVE relocation fills it. A dynamic PIE's imports' stubs read their own
        // slots.
        const uint64_t ifunc_word = shared->ifuncs ? shared->ifunc_bits[word] : 0;
        const uint64_t stub_slots = marks & stub_marks & ifunc_word & ~canonical;
        marks &= ~stub_slots;
        if (shared->ifuncs)
        {
            shared->stub_slot_marks[word] = stub_slots;
        }
        shared->got_marks[word] = marks;
        if (shared->canonical_marks != 0)
        {
            shared->canonical_marks[word] = canonical;
        }
        if (shared->tlsgd_marks != 0)
        {
            shared->tlsgd_marks[word] = gd;
            shared->tlsdesc_marks[word] = tlsdesc;
            const uint64_t pairs = (uint64_t)__builtin_popcountll(gd) + (uint64_t)__builtin_popcountll(tlsdesc);
            const uint64_t symbolic_gd = executable_slots_of_class(link, shared, word, gd, BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC);
            tlsgd_pairs += pairs;
            // A TLSDESC pair takes one relocation; a TLSGD pair its DTPMOD64 and, for a dynamic symbol, DTPOFF64 (#4944).
            tlsgd_relocations += pairs + (uint64_t)__builtin_popcountll(symbolic_gd);
        }
        count += (uint64_t)__builtin_popcountll(marks);
        if (stubbed)
        {
            shared->stub_marks[word] = stub_marks;
            stubs += (uint64_t)__builtin_popcountll(stub_marks);
            ifunc_stubs += (uint64_t)__builtin_popcountll(stub_marks & ifunc_word);
        }
        irelatives += shared->ifuncs ? (uint64_t)__builtin_popcountll(executable_ifunc_slots(link, shared, word, marks)) : 0;
        const uint64_t word_relative = dynamic ? (uint64_t)__builtin_popcountll(executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_RELATIVE)) : 0;
        symbolic += dynamic ? (uint64_t)__builtin_popcountll(executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC)) : 0;
        tpoff += dynamic ? (uint64_t)__builtin_popcountll(executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_TPOFF)) : 0;
        // With RELR, a word's RELATIVE slots are .relr.dyn's: the slots of a word's marked symbols are consecutive, at
        // most 64, so they take an address entry and at most one bitmap (executable_got_relr).
        relative += relr_slots ? 0 : word_relative;
        relr_relocations += relr_slots ? word_relative : 0;
        relr_words += relr_slots ? (word_relative >= 1 ? 1 : 0) + (word_relative >= 2 ? 1 : 0) : 0;
    }
    shared->got_counts[lane] = count;
    if (stubbed)
    {
        shared->dynamic_counts[lane].stubs = stubs;
        shared->dynamic_counts[lane].ifunc_stubs = ifunc_stubs;
        shared->dynamic_counts[lane].irelatives = irelatives;
    }
    if (dynamic)
    {
        shared->dynamic_counts[lane].got_relative = relative;
        shared->dynamic_counts[lane].got_symbolic = symbolic;
        shared->dynamic_counts[lane].got_tpoff = tpoff;
        shared->dynamic_counts[lane].tlsgd_pairs = tlsgd_pairs;
        shared->dynamic_counts[lane].tlsgd_relocations = tlsgd_relocations;
        shared->dynamic_counts[lane].got_relr_words = relr_words;
        shared->dynamic_counts[lane].relr_relocations += relr_relocations;
        shared->dynamic_counts[lane].relr_words += relr_words;
    }
}

// RELR (SHT_RELR): a list of 64-bit words, each an even address, whose word the loader relocates, or an odd bitmap
// whose bits 1 to 63 say which of the 63 words after the last address entry's (or the last bitmap's) it relocates
// too. The encoder takes the addresses in increasing order and writes them as lld does: an address entry, then a
// bitmap for each run of 63 words after it while each has a bit set; an address it can't put in the run (beyond an
// empty window, or not a multiple of 8 bytes from it) starts another. With `words` 0, it only counts.
#define BUSTER_EXECUTABLE_RELR_BITS 63
// An atom's RELR words with this bit: it is dense (its fixups are all ABS64 to the image, 8 bytes apart from an even
// offset in an atom aligned to 2 or more), and has no other relocations; with BUSTER_EXECUTABLE_RELR_RELA, it has
// .rela.dyn's. The other bits count its words: an atom's are at most its 8-byte fields, which its size bounds well below
// them.
#define BUSTER_EXECUTABLE_RELR_DENSE (1u << 31)
#define BUSTER_EXECUTABLE_RELR_RELA (1u << 30)
#define BUSTER_EXECUTABLE_RELR_WORDS (BUSTER_EXECUTABLE_RELR_RELA - 1)

typedef struct ExecutableRelr ExecutableRelr;
struct ExecutableRelr
{
    uint64_t* words;
    uint64_t count;
    uint64_t where;
    uint64_t bitmap;
    bool open;
};

static void executable_relr_emit(ExecutableRelr* relr, uint64_t word)
{
    if (relr->words != 0)
    {
        relr->words[relr->count] = word;
    }
    relr->count += 1;
}

static void executable_relr_add(ExecutableRelr* relr, uint64_t address)
{
    bool placed = false;
    while (!placed)
    {
        const uint64_t distance = address - relr->where;
        const bool aligned = relr->open && address >= relr->where && distance % 8 == 0;
        if (aligned && distance < 8 * BUSTER_EXECUTABLE_RELR_BITS)
        {
            relr->bitmap |= 1ull << (distance / 8);
            placed = true;
        }
        else if (aligned && relr->bitmap != 0)
        {
            // Past the window, which has bits: its bitmap, then the next window.
            executable_relr_emit(relr, relr->bitmap << 1 | 1);
            relr->bitmap = 0;
            relr->where += 8 * BUSTER_EXECUTABLE_RELR_BITS;
        }
        else
        {
            if (relr->open && relr->bitmap != 0)
            {
                executable_relr_emit(relr, relr->bitmap << 1 | 1);
            }
            executable_relr_emit(relr, address);
            relr->where = address + 8;
            relr->bitmap = 0;
            relr->open = true;
            placed = true;
        }
    }
}

// Ends a run: its last bitmap, if it has bits.
static void executable_relr_end(ExecutableRelr* relr)
{
    if (relr->open && relr->bitmap != 0)
    {
        executable_relr_emit(relr, relr->bitmap << 1 | 1);
    }
    relr->open = false;
    relr->bitmap = 0;
}

// A dense atom's words, from its first relocation's address and how many it has: an address entry, then the full
// bitmaps and the last, which is what executable_relr_add makes of them.
static uint64_t executable_relr_dense(uint64_t* words, uint64_t address, uint64_t count)
{
    const uint64_t bitmaps = (count - 1 + BUSTER_EXECUTABLE_RELR_BITS - 1) / BUSTER_EXECUTABLE_RELR_BITS;
    if (words != 0)
    {
        words[0] = address;
        for (uint64_t b = 0; b < bitmaps; b += 1)
        {
            const uint64_t left = count - 1 - b * BUSTER_EXECUTABLE_RELR_BITS;
            const uint64_t bits = left < BUSTER_EXECUTABLE_RELR_BITS ? left : BUSTER_EXECUTABLE_RELR_BITS;
            words[1 + b] = ((1ull << bits) - 1) << 1 | 1;
        }
    }
    return 1 + bitmaps;
}

// Whether a RELATIVE relocation at `offset` in an atom aligned to 2^`alignment_log2` can be RELR's: its address is
// even, which before the layout is known only of an atom aligned to 2 or more.
static bool executable_relr_eligible(uint8_t alignment_log2, uint32_t offset)
{
    return alignment_log2 >= 1 && offset % 2 == 0;
}

// The relocation class of an ABS64 fixup's target: RELATIVE for one the image defines and no library preempts
// (link_check refuses ABS64 to a TLS symbol), and the class otherwise: from the bitsets (executable_mark_symbols's).
// `outside` is whether the target may be outside the image or preemptible: a bit of the filter's. In a shared library, the filter takes almost every target, its preemptible definitions. A
// position-dependent executable's field to the image holds its address as the link has it: NONE for RELATIVE.
static uint8_t executable_abs64_class(const Link* link, const ExecutableShared* shared, SymbolId target, uint8_t atom_class, bool outside)
{
    uint8_t result = BUSTER_EXECUTABLE_RELOCATION_RELATIVE;
    if (outside)
    {
        result = executable_bit(shared->dynamic_bits, target)    ? BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC
                 : executable_bit(shared->relative_bits, target) ? BUSTER_EXECUTABLE_RELOCATION_RELATIVE
                 : executable_bit(shared->tpoff_bits, target)    ? BUSTER_EXECUTABLE_RELOCATION_TPOFF
                                                                 : BUSTER_EXECUTABLE_RELOCATION_NONE;
    }
    // A position-dependent executable's canonical PLT entry (#5555) is its stub's address in a non-writable field,
    // a link-time constant; a writable field takes the loader's R_X86_64_64 against the canonical symbol.
    if (shared->canonical_bits != 0 && executable_bit(shared->canonical_bits, target) && !link_class_is_written(atom_class))
    {
        result = BUSTER_EXECUTABLE_RELOCATION_NONE;
    }
    return result == BUSTER_EXECUTABLE_RELOCATION_RELATIVE && !shared->pie ? BUSTER_EXECUTABLE_RELOCATION_NONE : result;
}

// Whether a written atom is dense: every fixup ABS64 to a RELATIVE target, 8 bytes apart from an even first offset, in
// an atom aligned to 2 or more; 16 fixups at a time, the targets that the filter says may be outside the image looked
// up in the RELATIVE bitset (a few hundredths of them, at most).
static bool executable_atom_is_dense(const Link* link, const ExecutableShared* shared, const ExecutableFilter* filter, AtomId atom)
{
    const LinkFixups* fixups = &link->fixups;
    const FixupId begin = link->atoms.fixup_begin[atom];
    const uint32_t count = link->atoms.fixup_count[atom];
    const uint32_t first = count != 0 ? fixups->offset[begin] : 1;
    bool dense = count != 0 && executable_relr_eligible(link->atoms.alignment_log2[atom], first);
    const __m512i steps = _mm512_setr_epi32(0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120);
    for (uint32_t group = 0; dense && group < count; group += 16)
    {
        const __mmask16 lanes = count - group >= 16 ? 0xffff : (__mmask16)((1u << (count - group)) - 1);
        const __m128i kinds = _mm_and_si128(_mm_maskz_loadu_epi8(lanes, fixups->kind + begin + group), _mm_set1_epi8(BUSTER_LINK_FIXUP_KIND));
        const __m512i targets = _mm512_maskz_loadu_epi32(lanes, fixups->target + begin + group);
        const __m512i offsets = _mm512_maskz_loadu_epi32(lanes, fixups->offset + begin + group);
        const __m512i expected = _mm512_add_epi32(_mm512_set1_epi32((int)(first + 8 * group)), steps);
        const bool kinds_abs64 = _mm_mask_cmpneq_epi8_mask(lanes, kinds, _mm_set1_epi8(BUSTER_LINK_FIXUP_ABS64)) == 0;
        const bool spaced = _mm512_mask_cmpneq_epi32_mask(lanes, offsets, expected) == 0;
        bool relative = true;
        for (uint32_t hits = executable_filter_test(filter, targets, lanes); hits != 0; hits &= hits - 1)
        {
            relative = relative && executable_bit(shared->relative_bits, fixups->target[begin + group + (uint32_t)__builtin_ctz(hits)]);
        }
        dense = kinds_abs64 && spaced && relative;
    }
    return dense;
}

// A written atom's ABS64 fixups, one at a time: into `counts`, how many, and how many .rela.dyn and .relr.dyn
// relocate; the RELR words they take. The filter says which targets may be outside the image.
static uint64_t executable_classify_atom(const Link* link, const ExecutableShared* shared, const ExecutableFilter* filter, AtomId atom, ExecutableDynamicCounts* counts)
{
    const LinkFixups* fixups = &link->fixups;
    const FixupId begin = link->atoms.fixup_begin[atom];
    const FixupId atom_end = begin + link->atoms.fixup_count[atom];
    const uint8_t alignment_log2 = link->atoms.alignment_log2[atom];
    const bool text = link->atoms.class[atom] == BUSTER_LINK_CLASS_TEXT;
    ExecutableRelr relr = { 0 };
    for (FixupId group = begin; group < atom_end; group += 16)
    {
        const uint32_t count = atom_end - group < 16 ? (uint32_t)(atom_end - group) : 16;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count);
        const __mmask16 outside_mask = executable_filter_test(filter, _mm512_maskz_loadu_epi32(lanes, fixups->target + group), lanes);
        for (uint32_t k = 0; k < count; k += 1)
        {
            const FixupId fixup = group + k;
            const bool abs64 = (fixups->kind[fixup] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64;
            const SymbolId target = fixups->target[fixup];
            const bool outside = ((outside_mask >> k) & 1) != 0;
            const uint8_t class = abs64 ? executable_abs64_class(link, shared, target, link->atoms.class[atom], outside) : BUSTER_EXECUTABLE_RELOCATION_NONE;
            const bool relative = class == BUSTER_EXECUTABLE_RELOCATION_RELATIVE;
            const bool packed = relative && shared->relr && executable_relr_eligible(alignment_log2, fixups->offset[fixup]);
            counts->abs64_written += abs64 ? 1 : 0;
            counts->abs64_symbolic += class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC ? 1 : 0;
            counts->abs64_relative += relative && !packed ? 1 : 0;
            counts->text_relocations += text && (relative || class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC) ? 1 : 0;
            counts->relr_relocations += packed ? 1 : 0;
            if (packed)
            {
                executable_relr_add(&relr, fixups->offset[fixup]);
            }
        }
    }
    executable_relr_end(&relr);
    return relr.count;
}

// Of the 64 atoms from `first`, those in `valid` that are text atoms: -z notext's ABS64 relocations' home.
static uint64_t executable_text_atoms(const LinkAtoms* atoms, AtomId first, uint64_t valid)
{
    const __m512i classes = _mm512_maskz_loadu_epi8(valid, atoms->class + first);
    return valid & _mm512_cmpeq_epi8_mask(classes, _mm512_set1_epi8(BUSTER_LINK_CLASS_TEXT));
}

// Of the 64 atoms from `first`, those in `valid` that the loader writes: their classes looked up in
// executable_written_classes at once.
static uint64_t executable_written_atoms(const LinkAtoms* atoms, const ExecutableShared* shared, AtomId first, uint64_t valid)
{
    uint64_t result = 0;
    // Every class is below BUSTER_LINK_CLASS_COUNT, so its low 6 bits are its index in the table.
    const __m512i classes = _mm512_maskz_loadu_epi8(valid, atoms->class + first);
    const __m512i written = _mm512_permutexvar_epi8(classes, _mm512_load_si512(executable_written_classes));
    result = _mm512_mask_test_epi8_mask(valid, written, written);
    return result;
}

// A dynamic PIE's ABS64 fixups in this lane's range of the atoms the loader writes (found 64 at a time, with
// executable_written_atoms): how many, how many .rela.dyn relocates (to a dynamic symbol, R_X86_64_64; to the image,
// RELATIVE, when .relr.dyn can't: without RELR, or at an address that may be odd), and each atom's RELR words for the
// rest: an atom's RELATIVE relocations at even addresses encoded from its first one's (executable_relr_add), so that
// their words don't depend on where the layout puts the atom, and the section's size is known before it. A dense atom
// (executable_atom_is_dense, almost every pointer table) takes its counts and words from its fixup count alone.
static void executable_classify(const Link* link, ExecutableShared* shared, const ExecutableFilter* filter, uint32_t lane)
{
    const LinkAtoms* atoms = &link->atoms;
    ExecutableDynamicCounts* counts = &shared->dynamic_counts[lane];
    const Range64 range = lane_range(atoms->count - 1);
    const AtomId end = (AtomId)range.end + 1;
    for (AtomId first = (AtomId)range.begin + 1; first < end; first += 64)
    {
        const uint64_t remaining = end - first;
        const uint64_t valid = remaining >= 64 ? ~0ull : (1ull << remaining) - 1;
        uint64_t selected = executable_written_atoms(atoms, shared, first, valid);
        if (shared->notext)
        {
            selected |= executable_text_atoms(atoms, first, valid);
        }
        for (uint64_t left = selected; left != 0; left &= left - 1)
        {
            const AtomId atom = first + (AtomId)__builtin_ctzll(left);
            const bool dense = shared->relr && executable_class_is_written(atoms->class[atom]) &&
                               executable_atom_is_dense(link, shared, filter, atom);
            const uint32_t count = atoms->fixup_count[atom];
            const uint64_t rela = counts->abs64_relative + counts->abs64_symbolic;
            uint64_t words = 0;
            if (dense)
            {
                words = executable_relr_dense(0, 0, count);
                counts->abs64_written += count;
                counts->relr_relocations += count;
            }
            else
            {
                words = executable_classify_atom(link, shared, filter, atom, counts);
            }
            counts->relr_words += words;
            if (shared->relr)
            {
                const bool has_rela = counts->abs64_relative + counts->abs64_symbolic != rela;
                shared->relr_words[atom] = (uint32_t)words | (dense ? BUSTER_EXECUTABLE_RELR_DENSE : 0) | (has_rela ? BUSTER_EXECUTABLE_RELR_RELA : 0);
            }
        }
    }
}

// Whether a shared library refuses a fixup of `kind` whatever its target: a TPOFF32 or TPOFF64 (local-exec), whose
// offset from the thread pointer a shared library can't know, as lld refuses it with -shared.
static bool executable_shared_refuses(uint8_t kind)
{
    return kind == BUSTER_LINK_FIXUP_TPOFF32 || kind == BUSTER_LINK_FIXUP_TPOFF64;
}

// Whether a PIE can't relocate a fixup of `kind` to `target` in an atom of class `atom_class`: an ABS64
// that needs a relocation outside the atoms the loader writes (a text relocation), an ABS32 or ABS32S that needs one (no load
// address fits it), a fixup of another kind to a dynamic symbol, but for a GOT kind, a CALL, which goes to the symbol's
// stub, and a TLSGD of a dynamic PIE that relaxes its accesses (`relaxes_tls`), which becomes initial-exec, a PC32 or
// PC64 to address 0 (executable_is_absolute_zero), or a CALL, PC32 or PC64 to an absolute symbol
// (executable_refuses_absolute). Every other fixup to an absolute symbol is its value, which needs no relocation. A
// position-dependent executable (ExecutableShared.pie false) refuses only the fixups to an import there (its direct
// fixups' rule, executable_check_direct's): a weak reference to nothing is address 0 in a field the loader doesn't
// relocate (ExecutablePatch.zero_abs64).
static bool executable_is_refused(const Link* link, const ExecutableShared* shared, uint8_t kind, SymbolId target, uint8_t atom_class, ExecutableCause* cause)
{
    const uint8_t scope = shared->scope;
    const bool relaxes_tls = shared->relaxes_tls;
    const bool pie = shared->pie;
    const uint8_t class = executable_relocation_class(link, target, scope, shared->symbolic_mode, shared->dynamic_list_bits, shared->dynamic_list_words);
    const uint8_t source = link->symbols.source[target];
    const bool import = source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
    const bool relocated = pie ? class == BUSTER_EXECUTABLE_RELOCATION_RELATIVE || class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC
                               : class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC && import;
    const bool absolute32 = kind == BUSTER_LINK_FIXUP_ABS32 || kind == BUSTER_LINK_FIXUP_ABS32S;
    const bool absolute_small = kind == BUSTER_LINK_FIXUP_ABS8 || kind == BUSTER_LINK_FIXUP_ABS16;
    // A position-dependent executable's canonical PLT entry for an imported function (#4950): its stub stands
    // for the function, as a call's does, so an address-taken fixup to it is relocated, not refused. Its ABS64
    // fields take that stub's address directly (#5555), a link-time constant needing no text relocation.
    const bool canonical = !pie && scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS && import &&
                           (kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_ABS32 ||
                            kind == BUSTER_LINK_FIXUP_ABS32S || kind == BUSTER_LINK_FIXUP_ABS64) &&
                           (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
    // -z notext's ABS64s in text atoms take dynamic relocations instead (#5034); ABS32s still refuse, as GNU ld's do.
    const bool text = kind == BUSTER_LINK_FIXUP_ABS64 && !shared->notext && !canonical && !executable_class_is_written(atom_class);
    const bool module_kind = kind == BUSTER_LINK_FIXUP_DTPOFF32 || kind == BUSTER_LINK_FIXUP_DTPOFF64;
    const bool dynamic_tls = scope == BUSTER_EXECUTABLE_SCOPE_SHARED && (kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD ||
                                                                       (module_kind && link->symbols.atom[target] != 0));
    // A dynamic PIE's general-dynamic access to an import relaxes to initial-exec through its GOT slot, when the PIE
    // relaxes its accesses (executable_check_direct's rule).
    const bool initial_exec = scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS && kind == BUSTER_LINK_FIXUP_TLSGD && relaxes_tls;
    // A PLTOFF64 names its symbol's stub, as a CALL does (#4948). PC8 and PC16 (#5030) are direct as PC32 is: to a
    // symbol that nothing preempts the distance is load-invariant, and to a dynamic one no relocation patches the field.
    const bool direct = !executable_kind_reads_got(kind) && kind != BUSTER_LINK_FIXUP_ABS64 && kind != BUSTER_LINK_FIXUP_CALL && kind != BUSTER_LINK_FIXUP_PLTOFF64 &&
                        kind != BUSTER_LINK_FIXUP_TLSDESC_CALL && !dynamic_tls && !initial_exec && !canonical;
    const bool relative = kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_PC8 || kind == BUSTER_LINK_FIXUP_PC16;
    const bool absolute = link->symbols.source[target] == BUSTER_LINK_SOURCE_ABSOLUTE;
    const bool missing_tls_pair = scope == BUSTER_EXECUTABLE_SCOPE_SHARED && (kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC) &&
                                  link->symbols.atom[target] == 0 && class != BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC &&
                                  !executable_is_tls_module_base(link, target);
    const bool dynamic_direct = direct && class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC && (pie || import);
    const bool zero = pie && relative && executable_is_absolute_zero(link, target, scope);
    const bool absolute_refused = pie && absolute && executable_refuses_absolute(kind);
    // A TLSDESC access with no descriptor pairs allocated relaxes to local-exec unless its target is an import, which
    // cannot be relocated then (#4944, #5579).
    const bool tlsdesc_unpaired = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC && shared->tlsgd_slots == 0 &&
                                  !executable_tlsdesc_relaxes(shared, target);
    const bool refused = (relocated && (text || (absolute32 && !canonical) || absolute_small)) || dynamic_direct || tlsdesc_unpaired || zero || absolute_refused || missing_tls_pair ||
                         (scope == BUSTER_EXECUTABLE_SCOPE_SHARED && (executable_shared_refuses(kind) || (module_kind && link->symbols.atom[target] == 0)));
    *cause = !refused                          ? EXECUTABLE_CAUSE_NONE :
             text                              ? EXECUTABLE_CAUSE_RELOCATION_TEXT :
             relocated && absolute_small       ? EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE_SMALL :
             relocated && absolute32           ? EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE32 :
             dynamic_direct || tlsdesc_unpaired ? EXECUTABLE_CAUSE_RELOCATION_DYNAMIC :
             zero                              ? EXECUTABLE_CAUSE_RELOCATION_ZERO :
             absolute_refused                  ? EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE : EXECUTABLE_CAUSE_RELOCATION_SHARED;
    return refused;
}

// A PIE's fixups that it can't relocate (executable_is_refused), which the lanes' counts point to and lane 0
// finds, the exact path for what is rare: the smallest goes to `error`. A PIE's walk is wanted when an ABS64 is outside
// the atoms the loader writes, or an ABS32 or ABS32S is anywhere; a position-dependent executable's when an ABS64 to a
// dynamic symbol is outside them. Either's when a direct fixup was refused.
static void executable_check_relocations(const Link* link, const ExecutableShared* shared, uint32_t lanes, ExecutableLaneError* error)
{
    uint64_t abs64 = 0;
    uint64_t written = 0;
    uint64_t abs64_dynamic = 0;
    uint64_t symbolic = 0;
    uint64_t absolute32 = 0;
    uint64_t refused = 0;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        abs64 += shared->dynamic_counts[lane].abs64_fixups;
        written += shared->dynamic_counts[lane].abs64_written;
        abs64_dynamic += shared->dynamic_counts[lane].abs64_dynamic;
        symbolic += shared->dynamic_counts[lane].abs64_symbolic;
        absolute32 += shared->dynamic_counts[lane].absolute32;
        refused += shared->dynamic_counts[lane].refused;
    }
    const bool text = shared->pie ? abs64 != written : abs64_dynamic != symbolic;
    const LinkAtoms* atoms = &link->atoms;
    const LinkFixups* fixups = &link->fixups;
    FixupId failed = 0;
    AtomId failed_atom = 0;
    SymbolId failed_symbol = 0;
    ExecutableCause cause = EXECUTABLE_CAUSE_NONE;
    for (AtomId atom = 1; (text || absolute32 != 0 || refused != 0) && atom < atoms->count; atom += 1)
    {
        const FixupId begin = atoms->fixup_begin[atom];
        for (FixupId fixup = begin; fixup < begin + atoms->fixup_count[atom]; fixup += 1)
        {
            const uint8_t kind = fixups->kind[fixup] & BUSTER_LINK_FIXUP_KIND;
            const bool smaller = failed == 0 || fixup < failed;
            ExecutableCause current = EXECUTABLE_CAUSE_NONE;
            const SymbolId target = fixups->target[fixup];
            const bool refused_here = executable_is_refused(link, shared, kind, target, atoms->class[atom], &current);
            if (smaller && refused_here)
            {
                failed = fixup;
                failed_atom = atom;
                failed_symbol = target;
                cause = current;
            }
        }
    }
    if (failed != 0)
    {
        executable_lane_fail_detail(error, EXECUTABLE_ERROR_RELOCATION, cause, 0, 0, failed_atom, failed_symbol, failed);
    }
    else if (refused != 0)
    {
        // The counts refuse no fixup that this walk accepts. If the two ever disagree, the link fails, without a name,
        // rather than writing a field that nothing relocates (#5885).
        executable_lane_fail_detail(error, EXECUTABLE_ERROR_RELOCATION, EXECUTABLE_CAUSE_RELOCATION_UNNAMED, refused, 0, 0, 0, 0);
    }
}

// .dynamic's entries, in lld's order: DT_NEEDED (a dynamic PIE's and a shared library's), DT_SONAME (a shared
// library's, with one), DT_BIND_NOW with DT_FLAGS's DF_BIND_NOW and a PIE's DT_FLAGS_1's DF_1_NOW for `-z now`
// (#4908; DT_FLAGS also a shared library's DF_STATIC_TLS with initial-exec accesses and DF_ORIGIN for `-z origin`,
// whose DF_1_ORIGIN also brings DT_FLAGS_1 to a shared library, #5034), DT_FLAGS_1 (a PIE's) and
// DT_DEBUG (an executable's), the relocations' (.rela.dyn's, a static PIE's IRELATIVE ones among them, then .relr.dyn's), the
// symbols' and strings', DT_GNU_HASH, the init and fini arrays', DT_INIT and DT_FINI, the versions', and DT_NULL. With
// `entries` 0, only how many; otherwise their values from the layout, and DT_INIT's and DT_FINI's addresses.
#define BUSTER_EXECUTABLE_MAX_DYNAMIC_ENTRIES 34

static uint32_t executable_dynamic_entries(const ExecutableLayout* layout, const ExecutableDynamicTotals* totals, uint64_t init, uint64_t fini, Elf64_Dyn* entries)
{
    const ExecutableSectionLayout* sections = layout != 0 ? layout->sections : 0;
    const uint64_t base = layout != 0 ? layout->base : 0;
    const uint64_t relocations = totals->got_relative + totals->got_symbolic + totals->got_tpoff + totals->abs64_relative + totals->abs64_symbolic + totals->irelatives +
                                 totals->tlsgd_relocations + (totals->tlsld ? 1 : 0) + totals->copies;
    const uint64_t relative = totals->got_relative + totals->abs64_relative;
    const uint64_t rela = sections != 0 ? base + sections[EXECUTABLE_SECTION_RELA_DYN].address : 0;
    const uint64_t relr = sections != 0 ? base + sections[EXECUTABLE_SECTION_RELR_DYN].address : 0;
    const uint64_t dynsym = sections != 0 ? base + sections[EXECUTABLE_SECTION_DYNSYM].address : 0;
    const uint64_t dynstr = sections != 0 ? base + sections[EXECUTABLE_SECTION_DYNSTR].address : 0;
    const uint64_t gnu_hash = sections != 0 ? base + sections[EXECUTABLE_SECTION_GNU_HASH].address : 0;
    const uint64_t hash_address = sections != 0 ? base + sections[EXECUTABLE_SECTION_HASH].address : 0;
    const uint64_t versym = sections != 0 ? base + sections[EXECUTABLE_SECTION_VERSYM].address : 0;
    const uint64_t verneed = sections != 0 ? base + sections[EXECUTABLE_SECTION_VERNEED].address : 0;
    const ExecutableSectionLayout* preinit_array = sections != 0 ? &sections[EXECUTABLE_SECTION_PREINIT_ARRAY] : 0;
    const uint64_t verdef = sections != 0 ? base + sections[EXECUTABLE_SECTION_VERDEF].address : 0;
    const ExecutableSectionLayout* init_array = sections != 0 ? &sections[EXECUTABLE_SECTION_INIT_ARRAY] : 0;
    const ExecutableSectionLayout* fini_array = sections != 0 ? &sections[EXECUTABLE_SECTION_FINI_ARRAY] : 0;
    const Elf64_Dyn all[BUSTER_EXECUTABLE_MAX_DYNAMIC_ENTRIES] = {
        { .d_tag = totals->soname_name != 0 ? DT_SONAME : DT_NULL, .d_un.d_val = totals->soname_name },
        { .d_tag = totals->runpath_name != 0 ? (totals->old_dtags ? DT_RPATH : DT_RUNPATH) : DT_NULL, .d_un.d_val = totals->runpath_name },
        { .d_tag = totals->bind_now ? DT_BIND_NOW : DT_NULL, .d_un.d_val = 0 },
        { .d_tag = totals->static_tls || totals->bind_now || totals->textrel || totals->origin || totals->symbolic == 3 ? DT_FLAGS : DT_NULL,
          .d_un.d_val = (totals->static_tls ? DF_STATIC_TLS : 0) | (totals->bind_now ? DF_BIND_NOW : 0) |
                        (totals->textrel ? DF_TEXTREL : 0) | (totals->origin ? DF_ORIGIN : 0) | (totals->symbolic == 3 ? DF_SYMBOLIC : 0) },
        { .d_tag = totals->symbolic == 3 ? DT_SYMBOLIC : DT_NULL, .d_un.d_val = 0 },
        { .d_tag = totals->textrel ? DT_TEXTREL : DT_NULL, .d_un.d_val = 0 },
        { .d_tag = totals->flags_1 != 0 || totals->pie ? DT_FLAGS_1 : DT_NULL,
          .d_un.d_val = totals->flags_1 | (totals->pie ? DF_1_PIE | (totals->bind_now ? DF_1_NOW : 0) : 0) },
        { .d_tag = totals->shared ? DT_NULL : DT_DEBUG, .d_un.d_val = 0 },
        { .d_tag = relocations != 0 ? DT_RELA : DT_NULL, .d_un.d_ptr = rela },
        { .d_tag = relocations != 0 ? DT_RELASZ : DT_NULL, .d_un.d_val = relocations * sizeof(Elf64_Rela) },
        { .d_tag = relocations != 0 ? DT_RELAENT : DT_NULL, .d_un.d_val = sizeof(Elf64_Rela) },
        { .d_tag = relative != 0 ? DT_RELACOUNT : DT_NULL, .d_un.d_val = relative },
        { .d_tag = totals->relr_words != 0 ? DT_RELR : DT_NULL, .d_un.d_ptr = relr },
        { .d_tag = totals->relr_words != 0 ? DT_RELRSZ : DT_NULL, .d_un.d_val = totals->relr_words * sizeof(uint64_t) },
        { .d_tag = totals->relr_words != 0 ? DT_RELRENT : DT_NULL, .d_un.d_val = sizeof(uint64_t) },
        { .d_tag = DT_SYMTAB, .d_un.d_ptr = dynsym },
        { .d_tag = DT_SYMENT, .d_un.d_val = sizeof(Elf64_Sym) },
        { .d_tag = DT_STRTAB, .d_un.d_ptr = dynstr },
        { .d_tag = DT_STRSZ, .d_un.d_val = totals->linker_bytes[EXECUTABLE_SECTION_DYNSTR] },
        { .d_tag = totals->has_hash ? DT_HASH : DT_NULL, .d_un.d_ptr = hash_address },
        { .d_tag = totals->has_gnu_hash ? DT_GNU_HASH : DT_NULL, .d_un.d_ptr = gnu_hash },
        { .d_tag = totals->has_preinit_array ? DT_PREINIT_ARRAY : DT_NULL, .d_un.d_ptr = preinit_array != 0 ? base + preinit_array->address : 0 },
        { .d_tag = totals->has_preinit_array ? DT_PREINIT_ARRAYSZ : DT_NULL, .d_un.d_val = preinit_array != 0 ? preinit_array->size : 0 },
        { .d_tag = totals->has_init_array ? DT_INIT_ARRAY : DT_NULL, .d_un.d_ptr = init_array != 0 ? base + init_array->address : 0 },
        { .d_tag = totals->has_init_array ? DT_INIT_ARRAYSZ : DT_NULL, .d_un.d_val = init_array != 0 ? init_array->size : 0 },
        { .d_tag = totals->has_fini_array ? DT_FINI_ARRAY : DT_NULL, .d_un.d_ptr = fini_array != 0 ? base + fini_array->address : 0 },
        { .d_tag = totals->has_fini_array ? DT_FINI_ARRAYSZ : DT_NULL, .d_un.d_val = fini_array != 0 ? fini_array->size : 0 },
        { .d_tag = totals->has_init ? DT_INIT : DT_NULL, .d_un.d_ptr = init },
        { .d_tag = totals->has_fini ? DT_FINI : DT_NULL, .d_un.d_ptr = fini },
        { .d_tag = totals->versions != 0 || totals->version_defs != 0 ? DT_VERSYM : DT_NULL, .d_un.d_ptr = versym },
        { .d_tag = totals->versions != 0 ? DT_VERNEED : DT_NULL, .d_un.d_ptr = verneed },
        { .d_tag = totals->versions != 0 ? DT_VERNEEDNUM : DT_NULL, .d_un.d_val = totals->verneed_files },
        { .d_tag = totals->version_defs != 0 ? DT_VERDEF : DT_NULL, .d_un.d_ptr = verdef },
        { .d_tag = totals->version_defs != 0 ? DT_VERDEFNUM : DT_NULL, .d_un.d_val = totals->version_defs },
    };
    // The entries that apply, in order, then DT_NULL.
    uint32_t count = 0;
    for (uint32_t l = 0; l < totals->library_count; l += 1)
    {
        if (totals->needed_names[l] != 0)
        {
            if (entries != 0)
            {
                entries[count] = (Elf64_Dyn){ .d_tag = DT_NEEDED, .d_un.d_val = totals->needed_names[l] };
            }
            count += 1;
        }
    }
    for (uint32_t i = 0; i < BUSTER_EXECUTABLE_MAX_DYNAMIC_ENTRIES; i += 1)
    {
        if (all[i].d_tag != DT_NULL && entries != 0)
        {
            entries[count] = all[i];
        }
        count += all[i].d_tag != DT_NULL ? 1 : 0;
    }
    if (entries != 0)
    {
        entries[count] = (Elf64_Dyn){ .d_tag = DT_NULL };
    }
    return count + 1;
}

// The GNU hash of a name (.gnu.hash's): h = h * 33 + c from 5381, per byte.
// The SysV hash (elf_hash): the .hash table's chains, over the same dynsym indices .gnu.hash's buckets use.
static uint32_t executable_sysv_hash(const uint8_t* bytes, uint64_t length)
{
    uint32_t result = 0;
    for (uint64_t at = 0; at < length; at += 1)
    {
        const uint32_t high = (result >> 24) & 0xf0;
        result = (result << 4) + bytes[at];
        if (high != 0)
        {
            result ^= high >> 24;
        }
        result &= ~high;
    }
    return result;
}

static uint32_t executable_gnu_hash(const uint8_t* bytes, uint64_t length)
{
    uint32_t hash = 5381;
    for (uint64_t i = 0; i < length; i += 1)
    {
        hash = hash * 33 + bytes[i];
    }
    return hash;
}

// .gnu.hash's buckets for `exports` exports: one per four, at least one, as lld sizes them.
static uint32_t executable_gnu_hash_buckets(uint64_t exports)
{
    return exports / 4 > 1 ? (uint32_t)(exports / 4) : 1;
}

// The exports' passes (a PIE's ExecutableDynamic.exports): scalar, a name at a time, and data-parallel over the lanes,
// each its range of the exports and of .gnu.hash's buckets, in three phases. The files that every lane count writes
// compare them, as an exact twin would.
//
// In the count's phase: this lane's exports' GNU hashes, its count of them in each bucket, and its names' bytes with
// their NULs.
static void executable_hash_exports(const Link* link, ExecutableShared* shared, const ExecutableDynamic* dynamic, uint32_t lane)
{
    const uint32_t buckets = shared->buckets;
    uint32_t* counts = shared->bucket_counts + (uint64_t)lane * buckets;
    memset(counts, 0, (uint64_t)buckets * sizeof(uint32_t));
    const Range64 range = lane_range(dynamic->export_count);
    uint64_t bytes = 0;
    ExecutableDynamicCounts* dynamic_counts = &shared->dynamic_counts[lane];
    for (uint64_t e = range.begin; e < range.end; e += 1)
    {
        const NameId name = link->symbols.name[dynamic->exports[e]];
        const uint32_t hash = executable_gnu_hash(link->names.bytes[name], link->names.length[name]);
        shared->export_hashes[e] = hash;
        counts[hash % buckets] += 1;
        bytes += (uint64_t)link->names.length[name] + 1;
        // A copy's version is needed as an import's is (executable_count_dynamic_symbol); a hidden
        // version's bit (#5025) names its definition, not a need.
        const uint16_t version = dynamic->export_versions != 0 ? dynamic->export_versions[e] : 0;
        const uint16_t ndx = (uint16_t)(version & 0x7fff);
        if (ndx < shared->version_limit)
        {
            shared->versions_used[lane * shared->version_words + ndx / 64] |= 1ull << (ndx % 64);
        }
        if (ndx > VER_NDX_GLOBAL && (ndx >= shared->version_limit || shared->version_numbers[ndx] == 0) && dynamic_counts->unknown_version == 0)
        {
            dynamic_counts->unknown_version = dynamic->exports[e];
        }
    }
    shared->export_name_bytes[lane] = bytes;
}

// In the layout's phase: this lane's exports placed in .dynsym's order, lld's (by bucket, each bucket's in
// ExecutableDynamic.exports' order), from every lane's counts: an export's place is its bucket's first, past the lanes'
// before this one in it and this lane's before it, and its dynamic index follows the `undefined` entries. Before any
// lane writes a relocation against one: a shared library's preemptible definitions get GLOB_DAT and R_X86_64_64
// relocations (executable_dynamic_relocations). This lane writes its range of the buckets' first places, and the last
// lane the end. False if this lane's scratch arena can't hold its places by bucket.
static bool executable_place_exports(Link* link, ExecutableShared* shared, const ExecutableDynamic* dynamic, uint64_t undefined, uint32_t lane, uint32_t lanes,
                                     Arena* arena)
{
    const uint32_t buckets = shared->buckets;
    const uint64_t length = arena->length;
    uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, buckets);
    const bool result = next != 0;
    const Range64 bucket_range = lane_range(buckets);
    uint32_t place = 0;
    for (uint32_t b = 0; result && b < buckets; b += 1)
    {
        uint32_t before = 0;
        uint32_t total = 0;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            const uint32_t count = shared->bucket_counts[(uint64_t)other * buckets + b];
            before += other < lane ? count : 0;
            total += count;
        }
        next[b] = place + before;
        if (b >= bucket_range.begin && b < bucket_range.end)
        {
            shared->bucket_starts[b] = place;
        }
        place += total;
    }
    if (result && lane == lanes - 1)
    {
        shared->bucket_starts[buckets] = place;
    }
    const Range64 range = lane_range(dynamic->export_count);
    for (uint64_t e = range.begin; result && e < range.end; e += 1)
    {
        const uint32_t b = shared->export_hashes[e] % buckets;
        const uint32_t at = next[b];
        next[b] = at + 1;
        shared->export_places[e] = at;
        link->symbols.dynamic_index[dynamic->exports[e]] = (uint32_t)(1 + undefined + at);
    }
    arena_pop_to(arena, length);
    return result;
}

// A PIE's totals, the same on every lane, from the lanes' counts: what its sections hold, and their sizes for the
// layout. .gnu.hash has a bucket per four exports, at least one, and a Bloom filter of 12 bits per export in the next
// power of two of 64-bit words above them, as lld sizes them. A static PIE (with the static runtime) has no interpreter,
// library, versions or exports. A PIE that takes IFUNCs has its IRELATIVE relocations in .rela.dyn: one for each of its
// IFUNCs' stubs' slots and for each IFUNC's GOT slot without one.
static void executable_dynamic_totals(const Link* link, const ExecutableShared* shared, const ExecutableDynamic* dynamic, uint32_t lanes, uint64_t* library_data, ExecutableDynamicTotals* totals)
{
    *totals = (ExecutableDynamicTotals){
        .needed_names = library_data,
        .library_count = dynamic->library_count,
        .library_versions = library_data + dynamic->library_count,
    };
    memset(library_data, 0, 2 * (uint64_t)dynamic->library_count * sizeof(uint64_t));
    uint64_t name_bytes = 0;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        const ExecutableDynamicCounts* counts = &shared->dynamic_counts[lane];
        totals->stubs += counts->stubs;
        totals->ifunc_stubs += counts->ifunc_stubs;
        totals->undefined += counts->symbols;
        name_bytes += counts->name_bytes;
        totals->got_relative += counts->got_relative;
        totals->got_symbolic += counts->got_symbolic;
        totals->got_tpoff += counts->got_tpoff;
        totals->tlsgd_pairs += counts->tlsgd_pairs;
        totals->tlsgd_relocations += counts->tlsgd_relocations;
        totals->tlsld = totals->tlsld || counts->tlsld_accesses != 0;
        totals->static_tls = totals->static_tls || (dynamic->shared && counts->initial_exec != 0);
        totals->abs64_relative += counts->abs64_relative;
        totals->abs64_symbolic += counts->abs64_symbolic;
        totals->relr_relocations += counts->relr_relocations;
        totals->relr_words += counts->relr_words;
        totals->textrel = totals->textrel || counts->text_relocations != 0;
        totals->irelatives += shared->ifuncs ? counts->irelatives : 0;
        totals->has_init_array = totals->has_init_array || shared->counts[lane].bytes[executable_bucket(BUSTER_LINK_CLASS_INIT_ARRAY, BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2)] != 0;
        totals->has_fini_array = totals->has_fini_array || shared->counts[lane].bytes[executable_bucket(BUSTER_LINK_CLASS_FINI_ARRAY, BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2)] != 0;
        totals->has_preinit_array = totals->has_preinit_array || shared->counts[lane].bytes[executable_bucket(BUSTER_LINK_CLASS_PREINIT_ARRAY, BUSTER_EXECUTABLE_ENTRY_ALIGNMENT_LOG2)] != 0;
    }
    uint64_t version_name_bytes = 0;
    for (uint32_t v = 0; v < dynamic->version_count; v += 1)
    {
        const ExecutableVersion* version = &dynamic->versions[v];
        const bool used = shared->version_numbers[version->index] != 0;
        totals->versions += used ? 1 : 0;
        totals->library_versions[version->library] += used ? 1 : 0;
        version_name_bytes += used ? version->name.length + 1 : 0;
    }
    for (uint32_t l = 0; l < dynamic->library_count; l += 1)
    {
        totals->verneed_files += totals->library_versions[l] != 0 ? 1 : 0;
    }
    uint64_t export_bytes = 0;
    for (uint32_t lane = 0; lane < lanes; lane += 1)
    {
        export_bytes += shared->export_name_bytes[lane];
    }
    totals->irelatives += shared->ifuncs ? totals->ifunc_stubs : 0;
    totals->copies = dynamic->copy_count;
    totals->has_init = dynamic->init != 0;
    totals->has_fini = dynamic->fini != 0;
    totals->exports = dynamic->export_count;
    totals->export_names = 1 + name_bytes;
    uint64_t soname = totals->export_names + export_bytes;
    for (uint32_t l = 0; l < dynamic->library_count; l += 1)
    {
        const bool needed = dynamic->libraries[l].required || totals->library_versions[l] != 0;
        totals->needed_names[l] = needed ? soname : 0;
        soname += needed ? dynamic->libraries[l].name.length + 1 : 0;
    }
    totals->soname_name = dynamic->soname.length != 0 ? soname : 0;
    const uint64_t runpath = soname + (dynamic->soname.length != 0 ? dynamic->soname.length + 1 : 0);
    totals->runpath_name = dynamic->runpath.pointer != NULL ? runpath : 0;
    totals->old_dtags = dynamic->old_dtags;
    totals->bind_now = dynamic->bind_now;
    totals->has_gnu_hash = shared->hash_style != 1;
    totals->has_hash = shared->hash_style != 0;
    totals->symbolic = dynamic->symbolic;
    totals->origin = dynamic->origin;
    totals->version_names = runpath + (dynamic->runpath.pointer != NULL ? dynamic->runpath.length + 1 : 0);
    totals->version_defs = dynamic->version_def_count;
    totals->version_name_bytes = version_name_bytes;
    totals->shared = dynamic->shared;
    totals->pie = shared->pie && !dynamic->shared;
    totals->flags_1 = (totals->pie ? DF_1_PIE : 0) | (totals->pie && totals->bind_now ? DF_1_NOW : 0) | dynamic->flags_1;
    totals->buckets = executable_gnu_hash_buckets(totals->exports);
    uint64_t words = 1;
    while (totals->exports != 0 && words <= totals->exports * 12 / 64)
    {
        words *= 2;
    }
    totals->bloom_words = words;
    const uint64_t entries = 1 + totals->undefined + totals->exports;
    uint64_t* bytes = totals->linker_bytes;
    bytes[EXECUTABLE_SECTION_INTERP] = dynamic->interpreter.length != 0 ? dynamic->interpreter.length + 1 : 0;
    bytes[EXECUTABLE_SECTION_ABI_NOTE] = dynamic->note.length;
    bytes[EXECUTABLE_SECTION_DYNSYM] = entries * sizeof(Elf64_Sym);
    bytes[EXECUTABLE_SECTION_VERSYM] = totals->versions != 0 || dynamic->version_def_count != 0 ? entries * sizeof(Elf64_Half) : 0;
    bytes[EXECUTABLE_SECTION_VERNEED] = totals->verneed_files * sizeof(Elf64_Verneed) + totals->versions * sizeof(Elf64_Vernaux);
    uint64_t verdef_names = 0;
    uint64_t verdef_auxiliaries = 0;
    for (uint32_t d = 0; d < dynamic->version_def_count; d += 1)
    {
        verdef_names += dynamic->version_defs[d].name.length + 1 + (dynamic->version_defs[d].parent.length != 0 ? dynamic->version_defs[d].parent.length + 1 : 0);
        verdef_auxiliaries += dynamic->version_defs[d].parent.length != 0 ? 2 : 1;
    }
    bytes[EXECUTABLE_SECTION_VERDEF] = dynamic->version_def_count * sizeof(Elf64_Verdef) + verdef_auxiliaries * sizeof(Elf64_Verdaux);
    totals->hash_buckets = entries / 2 != 0 ? entries / 2 : 1;
    bytes[EXECUTABLE_SECTION_GNU_HASH] = totals->has_gnu_hash ? 16 + 8 * totals->bloom_words + 4 * totals->buckets + 4 * totals->exports : 0;
    bytes[EXECUTABLE_SECTION_HASH] = totals->has_hash ? (2 + totals->hash_buckets + entries) * sizeof(uint32_t) : 0;
    bytes[EXECUTABLE_SECTION_DYNSTR] = totals->version_names + version_name_bytes + verdef_names;
    bytes[EXECUTABLE_SECTION_RELA_DYN] =
        (totals->got_relative + totals->got_symbolic + totals->got_tpoff + totals->abs64_relative + totals->abs64_symbolic + totals->irelatives +
         totals->tlsgd_relocations + (totals->tlsld ? 1 : 0) + totals->copies) * sizeof(Elf64_Rela);
    bytes[EXECUTABLE_SECTION_RELR_DYN] = totals->relr_words * sizeof(uint64_t);
    bytes[EXECUTABLE_SECTION_PLT_GOT] = totals->stubs * BUSTER_EXECUTABLE_STUB_BYTES;
    totals->dynamic_entries = executable_dynamic_entries(0, totals, 0, 0, 0);
    bytes[EXECUTABLE_SECTION_DYNAMIC] = totals->dynamic_entries * sizeof(Elf64_Dyn);
}

// Numbers the versions that the imports need, from 2 in the order of ExecutableDynamic.versions (an executable's own
// are 0 and 1), from every lane's bitset, and with RELR GLIBC_ABI_DT_RELR; 0 for a version nothing needs.
static void executable_number_versions(ExecutableShared* shared, const ExecutableDynamic* dynamic, uint32_t lanes)
{
    memset(shared->version_numbers, 0, shared->version_limit * sizeof(uint16_t));
    // This output's own version definitions keep their indices (2..count, BASE 1) (#5025); the libraries'
    // versions are numbered after them, in the same index space.
    for (uint32_t d = 2; d <= dynamic->version_def_count; d += 1)
    {
        shared->version_numbers[d] = (uint16_t)d;
    }
    uint16_t number = dynamic->version_def_count != 0 ? (uint16_t)(dynamic->version_def_count + 1) : 2;
    for (uint32_t v = 0; v < dynamic->version_count; v += 1)
    {
        const uint16_t index = dynamic->versions[v].index;
        uint64_t used = shared->relr && index == dynamic->relr_version ? 1 : 0;
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            used |= shared->versions_used[lane * shared->version_words + index / 64] >> (index % 64) & 1;
        }
        // An index given twice is numbered once.
        const bool numbered = used != 0 && index > VER_NDX_GLOBAL && shared->version_numbers[index] == 0;
        shared->version_numbers[index] = numbered ? number : shared->version_numbers[index];
        number += numbered ? 1 : 0;
    }
}

// Why the placement refuses a block of its atoms, `lanes` of those from `block`, each already at its address: the
// first in id order that an ordered class's atom doesn't start at a multiple of its alignment (.eh_frame's records
// need only 4 bytes whatever their atoms' alignment, as lld writes them one after another), or that has bytes in the
// file past the reach of a 32-bit address. Out of line, as executable_count_others is.
static __attribute__((noinline, cold)) void executable_place_refused(const LinkAtoms* atoms, bool crt, AtomId block, uint32_t lanes, ExecutableLaneError* error)
{
    for (uint32_t left = lanes; left != 0; left &= left - 1)
    {
        const AtomId atom = block + (uint32_t)__builtin_ctz(left);
        const uint8_t class = atoms->class[atom];
        const uint64_t address = atoms->address[atom];
        const uint32_t required = class == BUSTER_LINK_CLASS_EH_FRAME && atoms->alignment_log2[atom] > 2 ? 2 : atoms->alignment_log2[atom];
        if (executable_class_is_ordered(class, crt) && (address & ((1ull << required) - 1)) != 0)
        {
            executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, EXECUTABLE_CAUSE_ATOM_ORDER, address, 1ull << required, atom, 0, 0);
        }
        if (executable_in_file(class, atoms->size[atom]) && address > UINT32_MAX)
        {
            executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, EXECUTABLE_CAUSE_ATOM_FAR, address, UINT32_MAX, atom, 0, 0);
        }
    }
}

// Fills this lane's atoms' addresses and pieces, and its range of the symbols' GOT slots and, in a dynamic PIE or with
// the static runtime, the references of the symbols that have stubs (their stubs' addresses), from where the layout puts
// its buckets, its slots and its stubs: after the lanes' before it, the IFUNCs' stubs first and the others' (a dynamic
// PIE's imports' and a shared library's preemptible definitions') after all of them; the GOT slot of an IFUNC whose stub
// only calls reach is its stub's. An atom of an ordered class whose place isn't a multiple of its alignment fails in
// `error`.
static void executable_place(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, uint32_t lane, ExecutableLaneError* error)
{
    const bool crt = layout->crt;
    // Each bucket's next address and piece; layout->bucket_delta has what its section's file offsets are past them.
    uint64_t addresses[BUSTER_EXECUTABLE_BUCKETS];
    uint64_t pieces[BUSTER_EXECUTABLE_BUCKETS];
    const uint64_t* deltas = layout->bucket_delta;
    // As in executable_count_atoms: executable_place_frames places .eh_frame's.
    const __mmask16 pooled = shared->frame_pool != 0 ? 0xffff : 0;
    for (uint32_t bucket = 0; bucket < BUSTER_EXECUTABLE_BUCKETS; bucket += 1)
    {
        addresses[bucket] = layout->bucket_address[bucket];
        pieces[bucket] = layout->bucket_piece[bucket];
        for (uint32_t other = 0; other < lane; other += 1)
        {
            addresses[bucket] += shared->counts[other].bytes[bucket];
            pieces[bucket] += shared->counts[other].pieces[bucket];
        }
    }
    // As executable_count goes, 16 atoms a block. A run of one bucket whose atoms' bytes are either all in the file or
    // none is placed in vectors, from the run's address and piece in registers: each atom's address is the run's plus
    // the padded sizes before it (prefix sums), and its piece's file offset that address's place in the block's
    // section. In any other block each lane takes its bucket's address and piece and leaves the next atom's.
    LinkAtoms* atoms = &link->atoms;
    const ExecutableAtomColumns columns = executable_atom_columns(atoms, shared, crt);
    const uint64_t* size_of = atoms->size;
    uint8_t* const* bytes_of = atoms->bytes;
    uint64_t* address_of = atoms->address;
    ExecutablePiece* placed = shared->pieces;
    uint32_t run = 0;
    uint64_t run_address = addresses[0];
    uint64_t run_piece = pieces[0];
    const Range64 atom_range = lane_range(atoms->count - 1);
    const AtomId atom_end = (AtomId)atom_range.end + 1;
    // The range's prioritized atoms, as executable_count meets them, which executable_place_prioritized places.
    const LinkPriorities* priorities = &link->priorities;
    uint32_t priority = executable_first_priority(priorities, (AtomId)atom_range.begin + 1);
    const __m512i lane_ids = _mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7);
    ExecutablePiece* const unfiled = (ExecutablePiece*)((uint8_t*)shared->unfiled + (uint64_t)lane * BUSTER_LANE_CACHE_LINE_BYTES);
    for (AtomId block = (AtomId)atom_range.begin + 1; block < atom_end; block += 16)
    {
        const AtomId block_end = atom_end - block > 16 ? block + 16 : atom_end;
        const __mmask16 lanes = executable_block_lanes(block, atom_end);
        const ExecutableAtomBlock taken = executable_atom_block(&columns, block, lanes);
        if (taken.uniform && (taken.in_file == lanes || taken.in_file == 0))
        {
            if (taken.bucket != run)
            {
                addresses[run] = run_address;
                pieces[run] = run_piece;
                run = taken.bucket;
                run_address = addresses[run];
                run_piece = pieces[run];
            }
            const uint64_t delta = deltas[run];
            const uint32_t count = block_end - block;
            for (uint32_t half = 0; half < 2 && 8 * half < count; half += 1)
            {
                const __mmask8 half_lanes = (__mmask8)(lanes >> (8 * half));
                const __m512i inclusive = executable_scan64(taken.padded[half]);
                const __m512i address = _mm512_sub_epi64(_mm512_add_epi64(_mm512_set1_epi64((long long)run_address), inclusive), taken.padded[half]);
                _mm512_mask_storeu_epi64(address_of + block + 8 * half, half_lanes, address);
                if (taken.in_file != 0)
                {
                    const __m512i bytes = _mm512_maskz_loadu_epi64(half_lanes, bytes_of + block + 8 * half);
                    const __m512i ids = _mm512_add_epi64(_mm512_set1_epi64((long long)(block + 8 * half)), lane_ids);
                    const uint32_t records = count - 8 * half >= 8 ? 8 : count - 8 * half;
                    executable_store_pieces(placed + run_piece, _mm512_add_epi64(address, _mm512_set1_epi64((long long)delta)), taken.sizes[half], bytes, ids, records);
                    run_piece += records;
                }
                run_address += executable_last64(inclusive);
            }
        }
        else
        {
            const ExecutableAtomLanes mixed = executable_atom_lanes(&columns, &taken, block, lanes);
            addresses[run] = run_address;
            pieces[run] = run_piece;
            uint32_t prioritized = 0;
            for (; priority < priorities->count && priorities->atom[priority] < block_end; priority += 1)
            {
                prioritized |= 1u << (priorities->atom[priority] - block);
            }
            // What each lane's address must have no bit of: an ordered class's atoms follow one another without
            // padding, so each must land on a multiple of its alignment (.eh_frame's records' is 4 bytes at most);
            // and an atom with bytes in the file is in the reach of a 32-bit address. A bound section's atom starts
            // its run's gap after the one before it (executable_bound_sections).
            const __m128i required = _mm_mask_min_epu8(taken.alignments, mixed.eh_frame, taken.alignments, _mm_set1_epi8(2));
            uint8_t lane_bucket[16];
            uint64_t lane_before[16];
            uint64_t lane_padded[16];
            uint64_t lane_refused[16];
            _mm_storeu_si128((__m128i*)lane_bucket, mixed.buckets);
            for (uint32_t half = 0; half < 2; half += 1)
            {
                const __m512i half_required = _mm512_cvtepu8_epi64(half == 0 ? required : _mm_bsrli_si128(required, 8));
                const __m512i misplaced = _mm512_maskz_sub_epi64((__mmask8)(mixed.ordered >> (8 * half)), _mm512_sllv_epi64(_mm512_set1_epi64(1), half_required), _mm512_set1_epi64(1));
                const __m512i far = _mm512_maskz_set1_epi64((__mmask8)(taken.in_file >> (8 * half)), (long long)~(uint64_t)UINT32_MAX);
                const __m512i before = taken.marked != 0 ? _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)(taken.marked >> (8 * half)), columns.bound_pad + block + 8 * half))
                                                         : _mm512_setzero_si512();
                _mm512_storeu_si512(lane_before + 8 * half, before);
                _mm512_storeu_si512(lane_padded + 8 * half, mixed.padded[half]);
                _mm512_storeu_si512(lane_refused + 8 * half, _mm512_or_si512(misplaced, far));
            }
            uint64_t refused = 0;
            const uint32_t here = lanes & ~(mixed.refused | prioritized | (uint32_t)(mixed.eh_frame & pooled));
            for (uint32_t left = here; left != 0; left &= left - 1)
            {
                const uint32_t index = (uint32_t)__builtin_ctz(left);
                const AtomId atom = block + index;
                const uint32_t bucket = lane_bucket[index];
                const uint64_t address = addresses[bucket] + lane_before[index];
                const uint64_t piece = pieces[bucket];
                const uint64_t filed = (taken.in_file >> index) & 1;
                ExecutablePiece* record = filed != 0 ? placed + piece : unfiled;
                refused |= address & lane_refused[index];
                address_of[atom] = address;
                *record = (ExecutablePiece){
                    .offset = address + deltas[bucket],
                    .size = size_of[atom],
                    .bytes = bytes_of[atom],
                    .atom = atom,
                };
                pieces[bucket] = piece + filed;
                addresses[bucket] = address + lane_padded[index];
            }
            run_address = addresses[run];
            run_piece = pieces[run];
            if (refused != 0)
            {
                executable_place_refused(atoms, crt, block, here, error);
            }
        }
    }

    uint32_t slot = 1;
    uint32_t gd_slot = (uint32_t)layout->tlsgd_slot;
    const bool stubbed = layout->dynamic || layout->runtime;
    uint64_t ifunc_stub = 0;
    uint64_t other_stub = 0;
    for (uint32_t other = 0; stubbed && other < lane_count(); other += 1)
    {
        other_stub += shared->dynamic_counts[other].ifunc_stubs;
    }
    for (uint32_t other = 0; other < lane; other += 1)
    {
        slot += (uint32_t)shared->got_counts[other];
        gd_slot += shared->tlsgd_slots != 0 ? 2 * (uint32_t)shared->dynamic_counts[other].tlsgd_pairs : 0;
        ifunc_stub += stubbed ? shared->dynamic_counts[other].ifunc_stubs : 0;
        other_stub += stubbed ? shared->dynamic_counts[other].stubs - shared->dynamic_counts[other].ifunc_stubs : 0;
    }
    const uint64_t stubs = layout->sections[EXECUTABLE_SECTION_PLT_GOT].address;
    const uint64_t count = link->symbols.count;
    const __m512i steps = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const Range64 words = lane_range(shared->words_per_lane);
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        // Each marked symbol's slot, one after another, and 0 for the others: 16 symbols at a time, the next slots
        // expanded into the marked lanes.
        const uint64_t first = 64 * word;
        const uint64_t marks = shared->got_marks[word];
        const uint64_t gd_marks = shared->tlsgd_marks != 0 ? shared->tlsgd_marks[word] | shared->tlsdesc_marks[word] : 0;
        const uint64_t both_marks = shared->tlsgd_marks != 0 ? shared->tlsgd_marks[word] & shared->tlsdesc_marks[word] : 0;
        for (uint32_t part = 0; part < 4; part += 1)
        {
            const uint64_t from = first + 16 * part;
            const __mmask16 valid = from < count ? (__mmask16)(count - from >= 16 ? 0xffff : (1u << (count - from)) - 1) : 0;
            const __mmask16 marked = (__mmask16)(marks >> (16 * part));
            const __m512i slots = _mm512_maskz_expand_epi32(marked, _mm512_add_epi32(_mm512_set1_epi32((int)slot), steps));
            _mm512_mask_storeu_epi32(link->symbols.got_slot + from, valid, slots);
            slot += (uint32_t)__builtin_popcount(marked);
            if (shared->tlsgd_slots != 0)
            {
                const __mmask16 gd_marked = (__mmask16)(gd_marks >> (16 * part));
                const __m512i pairs = _mm512_maskz_expand_epi32(gd_marked, _mm512_add_epi32(_mm512_set1_epi32((int)gd_slot), _mm512_slli_epi32(steps, 1)));
                _mm512_mask_storeu_epi32(shared->tlsgd_slots + from, valid, pairs);
                gd_slot += 2 * (uint32_t)__builtin_popcount(gd_marked);
            }
        }
        // A symbol with both pairs, which few links have: its own second one moves the word's later ones on.
        for (uint64_t left = both_marks; left != 0; left &= left - 1)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(left);
            shared->tlsgd_slots[first + bit] |= BUSTER_EXECUTABLE_PAIR_BOTH;
            for (uint64_t later = gd_marks & ~_bzhi_u64(~0ull, bit + 1); later != 0; later &= later - 1)
            {
                shared->tlsgd_slots[first + (uint64_t)__builtin_ctzll(later)] += 2;
            }
            gd_slot += 2;
        }
        // The symbols that have stubs, which their stubs stand for; and in an executable that takes IFUNCs, an IFUNC whose
        // stub only calls reach reads the stub's slot through the GOT (executable_reduce_got), its stub's place among the
        // IFUNCs' stubs after the GOT kinds' slots.
        const uint64_t stub_slots = shared->ifuncs ? shared->stub_slot_marks[word] : 0;
        const uint64_t ifunc_word = shared->ifuncs ? shared->ifunc_bits[word] : 0;
        for (uint64_t left = stubbed ? shared->stub_marks[word] : 0; left != 0; left &= left - 1)
        {
            const uint64_t bit = (uint64_t)__builtin_ctzll(left);
            const bool ifunc = (ifunc_word >> bit & 1) != 0;
            const uint64_t stub = ifunc ? ifunc_stub : other_stub;
            link->symbols.reference[first + bit] = (uint32_t)(stubs + BUSTER_EXECUTABLE_STUB_BYTES * stub);
            if ((stub_slots >> bit & 1) != 0)
            {
                link->symbols.got_slot[first + bit] = (uint32_t)(layout->stub_slot + stub);
            }
            ifunc_stub += ifunc ? 1 : 0;
            other_stub += ifunc ? 0 : 1;
        }
    }
}

// Places this lane's share of the .eh_frame atoms in a link that pools its CIEs, as executable_place does the others,
// after the lanes' before it: each atom's address is its first record's that stays, and each run of its records that do
// is a piece of the file and has its ExecutableFrameRun; and the CIEs that are the first of their kind leave their places
// for the FDEs that the patch points to them.
static void executable_place_frames(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableFrames* frames, uint32_t lane, ExecutableLaneError* error)
{
    LinkAtoms* atoms = &link->atoms;
    ExecutableFramePool* pool = shared->frame_pool;
    const uint32_t bucket = executable_bucket(BUSTER_LINK_CLASS_EH_FRAME, 0);
    const uint64_t delta = layout->bucket_delta[bucket];
    uint64_t address = layout->bucket_address[bucket];
    uint64_t piece = 0;
    for (uint32_t other = 0; other < lane; other += 1)
    {
        address += shared->counts[other].bytes[bucket];
        piece += shared->counts[other].pieces[bucket];
    }
    ExecutablePiece* placed = shared->pieces + layout->bucket_piece[bucket];
    const ExecutableCie* cies = frames->cies;
    const uint8_t* marks = frames->marks;
    for (uint32_t f = 0; f < frames->count; f += 1)
    {
        const AtomId atom = frames->atoms[f];
        const uint64_t size = atoms->size[atom];
        const FixupId begin = atoms->fixup_begin[atom];
        const FixupId end = begin + atoms->fixup_count[atom];
        const bool walked = (frames->fdes[f] & BUSTER_EXECUTABLE_FRAMES_WALKED) != 0;
        const uint32_t cie_count = frames->cie_counts[f];
        const uint32_t required = atoms->alignment_log2[atom] > 2 ? 2 : atoms->alignment_log2[atom];
        atoms->address[atom] = address;
        if ((address & ((1u << required) - 1)) != 0 || (size != 0 && address > UINT32_MAX))
        {
            executable_place_refused(atoms, layout->crt, atom, 1, error);
        }
        bool pooled = false;
        for (uint32_t c = 0; c < cie_count; c += 1)
        {
            pooled = pooled || cies[c].dropped;
        }
        uint64_t cursor = 0;
        FixupId fixup = begin;
        // Each stretch up to the next CIE that goes, and the one after the last.
        for (uint32_t c = 0; c <= cie_count; c += 1)
        {
            const bool last = c == cie_count;
            if (last || cies[c].dropped)
            {
                const uint64_t stop = last ? size : cies[c].offset;
                const FixupId stop_fixup = last ? end : cies[c].fixup;
                if (stop != cursor)
                {
                    const uint32_t fixup_count = stop_fixup - fixup;
                    const uint8_t* run_marks = walked ? marks + (fixup - begin) : 0;
                    uint32_t fdes = run_marks != 0 ? 0 : fixup_count;
                    for (uint32_t i = 0; run_marks != 0 && i < fixup_count; i += 64)
                    {
                        const __m512i group = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, fixup_count - i < 64 ? fixup_count - i : 64), run_marks + i);
                        fdes += (uint32_t)_mm_popcnt_u64(_mm512_test_epi8_mask(group, group));
                    }
                    pool->runs[piece] = (ExecutableFrameRun){
                        .marks = run_marks,
                        .cies = cies,
                        .cie_count = pooled ? cie_count : 0,
                        .address = (uint32_t)(address - cursor),
                        .from = (uint32_t)cursor,
                        .fixup = fixup,
                        .fixup_count = fixup_count,
                        .fdes = fdes,
                    };
                    placed[piece] = (ExecutablePiece){
                        .offset = address + delta,
                        .size = stop - cursor,
                        .bytes = atoms->bytes[atom] + cursor,
                        .atom = atom,
                    };
                    piece += 1;
                    address += stop - cursor;
                }
                cursor = last ? size : stop + cies[c].length;
                fixup = last ? end : cies[c].fixup + cies[c].fixup_count;
            }
            else if (cies[c].first)
            {
                pool->places[cies[c].id] = (uint32_t)(address + (cies[c].offset - cursor));
            }
        }
        cies += cie_count;
        marks += walked ? (uint64_t)atoms->fixup_count[atom] + 1 : 0;
    }
    if (lane == 0)
    {
        pool->piece = layout->bucket_piece[bucket];
        for (uint32_t other = 0; other < lane_count(); other += 1)
        {
            pool->piece_count += shared->counts[other].pieces[bucket];
        }
    }
}

// A dynamic PIE's pieces of the atoms the loader writes, with .dynamic's and .got's among them, which .relr.dyn's words
// are of: from .tdata's first bucket's to .bss's (zero-fill, without pieces).
static Range64 executable_written_pieces(const ExecutableLayout* layout)
{
    const Range64 result = {
        .begin = layout->bucket_piece[executable_bucket(BUSTER_LINK_CLASS_TDATA, BUSTER_EXECUTABLE_PAGE_LOG2)],
        .end = layout->bucket_piece[executable_bucket(BUSTER_LINK_CLASS_BSS, BUSTER_EXECUTABLE_PAGE_LOG2)],
    };
    return result;
}

// Whether priority entry `left` precedes `right`: its array (init before fini), then its numeric priority.
static bool executable_priority_before(const LinkPriorities* priorities, const LinkAtoms* atoms, uint32_t left, uint32_t right)
{
    const uint32_t left_array = executable_array_index(atoms->class[priorities->atom[left]]);
    const uint32_t right_array = executable_array_index(atoms->class[priorities->atom[right]]);
    bool result = left_array != right_array ? left_array < right_array
                                            : link_priority_compare(&priorities->priority[left], &priorities->priority[right]) < 0;
    return result;
}

// Lane 0: the prioritized init and fini array atoms (link->priorities), which the lanes' runs leave out. Each array's go
// first in its section, as GNU ld and lld put .init_array.N and .fini_array.N before .init_array and .fini_array: by
// priority, and in id order for equal ones (a stable bottom-up merge sort of the entries by array and priority), one
// after another from ExecutableLayout.prioritized_address, with their pieces from prioritized_piece. One lane sorts
// them: a program has a few (two of the static runtime's 2,622 members have one, and each constructor a program gives a
// priority). Returns false if the arena has no room for the sort.
static bool executable_place_prioritized(Link* link, const ExecutableLayout* layout, ExecutablePiece* placed, Arena* arena)
{
    const LinkPriorities* priorities = &link->priorities;
    const LinkAtoms* atoms = &link->atoms;
    const uint32_t count = priorities->count > 1 ? priorities->count - 1 : 0;
    uint32_t* entries = count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, 2 * (uint64_t)count) : 0;
    const bool result = count == 0 || entries != 0;
    uint32_t* from = entries;
    uint32_t* to = entries != 0 ? entries + count : 0;
    for (uint32_t e = 0; result && e < count; e += 1)
    {
        from[e] = e + 1;
    }
    for (uint64_t width = 1; result && width < count; width <<= 1)
    {
        for (uint64_t start = 0; start < count; start += 2 * width)
        {
            const uint32_t left = (uint32_t)start;
            const uint32_t middle = (uint32_t)(start + width < count ? start + width : count);
            const uint32_t end = (uint32_t)(start + 2 * width < count ? start + 2 * width : count);
            uint32_t l = left;
            uint32_t r = middle;
            uint32_t out = left;
            while (l < middle && r < end)
            {
                to[out++] = executable_priority_before(priorities, atoms, from[r], from[l]) ? from[r++] : from[l++];
            }
            while (l < middle)
            {
                to[out++] = from[l++];
            }
            while (r < end)
            {
                to[out++] = from[r++];
            }
        }
        uint32_t* swapped = from;
        from = to;
        to = swapped;
    }
    uint64_t address[2] = {
        layout->prioritized_address[0],
        layout->prioritized_address[1],
    };
    uint64_t piece[2] = {
        layout->prioritized_piece[0],
        layout->prioritized_piece[1],
    };
    for (uint32_t e = 0; result && e < count; e += 1)
    {
        const AtomId atom = priorities->atom[from[e]];
        const uint8_t class = atoms->class[atom];
        const uint32_t array = executable_array_index(class);
        atoms->address[atom] = address[array];
        if (executable_in_file(class, atoms->size[atom]))
        {
            placed[piece[array]] = (ExecutablePiece){
                .offset = executable_file_offset(layout, executable_class_section(class, layout->crt), address[array]),
                .size = atoms->size[atom],
                .bytes = atoms->bytes[atom],
                .atom = atom,
            };
            piece[array] += 1;
        }
        address[array] += atoms->size[atom];
    }
    return result;
}

// The 16 bits of a bitset of `words` words from bit `first` (as many as it has).
static uint32_t executable_bits16(const uint64_t* bits, uint64_t words, uint64_t first)
{
    const uint64_t word = first / 64;
    const uint32_t shift = (uint32_t)(first % 64);
    const uint64_t low = word < words ? bits[word] >> shift : 0;
    const uint64_t high = shift > 48 && word + 1 < words ? bits[word + 1] << (64 - shift) : 0;
    return (uint32_t)((low | high) & 0xffff);
}

// A stub at image offset `stub`, in the stubs' bytes: jmp [rip + its GOT slot], from the end of its 6 bytes, and a
// two-byte nop, as GNU ld's .plt.got entries are.
static void executable_write_stub(uint8_t* stubs, const ExecutableLayout* layout, uint32_t stub, uint32_t slot)
{
    const uint64_t stubs_address = layout->sections[EXECUTABLE_SECTION_PLT_GOT].address;
    const uint64_t got_address = layout->sections[EXECUTABLE_SECTION_GOT].address;
    uint8_t* bytes = stubs + (stub - stubs_address);
    const int32_t distance = (int32_t)(got_address + 8 * (uint64_t)slot - ((uint64_t)stub + 6));
    bytes[0] = 0xff;
    bytes[1] = 0x25;
    memcpy(bytes + 2, &distance, sizeof(distance));
    bytes[6] = 0x66;
    bytes[7] = 0x90;
}

// A link whose image extends to or past BUSTER_EXECUTABLE_MAX_ADDRESS, because a zero-fill atom needs more address space
// than a signed 32-bit reference reaches: each fixup to a symbol farther than INT32_MAX gets its full address in
// shared->far_addresses, and the checked patch computes the fixup's value and refuses it only if that doesn't fit its
// field (so a PC32 whose distance fits still links). A GOT-mediated fixup must have its slot; a far candidate that
// relaxed away would read slot 0, so that is refused. Lane 0 only, and only for such a link, so an ordinary one pays
// nothing.
static void executable_check_far(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, ExecutableLaneError* error)
{
    bool failed = false;
    for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
    {
        if (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE)
        {
            const int64_t relative = (int64_t)(link->symbols.value[symbol] - layout->base);
            if (relative < INT32_MIN || relative > INT32_MAX)
            {
                shared->far_addresses[symbol] = link->symbols.value[symbol];
            }
        }
    }
    // A narrow fixup to a far absolute whose value its field cannot hold is refused here, before any
    // writing, as GNU ld refuses it (relocation truncated to fit, #5021); the checked patch would refuse
    // it mid-write and leave a partial output. Wide and GOT-mediated fields hold the full value.
    if (shared->far_absolutes)
    {
        for (AtomId atom = 1; atom < link->atoms.count && !failed; atom += 1)
        {
            const FixupId begin = link->atoms.fixup_begin[atom];
            for (FixupId fixup = begin; fixup < begin + link->atoms.fixup_count[atom] && !failed; fixup += 1)
            {
                const SymbolId target = link->fixups.target[fixup];
                if (link->symbols.source[target] != BUSTER_LINK_SOURCE_ABSOLUTE || shared->far_addresses[target] == 0)
                {
                    continue;
                }
                const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
                const int64_t addend = (link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0
                                           ? link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]]
                                           : link->fixups.addend[fixup];
                const uint64_t symbol_value = link->symbols.value[target];
                const uint64_t place = layout->base + link->atoms.address[atom] + link->fixups.offset[fixup];
                uint64_t value = 0;
                uint64_t half = 0;
                uint64_t limit = 0;
                bool narrow = true;
                if (kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTTPOFF || kind == BUSTER_LINK_FIXUP_GOT32 || kind == BUSTER_LINK_FIXUP_GOT64 || kind == BUSTER_LINK_FIXUP_GOTOFF64 || kind == BUSTER_LINK_FIXUP_GOTPC64 || kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC || kind == BUSTER_LINK_FIXUP_PLTOFF64 || kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL)
                {
                }
                switch (kind)
                {
                case BUSTER_LINK_FIXUP_CALL:
                case BUSTER_LINK_FIXUP_PC32:
                    value = symbol_value + (uint64_t)addend - place;
                    half = 0x80000000ull;
                    limit = UINT32_MAX;
                    break;
                case BUSTER_LINK_FIXUP_ABS32:
                    value = symbol_value + (uint64_t)addend;
                    half = 0;
                    limit = UINT32_MAX;
                    break;
                case BUSTER_LINK_FIXUP_ABS32S:
                    value = symbol_value + (uint64_t)addend;
                    half = 0x80000000ull;
                    limit = UINT32_MAX;
                    break;
                case BUSTER_LINK_FIXUP_ABS16:
                    value = symbol_value + (uint64_t)addend;
                    half = 0x8000ull;
                    limit = 0xffffull;
                    break;
                case BUSTER_LINK_FIXUP_ABS8:
                    value = symbol_value + (uint64_t)addend;
                    half = 0x80ull;
                    limit = 0xffull;
                    break;
                default:
                    narrow = false;
                    break;
                }
                if (narrow && value + half > limit)
                {
                    executable_lane_fail_detail(error, EXECUTABLE_ERROR_FIXUP, EXECUTABLE_CAUSE_NONE, value, limit, atom, target, fixup);
                    failed = true;
                }
            }
        }
    }
    if (!failed && layout->image_size >= BUSTER_EXECUTABLE_MAX_ADDRESS)
    {
        const LinkAtoms* atoms = &link->atoms;
        const LinkSymbols* symbols = &link->symbols;
        for (AtomId atom = 1; atom < atoms->count && !failed; atom += 1)
        {
            const FixupId begin = atoms->fixup_begin[atom];
            for (FixupId fixup = begin; fixup < begin + atoms->fixup_count[atom] && !failed; fixup += 1)
            {
                const SymbolId target = link->fixups.target[fixup];
                const AtomId target_atom = symbols->atom[target];
                const uint8_t source = symbols->source[target];
                uint64_t address = 0;
                bool named = false;
                if (target_atom != 0 && !link_class_is_tls(atoms->class[target_atom]))
                {
                    address = layout->base + atoms->address[target_atom] + symbols->value[target];
                    named = true;
                }
                else if (target_atom == 0 && source == BUSTER_LINK_SOURCE_LINKER)
                {
                    uint64_t value = 0;
                    named = executable_linker_value(link, layout, target, &value);
                    address = layout->base + value;
                }
                if (!named || address <= (uint64_t)INT32_MAX)
                {
                    continue;
                }
                const uint8_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
                const bool got_kind = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_GOTTPOFF ||
                                      kind == BUSTER_LINK_FIXUP_GOTPC32 || kind == BUSTER_LINK_FIXUP_GOT64 || kind == BUSTER_LINK_FIXUP_GOTPC64;
                if (got_kind && symbols->got_slot[target] == 0 && !executable_is_got_base(link, target))
                {
                    executable_lane_fail_detail(error, EXECUTABLE_ERROR_LAYOUT, EXECUTABLE_CAUSE_FAR_GOT, address, INT32_MAX, target_atom, target, fixup);
                    failed = true;
                }
                else
                {
                    shared->far_addresses[target] = address;
                }
            }
        }
    }
}

// The references and GOT slots of a block's `lanes`, symbols in atoms that aren't thread-local nor IFUNCs: their atoms'
// addresses by gathers, their references in vectors, and a slot's value written one at a time. `preempted` and
// `stubbed` are the block's preemptible definitions and those with stubs, which keep their stubs' references
// (executable_place's) and whose stubs executable_write_dynamic_stubs writes after the blocks. The columns, the GOT and
// the base come in locals, which the stores to the references can't alias.
static inline __attribute__((always_inline)) void executable_resolve_plain(const ExecutableShared* shared, SymbolId block, __mmask16 lanes, __m512i atoms, uint32_t preempted, uint32_t stubbed, const uint64_t* value_of, const uint32_t* slot_of, uint32_t* reference_of, const uint64_t* address_of, uint8_t* got, uint64_t base)
{
    __m256i references[2];
    for (uint32_t half = 0; half < 2; half += 1)
    {
        const __mmask8 half_lanes = (__mmask8)(lanes >> (8 * half));
        const __m256i half_atoms = half == 0 ? _mm512_castsi512_si256(atoms) : _mm512_extracti64x4_epi64(atoms, 1);
        const __m512i addresses = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), half_lanes, half_atoms, address_of, 8);
        const __m512i values = _mm512_maskz_loadu_epi64(half_lanes, value_of + block + 8 * half);
        references[half] = _mm512_cvtepi64_epi32(_mm512_add_epi64(addresses, values));
    }
    const __m512i reference = _mm512_inserti64x4(_mm512_castsi256_si512(references[0]), references[1], 1);
    _mm512_mask_storeu_epi32(reference_of + block, (__mmask16)(lanes & ~stubbed), reference);
    const __mmask16 unpreempted = (__mmask16)(lanes & ~preempted);
    const __mmask16 slotted = _mm512_mask_test_epi32_mask(unpreempted, _mm512_maskz_loadu_epi32(unpreempted, slot_of + block), _mm512_set1_epi32(-1));
    // A slot's value is its symbol's address, the far one where the link has it: the references from the vector's
    // lanes, compressed in the slots' order, rather than from the bytes the store above has just written, which a load
    // would wait for.
    __m512i slotted_references = _mm512_maskz_compress_epi32(slotted, reference);
    for (uint32_t left = slotted; left != 0; left &= left - 1)
    {
        const SymbolId symbol = block + (SymbolId)__builtin_ctz(left);
        const uint64_t far = shared->far_addresses != 0 ? shared->far_addresses[symbol] : 0;
        const int64_t value = far != 0 ? (int64_t)far : (int64_t)base + _mm_cvtsi128_si32(_mm512_castsi512_si128(slotted_references));
        memcpy(got + 8 * (uint64_t)slot_of[symbol], &value, sizeof(value));
        slotted_references = _mm512_alignr_epi32(slotted_references, slotted_references, 1);
    }
}

// The classes and addresses of a block's `past` lanes, symbols in atoms past the classes' gather's limit (the last
// three atoms the table can hold, whose 4-byte reads would pass the class column's end, and ids a signed 32-bit index
// can't hold): by gathers of 64-bit indices. A class is the last of the 4 bytes that end at its atom; atoms 1 and 2,
// which have no 3 bytes before them, take theirs from the column's first bytes, loaded once and shifted a lane.
static inline __attribute__((always_inline)) void executable_resolve_past(const Link* link, __mmask16 past, __m512i atoms, __m512i* classes, __m512i addresses[2])
{
    const uint8_t* class_of = link->atoms.class;
    const uint64_t* address_of = link->atoms.address;
    const uint32_t capacity = link->atoms.capacity;
    const __m512i head = _mm512_broadcastd_epi32(_mm_maskz_loadu_epi8((__mmask16)_bzhi_u32(0xf, capacity < 4 ? capacity : 4), class_of));
    const __mmask16 first = _mm512_mask_cmplt_epu32_mask(past, atoms, _mm512_set1_epi32(3));
    const __mmask16 later = (__mmask16)(past & ~first);
    const __m512i ending = _mm512_sub_epi32(atoms, _mm512_set1_epi32(3));
    __m256i gathered[2];
    for (uint32_t half = 0; half < 2; half += 1)
    {
        const __m512i indices = _mm512_cvtepu32_epi64(half == 0 ? _mm512_castsi512_si256(atoms) : _mm512_extracti64x4_epi64(atoms, 1));
        const __m512i endings = _mm512_cvtepu32_epi64(half == 0 ? _mm512_castsi512_si256(ending) : _mm512_extracti64x4_epi64(ending, 1));
        addresses[half] = _mm512_mask_i64gather_epi64(addresses[half], (__mmask8)(past >> (8 * half)), indices, address_of, 8);
        gathered[half] = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), (__mmask8)(later >> (8 * half)), endings, class_of, 1);
    }
    const __m512i later_classes = _mm512_srli_epi32(_mm512_inserti64x4(_mm512_castsi256_si512(gathered[0]), gathered[1], 1), 24);
    const __m512i first_classes = _mm512_and_si512(_mm512_srlv_epi32(head, _mm512_slli_epi32(atoms, 3)), _mm512_set1_epi32(0xff));
    *classes = _mm512_mask_mov_epi32(*classes, later, later_classes);
    *classes = _mm512_mask_mov_epi32(*classes, first, first_classes);
}

// The lowest and highest reference of a static executable's absolute symbols, kept a lane of 16 each while the
// blocks go by (executable_resolve_symbols reduces them at the end).
typedef struct ExecutableAbsoluteBounds ExecutableAbsoluteBounds;
struct ExecutableAbsoluteBounds
{
    __m512i lowest;
    __m512i highest;
};

// A GOT slot's value for its symbol's reference `offset`: a TLS symbol's is its offset from the thread pointer plus
// `tls_addend`; another's its address, the far one where the link has it (`far_of`, executable_check_far's).
static inline __attribute__((always_inline)) int64_t executable_slot_value(const uint64_t* far_of, SymbolId symbol, int32_t offset, bool tls, int64_t tls_addend, uint64_t base)
{
    const uint64_t far = far_of != 0 ? far_of[symbol] : 0;
    return tls       ? (int64_t)offset + tls_addend
           : far != 0 ? (int64_t)far
                      : (int64_t)base + offset;
}

// What executable_resolve_mixed leaves of a block, out of its way: a link has a handful of such symbols, or fails.
// `kinds` has four masks of the block's lanes, 16 bits each from the lowest:
//   - The rare ones: the symbols without an atom that are neither absolute nor weak and defined nowhere. One of the
//     linker's own names is looked up (executable_linker_value), and gets its reference and its GOT slot, as the
//     block's others have theirs: the names' references are a vector's lanes, stored once after the lookups. A name's
//     value is a load from the layout's by its index: a gather of the block's names' values by their indices, after
//     the lookups, read 1.17 times as long with one name a block on the 9700X and 1.00 with four, and the static links
//     of hello and the sqlite3 shell have one to four in a block (#4482). Any other has no reference: undefined and not
//     weak, a name the linker doesn't define, or a source this writer can't place.
//   - The absolute symbols farther than int32 from the base, which have none either.
//   - The rare ones with a GOT slot, and the block's thread-local symbols, for the names' slots.
// The block's first symbol without a reference fails the link, with its error.
static __attribute__((noinline, cold)) void executable_resolve_rare(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, SymbolId block, uint64_t kinds, ExecutableLaneError* error)
{
    LinkSymbols* symbols = &link->symbols;
    const uint32_t slots = (uint32_t)(kinds >> 32) & 0xffff;
    __m512i references = _mm512_setzero_si512();
    uint32_t named = 0;
    uint32_t undefined = 0;
    uint32_t unsupported = (uint32_t)(kinds >> 16) & 0xffff;
    for (uint32_t left = (uint32_t)kinds & 0xffff; left != 0; left &= left - 1)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(left);
        const SymbolId symbol = block + lane;
        const uint8_t source = symbols->source[symbol];
        uint64_t value = 0;
        if (source == BUSTER_LINK_SOURCE_LINKER && executable_linker_value(link, layout, symbol, &value))
        {
            references = _mm512_mask_set1_epi32(references, (__mmask16)(1u << lane), (int)(uint32_t)value);
            named |= 1u << lane;
            if ((slots >> lane & 1) != 0)
            {
                const int64_t tls_addend = shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED ? (int64_t)layout->tls_block : 0;
                const int64_t slot_value = executable_slot_value(shared->far_addresses, symbol, (int32_t)(uint32_t)value, (kinds >> (48 + lane) & 1) != 0, tls_addend, layout->base);
                memcpy(shared->got + 8 * (uint64_t)symbols->got_slot[symbol], &slot_value, sizeof(slot_value));
            }
        }
        else if (source == BUSTER_LINK_SOURCE_NONE)
        {
            undefined |= 1u << lane;
        }
        else
        {
            unsupported |= 1u << lane;
        }
    }
    _mm512_mask_storeu_epi32(symbols->reference + block, (__mmask16)named, references);
    if ((undefined | unsupported) != 0)
    {
        const uint32_t first = (uint32_t)__builtin_ctz(undefined | unsupported);
        executable_lane_fail(error, (undefined >> first & 1) != 0 ? EXECUTABLE_ERROR_UNDEFINED : EXECUTABLE_ERROR_UNSUPPORTED, 0, block + first, 0);
    }
}

// The references and GOT slots of a block that isn't of plain symbols alone: every lane's reference in vectors, by
// masks of what each symbol is. `near` are the lanes whose atoms' classes the caller gathered, and `near_tls` those of
// them in a thread-local atom.
//   - In an atom: its address plus the symbol's value, and in a thread-local atom less the TLS block's end (an offset
//     from the thread pointer), which is 32-bit arithmetic on the narrowed sum.
//   - Without an atom, by its source and flags, which a block of symbols in atoms doesn't read (link_check gives an
//     atom's symbol a source that isn't one of these):
//       - Absolute: its value as an image offset, which the patch takes as an address again; one farther than int32
//         from the base can't be one. A static executable's lowest and highest go to `bounds`.
//       - Weak and defined nowhere: address 0, as an image offset; for a thread-local one, an offset of 0 from the
//         thread pointer, in TPOFF32 fields and GOT slots alike, as GNU ld gives it.
//       - A dynamic symbol that isn't defined (`symbolic`) is the dynamic loop's.
//       - A __tls_get_addr that isn't defined, whose calls the TLS accesses' relaxation consumes, refers to nothing
//         (one defined, in an atom or absolute, is as any other symbol: its other references are ordinary ones).
//       - Any other gets 0 here, and what it is after everything else, out of line (executable_resolve_rare): one of
//         the linker's own names, or a symbol that fails the link. The block's body calls nothing before that, so
//         it keeps what it computes in registers.
// A symbol with a stub (an IFUNC's, or a shared library's preemptible definition's that a call reaches) keeps its
// reference, the stub's (executable_place's). It is in an atom that isn't thread-local: link_check refuses a call to
// a thread-local symbol, and a shared library's relocation check a call to an absolute one, before any reference is
// resolved. Then, a lane at a time as the plain blocks' are, the IFUNCs' stubs' bytes and the slots' values (a
// preemptible definition's stub is executable_write_dynamic_stubs's). In the blocks' loop's body: called from it, a
// block in four with one absolute symbol read 1.01 times the one-at-a-time loop this replaced, on the 9700X.
static inline __attribute__((always_inline)) void executable_resolve_mixed(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, SymbolId block, __mmask16 lanes, __m512i atoms, __mmask16 near, __mmask16 near_tls, uint32_t ifuncs, ExecutableAbsoluteBounds* bounds, ExecutableLaneError* error)
{
    LinkSymbols* symbols = &link->symbols;
    const uint64_t* value_of = symbols->value;
    const uint32_t* slot_of = symbols->got_slot;
    uint32_t* reference_of = symbols->reference;
    const uint64_t* address_of = link->atoms.address;
    const uint64_t base = layout->base;
    const __mmask16 in_atom = _mm512_mask_test_epi32_mask(lanes, atoms, atoms);
    const __mmask16 past = (__mmask16)(in_atom & ~near);
    uint32_t tls_atom = near_tls;
    __m512i addresses[2];
    for (uint32_t half = 0; half < 2; half += 1)
    {
        const __m256i half_atoms = half == 0 ? _mm512_castsi512_si256(atoms) : _mm512_extracti64x4_epi64(atoms, 1);
        addresses[half] = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), (__mmask8)(near >> (8 * half)), half_atoms, address_of, 8);
    }
    if (past != 0)
    {
        __m512i classes = _mm512_setzero_si512();
        executable_resolve_past(link, past, atoms, &classes, addresses);
        tls_atom |= _mm512_mask_cmpeq_epi32_mask(past, classes, _mm512_set1_epi32(BUSTER_LINK_CLASS_TDATA)) |
                    _mm512_mask_cmpeq_epi32_mask(past, classes, _mm512_set1_epi32(BUSTER_LINK_CLASS_TBSS));
    }
    // Every lane's value plus its atom's address, 0 without one: an atom's symbol's reference, and an absolute one's
    // value.
    __m512i sums[2];
    for (uint32_t half = 0; half < 2; half += 1)
    {
        sums[half] = _mm512_add_epi64(addresses[half], _mm512_maskz_loadu_epi64((__mmask8)(lanes >> (8 * half)), value_of + block + 8 * half));
    }
    __m512i reference = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi64_epi32(sums[0])), _mm512_cvtepi64_epi32(sums[1]), 1);
    const uint32_t tls_end = (uint32_t)(layout->sections[EXECUTABLE_SECTION_TDATA].address + layout->tls_block);
    reference = _mm512_mask_sub_epi32(reference, (__mmask16)tls_atom, reference, _mm512_set1_epi32((int)tls_end));
    const uint32_t dynamic = layout->dynamic ? executable_bits16(shared->dynamic_bits, shared->words_per_lane, block) & lanes : 0;
    const uint64_t relaxed_lane = (uint64_t)shared->relaxed - block;
    const uint32_t relaxed = relaxed_lane < 16 ? 1u << relaxed_lane : 0;
    // A shared library's preemptible definitions (in an atom, or absolute); the other dynamic symbols are the dynamic
    // loop's.
    uint32_t preempted = dynamic & in_atom;
    uint32_t symbolic = 0;
    uint32_t tls = tls_atom;
    uint32_t absolute = 0;
    uint32_t rare = 0;
    uint32_t outside = 0;
    const uint32_t without = lanes & ~in_atom;
    if (without != 0)
    {
        const __m128i sources = _mm_maskz_loadu_epi8((__mmask16)without, symbols->source + block);
        const __m128i flags = _mm_maskz_loadu_epi8((__mmask16)without, symbols->flags + block);
        absolute = _mm_mask_cmpeq_epi8_mask((__mmask16)without, sources, _mm_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE));
        const uint32_t typed_tls = _mm_mask_cmpeq_epi8_mask((__mmask16)without, _mm_and_si128(flags, _mm_set1_epi8(BUSTER_LINK_SYMBOL_TYPE)), _mm_set1_epi8(BUSTER_LINK_SYMBOL_TLS));
        // The lanes whose reference comes from their source, less the absolute ones; of them, the weak ones defined
        // nowhere (a source of none, which is 0).
        const uint32_t sourced = without & ~relaxed & ~dynamic;
        const __mmask16 unsourced = _mm_mask_testn_epi8_mask((__mmask16)sourced, sources, sources);
        const uint32_t weak_nowhere = _mm_mask_cmpeq_epi8_mask(unsourced, _mm_and_si128(flags, _mm_set1_epi8(BUSTER_LINK_SYMBOL_BINDING)), _mm_set1_epi8(BUSTER_LINK_SYMBOL_WEAK));
        rare = sourced & ~absolute & ~weak_nowhere;
        preempted |= dynamic & absolute;
        symbolic = dynamic & without & ~absolute;
        // Nothing for the lanes without an atom; then an absolute symbol's value less the base, and address 0 less
        // the base.
        reference = _mm512_maskz_mov_epi32((__mmask16)~(without & ~absolute), reference);
        reference = _mm512_mask_sub_epi32(reference, (__mmask16)(absolute | (weak_nowhere & ~typed_tls)), reference, _mm512_set1_epi32((int)(uint32_t)base));
        if (absolute != 0)
        {
            // Outside int32 from the base: with 2^31 more, anything in the upper half.
            const __m512i low = _mm512_set1_epi64((int64_t)(base - 0x80000000ull));
            const __m512i upper = _mm512_set1_epi64((int64_t)0xffffffff00000000ull);
            for (uint32_t half = 0; half < 2; half += 1)
            {
                outside |= (uint32_t)_mm512_mask_test_epi64_mask((__mmask8)(absolute >> (8 * half)), _mm512_sub_epi64(sums[half], low), upper) << (8 * half);
            }
        }
        tls |= typed_tls;
    }
    // A stub's symbol keeps the stub's reference: its lane takes it, for the slot's value, and the store leaves the
    // column's as it is, which executable_write_dynamic_stubs may be reading in another lane.
    const uint32_t stubbed = (ifuncs | preempted) != 0 ? executable_bits16(shared->stub_marks, shared->words_per_lane, block) & (ifuncs | preempted) : 0;
    if (stubbed != 0)
    {
        reference = _mm512_mask_loadu_epi32(reference, (__mmask16)stubbed, reference_of + block);
    }
    // A static executable's absolute symbols' references, whatever gave them.
    if (absolute != 0 && !layout->pie)
    {
        bounds->lowest = _mm512_mask_min_epi32(bounds->lowest, (__mmask16)absolute, bounds->lowest, reference);
        bounds->highest = _mm512_mask_max_epi32(bounds->highest, (__mmask16)absolute, bounds->highest, reference);
    }
    _mm512_mask_storeu_epi32(reference_of + block, (__mmask16)(lanes & ~symbolic & ~stubbed), reference);
    // The IFUNCs' stubs, each reading its own slot among the stubs' (which its IRELATIVE relocation fills). A preemptible
    // definition's is executable_write_dynamic_stubs's, after the blocks, as an import's.
    for (uint32_t left = stubbed & ifuncs; left != 0; left &= left - 1)
    {
        const SymbolId symbol = block + (SymbolId)__builtin_ctz(left);
        const uint32_t stub = reference_of[symbol];
        const uint64_t index = (stub - layout->sections[EXECUTABLE_SECTION_PLT_GOT].address) / BUSTER_EXECUTABLE_STUB_BYTES;
        executable_write_stub(shared->section_bytes[EXECUTABLE_SECTION_PLT_GOT], layout, stub, (uint32_t)(layout->stub_slot + index));
    }
    // The slots. An IFUNC's holds its stub's address when the stub stands for its address; it is the stub's own, which
    // its IRELATIVE relocation fills, when only calls reach the stub, and the IFUNC's without one. A preemptible
    // definition's stays 0, which the loader fills (GLOB_DAT, or TPOFF64 for a thread-local). A TLS symbol's holds its
    // offset from the thread pointer (TPOFF64), or in a shared library its offset in the TLS segment (the reference
    // less the block's end), which its TPOFF64 relocation's addend repeats; another's its address: in a dynamic PIE,
    // the address at base 0, which a RELATIVE relocation's addend repeats. The far addresses and the GOT come in
    // locals, which the stores to the slots can't alias.
    const uint32_t stub_slots = (stubbed & ifuncs) != 0 ? executable_bits16(shared->stub_slot_marks, shared->words_per_lane, block) : 0;
    const uint32_t eligible = lanes & ~symbolic & ~preempted & (~ifuncs | (stubbed & ~stub_slots));
    const uint32_t slotted = _mm512_mask_test_epi32_mask((__mmask16)eligible, _mm512_maskz_loadu_epi32((__mmask16)eligible, slot_of + block), _mm512_set1_epi32(-1));
    const int64_t tls_addend = shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED ? (int64_t)layout->tls_block : 0;
    const uint64_t* far_of = shared->far_addresses;
    uint8_t* got = shared->got;
    // From the references' lanes, compressed in the slots' order, rather than from the bytes the store above has just
    // written, which a load would wait for.
    const uint32_t written = slotted & ~rare;
    __m512i written_references = _mm512_maskz_compress_epi32((__mmask16)written, reference);
    for (uint32_t left = written; left != 0; left &= left - 1)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(left);
        const SymbolId symbol = block + lane;
        const int64_t value = executable_slot_value(far_of, symbol, _mm_cvtsi128_si32(_mm512_castsi512_si128(written_references)), (tls >> lane & 1) != 0, tls_addend, base);
        memcpy(got + 8 * (uint64_t)slot_of[symbol], &value, sizeof(value));
        written_references = _mm512_alignr_epi32(written_references, written_references, 1);
    }
    BUSTER_UNUSED(outside);
    if (rare != 0)
    {
        executable_resolve_rare(link, shared, layout, block, (uint64_t)rare | (uint64_t)(slotted & rare) << 32 | (uint64_t)(tls & 0xffff) << 48, error);
    }
}

// The references and GOT slots of the symbols from `first` to `end`, 16 at a time; `absolute_bounds` takes the lowest
// and highest reference of a static executable's absolute symbols among them where one is below or above what it
// holds. For executable_resolve and the benchmark's rows of it. A function of its own, with the plain block's branch
// expected: the plain block's instructions are the same wherever this loop is, but with it in executable_resolve's
// body, or without the mark, the symbols' phase of a shared library of 180,000 workers read 6 to 10% above the
// one-at-a-time loop's on the 9700X (and reads 0.98 of it so).
static __attribute__((noinline)) void executable_resolve_symbols(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, SymbolId first, SymbolId symbol_end, int64_t* absolute_bounds, ExecutableLaneError* error)
{
    LinkSymbols* symbols = &link->symbols;
    const AtomId* atom_of = symbols->atom;
    const uint64_t* value_of = symbols->value;
    const uint32_t* slot_of = symbols->got_slot;
    uint32_t* reference_of = symbols->reference;
    const uint8_t* class_of = link->atoms.class;
    const uint64_t* address_of = link->atoms.address;
    uint8_t* got = shared->got;
    const bool takes_ifuncs = shared->ifuncs;
    const bool library = shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED;
    const uint64_t base = layout->base;
    ExecutableAbsoluteBounds bounds = {
        .lowest = _mm512_set1_epi32(INT32_MAX),
        .highest = _mm512_set1_epi32(INT32_MIN),
    };
    // 16 symbols at a time. Those in an atom that isn't thread-local, as most are, less the IFUNCs: their classes and
    // addresses by gathers, their references and GOT slots in vectors, and a slot's value written one at a time. The
    // class gather reads 4 bytes, so an atom must be 3 below the end of the class column (and its id fit a gather's
    // signed index). A block with any other symbol goes whole to executable_resolve_mixed (#3454: a static link with
    // libc has one such symbol or two in a fifth of its blocks).
    const uint64_t gather_limit = link->atoms.capacity > 3 ? link->atoms.capacity - 3 : 0;
    const __m512i limit = _mm512_set1_epi32((int)(gather_limit < INT32_MAX ? gather_limit : INT32_MAX));
    for (SymbolId block = first; block < symbol_end; block += 16)
    {
        const __mmask16 lanes = executable_block_lanes(block, symbol_end);
        const __m512i atoms = _mm512_maskz_loadu_epi32(lanes, atom_of + block);
        const __mmask16 defined = _mm512_mask_cmpneq_epi32_mask(lanes, atoms, _mm512_setzero_si512()) & _mm512_mask_cmplt_epu32_mask(lanes, atoms, limit);
        const __m512i classes = _mm512_and_si512(_mm512_mask_i32gather_epi32(_mm512_setzero_si512(), defined, atoms, class_of, 1), _mm512_set1_epi32(0xff));
        const __mmask16 tls = _mm512_mask_cmpeq_epi32_mask(defined, classes, _mm512_set1_epi32(BUSTER_LINK_CLASS_TDATA)) |
                              _mm512_mask_cmpeq_epi32_mask(defined, classes, _mm512_set1_epi32(BUSTER_LINK_CLASS_TBSS));
        const uint32_t ifuncs = takes_ifuncs ? executable_bits16(shared->ifunc_bits, shared->words_per_lane, block) & lanes : 0;
        // A shared library's preemptible definitions keep the references of their stubs (executable_place's), and
        // their GOT slots 0, which the loader fills.
        const uint32_t preempted = library ? executable_bits16(shared->dynamic_bits, shared->words_per_lane, block) & lanes : 0;
        const uint32_t stubbed = preempted != 0 ? executable_bits16(shared->stub_marks, shared->words_per_lane, block) & preempted : 0;
        // A block of symbols in an atom that isn't thread-local, less the IFUNCs, as most are, takes the block's own
        // lanes for its mask, so that the addresses' gathers don't wait for the classes' (through the mask, they took
        // the symbols' phase of 180,000 functions from 202 to 232 us). Any other block goes whole, by masks of what
        // its symbols are.
        const __mmask16 plain_lanes = (__mmask16)(defined & ~tls & ~ifuncs);
        if (BUSTER_LIKELY(plain_lanes == lanes))
        {
            executable_resolve_plain(shared, block, lanes, atoms, preempted, stubbed, value_of, slot_of, reference_of, address_of, got, base);
        }
        else
        {
            executable_resolve_mixed(link, shared, layout, block, lanes, atoms, defined, tls, ifuncs, &bounds, error);
        }
    }
    // The lanes' bounds: with no absolute symbol the lowest stays above the highest.
    const int64_t lowest = _mm512_reduce_min_epi32(bounds.lowest);
    const int64_t highest = _mm512_reduce_max_epi32(bounds.highest);
    absolute_bounds[0] = lowest <= highest && lowest < absolute_bounds[0] ? lowest : absolute_bounds[0];
    absolute_bounds[1] = lowest <= highest && highest > absolute_bounds[1] ? highest : absolute_bounds[1];
}

// The stubs of a word's dynamic symbols that have them (`marks`): an import's, and a shared library's preemptible
// definition's that a call reaches. Each jumps through its symbol's GOT slot, which the loader fills, as
// executable_write_stub writes one. Their references are their stubs' addresses (executable_place's), which the blocks
// leave as they are; executable_place numbers these stubs after the IFUNCs' in the symbols' order, so that a word's are
// one after another. 16 symbols at a time: the stubs' references and slots compressed into the low lanes, each stub's
// 8 bytes made in a 64-bit lane, and stored from the first stub's place. After the blocks rather than in them: a plain
// block's stubs each read their reference from the bytes the block's masked store had just written (leaving those
// lanes as they were), and waited for it (#4480).
static inline __attribute__((always_inline)) void executable_write_dynamic_stubs(const ExecutableLayout* layout, const uint32_t* reference_of, const uint32_t* slot_of, uint8_t* stub_bytes, uint64_t first, uint64_t marks)
{
    // A stub's field is its slot's address less the end of its jmp, the stub's first 6 bytes: modulo 2^32, as the
    // field is.
    const __m512i got_less = _mm512_set1_epi32((int)(uint32_t)(layout->sections[EXECUTABLE_SECTION_GOT].address - 6));
    // ff 25 (jmp *disp32(%rip)), the field, and 66 90 (a 2-byte nop).
    const __m512i opcodes = _mm512_set1_epi64((int64_t)0x9066000000000000ull | 0x25ff);
    const uint32_t stubs_address = (uint32_t)layout->sections[EXECUTABLE_SECTION_PLT_GOT].address;
    uint8_t* at = stub_bytes + (reference_of[first + (uint64_t)__builtin_ctzll(marks)] - stubs_address);
    for (uint32_t part = 0; part < 4; part += 1)
    {
        const __mmask16 marked = (__mmask16)(marks >> (16 * part));
        const __m512i references = _mm512_maskz_compress_epi32(marked, _mm512_maskz_loadu_epi32(marked, reference_of + first + 16 * part));
        const __m512i slots = _mm512_maskz_compress_epi32(marked, _mm512_maskz_loadu_epi32(marked, slot_of + first + 16 * part));
        const __m512i fields = _mm512_sub_epi32(_mm512_add_epi32(got_less, _mm512_slli_epi32(slots, 3)), references);
        const __m512i low = _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(_mm512_castsi512_si256(fields)), 16), opcodes);
        const __m512i high = _mm512_or_si512(_mm512_slli_epi64(_mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(fields, 1)), 16), opcodes);
        const uint32_t count = (uint32_t)__builtin_popcount(marked);
        _mm512_mask_storeu_epi64(at, (__mmask8)_bzhi_u32(0xff, count), low);
        _mm512_mask_storeu_epi64(at + 64, (__mmask8)(_bzhi_u32(0xffff, count) >> 8), high);
        at += BUSTER_EXECUTABLE_STUB_BYTES * count;
    }
}

// Fills this lane's range of the symbols' references and their GOT slots, and of the chunks' boundaries. Most symbols
// are in an atom that isn't thread-local, whose reference comes from the columns directly, 16 symbols a step; a block
// with any other symbol gets every lane's reference by masks of what its symbols are (executable_resolve_mixed), and
// in a static executable, the lane's lowest and highest reference of an absolute symbol, for the patch's range proof.
// An IFUNC of an executable that takes them is such a symbol: one with a stub keeps its reference (the stub's, from
// executable_place) and gets the stub's bytes, and its GOT slot holds the stub's address when the stub stands for its
// address; the GOT slot of each other stays 0, which an IRELATIVE relocation fills at startup (that of one whose stub
// only calls reach is the stub's). The dynamic symbols come after, by this lane's range of the bitsets' words (as
// executable_mark_symbols counts them): the stubs of those that have them (executable_write_dynamic_stubs), and the
// undefined ones' references (a stub's address from executable_place, or address 0) and their .dynsym entries, names
// and versions, after the lanes' before them, with their indices; the other symbols' indices are 0. Then the RELR words of
// this lane's range of the written pieces (executable_written_pieces) before and after the GOT's. Failures go to
// `error`.
static void executable_resolve(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, uint32_t lane, ExecutableLaneError* error)
{
    LinkSymbols* symbols = &link->symbols;
    const bool dynamic = layout->dynamic;
    uint8_t* stub_bytes = shared->section_bytes[EXECUTABLE_SECTION_PLT_GOT];
    const Range64 symbol_range = lane_range(symbols->count - 1);
    int64_t absolute_bounds[2] = { INT64_MAX, INT64_MIN };
    executable_resolve_symbols(link, shared, layout, (SymbolId)symbol_range.begin + 1, (SymbolId)symbol_range.end + 1, absolute_bounds, error);
    shared->absolute_bounds[2 * lane] = absolute_bounds[0];
    shared->absolute_bounds[2 * lane + 1] = absolute_bounds[1];
    uint64_t entry = 1;
    uint64_t name_offset = 1;
    for (uint32_t other = 0; dynamic && other < lane; other += 1)
    {
        entry += shared->dynamic_counts[other].symbols;
        name_offset += shared->dynamic_counts[other].name_bytes;
    }
    Elf64_Sym* dynsym = (Elf64_Sym*)shared->section_bytes[EXECUTABLE_SECTION_DYNSYM];
    Elf64_Half* versym = (Elf64_Half*)shared->section_bytes[EXECUTABLE_SECTION_VERSYM];
    uint8_t* dynstr = shared->section_bytes[EXECUTABLE_SECTION_DYNSTR];
    const Range64 words = lane_range(dynamic ? shared->words_per_lane : 0);
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        const uint64_t first = 64 * word;
        const uint64_t stubbed_word = shared->stub_marks[word] & shared->dynamic_bits[word];
        if (stubbed_word != 0)
        {
            executable_write_dynamic_stubs(layout, symbols->reference, symbols->got_slot, stub_bytes, first, stubbed_word);
        }
        // The undefined ones, neither in an atom nor absolute (executable_is_defined), by masks of the word's symbols: a
        // shared library's preemptible definitions are exports (executable_number_exports).
        const uint64_t dynamic_word = shared->dynamic_bits[word];
        uint64_t defined = 0;
        if (dynamic_word != 0)
        {
            const __m512i sources = _mm512_maskz_loadu_epi8(dynamic_word, symbols->source + first);
            defined = _mm512_mask_cmpeq_epi8_mask(dynamic_word, sources, _mm512_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE));
            for (uint32_t part = 0; part < 4; part += 1)
            {
                const __mmask16 marked = (__mmask16)(dynamic_word >> (16 * part));
                const __m512i atoms = _mm512_maskz_loadu_epi32(marked, symbols->atom + first + 16 * part);
                defined |= (uint64_t)_mm512_mask_test_epi32_mask(marked, atoms, atoms) << (16 * part);
            }
        }
        uint64_t undefined = dynamic_word & ~defined;
        // A canonical PLT entry's symbol (#4950) is defined at its stub, not undefined.
        if (shared->canonical_bits != 0)
        {
            undefined &= ~shared->canonical_bits[word];
        }

        for (uint64_t left = undefined; left != 0; left &= left - 1)
        {
            // A stub's address, or address 0 (its fixups reach it through the GOT or the loader). Its GOT slot holds 0
            // (executable_prepare's), which the loader replaces.
            const SymbolId symbol = (SymbolId)(first + (uint64_t)__builtin_ctzll(left));
            const bool stubbed = (stubbed_word >> (symbol % 64) & 1) != 0;
            symbols->reference[symbol] = stubbed ? symbols->reference[symbol] : (uint32_t)(0 - layout->base);
            // Undefined, at its binding and type with default visibility; versioned at its import's version (the
            // executable's number for it), as unversioned for an import without one, or for a weak reference to
            // nothing as local (lld's 0).
            const bool import = symbols->source[symbol] == BUSTER_LINK_SOURCE_RUNTIME_SHARED || symbols->source[symbol] == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
            const NameId name = symbols->name[symbol];
            const uint64_t length = link->names.length[name];
            memcpy(dynstr + name_offset, link->names.bytes[name], length);
            dynstr[name_offset + length] = 0;
            dynsym[entry] = (Elf64_Sym){
                .st_name = (uint32_t)name_offset,
                .st_info = link_symbol_elf_info(symbols->flags[symbol]),
                .st_other = (uint8_t)(symbols->flags[symbol] >> 6),
                .st_shndx = SHN_UNDEF,
            };
            const uint16_t version = import ? symbols->version[symbol] : 0;
            const uint16_t number = version < shared->version_limit ? shared->version_numbers[version] : 0;
            if (versym != 0)
            {
                versym[entry] = import ? (number != 0 ? number : VER_NDX_GLOBAL) : VER_NDX_LOCAL;
            }
            symbols->dynamic_index[symbol] = (uint32_t)entry;
            entry += 1;
            name_offset += length + 1;
        }
    }
    const Range64 boundary_range = lane_range(layout->chunk_count - 1);
    for (uint64_t chunk = boundary_range.begin + 1; chunk < boundary_range.end + 1; chunk += 1)
    {
        shared->boundaries[chunk] = executable_chunk_boundary(link, shared->frame_pool, shared->pieces, layout->piece_count, chunk * BUSTER_EXECUTABLE_CHUNK_BYTES);
    }
    uint64_t before = 0;
    uint64_t after = 0;
    const uint64_t got_piece = layout->section_piece[EXECUTABLE_SECTION_GOT];
    const Range64 written = executable_written_pieces(layout);
    const Range64 piece_range = lane_range(dynamic && shared->relr ? written.end - written.begin : 0);
    for (uint64_t piece = written.begin + piece_range.begin; piece < written.begin + piece_range.end; piece += 1)
    {
        const AtomId atom = shared->pieces[piece].atom;
        const uint64_t words_of_atom = atom != 0 ? shared->relr_words[atom] & BUSTER_EXECUTABLE_RELR_WORDS : 0;
        // A link without a GOT has its piece 0, the headers', before every atom.
        before += piece < got_piece ? words_of_atom : 0;
        after += piece < got_piece ? 0 : words_of_atom;
    }
    if (dynamic)
    {
        shared->dynamic_counts[lane].relr_before_got = before;
        shared->dynamic_counts[lane].relr_after_got = after;
    }
}

// The IRELATIVE relocations of an executable that takes IFUNCs, at `rela`: a static executable's .rela.iplt, or the end
// of a PIE's .rela.dyn. In slot order: this lane's range of the GOT's words, the GOT slots of its IFUNCs without stubs
// (executable_ifunc_slots), then the IFUNCs' stubs' slots, each after the lanes' before it. An IRELATIVE relocation's
// addend is the IFUNC's own address, its resolver's, which fills the slot when called: libc.a's startup calls a static
// executable's between __rela_iplt_start and __rela_iplt_end and a static PIE's as it relocates itself, and the loader a
// dynamic PIE's, after the others in .rela.dyn, as lld's .rela.dyn has its .iplt's relocations last.
static void executable_irelative_relocations(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, Elf64_Rela* rela, uint32_t lanes, uint32_t lane)
{
    uint64_t index = 0;
    uint64_t stub_index = 0;
    uint64_t before_stubs = 0;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        index += other < lane ? shared->dynamic_counts[other].irelatives : 0;
        stub_index += other < lane ? shared->dynamic_counts[other].ifunc_stubs : 0;
        before_stubs += shared->dynamic_counts[other].irelatives;
    }
    const uint64_t got = layout->base + layout->sections[EXECUTABLE_SECTION_GOT].address;
    const Range64 words = lane_range(shared->words_per_lane);
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        for (uint64_t left = executable_ifunc_slots(link, shared, word, shared->got_marks[word]); left != 0; left &= left - 1)
        {
            const SymbolId symbol = (SymbolId)(64 * word + (uint64_t)__builtin_ctzll(left));
            rela[index] = (Elf64_Rela){
                .r_offset = got + 8 * (uint64_t)link->symbols.got_slot[symbol],
                .r_info = ELF64_R_INFO(0, R_X86_64_IRELATIVE),
                .r_addend = (int64_t)(layout->base + link->atoms.address[link->symbols.atom[symbol]] + link->symbols.value[symbol]),
            };
            index += 1;
        }
        for (uint64_t left = shared->stub_marks[word] & shared->ifunc_bits[word]; left != 0; left &= left - 1)
        {
            const SymbolId symbol = (SymbolId)(64 * word + (uint64_t)__builtin_ctzll(left));
            rela[before_stubs + stub_index] = (Elf64_Rela){
                .r_offset = got + 8 * (layout->stub_slot + stub_index),
                .r_info = ELF64_R_INFO(0, R_X86_64_IRELATIVE),
                .r_addend = (int64_t)(layout->base + link->atoms.address[link->symbols.atom[symbol]] + link->symbols.value[symbol]),
            };
            stub_index += 1;
        }
    }
}

// A dynamic PIE's .rela.dyn: this lane's range of the GOT's words (the slots the loader relocates, in slot order) and
// of the atoms (the ABS64 fixups of the atoms the loader writes that .relr.dyn doesn't hold, in fixup order), each at
// its place after the lanes' before it: RELATIVE relocations first (the GOT's, then the fixups'), then the others
// (likewise), so that DT_RELACOUNT counts the first ones. A RELATIVE relocation's addend is the address at base 0; a
// SYMBOLIC one names its target's .dynsym entry: GLOB_DAT or TPOFF64 for a slot, R_X86_64_64 with the fixup's addend
// for a fixup. The slots by class come from the bitsets, and with RELR only the atoms that executable_classify found
// .rela.dyn relocations in (BUSTER_EXECUTABLE_RELR_RELA) are read again.
static void executable_dynamic_relocations(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableDynamic* dynamic,
                                           const ExecutableDynamicTotals* totals, const ExecutableFilter* filter, uint32_t lane)
{
    Elf64_Rela* rela = (Elf64_Rela*)shared->section_bytes[EXECUTABLE_SECTION_RELA_DYN];
    const uint64_t relative_total = totals->got_relative + totals->abs64_relative;
    uint64_t got_relative = 0;
    uint64_t got_symbolic = relative_total;
    uint64_t abs64_relative = totals->got_relative;
    uint64_t abs64_symbolic = relative_total + totals->got_symbolic;
    uint64_t got_tpoff = relative_total + totals->got_symbolic + totals->abs64_symbolic;
    uint64_t got_tlsgd = relative_total + totals->got_symbolic + totals->abs64_symbolic + totals->got_tpoff;
    for (uint32_t other = 0; other < lane; other += 1)
    {
        got_relative += shared->dynamic_counts[other].got_relative;
        got_symbolic += shared->dynamic_counts[other].got_symbolic;
        abs64_relative += shared->dynamic_counts[other].abs64_relative;
        abs64_symbolic += shared->dynamic_counts[other].abs64_symbolic;
        got_tpoff += shared->dynamic_counts[other].got_tpoff;
        got_tlsgd += shared->dynamic_counts[other].tlsgd_relocations;
    }
    const ExecutableSectionLayout* tdata = &layout->sections[EXECUTABLE_SECTION_TDATA];
    const LinkSymbols* symbols = &link->symbols;
    const uint64_t got = layout->base + layout->sections[EXECUTABLE_SECTION_GOT].address;
    const Range64 words = lane_range(shared->words_per_lane);
    for (uint64_t word = words.begin; word < words.end; word += 1)
    {
        const uint64_t marks = shared->got_marks[word];
        for (uint64_t left = shared->relr ? 0 : executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_RELATIVE); left != 0; left &= left - 1)
        {
            const SymbolId symbol = (SymbolId)(word * 64 + (uint64_t)__builtin_ctzll(left));
            const uint64_t far = shared->far_addresses != 0 ? shared->far_addresses[symbol] : 0;
            rela[got_relative] = (Elf64_Rela){
                .r_offset = got + 8 * (uint64_t)symbols->got_slot[symbol],
                .r_info = ELF64_R_INFO(0, R_X86_64_RELATIVE),
                .r_addend = far != 0 ? (int64_t)far : (int64_t)layout->base + (int32_t)symbols->reference[symbol],
            };
            got_relative += 1;
        }
        for (uint64_t left = executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC); left != 0; left &= left - 1)
        {
            const SymbolId symbol = (SymbolId)(word * 64 + (uint64_t)__builtin_ctzll(left));
            // A canonical PLT entry's slot is JUMP_SLOT (#5553): its undefined symbol has the stub's address, so
            // the loader's PLT lookup skips it and fills the slot with the library's definition.
            const bool canonical = shared->canonical_bits != 0 && executable_bit(shared->canonical_bits, symbol);
            const uint32_t type = executable_is_tls(link, symbol) ? R_X86_64_TPOFF64 : canonical ? R_X86_64_JUMP_SLOT : R_X86_64_GLOB_DAT;
            rela[got_symbolic] = (Elf64_Rela){
                .r_offset = got + 8 * (uint64_t)symbols->got_slot[symbol],
                .r_info = ELF64_R_INFO(symbols->dynamic_index[symbol], type),
                .r_addend = 0,
            };
            got_symbolic += 1;
        }
        // A shared library's own thread-locals: their offsets in the TLS segment, to which the loader adds the
        // library's TLS block's from the thread pointer.
        for (uint64_t left = executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_TPOFF); left != 0; left &= left - 1)
        {
            const SymbolId symbol = (SymbolId)(word * 64 + (uint64_t)__builtin_ctzll(left));
            rela[got_tpoff] = (Elf64_Rela){
                .r_offset = got + 8 * (uint64_t)symbols->got_slot[symbol],
                .r_info = ELF64_R_INFO(0, R_X86_64_TPOFF64),
                .r_addend = (int64_t)(link->atoms.address[symbols->atom[symbol]] + symbols->value[symbol] - tdata->address),
            };
            got_tpoff += 1;
        }
        const uint64_t descriptors = shared->tlsdesc_marks != 0 ? shared->tlsdesc_marks[word] : 0;
        const uint64_t general = shared->tlsgd_marks != 0 ? shared->tlsgd_marks[word] : 0;
        for (uint64_t left = general | descriptors; left != 0; left &= left - 1)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(left);
            const SymbolId symbol = (SymbolId)(word * 64 + bit);
            const bool symbolic = executable_bit(shared->dynamic_bits, symbol);
            const uint32_t index = symbolic ? symbols->dynamic_index[symbol] : 0;
            // The offset in the TLS segment of a symbol that the loader doesn't look up; the module base's is 0.
            const uint64_t offset = !symbolic && symbols->atom[symbol] != 0 ? (uint64_t)((int64_t)(int32_t)symbols->reference[symbol] + (int64_t)layout->tls_block) : 0;
            if ((descriptors >> bit & 1) != 0)
            {
                // A TLSDESC pair takes one R_X86_64_TLSDESC relocation, as GNU ld and lld write it (#4944), whose
                // addend is that offset.
                rela[got_tlsgd] = (Elf64_Rela){
                    .r_offset = got + 8 * executable_pair_slot(shared->tlsgd_slots[symbol], BUSTER_LINK_FIXUP_GOTPC32_TLSDESC),
                    .r_info = ELF64_R_INFO(index, R_X86_64_TLSDESC),
                    .r_addend = (int64_t)offset,
                };
                got_tlsgd += 1;
            }
            if ((general >> bit & 1) == 0)
            {
                continue;
            }
            const uint64_t slot = executable_pair_slot(shared->tlsgd_slots[symbol], BUSTER_LINK_FIXUP_TLSGD);
            rela[got_tlsgd] = (Elf64_Rela){
                .r_offset = got + 8 * slot,
                .r_info = ELF64_R_INFO(index, R_X86_64_DTPMOD64),
                .r_addend = 0,
            };
            got_tlsgd += 1;
            if (symbolic)
            {
                rela[got_tlsgd] = (Elf64_Rela){
                    .r_offset = got + 8 * (slot + 1),
                    .r_info = ELF64_R_INFO(index, R_X86_64_DTPOFF64),
                    .r_addend = 0,
                };
                got_tlsgd += 1;
            }
            else
            {
                memcpy(shared->got + 8 * (slot + 1), &offset, sizeof(offset));
            }
        }
    }
    if (lane == 0 && totals->tlsld)
    {
        const uint64_t at = relative_total + totals->got_symbolic + totals->abs64_symbolic + totals->got_tpoff + totals->tlsgd_relocations;
        rela[at] = (Elf64_Rela){
            .r_offset = got + 8 * layout->tlsld_slot,
            .r_info = ELF64_R_INFO(0, R_X86_64_DTPMOD64),
            .r_addend = 0,
        };
    }
    // The copies, after the others but the IRELATIVE ones, as lld writes them: each at its definition, against its
    // .dynsym entry, an export's.
    if (lane == 0)
    {
        const uint64_t at = relative_total + totals->got_symbolic + totals->abs64_symbolic + totals->got_tpoff + totals->tlsgd_relocations + (totals->tlsld ? 1 : 0);
        for (uint32_t c = 0; c < dynamic->copy_count; c += 1)
        {
            const SymbolId copy = dynamic->copies[c];
            rela[at + c] = (Elf64_Rela){
                .r_offset = layout->base + link->atoms.address[symbols->atom[copy]],
                .r_info = ELF64_R_INFO(symbols->dynamic_index[copy], R_X86_64_COPY),
                .r_addend = 0,
            };
        }
    }
    const LinkAtoms* atoms = &link->atoms;
    const LinkFixups* fixups = &link->fixups;
    const Range64 range = lane_range(atoms->count - 1);
    const AtomId atoms_end = (AtomId)range.end + 1;
    for (AtomId first = (AtomId)range.begin + 1; first < atoms_end; first += 64)
    {
        const uint64_t remaining = atoms_end - first;
        const uint64_t valid = remaining >= 64 ? ~0ull : (1ull << remaining) - 1;
        // The written atoms, and with -z notext the text atoms whose ABS64s the counts classified (#5034).
        uint64_t selected = executable_written_atoms(atoms, shared, first, valid);
        if (shared->notext)
        {
            selected |= executable_text_atoms(atoms, first, valid);
        }
        for (uint64_t written = selected; written != 0; written &= written - 1)
        {
            const AtomId atom = first + (AtomId)__builtin_ctzll(written);
            const bool skipped = shared->relr && (shared->relr_words[atom] & BUSTER_EXECUTABLE_RELR_RELA) == 0;
            const FixupId begin = atoms->fixup_begin[atom];
            const FixupId end = skipped ? begin : begin + atoms->fixup_count[atom];
            for (FixupId group = begin; group < end; group += 16)
            {
                const uint32_t count = end - group < 16 ? (uint32_t)(end - group) : 16;
                const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count);
                const __mmask16 outside_mask = executable_filter_test(filter, _mm512_maskz_loadu_epi32(lanes, fixups->target + group), lanes);
                for (uint32_t k = 0; k < count; k += 1)
                {
                    const FixupId fixup = group + k;
                    const uint8_t kind = fixups->kind[fixup];
                    const SymbolId target = fixups->target[fixup];
                    const bool outside = ((outside_mask >> k) & 1) != 0;
                    const uint8_t class = (kind & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64 ? executable_abs64_class(link, shared, target, atoms->class[atom], outside)
                                                                                                         : BUSTER_EXECUTABLE_RELOCATION_NONE;
                    const bool packed = shared->relr && executable_relr_eligible(atoms->alignment_log2[atom], fixups->offset[fixup]);
                    const int64_t addend = (kind & BUSTER_LINK_FIXUP_WIDE) != 0 ? fixups->wide_addends[(uint32_t)fixups->addend[fixup]] : fixups->addend[fixup];
                    const uint64_t place = layout->base + atoms->address[atom] + fixups->offset[fixup];
                    if (class == BUSTER_EXECUTABLE_RELOCATION_RELATIVE && !packed)
                    {
                        const uint64_t far = shared->far_addresses != 0 ? shared->far_addresses[target] : 0;
                        const uint64_t value_at_base = far != 0 ? far : layout->base + (uint64_t)(int64_t)(int32_t)symbols->reference[target];
                        rela[abs64_relative] = (Elf64_Rela){
                            .r_offset = place,
                            .r_info = ELF64_R_INFO(0, R_X86_64_RELATIVE),
                            // The loader adds B + A modulo 2^64 (#4819): a wide addend is computed unsigned, never signed.
                            .r_addend = (int64_t)(value_at_base + (uint64_t)addend),
                        };
                        abs64_relative += 1;
                    }
                    else if (class == BUSTER_EXECUTABLE_RELOCATION_SYMBOLIC)
                    {
                        rela[abs64_symbolic] = (Elf64_Rela){
                            .r_offset = place,
                            .r_info = ELF64_R_INFO(symbols->dynamic_index[target], R_X86_64_64),
                            .r_addend = addend,
                        };
                        abs64_symbolic += 1;
                    }
                }
            }
        }
    }
}

// A dynamic PIE's GOT slots in .relr.dyn: this lane's range of the GOT's words of marks, each word's RELATIVE slots an
// address entry and, with more than one, a bitmap, at `words`. A word's marked symbols have consecutive slots from its
// first one's, so the RELATIVE ones' ranks among them (a pext of the bitsets) are the slots: the lowest the address
// entry's, the others the bitmap's bits, as executable_relr_add sets them. The slots hold their addresses at base 0
// (executable_resolve).
static void executable_got_relr(const Link* link, const ExecutableShared* shared, const ExecutableLayout* layout, uint64_t* words)
{
    const uint64_t got = layout->base + layout->sections[EXECUTABLE_SECTION_GOT].address;
    const Range64 range = lane_range(shared->words_per_lane);
    uint64_t at = 0;
    for (uint64_t word = range.begin; words != 0 && word < range.end; word += 1)
    {
        const uint64_t marks = shared->got_marks[word];
        const uint64_t relative = executable_slots_of_class(link, shared, word, marks, BUSTER_EXECUTABLE_RELOCATION_RELATIVE);
        if (relative != 0)
        {
            const uint64_t first_slot = link->symbols.got_slot[word * 64 + (uint64_t)__builtin_ctzll(marks)];
            const uint64_t ranks = _pext_u64(relative, marks);
            const uint64_t lowest = (uint64_t)__builtin_ctzll(ranks);
            // The ranks after the lowest, at most 63 of them.
            const uint64_t rest = ranks >> lowest >> 1;
            words[at] = got + 8 * (first_slot + lowest);
            if (rest != 0)
            {
                words[at + 1] = rest << 1 | 1;
            }
            at += rest != 0 ? 2 : 1;
        }
    }
}

// A dynamic PIE's .relr.dyn, in address order: the atoms' words before the GOT's piece, the GOT's slots' words
// (executable_got_relr), then the atoms' words after it; this lane's ranges of the written pieces
// (executable_written_pieces, in file order, which is address order) and of the GOT's words each at its place within
// its part. A dense atom's words come from its first fixup's address and its fixup count (executable_relr_dense);
// another's are its RELATIVE ABS64 fixups at even addresses encoded again, which the field's bytes give the addend of
// (the patch writes S + A there).
static void executable_relr_relocations(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableFilter* filter, uint32_t lane,
                                        uint32_t lanes)
{
    uint64_t* words = (uint64_t*)shared->section_bytes[EXECUTABLE_SECTION_RELR_DYN];
    // The words of the atoms before the GOT's piece, the GOT's, then the atoms' after it: each lane's at its place
    // within each.
    uint64_t before = 0;
    uint64_t got_words = 0;
    uint64_t at = 0;
    uint64_t got_at = 0;
    uint64_t after_at = 0;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        const ExecutableDynamicCounts* counts = &shared->dynamic_counts[other];
        before += counts->relr_before_got;
        got_words += counts->got_relr_words;
        at += other < lane ? counts->relr_before_got : 0;
        got_at += other < lane ? counts->got_relr_words : 0;
        after_at += other < lane ? counts->relr_after_got : 0;
    }
    got_at += before;
    after_at += before + got_words;
    executable_got_relr(link, shared, layout, words != 0 ? words + got_at : 0);
    const uint64_t got_piece = layout->section_piece[EXECUTABLE_SECTION_GOT];
    const LinkAtoms* atoms = &link->atoms;
    const LinkFixups* fixups = &link->fixups;
    const Range64 written = executable_written_pieces(layout);
    const Range64 piece_range = lane_range(written.end - written.begin);
    const uint64_t first_piece = written.begin + piece_range.begin;
    // A range that starts after the GOT's piece is all after it; one that has it moves past the GOT's words there.
    at = first_piece > got_piece ? after_at : at;
    for (uint64_t piece = first_piece; words != 0 && piece < written.begin + piece_range.end; piece += 1)
    {
        at = piece == got_piece ? after_at : at;
        const AtomId atom = shared->pieces[piece].atom;
        const uint32_t marked = atom != 0 ? shared->relr_words[atom] : 0;
        const FixupId begin = atom != 0 ? atoms->fixup_begin[atom] : 0;
        const uint64_t address = atom != 0 ? layout->base + atoms->address[atom] : 0;
        if ((marked & BUSTER_EXECUTABLE_RELR_DENSE) != 0)
        {
            at += executable_relr_dense(words + at, address + fixups->offset[begin], atoms->fixup_count[atom]);
        }
        else if ((marked & BUSTER_EXECUTABLE_RELR_WORDS) != 0)
        {
            ExecutableRelr relr = {
                .words = words + at,
            };
            const FixupId atom_end = begin + atoms->fixup_count[atom];
            for (FixupId group = begin; group < atom_end; group += 16)
            {
                const uint32_t count = atom_end - group < 16 ? (uint32_t)(atom_end - group) : 16;
                const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count);
                const __mmask16 outside_mask = executable_filter_test(filter, _mm512_maskz_loadu_epi32(lanes, fixups->target + group), lanes);
                for (uint32_t k = 0; k < count; k += 1)
                {
                    const FixupId fixup = group + k;
                    const SymbolId target = fixups->target[fixup];
                    const bool outside = ((outside_mask >> k) & 1) != 0;
                    const bool abs64 = (fixups->kind[fixup] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_ABS64;
                    const bool relative = abs64 && executable_abs64_class(link, shared, target, atoms->class[atom], outside) == BUSTER_EXECUTABLE_RELOCATION_RELATIVE;
                    if (relative && executable_relr_eligible(atoms->alignment_log2[atom], fixups->offset[fixup]))
                    {
                        executable_relr_add(&relr, address + fixups->offset[fixup]);
                    }
                }
            }
            executable_relr_end(&relr);
            at += relr.count;
        }
    }
}

// A PIE's sections that lane 0 writes once the symbols are resolved: the exports' .dynsym entries, names and versions
// after the undefined ones, in .gnu.hash's order (by bucket, a counting sort that keeps ExecutableDynamic's order within
// one), their indices, and .gnu.hash; the library's name and the needed versions' after the names in .dynstr, and
// .gnu.version_r; and .dynamic. A static PIE's .dynsym has the null symbol alone, and its .gnu.hash no symbols, as lld
// writes them. Returns false if the arena can't hold the exports' hashes and order.
// In the dynamic sections' phase: this lane's exports (executable_place_exports placed them), each one's name in .dynstr,
// after the lanes' before this one's (the exports' names are in ExecutableDynamic.exports' order), its .dynsym entry at
// its place, its version (global), its hash in .gnu.hash's chain with the low bit set for its bucket's last, and its
// two Bloom bits (by bits 0 to 5 and 26 to 31 of its hash, in the word bits 6 and up select), one OR of a word, atomic
// with more than one lane, since the lanes' exports share words; and this lane's range of .gnu.hash's buckets, each
// one's first .dynsym index, or 0 for none. executable_prepare zeroed .gnu.hash, and lane 0 writes its header.
// executable_symbol_sections': the allocated section a boundary address belongs to.
static uint16_t executable_boundary_section(const ExecutableLayout* layout, uint64_t address);

static void executable_write_exports(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableDynamic* dynamic,
                                     const ExecutableDynamicTotals* totals, uint32_t lane, uint32_t lanes)
{
    const LinkSymbols* symbols = &link->symbols;
    const uint32_t buckets = shared->buckets;
    Elf64_Sym* dynsym = (Elf64_Sym*)shared->section_bytes[EXECUTABLE_SECTION_DYNSYM];
    Elf64_Half* versym = (Elf64_Half*)shared->section_bytes[EXECUTABLE_SECTION_VERSYM];
    uint8_t* dynstr = shared->section_bytes[EXECUTABLE_SECTION_DYNSTR];
    uint8_t* gnu_hash = shared->section_bytes[EXECUTABLE_SECTION_GNU_HASH];
    uint64_t* bloom = gnu_hash != 0 ? (uint64_t*)(gnu_hash + 16) : 0;
    uint8_t* bucket_bytes = gnu_hash != 0 ? gnu_hash + 16 + 8 * totals->bloom_words : 0;
    uint8_t* chain = gnu_hash != 0 ? bucket_bytes + 4 * (uint64_t)buckets : 0;
    const ExecutableSectionLayout* tdata = &layout->sections[EXECUTABLE_SECTION_TDATA];
    uint64_t name_offset = totals->export_names;
    for (uint32_t other = 0; other < lane; other += 1)
    {
        name_offset += shared->export_name_bytes[other];
    }
    uint64_t local_bloom[256];
    const bool use_local_bloom = lanes > 1 && totals->bloom_words != 0 && totals->bloom_words <= 256;
    if (use_local_bloom)
    {
        memset(local_bloom, 0, totals->bloom_words * sizeof(uint64_t));
    }
    const Range64 range = lane_range(dynamic->export_count);
    for (uint64_t e = range.begin; e < range.end; e += 1)
    {
        const SymbolId symbol = dynamic->exports[e];
        const uint32_t hash = shared->export_hashes[e];
        const uint32_t place = shared->export_places[e];
        const uint32_t b = hash % buckets;
        const uint32_t index = (uint32_t)(1 + totals->undefined + place);
        const NameId name = symbols->name[symbol];
        const uint64_t length = link->names.length[name];
        memcpy(dynstr + name_offset, link->names.bytes[name], length);
        dynstr[name_offset + length] = 0;
        // Defined in its atom's section at its address, or for a TLS symbol at its offset in the TLS segment. A
        // linker-defined bound's address is its bound atoms', in the section that holds them, as GNU ld's entry is.
        const AtomId atom = symbols->atom[symbol];
        const bool tls = executable_is_tls(link, symbol);
        uint16_t shndx = SHN_ABS;
        uint64_t address = (uint64_t)(int64_t)(int32_t)symbols->reference[symbol];
        const bool canonical = shared->canonical_bits != 0 && executable_bit(shared->canonical_bits, symbol);
        if (atom != 0)
        {
            const uint8_t section = executable_atom_section(layout, link->atoms.class[atom], link->atoms.address[atom], true);
            uint64_t start = 0;
            const uint16_t run = layout->runs_apart && executable_run_is_apart(layout, link->atoms.address[atom])
                                     ? executable_run_section(layout, &link->atoms, atom, &start)
                                     : SHN_UNDEF;
            shndx = run != SHN_UNDEF && start == 0 ? run : section != EXECUTABLE_SECTION_COUNT ? layout->section_index[section] : SHN_ABS;
            address = link->atoms.address[atom] + symbols->value[symbol];
        }
        else if (symbols->source[symbol] == BUSTER_LINK_SOURCE_LINKER)
        {
            // In its section, not absolute: the loader adds the load address to the one and not to the other.
            uint64_t offset = 0;
            if (executable_linker_value(link, layout, symbol, &offset))
            {
                shndx = executable_boundary_section(layout, offset);
                address = offset;
            }
        }
        else if (canonical)
        {
            // A canonical PLT entry (#5553): undefined with its stub's address as its value and no size, as lld and
            // GNU ld write it, so a JUMP_SLOT lookup skips it while the library's own reference binds to its stub.
            shndx = SHN_UNDEF;
        }
        dynsym[index] = (Elf64_Sym){
            .st_name = (uint32_t)name_offset,
            .st_info = link_symbol_elf_info(symbols->flags[symbol]),
            .st_other = (uint8_t)(symbols->flags[symbol] >> 6),
            .st_shndx = shndx,
            .st_value = tls ? address - tdata->address : layout->base + address,
            .st_size = canonical ? 0 : symbols->size[symbol],
        };
        if (versym != 0)
        {
            const uint16_t version = dynamic->export_versions != 0 ? dynamic->export_versions[e] : 0;
            const uint16_t ndx = (uint16_t)(version & 0x7fff);
            versym[index] = ndx > VER_NDX_GLOBAL ? (uint16_t)(shared->version_numbers[ndx] | (version & 0x8000)) : VER_NDX_GLOBAL;
        }
        if (totals->has_gnu_hash)
        {
            const uint64_t bits = 1ull << (hash % 64) | 1ull << ((hash >> 26) % 64);
            const uint64_t bloom_index = (hash / 64) % totals->bloom_words;
            if (use_local_bloom)
            {
                local_bloom[bloom_index] |= bits;
            }
            else if (lanes > 1)
            {
                __atomic_fetch_or(bloom + bloom_index, bits, __ATOMIC_RELAXED);
            }
            else
            {
                bloom[bloom_index] |= bits;
            }
            const bool last = place + 1 == shared->bucket_starts[b + 1];
            const uint32_t chained = last ? hash | 1 : hash & ~1u;
            memcpy(chain + 4 * (uint64_t)place, &chained, sizeof(chained));
        }
        name_offset += length + 1;
    }
    if (totals->has_gnu_hash && use_local_bloom)
    {
        for (uint64_t w = 0; w < totals->bloom_words; w += 1)
        {
            if (local_bloom[w] != 0)
            {
                __atomic_fetch_or(bloom + w, local_bloom[w], __ATOMIC_RELAXED);
            }
        }
    }
    if (totals->has_gnu_hash)
    {
        const Range64 bucket_range = lane_range(buckets);
        for (uint64_t b = bucket_range.begin; b < bucket_range.end; b += 1)
        {
            const uint32_t first = shared->bucket_starts[b];
            const uint32_t index = first != shared->bucket_starts[b + 1] ? (uint32_t)(1 + totals->undefined + first) : 0;
            memcpy(bucket_bytes + 4 * b, &index, sizeof(index));
        }
    }
}

// Lane 0's part of the dynamic sections, but the exports' (executable_write_exports): .gnu.hash's header, the needed
// libraries' and versions' names and .gnu.version_r, .interp, the ABI note and .dynamic.
// The ELF hash of a version name (vd_hash/vna_hash), as the loader computes it.
static uint32_t executable_elf_hash(String8 name)
{
    uint32_t hash = 0;
    for (uint64_t i = 0; i < name.length; i += 1)
    {
        hash = (hash << 4) + (uint8_t)name.pointer[i];
        const uint32_t high = hash & 0xf0000000u;
        hash ^= high >> 24;
        hash &= ~high;
    }
    return hash;
}

static bool executable_dynamic_sections(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableDynamic* dynamic, const ExecutableDynamicTotals* totals)
{
    const bool result = true;
    {
        LinkSymbols* symbols = &link->symbols;
        uint8_t* dynstr = shared->section_bytes[EXECUTABLE_SECTION_DYNSTR];
        // .gnu.hash's header: its buckets, the first export's .dynsym index, its Bloom words and its shift.
        const uint32_t header[4] = {
            shared->buckets,
            (uint32_t)(1 + totals->undefined),
            (uint32_t)totals->bloom_words,
            26,
        };
        if (totals->has_gnu_hash)
        {
            memcpy(shared->section_bytes[EXECUTABLE_SECTION_GNU_HASH], header, sizeof(header));
        }

        // The needed libraries' names, a shared library's soname, then the needed versions' names, each with its NUL,
        // and .gnu.version_r as lld lays it out: an entry per library with a needed version, in ExecutableDynamic's
        // order, then the auxiliary entries, one per needed version, in ExecutableDynamic's order, which has each
        // library's together.
        for (uint32_t l = 0; l < dynamic->library_count; l += 1)
        {
            if (totals->needed_names[l] != 0)
            {
                memcpy(dynstr + totals->needed_names[l], dynamic->libraries[l].name.pointer, dynamic->libraries[l].name.length);
                dynstr[totals->needed_names[l] + dynamic->libraries[l].name.length] = 0;
            }
        }
        if (totals->soname_name != 0)
        {
            memcpy(dynstr + totals->soname_name, dynamic->soname.pointer, dynamic->soname.length);
            dynstr[totals->soname_name + dynamic->soname.length] = 0;
        }
        if (totals->runpath_name != 0)
        {
            memcpy(dynstr + totals->runpath_name, dynamic->runpath.pointer, dynamic->runpath.length);
            dynstr[totals->runpath_name + dynamic->runpath.length] = 0;
        }
        uint8_t* verneed = shared->section_bytes[EXECUTABLE_SECTION_VERNEED];
        const uint64_t files = totals->verneed_files;
        uint64_t file = 0;
        uint64_t first_auxiliary = 0;
        for (uint32_t l = 0; l < dynamic->library_count; l += 1)
        {
            if (totals->library_versions[l] != 0)
            {
                // vn_aux is from this entry to its library's first auxiliary entry, after every library's entry.
                const Elf64_Verneed needed = {
                    .vn_version = VER_NEED_CURRENT,
                    .vn_cnt = (uint16_t)totals->library_versions[l],
                    .vn_file = (uint32_t)totals->needed_names[l],
                    .vn_aux = (uint32_t)((files - file) * sizeof(Elf64_Verneed) + first_auxiliary * sizeof(Elf64_Vernaux)),
                    .vn_next = file + 1 < files ? sizeof(Elf64_Verneed) : 0,
                };
                memcpy(verneed + file * sizeof(Elf64_Verneed), &needed, sizeof(needed));
                file += 1;
                first_auxiliary += totals->library_versions[l];
            }
        }
        uint64_t version_name = totals->version_names;
        uint32_t auxiliary = 0;
        uint64_t library_auxiliaries = 0;
        uint32_t previous_library = 0;
        for (uint32_t v = 0; v < dynamic->version_count; v += 1)
        {
            const ExecutableVersion* version = &dynamic->versions[v];
            const uint16_t number = shared->version_numbers[version->index];
            // The first time an index is given (after this output's own version definitions, #5025).
            const bool needed = number != 0 && number == (dynamic->version_def_count != 0 ? dynamic->version_def_count + 1 : 2) + auxiliary;
            if (needed)
            {
                memcpy(dynstr + version_name, version->name.pointer, version->name.length);
                dynstr[version_name + version->name.length] = 0;
                library_auxiliaries = previous_library == version->library ? library_auxiliaries + 1 : 1;
                previous_library = version->library;
                const Elf64_Vernaux entry = {
                    .vna_hash = version->hash,
                    .vna_flags = 0,
                    .vna_other = number,
                    .vna_name = (uint32_t)version_name,
                    .vna_next = library_auxiliaries < totals->library_versions[version->library] ? sizeof(Elf64_Vernaux) : 0,
                };
                memcpy(verneed + files * sizeof(Elf64_Verneed) + auxiliary * sizeof(Elf64_Vernaux), &entry, sizeof(entry));
                version_name += version->name.length + 1;
                auxiliary += 1;
            }
        }

        // .gnu.version_d (#5025): each definition's entry, then name and parent auxiliaries after all entries.
        // (vd_hash is the ELF hash of the name, as the loader computes it.)
        if (dynamic->version_def_count != 0)
        {
            uint8_t* verdef = shared->section_bytes[EXECUTABLE_SECTION_VERDEF];
            uint64_t first_auxiliary_at = (uint64_t)dynamic->version_def_count * sizeof(Elf64_Verdef);
            uint32_t auxiliary_index = 0;
            for (uint32_t d = 0; d < dynamic->version_def_count; d += 1)
            {
                const ExecutableVersionDef* definition = &dynamic->version_defs[d];
                const bool has_parent = definition->parent.length != 0;
                memcpy(dynstr + version_name, definition->name.pointer, definition->name.length);
                dynstr[version_name + definition->name.length] = 0;
                const uint32_t name_offset = (uint32_t)version_name;
                version_name += definition->name.length + 1;
                uint32_t parent_offset = 0;
                if (has_parent)
                {
                    memcpy(dynstr + version_name, definition->parent.pointer, definition->parent.length);
                    dynstr[version_name + definition->parent.length] = 0;
                    parent_offset = (uint32_t)version_name;
                    version_name += definition->parent.length + 1;
                }
                const Elf64_Verdef entry = {
                    .vd_version = VER_DEF_CURRENT,
                    .vd_flags = definition->flags,
                    .vd_ndx = (uint16_t)(d + 1),
                    .vd_cnt = (uint16_t)(has_parent ? 2 : 1),
                    .vd_hash = executable_elf_hash(definition->name),
                    .vd_aux = (uint32_t)(first_auxiliary_at + (uint64_t)auxiliary_index * sizeof(Elf64_Verdaux) - (uint64_t)d * sizeof(Elf64_Verdef)),
                    .vd_next = d + 1 < dynamic->version_def_count ? sizeof(Elf64_Verdef) : 0,
                };
                memcpy(verdef + (uint64_t)d * sizeof(Elf64_Verdef), &entry, sizeof(entry));
                const Elf64_Verdaux name_aux = { .vda_name = name_offset, .vda_next = has_parent ? sizeof(Elf64_Verdaux) : 0 };
                memcpy(verdef + first_auxiliary_at + (uint64_t)auxiliary_index * sizeof(Elf64_Verdaux), &name_aux, sizeof(name_aux));
                auxiliary_index += 1;
                if (has_parent)
                {
                    const Elf64_Verdaux parent_aux = { .vda_name = parent_offset, .vda_next = 0 };
                    memcpy(verdef + first_auxiliary_at + (uint64_t)auxiliary_index * sizeof(Elf64_Verdaux), &parent_aux, sizeof(parent_aux));
                    auxiliary_index += 1;
                }
            }
        }

        // .interp (a dynamic PIE's) and the ABI note, copied, and .dynamic.
        uint8_t* interp = shared->section_bytes[EXECUTABLE_SECTION_INTERP];
        if (interp != 0)
        {
            memcpy(interp, dynamic->interpreter.pointer, dynamic->interpreter.length);
            interp[dynamic->interpreter.length] = 0;
        }
        if (dynamic->note.length != 0)
        {
            memcpy(shared->section_bytes[EXECUTABLE_SECTION_ABI_NOTE], dynamic->note.pointer, dynamic->note.length);
        }
        const uint64_t init = dynamic->init != 0 ? layout->base + (uint64_t)(int64_t)(int32_t)symbols->reference[dynamic->init] : 0;
        const uint64_t fini = dynamic->fini != 0 ? layout->base + (uint64_t)(int64_t)(int32_t)symbols->reference[dynamic->fini] : 0;
        executable_dynamic_entries(layout, totals, init, fini, (Elf64_Dyn*)shared->section_bytes[EXECUTABLE_SECTION_DYNAMIC]);
    }
    return result;
}

// The first fixup from `fixup` to `end` of kind `kind`, or `end`, 64 kinds at a time.
static FixupId executable_next_of_kind(const LinkFixups* fixups, uint8_t kind, FixupId fixup, FixupId end)
{
    uint64_t hits = 0;
    FixupId first = fixup;
    while (hits == 0 && first < end)
    {
        const uint32_t left = end - first;
        const __m512i bytes = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, left < 64 ? left : 64), fixups->kind + first);
        hits = _mm512_cmpeq_epi8_mask(_mm512_and_si512(bytes, _mm512_set1_epi8(BUSTER_LINK_FIXUP_KIND)), _mm512_set1_epi8((char)kind));
        first += hits != 0 ? (uint32_t)__builtin_ctzll(hits) : 64;
    }
    return first < end ? first : end;
}

// Descriptor pairs' marks and slots: a shared library's TLSGD machinery, and a dynamic executable's for TLSDESC accesses
// that don't relax (#4944, #5579), once its lanes have found one (ExecutableShared.tlsdesc). A static image has no loader
// to fill them: its own TLS symbols' TLSDESC accesses relax to local-exec, and any other is refused in executable_count
// and the layout phase (#5579).
static bool executable_allocate_pairs(Arena* arena, const Link* link, ExecutableShared* shared, uint32_t lanes)
{
    shared->tlsgd_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
    shared->tlsdesc_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
    shared->tlsgd_slots = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count);
    return shared->tlsgd_marks != 0 && shared->tlsdesc_marks != 0 && shared->tlsgd_slots != 0;
}

// Allocates what the lanes share, from lane 0's scratch arena: 0 if it doesn't fit.
static ExecutableShared* executable_allocate(Arena* arena, const Link* link, uint32_t lanes, const ExecutableOptions* options)
{
    const ExecutableDynamic* dynamic = options->dynamic;
    ExecutableShared* shared = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableShared, 1);
    bool fits = shared != 0;
    if (fits)
    {
        *shared = (ExecutableShared){ 0 };
        for (uint32_t slot = 0; slot < options->inserted_note_count && slot < BUSTER_EXECUTABLE_INSERTED_NOTES; slot += 1)
        {
            shared->inserted_names[slot] = options->inserted_notes[slot];
        }
        shared->words_per_lane = link->symbols.count / 64 + 1;
        shared->counts = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableCounts, lanes);
        shared->unfiled = arena_push_array(arena, lanes, BUSTER_LANE_CACHE_LINE_BYTES, BUSTER_LANE_CACHE_LINE_BYTES);
        shared->errors = arena_push_array(arena, (uint64_t)lanes * EXECUTABLE_PHASES, sizeof(ExecutableLaneError), BUSTER_LANE_CACHE_LINE_BYTES);
        shared->got_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        shared->relax_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        shared->relaxable_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        shared->got_counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes);
        shared->addend_magnitudes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes);
        shared->absolute_bounds = BUSTER_ARENA_PUSH_ARRAY(arena, int64_t, 2 * (uint64_t)lanes);
        const ExecutableDebugSections* debug = options->debug_sections;
        const uint64_t debug_parts = debug != 0 ? debug->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] : 0;
        shared->pieces = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutablePiece, executable_piece_room(link, debug));
        bool debug_relocated = false;
        for (uint64_t part = 0; debug != 0 && debug->parts != 0 && !debug_relocated && part < debug_parts; part += 1)
        {
            debug_relocated = debug->parts[part].relocation_count != 0;
        }
        shared->debug_addresses = debug_relocated ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)link->symbols.count + 8) : 0;
        shared->runtime = options->runtime != 0;
        shared->notext = options->notext;
        // A shared library takes IFUNCs too (#5026): stubs and IRELATIVE slots, the loader applying the latter.
        shared->ifuncs = shared->runtime || dynamic != 0;
        shared->hash_style = options->hash_style;
        shared->no_eh_frame_hdr = options->no_eh_frame_hdr;
        shared->debug_sections = options->debug_sections;
        shared->crt = dynamic != 0 || shared->runtime;
        shared->slot_sizes = options->slot_sizes;
        shared->atom_places = options->atom_places;
        shared->scope = dynamic == 0 || shared->runtime ? BUSTER_EXECUTABLE_SCOPE_STATIC : dynamic->shared ? BUSTER_EXECUTABLE_SCOPE_SHARED : BUSTER_EXECUTABLE_SCOPE_IMPORTS;
        shared->pie = dynamic != 0 && !dynamic->position_dependent;
        shared->symbolic_mode = dynamic != 0 ? dynamic->symbolic : 0;
        shared->dynamic_list_bits = dynamic != 0 ? dynamic->dynamic_list_bits : 0;
        shared->dynamic_list_words = dynamic != 0 ? dynamic->dynamic_list_words : 0;
        // A dynamic PIE relaxes its accesses when its producer names __tls_get_addr (the direct path's dynamic_inputs; a
        // link without the name has no access's call), and refuses them otherwise, as before #515 (link-foreign's).
        const SymbolId tls_get_addr = shared->runtime ? options->runtime->tls_get_addr : shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS ? dynamic->tls_get_addr : 0;
        shared->relaxed = tls_get_addr < link->symbols.count ? tls_get_addr : 0;
        shared->relaxes_tls = shared->runtime || shared->relaxed != 0;
        // The filters: a PIE's of the symbols outside the image, then the IFUNCs'.
        shared->ifunc_filter = dynamic != 0 ? BUSTER_EXECUTABLE_FILTER_WORDS : 0;
        shared->filter_words = shared->ifunc_filter + (shared->ifuncs ? 2 * BUSTER_EXECUTABLE_FILTER_WORDS : 0);
        fits = shared->counts != 0 && shared->unfiled != 0 && shared->errors != 0 && shared->got_marks != 0 && shared->relax_marks != 0 && shared->relaxable_bits != 0 && shared->got_counts != 0 &&
               shared->addend_magnitudes != 0 && shared->absolute_bounds != 0 && shared->pieces != 0 &&
               (!debug_relocated || shared->debug_addresses != 0);
    }
    if (fits && options->symbols != 0)
    {
        shared->symbol_counts = arena_push_array(arena, lanes, sizeof(ExecutableSymbolCounts), BUSTER_LANE_CACHE_LINE_BYTES);
        fits = shared->symbol_counts != 0;
    }
    if (fits && options->pool_cies && !options->emit_relocs)
    {
        ExecutableFramePool* pool = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableFramePool, 1);
        ExecutableFrameShare* shares = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableFrameShare, lanes);
        uint8_t* whole = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, link->atoms.count);
        uint64_t* sections = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        fits = pool != 0 && shares != 0 && whole != 0 && sections != 0;
        if (fits)
        {
            memset(whole, 0, link->atoms.count);
            *pool = (ExecutableFramePool){
                .whole = whole,
                .sections = sections,
                .shares = shares,
            };
            shared->frame_pool = pool;
        }
    }
    if (fits && (dynamic != 0 || shared->runtime))
    {
        shared->filters = arena_push_array(arena, (uint64_t)lanes * shared->filter_words, sizeof(uint32_t), 64);
        shared->dynamic_counts = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableDynamicCounts, lanes);
        shared->stub_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        fits = shared->filters != 0 && shared->dynamic_counts != 0 && shared->stub_marks != 0;
    }
    if (fits && dynamic != 0)
    {
        // The versions' indices, below the largest one's.
        uint32_t limit = VER_NDX_GLOBAL + 1;
        for (uint32_t v = 0; v < dynamic->version_count; v += 1)
        {
            limit = dynamic->versions[v].index >= limit ? dynamic->versions[v].index + 1u : limit;
        }
        limit = dynamic->version_def_count + 1 > limit ? dynamic->version_def_count + 1 : limit;
        shared->version_limit = limit;
        shared->version_words = limit / 64 + 1;
        // A position-dependent executable has no RELATIVE relocation for RELR to hold, nor a need of its version.
        shared->relr = dynamic->relr && shared->pie;
        shared->dynamic_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        shared->relative_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        shared->tpoff_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        shared->relr_words = shared->relr ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count) : 0;
        shared->versions_used = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->version_words);
        shared->version_numbers = BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, limit);
        shared->buckets = executable_gnu_hash_buckets(dynamic->export_count);
        shared->export_hashes = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)dynamic->export_count + 1);
        shared->bucket_counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)lanes * shared->buckets);
        shared->export_name_bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes);
        shared->export_places = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)dynamic->export_count + 1);
        shared->bucket_starts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)shared->buckets + 1);
        fits = shared->dynamic_bits != 0 && shared->relative_bits != 0 && shared->tpoff_bits != 0 && (!shared->relr || shared->relr_words != 0) &&
               shared->versions_used != 0 && shared->version_numbers != 0 && shared->export_hashes != 0 && shared->bucket_counts != 0 &&
               shared->export_name_bytes != 0 && shared->export_places != 0 && shared->bucket_starts != 0;
        if (fits)
        {
            // Until executable_number_versions, this is the metadata-presence table read by the existing symbol
            // pass. The count barrier separates those reads from replacement with output version numbers.
            memset(shared->version_numbers, 0, limit * sizeof(uint16_t));
            for (uint32_t v = 0; v < dynamic->version_count; v += 1)
            {
                shared->version_numbers[dynamic->versions[v].index] = 1;
            }
            // This output's own version definitions are numbered already (#5025), for the counts' checks.
            for (uint32_t d = 2; d <= dynamic->version_def_count; d += 1)
            {
                shared->version_numbers[d] = (uint16_t)d;
            }
        }
    }
    if (fits && dynamic != 0 && !shared->pie)
    {
        shared->zero_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        fits = shared->zero_marks != 0;
    }
    if (fits && shared->scope == BUSTER_EXECUTABLE_SCOPE_SHARED)
    {
        fits = executable_allocate_pairs(arena, link, shared, lanes);
    }
    if (fits && shared->ifuncs)
    {
        shared->ifunc_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        shared->canonical_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        shared->stub_slot_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        fits = shared->ifunc_bits != 0 && shared->canonical_marks != 0 && shared->stub_slot_marks != 0;
    }
    if (fits && shared->canonical_marks == 0 && dynamic != 0 && !shared->pie)
    {
        // A position-dependent executable's canonical PLT entries (#4950) mark in the same bitset IFUNCs' do.
        shared->canonical_marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, lanes * shared->words_per_lane);
        fits = shared->canonical_marks != 0;
    }
    if (fits && shared->canonical_bits == 0 && dynamic != 0 && !shared->pie)
    {
        shared->canonical_bits = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane);
        fits = shared->canonical_bits != 0;
        if (fits && shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS)
        {
            memset(shared->canonical_bits, 0, shared->words_per_lane * sizeof(uint64_t));
            for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
            {
                const bool written = link_class_is_written(link->atoms.class[atom]);
                const FixupId begin = link->atoms.fixup_begin[atom];
                for (FixupId f = begin; f < begin + link->atoms.fixup_count[atom]; f += 1)
                {
                    const uint8_t kind = link->fixups.kind[f] & BUSTER_LINK_FIXUP_KIND;
                    const SymbolId target = link->fixups.target[f];
                    const uint8_t source = link->symbols.source[target];
                    if ((kind == BUSTER_LINK_FIXUP_PC32 || kind == BUSTER_LINK_FIXUP_PC64 || kind == BUSTER_LINK_FIXUP_ABS32 ||
                         kind == BUSTER_LINK_FIXUP_ABS32S || (kind == BUSTER_LINK_FIXUP_ABS64 && !written)) &&
                        (source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || source == BUSTER_LINK_SOURCE_FOREIGN_SHARED) &&
                        (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION)
                    {
                        shared->canonical_bits[target / 64] |= 1ull << (target % 64);
                    }
                }
            }
        }
    }
    if (fits)
    {
        memset(shared->errors, 0, (uint64_t)lanes * EXECUTABLE_PHASES * sizeof(ExecutableLaneError));
    }
    return fits ? shared : 0;
}

// The CIEs of the atoms that lost one to the pool, for a capture: the runs of an atom are one after another and share
// them. False if the arena can't hold them; without a pool there are none.
static bool executable_capture_cies(ExecutableCapture* capture, const ExecutableFramePool* pool, const ExecutablePiece* pieces, uint32_t atom_count)
{
    uint32_t* begin = pool != 0 ? BUSTER_ARENA_PUSH_ARRAY(capture->arena, uint32_t, (uint64_t)atom_count + 1) : 0;
    ExecutableCaptureCie* cies = 0;
    bool result = pool == 0 || begin != 0;
    if (begin != 0)
    {
        memset(begin, 0, ((uint64_t)atom_count + 1) * sizeof(*begin));
        for (uint64_t r = 0; r < pool->piece_count; r += 1)
        {
            begin[pieces[pool->piece + r].atom + 1] = pool->runs[r].cie_count;
        }
        for (uint32_t atom = 0; atom < atom_count; atom += 1)
        {
            begin[atom + 1] += begin[atom];
        }
        cies = BUSTER_ARENA_PUSH_ARRAY(capture->arena, ExecutableCaptureCie, (uint64_t)begin[atom_count] + 1);
        result = cies != 0;
    }
    for (uint64_t r = 0; cies != 0 && r < pool->piece_count; r += 1)
    {
        const ExecutableFrameRun* run = &pool->runs[r];
        for (uint32_t c = 0; c < run->cie_count; c += 1)
        {
            cies[begin[pieces[pool->piece + r].atom] + c] = (ExecutableCaptureCie){
                .offset = run->cies[c].offset,
                .length = run->cies[c].length,
                .place = pool->places[run->cies[c].id],
                .dropped = run->cies[c].dropped,
            };
        }
    }
    capture->cie_begin = begin;
    capture->cies = cies;
    return result;
}

static void executable_capture_write(const Link* link, const ExecutableOptions* options, const ExecutableLayout* layout, const ExecutableShared* shared,
                                     const ExecutableSymbols* selected, const ExecutableDynamicTotals* totals, uint32_t lanes, bool checked)
{
    ExecutableCapture* capture = options->capture;
    if (capture != 0 && capture->arena != 0)
    {
        Arena* arena = capture->arena;
        capture->captured = false;
        capture->pie = layout->pie;
        capture->scope_imports = shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS;
        capture->scope_static = shared->scope == BUSTER_EXECUTABLE_SCOPE_STATIC;
        capture->checked = checked;
        capture->crt = layout->crt;
        capture->has_build_id = layout->sections[EXECUTABLE_SECTION_BUILD_ID].size > sizeof(Elf64_Nhdr) + 4;
        capture->has_tls = layout->tls_size != 0;
        capture->section_count = EXECUTABLE_SECTION_COUNT;
        capture->section_header_count = layout->section_header_count;
        capture->chunk_count = (uint32_t)layout->chunk_count;
        capture->atom_count = link->atoms.count;
        capture->symbol_count = link->symbols.count;
        capture->selected_symbol_count = selected->count;
        capture->symtab_local_count = layout->symbol_local_count;
        capture->lane_count = lanes;
        capture->words_per_lane = (uint32_t)shared->words_per_lane;
        capture->relaxed_symbol = shared->relaxed;
        capture->symbolic_mode = shared->symbolic_mode;
        capture->dynamic_list_words = shared->dynamic_list_bits != 0 ? shared->dynamic_list_words : 0;
        capture->file_size = layout->file_size;
        capture->header_bytes = layout->header_bytes;
        capture->image_base = layout->base;
        capture->entry_address = layout->header_bytes >= sizeof(Elf64_Ehdr) ? ((const Elf64_Ehdr*)(const void*)shared->headers.headers)->e_entry : 0;
        capture->tls_alignment = layout->tls_alignment;
        capture->tls_size = layout->tls_size;
        capture->tls_block = totals->shared ? layout->tls_block : 0;
        capture->tlsld_slot = layout->tlsld_slot;
        capture->got_offset = layout->sections[EXECUTABLE_SECTION_GOT].offset;
        capture->got_address = layout->sections[EXECUTABLE_SECTION_GOT].address;
        capture->shstrtab_offset = layout->shstrtab_offset;
        capture->shstrtab_size = layout->shstrtab_size;
        capture->section_headers_offset = layout->section_headers_offset;
        capture->build_id_digest_offset = capture->has_build_id ? layout->sections[EXECUTABLE_SECTION_BUILD_ID].offset + sizeof(Elf64_Nhdr) + 4 : 0;

        capture->section_offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, EXECUTABLE_SECTION_COUNT);
        capture->section_addresses = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, EXECUTABLE_SECTION_COUNT);
        capture->section_sizes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, EXECUTABLE_SECTION_COUNT);
        capture->section_indices = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, EXECUTABLE_SECTION_COUNT);
        capture->chunk_boundaries = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, layout->chunk_count + 1);
        capture->chunk_hashes = layout->chunk_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, BUSTER_EXECUTABLE_BUILD_ID_BYTES * layout->chunk_count) : 0;
        capture->atom_file_offsets = link->atoms.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count) : 0;
        capture->atom_addresses = link->atoms.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count) : 0;
        capture->atom_padded_sizes = link->atoms.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count) : 0;
        capture->debug_addresses = shared->debug_addresses != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->symbols.count) : 0;
        capture->far_addresses = shared->far_addresses != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->symbols.count) : 0;
        capture->tlsgd_slots = shared->tlsgd_slots != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count) : 0;
        capture->got_slots = link->symbols.got_slot != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count) : 0;
        capture->references = link->symbols.reference != 0 && link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count) : 0;
        capture->dynamic_bits = shared->dynamic_bits != 0 && shared->words_per_lane != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane) : 0;
        capture->dynamic_list_bits = shared->dynamic_list_bits != 0 && shared->dynamic_list_words != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->dynamic_list_words) : 0;
        capture->canonical_bits = shared->canonical_bits != 0 && shared->words_per_lane != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane) : 0;
        capture->relaxable_bits = shared->relaxable_bits != 0 && shared->words_per_lane != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane) : 0;
        capture->stub_bits = shared->stub_marks != 0 && shared->words_per_lane != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, shared->words_per_lane) : 0;
        capture->selected_symbol_ids = selected->count != 0 && selected->ids != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, selected->count) : 0;
        capture->symbol_symtab_index = link->symbols.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count) : 0;
        capture->atom_kept_sizes = shared->frame_pool != 0 && link->atoms.count != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->atoms.count) : 0;
        const bool cies = executable_capture_cies(capture, shared->frame_pool, shared->pieces, link->atoms.count);

        const bool ok = capture->section_offsets != 0 && capture->section_addresses != 0 && capture->section_sizes != 0 &&
                        capture->section_indices != 0 && capture->chunk_boundaries != 0 &&
                        (layout->chunk_count == 0 || capture->chunk_hashes != 0) &&
                        (link->atoms.count == 0 || (capture->atom_file_offsets != 0 && capture->atom_addresses != 0 && capture->atom_padded_sizes != 0)) &&
                        (shared->debug_addresses == 0 || link->symbols.count == 0 || capture->debug_addresses != 0) &&
                        (shared->far_addresses == 0 || link->symbols.count == 0 || capture->far_addresses != 0) &&
                        (shared->tlsgd_slots == 0 || link->symbols.count == 0 || capture->tlsgd_slots != 0) &&
                        (link->symbols.got_slot == 0 || link->symbols.count == 0 || capture->got_slots != 0) &&
                        (link->symbols.reference == 0 || link->symbols.count == 0 || capture->references != 0) &&
                        (shared->dynamic_bits == 0 || shared->words_per_lane == 0 || capture->dynamic_bits != 0) &&
                        (shared->dynamic_list_bits == 0 || shared->dynamic_list_words == 0 || capture->dynamic_list_bits != 0) &&
                        (shared->canonical_bits == 0 || shared->words_per_lane == 0 || capture->canonical_bits != 0) &&
                        (shared->stub_marks == 0 || shared->words_per_lane == 0 || capture->stub_bits != 0) &&
                        (shared->relaxable_bits == 0 || shared->words_per_lane == 0 || capture->relaxable_bits != 0) &&
                        (selected->count == 0 || selected->ids == 0 || capture->selected_symbol_ids != 0) &&
                        (link->symbols.count == 0 || capture->symbol_symtab_index != 0) &&
                        (shared->frame_pool == 0 || link->atoms.count == 0 || capture->atom_kept_sizes != 0) && cies;
        if (ok)
        {
            for (uint32_t s = 0; s < EXECUTABLE_SECTION_COUNT; s += 1)
            {
                capture->section_offsets[s] = layout->sections[s].offset;
                capture->section_addresses[s] = layout->sections[s].address;
                capture->section_sizes[s] = layout->sections[s].size;
                capture->section_indices[s] = layout->section_index[s];
            }
            memcpy(capture->chunk_boundaries, shared->boundaries, (layout->chunk_count + 1) * sizeof(uint64_t));
            if (capture->chunk_hashes != 0)
            {
                memcpy(capture->chunk_hashes, shared->hashes, BUSTER_EXECUTABLE_BUILD_ID_BYTES * layout->chunk_count);
            }
            if (link->atoms.count != 0)
            {
                capture->atom_file_offsets[0] = UINT64_MAX;
                capture->atom_addresses[0] = link->atoms.address[0];
                capture->atom_padded_sizes[0] = 0;
                for (AtomId a = 1; a < link->atoms.count; a += 1)
                {
                    capture->atom_file_offsets[a] = UINT64_MAX;
                    capture->atom_addresses[a] = link->atoms.address[a];
                    // What the layout reserved, which a patch in place may fill and never passes: a bound atom's extent,
                    // as executable_atom_lanes counts it, or another's padded one, as executable_atom_block does.
                    const uint64_t extent = executable_atom_extent(&link->atoms, options->slot_sizes, a);
                    if (shared->bound != 0 && shared->bound[a] != 0)
                    {
                        capture->atom_padded_sizes[a] = extent;
                    }
                    else
                    {
                        const uint8_t cls = link->atoms.class[a];
                        const bool known = cls != BUSTER_LINK_CLASS_NONE && cls < BUSTER_LINK_CLASS_COUNT;
                        const uint32_t log2 = known ? executable_alignment_log2(cls, link->atoms.alignment_log2[a], link->atoms.size[a], layout->crt) : 0;
                        capture->atom_padded_sizes[a] = log2 < BUSTER_EXECUTABLE_ALIGNMENTS ? executable_align(extent, 1ull << log2) : extent;
                    }
                }
                for (uint64_t p = 0; p < layout->piece_count; p += 1)
                {
                    const ExecutablePiece* piece = &shared->pieces[p];
                    if (piece->atom != 0 && piece->part == 0 && piece->atom < link->atoms.count)
                    {
                        capture->atom_file_offsets[piece->atom] = piece->offset;
                    }
                }
                const ExecutableFramePool* pool = shared->frame_pool;
                for (AtomId a = 0; pool != 0 && a < link->atoms.count; a += 1)
                {
                    capture->atom_kept_sizes[a] = link->atoms.class[a] == BUSTER_LINK_CLASS_EH_FRAME ? 0 : link->atoms.size[a];
                }
                for (uint64_t p = pool != 0 ? pool->piece_count : 0; p > 0; p -= 1)
                {
                    // From the last, so that an atom of several runs keeps its first one's place.
                    const ExecutablePiece* piece = &shared->pieces[pool->piece + p - 1];
                    capture->atom_file_offsets[piece->atom] = piece->offset;
                    capture->atom_kept_sizes[piece->atom] += piece->size;
                }
            }
            if (capture->debug_addresses != 0)
            {
                memcpy(capture->debug_addresses, shared->debug_addresses, (uint64_t)link->symbols.count * sizeof(uint64_t));
            }
            if (capture->far_addresses != 0)
            {
                memcpy(capture->far_addresses, shared->far_addresses, (uint64_t)link->symbols.count * sizeof(uint64_t));
            }
            if (capture->tlsgd_slots != 0)
            {
                memcpy(capture->tlsgd_slots, shared->tlsgd_slots, (uint64_t)link->symbols.count * sizeof(uint32_t));
            }
            if (capture->got_slots != 0)
            {
                memcpy(capture->got_slots, link->symbols.got_slot, (uint64_t)link->symbols.count * sizeof(uint32_t));
            }
            if (capture->references != 0)
            {
                memcpy(capture->references, link->symbols.reference, (uint64_t)link->symbols.count * sizeof(uint32_t));
            }
            if (capture->dynamic_bits != 0)
            {
                memcpy(capture->dynamic_bits, shared->dynamic_bits, shared->words_per_lane * sizeof(uint64_t));
            }
            if (capture->dynamic_list_bits != 0)
            {
                memcpy(capture->dynamic_list_bits, shared->dynamic_list_bits, shared->dynamic_list_words * sizeof(uint64_t));
            }
            if (capture->canonical_bits != 0)
            {
                memcpy(capture->canonical_bits, shared->canonical_bits, shared->words_per_lane * sizeof(uint64_t));
            }
            if (capture->stub_bits != 0)
            {
                // The lanes' rows, reduced into the first (executable_reduce_got).
                memcpy(capture->stub_bits, shared->stub_marks, shared->words_per_lane * sizeof(uint64_t));
            }
            if (capture->relaxable_bits != 0)
            {
                memcpy(capture->relaxable_bits, shared->relaxable_bits, shared->words_per_lane * sizeof(uint64_t));
            }
            if (capture->selected_symbol_ids != 0)
            {
                memcpy(capture->selected_symbol_ids, selected->ids, (uint64_t)selected->count * sizeof(uint32_t));
            }
            if (capture->symbol_symtab_index != 0)
            {
                memset(capture->symbol_symtab_index, 0, (uint64_t)link->symbols.count * sizeof(uint32_t));
                uint32_t local_slot = 1 + layout->section_symbol_count;
                uint32_t global_slot = 1 + layout->symbol_local_count;
                for (uint32_t i = 0; i < selected->count && selected->ids != 0; i += 1)
                {
                    const SymbolId sym = selected->ids[i];
                    const uint8_t flags = link->symbols.flags[sym];
                    const uint8_t vis = flags & BUSTER_LINK_SYMBOL_VISIBILITY;
                    const bool is_local = (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL || vis == BUSTER_LINK_SYMBOL_HIDDEN || vis == BUSTER_LINK_SYMBOL_INTERNAL;
                    capture->symbol_symtab_index[sym] = is_local ? local_slot++ : global_slot++;
                }
            }
            capture->captured = true;
        }
    }
}

// Lane 0's part once the layout is known: the arrays sized by it, the linker's sections' bytes, and the linker's
// pieces. Returns false if the arena can't hold them.
static bool executable_symbol_is_local(uint8_t flags);
static bool executable_has_section_symbol(const ExecutableLayout* layout, uint32_t section);
static uint64_t executable_debug_tombstone(uint32_t section, uint8_t kind);
static bool executable_debug_string_place(const ExecutableDebugStrings* strings, uint64_t at, uint64_t* place);
static bool executable_debug_symbol_value(const Link* link, const ExecutableLayout* layout, SymbolId symbol, uint8_t kind, uint32_t section, int64_t addend,
                                          uint64_t* value);

// --emit-relocs' fill (lane 0, in the dynamic phase after layout and symbol resolution): each .rela.* section's
// entries from the imported fixups (and, for the debug kinds, the parts' relocations), resolved as
// executable_rela_resolve decided and counted in the layout totals, sorted by field offset. A debug relocation
// whose value is a place or a tombstone names the field's own debug section (its symbol's value is 0 there, so
// the addend carries the value; the target section is not encoded in its meaning). False on anything the totals
// did not already refuse.
static bool executable_prepare_relas(Arena* arena, const Link* link, const ExecutableLayout* layout, ExecutableShared* shared,
                                     const ExecutableSymbols* selected)
{
    bool result = true;
    uint32_t* const sym_index = layout->emit_relocs ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count != 0 ? link->symbols.count : 1) : 0;
    uint32_t section_index_of[EXECUTABLE_SECTION_COUNT] = { 0 };
    Elf64_Rela* next_entry[EXECUTABLE_SECTION_COUNT] = { 0 };
    const Elf64_Rela* end_entry[EXECUTABLE_SECTION_COUNT] = { 0 };
    result = result && (!layout->emit_relocs || (sym_index != 0 && selected != 0));
    if (result && layout->emit_relocs)
    {
        memset(sym_index, 0, sizeof(uint32_t) * link->symbols.count);
        uint32_t local_slot = 1 + layout->section_symbol_count;
        uint32_t global_slot = 1 + layout->symbol_local_count;
        for (uint32_t i = 0; i < selected->count; i += 1)
        {
            const SymbolId symbol = selected->ids[i];
            sym_index[symbol] = executable_symbol_is_local(link->symbols.flags[symbol]) ? local_slot++ : global_slot++;
        }
        uint32_t entry = 1;
        for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
        {
            if (executable_has_section_symbol(layout, section))
            {
                section_index_of[section] = entry++;
            }
            next_entry[section] = (Elf64_Rela*)shared->section_bytes[section];
            end_entry[section] = (const Elf64_Rela*)(shared->section_bytes[section] != 0 ? shared->section_bytes[section] + layout->sections[section].size : 0);
        }
    }
    for (AtomId atom = 1; result && layout->emit_relocs && atom < link->atoms.count; atom += 1)
    {
        const uint32_t begin = link->atoms.fixup_begin[atom];
        for (uint32_t at = 0; result && at < link->atoms.fixup_count[atom]; at += 1)
        {
            const FixupId fixup = begin + at;
            const uint32_t elf_type = link->fixups.elf_type[fixup];
            if (elf_type == 0)
            {
                continue;
            }
            const ExecutableRelaResolution resolution = executable_rela_resolve(link, layout->crt, atom, fixup);
            const SymbolId target = link->fixups.target[fixup];
            uint32_t index = 0;
            int64_t addend = resolution.addend;
            if (resolution.unsupported)
            {
                result = false;
            }
            else if (!resolution.drop && resolution.folded)
            {
                const AtomId target_atom = link->symbols.atom[target];
                const uint32_t actual = executable_atom_section(layout, link->atoms.class[target_atom], link->atoms.address[target_atom], layout->crt);
                if (actual == resolution.target_section && section_index_of[resolution.target_section] != 0)
                {
                    index = section_index_of[resolution.target_section];
                    addend += (int64_t)(link->atoms.address[target_atom] - layout->sections[resolution.target_section].address);
                }
                else
                {
                    index = sym_index[target];
                    addend = link_fixup_addend(link, fixup);
                }
            }
            else if (!resolution.drop)
            {
                index = sym_index[target];
            }
            if (!resolution.drop && (index == 0 || next_entry[resolution.rela_section] >= end_entry[resolution.rela_section]))
            {
                result = false;
            }
            else if (!resolution.drop)
            {
                *next_entry[resolution.rela_section] = (Elf64_Rela){
                    .r_offset = layout->base + link->atoms.address[atom] + link->fixups.offset[fixup],
                    .r_info = ELF64_R_INFO(index, elf_type),
                    .r_addend = addend,
                };
                next_entry[resolution.rela_section] += 1;
            }
        }
    }
    const ExecutableDebugSections* debug = shared->debug_sections;
    for (uint32_t kind = 0; result && layout->emit_relocs && debug != 0 && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        const uint32_t field_section = EXECUTABLE_SECTION_DEBUG_INFO + kind;
        const uint32_t rela_section = EXECUTABLE_SECTION_RELA_DEBUG_INFO + kind;
        for (uint32_t part = debug->part_begin[kind]; result && part < debug->part_begin[kind + 1]; part += 1)
        {
            const ExecutableDebugPart* piece = &debug->parts[part];
            for (uint64_t at = 0; result && at < piece->relocation_count; at += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, piece->relocations + at * sizeof(Elf64_Rela), sizeof(relocation));
                const uint32_t type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
                const uint64_t index = ELF64_R_SYM(relocation.r_info);
                const uint64_t meaning = index != 0 && index < piece->meaning_count ? piece->meanings[index] : 0;
                const uint64_t held = meaning & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK;
                const uint64_t cls = meaning >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
                uint32_t out_index = 0;
                int64_t addend = 0;
                if (index == 0 || cls == BUSTER_EXECUTABLE_DEBUG_PLACE)
                {
                    out_index = section_index_of[field_section];
                    addend = (int64_t)(held + (uint64_t)relocation.r_addend);
                }
                else if (cls == BUSTER_EXECUTABLE_DEBUG_SYMBOL)
                {
                    out_index = held != 0 && held < link->symbols.count ? sym_index[held] : 0;
                    addend = relocation.r_addend;
                    if (out_index == 0 && held < link->symbols.count)
                    {
                        // The symtab does not hold it (a debug-only reference): its computed value, against the
                        // field's own section symbol (value 0), as executable_debug_exact writes it.
                        const uint8_t debug_kind = type == R_X86_64_32 ? BUSTER_EXECUTABLE_DEBUG_ABS32 : type == R_X86_64_DTPOFF32 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF32 :
                                                   type == R_X86_64_DTPOFF64 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF64 : BUSTER_EXECUTABLE_DEBUG_ABS64;
                        uint64_t value = 0;
                        result = executable_debug_symbol_value(link, layout, (SymbolId)held, debug_kind, field_section, relocation.r_addend, &value);
                        out_index = section_index_of[field_section];
                        addend = (int64_t)value;
                    }
                }
                else if (cls == BUSTER_EXECUTABLE_DEBUG_STRING)
                {
                    const bool own = (held & BUSTER_EXECUTABLE_DEBUG_STRING_OWN) != 0;
                    const uint64_t map = (held & ~BUSTER_EXECUTABLE_DEBUG_STRING_OWN) >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
                    const uint64_t place_at = (held & UINT32_MAX) + (own ? 0 : (uint64_t)relocation.r_addend);
                    uint64_t place = 0;
                    result = map < debug->string_count && executable_debug_string_place(&debug->strings[map], place_at, &place);
                    place += own ? (uint64_t)relocation.r_addend : 0;
                    if (result && debug->strings[map].symbol != 0)
                    {
                        uint64_t address = 0;
                        result = executable_debug_symbol_value(link, layout, debug->strings[map].symbol, BUSTER_EXECUTABLE_DEBUG_ABS64, field_section, 0, &address);
                        place += address - debug->strings[map].symbol_place;
                    }
                    out_index = section_index_of[field_section];
                    addend = (int64_t)place;
                }
                else
                {
                    const uint8_t debug_kind = type == R_X86_64_32 ? BUSTER_EXECUTABLE_DEBUG_ABS32 : type == R_X86_64_DTPOFF32 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF32 :
                                               type == R_X86_64_DTPOFF64 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF64 : BUSTER_EXECUTABLE_DEBUG_ABS64;
                    out_index = section_index_of[field_section];
                    addend = (int64_t)executable_debug_tombstone(field_section, debug_kind);
                }
                if (out_index == 0 || next_entry[rela_section] >= end_entry[rela_section])
                {
                    result = false;
                }
                else
                {
                    *next_entry[rela_section] = (Elf64_Rela){
                        .r_offset = piece->offset + relocation.r_offset,
                        .r_info = ELF64_R_INFO(out_index, type),
                        .r_addend = addend,
                    };
                    next_entry[rela_section] += 1;
                }
            }
        }
    }
    for (uint32_t section = EXECUTABLE_SECTION_RELA_RODATA; result && layout->emit_relocs && section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const uint64_t count = layout->sections[section].size / sizeof(Elf64_Rela);
        if (count > 1)
        {
            uint32_t* const order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
            uint32_t* const spare = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
            Elf64_Rela* const sorted = BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Rela, count);
            result = order != 0 && spare != 0 && sorted != 0;
            if (result)
            {
                for (uint64_t at = 0; at < count; at += 1)
                {
                    order[at] = (uint32_t)at;
                }
                const String8 entries = { .pointer = (char*)shared->section_bytes[section], .length = layout->sections[section].size };
                const uint32_t* const indices = import_sort_relocations(entries, order, spare, count);
                const Elf64_Rela* const original = (const Elf64_Rela*)shared->section_bytes[section];
                for (uint64_t at = 0; at < count; at += 1)
                {
                    sorted[at] = original[indices[at]];
                }
                memcpy(shared->section_bytes[section], sorted, layout->sections[section].size);
            }
        }
    }
    return result;
}

static bool executable_prepare(Arena* arena, const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, uint32_t lanes)
{
    const uint64_t parts = BUSTER_LANE_PARTS_PER_LANE * (uint64_t)lanes;
    shared->got = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, 8 * (layout->got_slots + 1));
    const uint32_t symbols = link->symbols.count;
    // 64 symbols' sources at a time: few links have an absolute symbol.
    for (SymbolId first = 0; first < symbols && !shared->far_absolutes; first += 64)
    {
        const uint32_t left = symbols - first;
        const __m512i sources = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, left < 64 ? left : 64), link->symbols.source + first);
        uint64_t absolute = _mm512_cmpeq_epi8_mask(sources, _mm512_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE));
        for (; absolute != 0 && !shared->far_absolutes; absolute &= absolute - 1)
        {
            const int64_t relative = (int64_t)(link->symbols.value[first + (SymbolId)__builtin_ctzll(absolute)] - layout->base);
            shared->far_absolutes = relative < INT32_MIN || relative > INT32_MAX;
        }
    }
    shared->far_addresses = layout->image_size >= BUSTER_EXECUTABLE_MAX_ADDRESS || shared->far_absolutes ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, symbols) : 0;
    if (shared->far_addresses != 0)
    {
        memset(shared->far_addresses, 0, (uint64_t)symbols * sizeof(*shared->far_addresses));
    }
    shared->boundaries = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, layout->chunk_count + 1);
    shared->hashes = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, BUSTER_EXECUTABLE_BUILD_ID_BYTES * layout->chunk_count);
    shared->part_boundaries = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, parts + 1);
    shared->orders = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, parts * lanes);
    bool result = shared->got != 0 && shared->boundaries != 0 && shared->hashes != 0 && shared->part_boundaries != 0 && shared->orders != 0 &&
                  (layout->image_size < BUSTER_EXECUTABLE_MAX_ADDRESS || shared->far_addresses != 0);
    // The sections of the linker's own that their phases fill, a dynamic PIE's, a static executable's with the C runtime
    // and .eh_frame_hdr: their first entries here.
    for (uint32_t section = 0; result && section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const bool own = section != EXECUTABLE_SECTION_BUILD_ID && section != EXECUTABLE_SECTION_GOT && executable_linker_before[section] != BUSTER_LINK_CLASS_COUNT &&
                         (layout->crt || section == EXECUTABLE_SECTION_EH_FRAME_HDR || section >= EXECUTABLE_SECTION_DEBUG_INFO);
        const uint64_t size = layout->sections[section].size;
        // A section that ExecutableDebugSections gives is its parts' pieces, with no bytes of the writer's.
        const bool given = shared->debug_sections != 0 && section >= EXECUTABLE_SECTION_DEBUG_INFO && section < EXECUTABLE_SECTION_SYMTAB;
        shared->section_bytes[section] = !given && own && size != 0 ? arena_push_array(arena, size, 1, 8) : 0;
        result = given || !own || size == 0 || shared->section_bytes[section] != 0;
    }
    if (result && layout->dynamic)
    {
        if (shared->section_bytes[EXECUTABLE_SECTION_DYNSYM] != 0)
        {
            memset(shared->section_bytes[EXECUTABLE_SECTION_DYNSYM], 0, sizeof(Elf64_Sym));
        }
        if (shared->section_bytes[EXECUTABLE_SECTION_DYNSTR] != 0)
        {
            shared->section_bytes[EXECUTABLE_SECTION_DYNSTR][0] = 0;
        }
        // .gnu.hash's Bloom words, which the lanes OR the exports' bits into (executable_write_exports).
        if (shared->section_bytes[EXECUTABLE_SECTION_GNU_HASH] != 0)
        {
            memset(shared->section_bytes[EXECUTABLE_SECTION_GNU_HASH], 0, layout->sections[EXECUTABLE_SECTION_GNU_HASH].size);
        }
        if (shared->section_bytes[EXECUTABLE_SECTION_VERSYM] != 0)
        {
            memset(shared->section_bytes[EXECUTABLE_SECTION_VERSYM], 0, sizeof(Elf64_Half));
        }
    }
    shared->debug_begin = UINT64_MAX;
    shared->debug_end = 0;
    for (uint32_t section = EXECUTABLE_SECTION_DEBUG_INFO; shared->debug_sections != 0 && section < EXECUTABLE_SECTION_SYMTAB; section += 1)
    {
        const ExecutableSectionLayout* placed = &layout->sections[section];
        shared->debug_begin = placed->size != 0 && placed->offset < shared->debug_begin ? placed->offset : shared->debug_begin;
        shared->debug_end = placed->size != 0 && placed->offset + placed->size > shared->debug_end ? placed->offset + placed->size : shared->debug_end;
    }
    if (result)
    {
        memset(shared->got, 0, 8 * (layout->got_slots + 1));
        shared->boundaries[0] = 0;
        shared->boundaries[layout->chunk_count] = layout->file_size;
        ExecutablePiece* pieces = shared->pieces;
        shared->section_bytes[EXECUTABLE_SECTION_BUILD_ID] = shared->headers.note;
        shared->section_bytes[EXECUTABLE_SECTION_GOT] = shared->got;
        pieces[0] = (ExecutablePiece){
            .offset = 0,
            .size = layout->header_bytes,
            .bytes = shared->headers.headers,
        };
        for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
        {
            const ExecutableSectionLayout* placed = &layout->sections[section];
            const ExecutableDebugSections* debug = shared->debug_sections;
            const bool given = debug != 0 && section >= EXECUTABLE_SECTION_DEBUG_INFO && section < EXECUTABLE_SECTION_SYMTAB;
            if (given && layout->section_piece[section] != 0)
            {
                // A producer's debug section: a piece a part, in the parts' order, the gaps between them the file's zeros.
                const uint32_t kind = section - EXECUTABLE_SECTION_DEBUG_INFO;
                for (uint32_t part = debug->part_begin[kind]; part < debug->part_begin[kind + 1]; part += 1)
                {
                    pieces[layout->section_piece[section] + (part - debug->part_begin[kind])] = (ExecutablePiece){
                        .offset = placed->offset + debug->parts[part].offset,
                        .size = debug->parts[part].size,
                        .bytes = (uint8_t*)(uintptr_t)debug->parts[part].bytes,
                        .part = part + 1,
                    };
                }
            }
            else if (layout->section_piece[section] != 0)
            {
                pieces[layout->section_piece[section]] = (ExecutablePiece){
                    .offset = placed->offset,
                    .size = placed->size,
                    .bytes = shared->section_bytes[section],
                };
            }
        }
        pieces[layout->piece_count - 2] = (ExecutablePiece){
            .offset = layout->shstrtab_offset,
            .size = layout->shstrtab_size,
            .bytes = (uint8_t*)shared->headers.shstrtab,
        };
        pieces[layout->piece_count - 1] = (ExecutablePiece){
            .offset = layout->section_headers_offset,
            .size = layout->section_header_count * sizeof(Elf64_Shdr),
            .bytes = (uint8_t*)shared->headers.section_headers,
        };
    }
    return result;
}

// Records a failed write of the output in a lane's error.
static void executable_lane_fail_write(ExecutableLaneError* error, int system_error)
{
    if (error->error == EXECUTABLE_ERROR_NONE)
    {
        executable_lane_fail(error, EXECUTABLE_ERROR_FILE, 0, 0, 0);
        error->system_error = system_error;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// A producer's debug sections (ExecutableDebugSections, #4273)
//
// Their parts are pieces of the file whose bytes stay where the producer has them (a foreign link's in its inputs'
// mappings): a chunk with a part's bytes is staged, and the part's relocations whose fields are in the chunk are
// applied to the staged bytes (executable_debug_chunk), so that the sections are read once, into a lane's buffer in L2,
// on the way to the file. A relocation's value needs its symbol's address, which the lanes work out for every symbol of
// the link once the references are known (executable_debug_addresses), so that a batch of relocations takes it by a
// gather. A part's relocations are in the order of their fields (the producer's check), so a chunk finds its first by
// a binary search and takes them eight at a time from there (executable_debug_apply): the records de-interleaved by
// permutes, the symbols' meanings and the addresses by gathers, the fields by scatters. The lanes of a batch that
// aren't that simple go one at a time (executable_debug_exact): a thread-local's offset, a field that a chunk's
// boundary cuts (the bytes of it in the chunk are written, and the other chunk writes the others), a value that
// doesn't fit its 4 bytes, and anything the producer's check should have refused, which fails the link here rather
// than write outside the buffer.

// lld's tombstone for a debug section's reference to discarded code or data (a field of BUSTER_EXECUTABLE_DEBUG_ABS64's kind or
// another in `section`): all ones in .debug_names, whose name index would read 0 as its first unit's offset (an ABS32's
// 32 bits, as lld truncates R_X86_64_32's), 1 in .debug_ranges and .debug_loc, whose lists 0 would end, and 0 elsewhere.
static uint64_t executable_debug_tombstone(uint32_t section, uint8_t kind)
{
    const uint64_t tombstone = section == EXECUTABLE_SECTION_DEBUG_NAMES                                          ? UINT64_MAX :
                               section == EXECUTABLE_SECTION_DEBUG_RANGES || section == EXECUTABLE_SECTION_DEBUG_LOC ? 1 :
                                                                                                                     0;
    return kind == BUSTER_EXECUTABLE_DEBUG_ABS32 ? (uint32_t)tombstone : tombstone;
}

// Whether a producer's debug sections are ones the writer takes: each kind's size within
// DWARF32's reach and its alignment a power of two to 4096 (or 0); a kind of no size without parts and another with
// one at least, each of at least a byte, with bytes, one after another within the size; and a part's relocations and
// meanings there when it has relocations.
static bool executable_debug_sections_valid(const ExecutableOptions* options)
{
    const ExecutableDebugSections* debug = options->debug_sections;
    bool valid = debug == 0 || (debug->part_begin[0] == 0 && (debug->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] == 0 || debug->parts != 0));
    for (uint32_t kind = 0; valid && debug != 0 && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        const uint64_t alignment = debug->alignments[kind];
        const uint64_t size = debug->sizes[kind];
        const uint32_t first = debug->part_begin[kind];
        const uint32_t last = debug->part_begin[kind + 1];
        valid = first <= last && (first != last) == (size != 0) && size < 0xfffffff0u && (alignment & (alignment - 1)) == 0 && alignment <= 4096;
        uint64_t end = 0;
        for (uint32_t p = first; valid && p < last; p += 1)
        {
            const ExecutableDebugPart* part = &debug->parts[p];
            valid = part->size != 0 && part->bytes != 0 && part->offset >= end && part->offset <= size && part->size <= size - part->offset &&
                    (part->relocation_count == 0 || (part->relocations != 0 && (part->meanings != 0 || part->meaning_count == 0)));
            end = part->offset + part->size;
        }
    }
    valid = valid && (debug == 0 || debug->string_count == 0 || debug->strings != 0);
    for (uint32_t s = 0; valid && debug != 0 && s < debug->string_count; s += 1)
    {
        const ExecutableDebugStrings* strings = &debug->strings[s];
        const bool valid_strings = (strings->strings != 0 && (strings->strings[0] >> 32) == 0) ||
                                   (strings->compact_strings != 0 && (strings->compact_strings[0] >> 25) == 0);
        // A section's first string starts it.
        valid = strings->size < 0xfffffff0u && (strings->size == 0 || (strings->index != 0 && strings->index[0] == 0 && valid_strings));
    }
    return valid;
}

// Where the output has place `at` of an input section of merged strings (ExecutableDebugStrings): its string's place
// there plus its distance from that string's start, the last start at or before it, the section's end being its last
// string's (where lld has a symbol there); false for a place past the section.
static bool executable_debug_string_place(const ExecutableDebugStrings* strings, uint64_t at, uint64_t* place)
{
    bool result = strings->size != 0 && at <= strings->size;
    if (result)
    {
        // The last string that starts at or before the place's byte, the section's last byte for its end: past its
        // bucket's strings that do, or the one before the bucket's where none does.
        const uint64_t byte = at < strings->size ? at : strings->size - 1;
        const uint64_t bucket = byte / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET;
        const uint64_t end = strings->index[bucket + 1];
        uint64_t ordinal = strings->index[bucket];
        if (strings->compact_strings != 0)
        {
            const uint32_t byte_low = (uint32_t)(byte & 127u);
            while (ordinal < end && (strings->compact_strings[ordinal] >> 25) <= byte_low)
            {
                ordinal += 1;
            }
            // The section's first string starts it, so one is before any byte.
            result = ordinal != 0;
            if (result)
            {
                uint64_t prev_bucket = bucket;
                while (prev_bucket > 0 && strings->index[prev_bucket] >= ordinal)
                {
                    prev_bucket -= 1;
                }
                const uint32_t entry = strings->compact_strings[ordinal - 1];
                const uint64_t start = (prev_bucket << 7) | (entry >> 25);
                *place = (entry & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK) + (at - start);
            }
        }
        else
        {
            while (ordinal < end && strings->strings[ordinal] >> 32 <= byte)
            {
                ordinal += 1;
            }
            // The section's first string starts it, so one is before any byte.
            result = ordinal != 0;
            const uint64_t string = result ? strings->strings[ordinal - 1] : 0;
            *place = (string & UINT32_MAX) + (at - (string >> 32));
        }
    }
    return result;
}

// What a place of `strings` lacks to be a reference's value: nothing for a debug section's strings, and for a loaded
// section's literals the address of place 0, by their symbol's among `addresses` (ExecutableShared.debug_addresses).
static inline uint64_t executable_debug_string_base(const ExecutableDebugStrings* strings, const uint64_t* addresses)
{
    return strings->symbol != 0 ? addresses[strings->symbol] - strings->symbol_place : 0;
}

// The value a debug section's relocation of kind `kind` (BUSTER_EXECUTABLE_DEBUG_ABS64 and the others) in `section` gets for
// the link's symbol `symbol` and `addend` (see ExecutableDebugSections), or false if it can't have one: a symbol the
// link hasn't, a name of the linker's own that it doesn't know, an ABS32 whose value doesn't fit 32 unsigned bits or a
// DTPOFF32 whose value doesn't fit 32 signed bits (as lld checks R_X86_64_32 and R_X86_64_DTPOFF32), or a DTPOFF to a
// symbol that isn't thread-local. Symbol 0 is one of discarded code: lld's tombstone.
static bool executable_debug_symbol_value(const Link* link, const ExecutableLayout* layout, SymbolId symbol, uint8_t kind, uint32_t section, int64_t addend, uint64_t* value)
{
    bool valid = kind <= BUSTER_EXECUTABLE_DEBUG_DTPOFF64 && symbol < link->symbols.count;
    const AtomId atom = valid && symbol != 0 ? link->symbols.atom[symbol] : 0;
    const bool tls = atom != 0 && link_class_is_tls(link->atoms.class[atom]);
    const bool module_offset = kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 || kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    const bool wide = kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    uint64_t result = 0;
    if (valid && symbol == 0)
    {
        result = executable_debug_tombstone(section, kind);
    }
    else if (valid && module_offset)
    {
        // A weak thread-local defined nowhere is at offset 0, as GNU ld gives it.
        valid = tls || (atom == 0 && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE);
        result = (tls ? link->atoms.address[atom] + link->symbols.value[symbol] - layout->sections[EXECUTABLE_SECTION_TDATA].address : 0) + (uint64_t)addend;
    }
    else if (valid && atom != 0)
    {
        result = layout->base + link->atoms.address[atom] + link->symbols.value[symbol] + (uint64_t)addend;
    }
    else if (valid && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE)
    {
        result = link->symbols.value[symbol] + (uint64_t)addend;
    }
    else if (valid && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_LINKER)
    {
        uint64_t offset = 0;
        valid = executable_linker_value(link, layout, symbol, &offset);
        result = layout->base + offset + (uint64_t)addend;
    }
    else if (valid)
    {
        result = layout->base + (uint64_t)(int64_t)(int32_t)link->symbols.reference[symbol] + (uint64_t)addend;
    }
    const bool fits = kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 ? result + UINT64_C(0x80000000) <= UINT32_MAX : result <= UINT32_MAX;
    *value = result;
    return valid && (wide || fits);
}

// This lane's symbols' addresses as a debug section's reference holds them, without its addend
// (ExecutableShared.debug_addresses), once the symbols' references are known: a definition's place (its atom's, not a
// stub's), an absolute symbol's value, or for a symbol without a definition its reference (address 0 for a weak one
// defined nowhere), as executable_debug_symbol_value gives an ABS64's. Eight symbols at a time, by a gather of their
// atoms' places; a name of the linker's own, of which a link has a few, one at a time (every one is known by now: the
// symbols' phase refused the link otherwise, executable_resolve_mixed).
static void executable_debug_addresses(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout)
{
    const LinkSymbols* symbols = &link->symbols;
    const Range64 range = lane_range(symbols->count);
    const __m512i base = _mm512_set1_epi64((long long)layout->base);
    for (uint64_t first = range.begin; first < range.end; first += 8)
    {
        const uint64_t left = range.end - first;
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, left < 8 ? (uint32_t)left : 8);
        const __m256i atoms = _mm256_maskz_loadu_epi32(lanes, symbols->atom + first);
        const __mmask8 defined = _mm256_mask_test_epi32_mask(lanes, atoms, atoms);
        const __m512i values = _mm512_maskz_loadu_epi64(lanes, symbols->value + first);
        const __m512i places = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), defined, atoms, link->atoms.address, 8);
        const __m128i sources = _mm_maskz_loadu_epi8(lanes, symbols->source + first);
        const __mmask8 undefined = lanes & (__mmask8)~defined;
        const __mmask8 absolute = _mm_mask_cmpeq_epi8_mask(undefined, sources, _mm_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE));
        const __mmask8 named = _mm_mask_cmpeq_epi8_mask(undefined, sources, _mm_set1_epi8(BUSTER_LINK_SOURCE_LINKER));
        const __m512i references = _mm512_cvtepi32_epi64(_mm256_maskz_loadu_epi32(lanes, symbols->reference + first));
        __m512i addresses = _mm512_add_epi64(base, references);
        addresses = _mm512_mask_add_epi64(addresses, defined, _mm512_add_epi64(base, places), values);
        addresses = _mm512_mask_mov_epi64(addresses, absolute, values);
        _mm512_mask_storeu_epi64(shared->debug_addresses + first, lanes, addresses);
        for (uint32_t rest = named; rest != 0; rest &= rest - 1)
        {
            const SymbolId symbol = (SymbolId)(first + (uint32_t)__builtin_ctz(rest));
            uint64_t offset = 0;
            executable_linker_value(link, layout, symbol, &offset);
            shared->debug_addresses[symbol] = layout->base + offset;
        }
    }
}

// What applying the parts' relocations reads: the link and its layout, the producer's sections, and every symbol's
// address (ExecutableShared.debug_addresses), which the batches gather.
typedef struct ExecutableDebugPatch ExecutableDebugPatch;
struct ExecutableDebugPatch
{
    const Link* link;
    const ExecutableLayout* layout;
    const ExecutableDebugSections* debug;
    const uint64_t* addresses;
};

// Records a debug relocation's failure in a lane's error: the one whose field is first in the file, which doesn't
// depend on the order the lanes take the chunks in, with its symbol (0 for a relocation that names none of the link's).
// A fixup's failure stays.
static void executable_lane_fail_debug(ExecutableLaneError* error, uint64_t file_offset, SymbolId symbol)
{
    const bool held = error->error == EXECUTABLE_ERROR_UNSUPPORTED && error->cause == EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG_SYMBOL;
    if (error->error == EXECUTABLE_ERROR_NONE || (held && file_offset < error->value))
    {
        *error = (ExecutableLaneError){
            .error = EXECUTABLE_ERROR_UNSUPPORTED,
            .symbol = symbol,
            .cause = EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG_SYMBOL,
            .value = file_offset,
        };
    }
}

// One relocation of a part in `section`, by itself: its value (see ExecutableDebugSections), of which the bytes in
// [lo, hi) of the part are written at `bytes` plus their offsets in the part. Returns false, with the link's symbol it
// names if any, for one that can't be applied: a type debug sections don't take, a field outside the part, a symbol
// index past the part's meanings, a value that doesn't fit its 4 bytes, or a symbol without one.
static bool executable_debug_exact(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, Elf64_Rela relocation, uint8_t* bytes, uint64_t lo,
                                   uint64_t hi, SymbolId* symbol)
{
    const uint32_t type = ELF64_R_TYPE(relocation.r_info);
    const uint64_t index = ELF64_R_SYM(relocation.r_info);
    const bool known = type == R_X86_64_64 || type == R_X86_64_32 || type == R_X86_64_DTPOFF32 || type == R_X86_64_DTPOFF64;
    const uint8_t kind = type == R_X86_64_64 ? BUSTER_EXECUTABLE_DEBUG_ABS64 : type == R_X86_64_32 ? BUSTER_EXECUTABLE_DEBUG_ABS32 : type == R_X86_64_DTPOFF32 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF32 :
                         BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    const uint64_t width = kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64 ? 8 : 4;
    const uint64_t offset = relocation.r_offset;
    bool valid = known && offset <= part->size && width <= part->size - offset && (index == 0 || index < part->meaning_count);
    const uint64_t meaning = valid && index != 0 ? part->meanings[index] : 0;
    const uint64_t class = meaning >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
    const uint64_t held = meaning & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK;
    uint64_t value = 0;
    *symbol = 0;
    if (valid && (index == 0 || class == BUSTER_EXECUTABLE_DEBUG_PLACE))
    {
        value = held + (uint64_t)relocation.r_addend;
        valid = width == 8 || (kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 ? value + UINT64_C(0x80000000) <= UINT32_MAX : value <= UINT32_MAX);
    }
    else if (valid && class == BUSTER_EXECUTABLE_DEBUG_SYMBOL)
    {
        *symbol = held < patch->link->symbols.count ? (SymbolId)held : 0;
        valid = held < patch->link->symbols.count && executable_debug_symbol_value(patch->link, patch->layout, (SymbolId)held, kind, section, relocation.r_addend, &value);
    }
    else if (valid && class == BUSTER_EXECUTABLE_DEBUG_STRING)
    {
        // The section's symbol's addend is part of the place; another symbol's is added to its own place's.
        const bool own = (held & BUSTER_EXECUTABLE_DEBUG_STRING_OWN) != 0;
        const uint64_t map = (held & ~BUSTER_EXECUTABLE_DEBUG_STRING_OWN) >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
        const uint64_t at = (held & UINT32_MAX) + (own ? 0 : (uint64_t)relocation.r_addend);
        valid = (kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || kind == BUSTER_EXECUTABLE_DEBUG_ABS32) && map < patch->debug->string_count &&
                executable_debug_string_place(&patch->debug->strings[map], at, &value);
        value += own ? (uint64_t)relocation.r_addend : 0;
        value += valid ? executable_debug_string_base(&patch->debug->strings[map], patch->addresses) : 0;
        valid = valid && (width == 8 || value <= UINT32_MAX);
    }
    else if (valid)
    {
        value = executable_debug_tombstone(section, kind);
    }
    const uint64_t from = offset > lo ? offset : lo;
    const uint64_t to = valid && offset + width < hi ? offset + width : hi;
    if (valid && from < to)
    {
        memcpy(bytes + from, (const uint8_t*)&value + (from - offset), to - from);
    }
    return valid;
}

static inline uint32_t executable_read_u32(const uint8_t* bytes)
{
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static inline uint64_t executable_read_u64(const uint8_t* bytes)
{
    uint64_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

typedef struct ExecutableDebugBatch ExecutableDebugBatch;
struct ExecutableDebugBatch
{
    const uint8_t* at;
    const ExecutableDebugStrings* strings_map;
    _Alignas(64) uint64_t val_lanes[8];
    uint64_t at_lanes[8];
    uint32_t bucket_lanes[8];
    uint32_t first_lanes[8];
    uint32_t limit_lanes[8];
    __mmask8 present;
    __mmask8 absolute64;
    __mmask8 absolute32;
    __mmask8 named;
    __mmask8 symbolized;
    __mmask8 placed;
    __mmask8 linked;
    __mmask8 addressed;
    __mmask8 stringed;
    __mmask8 inside;
    __mmask8 own;
    __mmask8 before;
    __mmask8 reaching;
    __mmask8 whole;
    __mmask8 unfit_base;
};

BUSTER_INLINE void executable_debug_prepare_batch(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, const uint8_t* at, uint32_t count,
                                                  uint64_t lo, uint64_t hi, ExecutableDebugBatch* b, __m512i low32)
{
    const __m512i offsets_first = _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0);
    const __m512i offsets_last = _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0);
    const __m512i infos_first = _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1);
    const __m512i infos_last = _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0);
    const __m512i addends_first = _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2);
    const __m512i addends_last = _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0);
    const __m512i range_low = _mm512_set1_epi64((long long)lo);
    const __m512i range_high = _mm512_set1_epi64((long long)hi);
    const __m512i meaning_count = _mm512_set1_epi64((long long)part->meaning_count);
    const __m512i symbol_count = _mm512_set1_epi64((long long)patch->link->symbols.count);
    const __m512i value_mask = _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_DEBUG_VALUE_MASK);
    const __m512i tombstone = _mm512_set1_epi64((long long)executable_debug_tombstone(section, BUSTER_EXECUTABLE_DEBUG_ABS64));
    const __m512i tombstone32 = _mm512_set1_epi64((long long)executable_debug_tombstone(section, BUSTER_EXECUTABLE_DEBUG_ABS32));

    b->at = at;
    b->strings_map = 0;
    b->inside = 0;
    __m512i first;
    __m512i middle;
    __m512i last;
    if (count == 8)
    {
        first = _mm512_loadu_si512(at);
        middle = _mm512_loadu_si512(at + 64);
        last = _mm512_loadu_si512(at + 128);
    }
    else
    {
        const uint32_t quads = 3 * count;
        first = _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads), at);
        middle = quads > 8 ? _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads - 8), at + 64) : _mm512_setzero_si512();
        last = quads > 16 ? _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, quads - 16), at + 128) : _mm512_setzero_si512();
    }
    const __m512i offsets = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, offsets_first, middle), offsets_last, last);
    const __m512i infos = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, infos_first, middle), infos_last, last);
    const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(first, addends_first, middle), addends_last, last);
    const __mmask8 present = (__mmask8)_bzhi_u32(0xff, count);
    const __m512i types = _mm512_and_si512(infos, low32);
    const __m512i indices = _mm512_srli_epi64(infos, 32);
    const __mmask8 absolute64 = _mm512_mask_cmpeq_epi64_mask(present, types, _mm512_set1_epi64(R_X86_64_64));
    const __mmask8 absolute32 = _mm512_mask_cmpeq_epi64_mask(present, types, _mm512_set1_epi64(R_X86_64_32));
    const __mmask8 module64 = _mm512_mask_cmpeq_epi64_mask(present, types, _mm512_set1_epi64(R_X86_64_DTPOFF64));
    const __m512i widths = _mm512_mask_blend_epi64(absolute64 | module64, _mm512_set1_epi64(4), _mm512_set1_epi64(8));
    const __m512i ends = _mm512_add_epi64(offsets, widths);
    const __mmask8 before = _mm512_mask_cmplt_epu64_mask(present, offsets, range_high);
    const __mmask8 reaching = _mm512_mask_cmpgt_epu64_mask(before, ends, range_low);
    const __mmask8 whole = _mm512_mask_cmpge_epu64_mask(reaching, offsets, range_low) & _mm512_cmple_epu64_mask(ends, range_high);
    const __mmask8 named = _mm512_mask_test_epi64_mask(whole, indices, indices);
    const __mmask8 symbolized = _mm512_mask_cmplt_epu64_mask(named, indices, meaning_count);
    uint64_t m0 = 0;
    uint64_t m1 = 0;
    uint64_t m2 = 0;
    uint64_t m3 = 0;
    uint64_t m4 = 0;
    uint64_t m5 = 0;
    uint64_t m6 = 0;
    uint64_t m7 = 0;
    __m512i meanings = _mm512_setzero_si512();
    if (symbolized != 0)
    {
        const __m512i first_idx = _mm512_permutexvar_epi64(_mm512_setzero_si512(), indices);
        if (symbolized == 0xff && _mm512_cmpeq_epi64_mask(indices, first_idx) == 0xff)
        {
            const uint64_t idx0 = executable_read_u32(at + offsetof(Elf64_Rela, r_info) + 4);
            m0 = part->meanings[idx0];
            m1 = m0;
            m2 = m0;
            m3 = m0;
            m4 = m0;
            m5 = m0;
            m6 = m0;
            m7 = m0;
            meanings = _mm512_set1_epi64((long long)m0);
        }
        else if (symbolized == 0xff)
        {
            m0 = part->meanings[executable_read_u32(at + 0 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m1 = part->meanings[executable_read_u32(at + 1 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m2 = part->meanings[executable_read_u32(at + 2 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m3 = part->meanings[executable_read_u32(at + 3 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m4 = part->meanings[executable_read_u32(at + 4 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m5 = part->meanings[executable_read_u32(at + 5 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m6 = part->meanings[executable_read_u32(at + 6 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            m7 = part->meanings[executable_read_u32(at + 7 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)];
            meanings = _mm512_set_epi64((long long)m7, (long long)m6, (long long)m5, (long long)m4, (long long)m3, (long long)m2, (long long)m1, (long long)m0);
        }
        else
        {
            m0 = (symbolized & 0x01u) != 0 ? part->meanings[executable_read_u32(at + 0 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m1 = (symbolized & 0x02u) != 0 ? part->meanings[executable_read_u32(at + 1 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m2 = (symbolized & 0x04u) != 0 ? part->meanings[executable_read_u32(at + 2 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m3 = (symbolized & 0x08u) != 0 ? part->meanings[executable_read_u32(at + 3 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m4 = (symbolized & 0x10u) != 0 ? part->meanings[executable_read_u32(at + 4 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m5 = (symbolized & 0x20u) != 0 ? part->meanings[executable_read_u32(at + 5 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m6 = (symbolized & 0x40u) != 0 ? part->meanings[executable_read_u32(at + 6 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            m7 = (symbolized & 0x80u) != 0 ? part->meanings[executable_read_u32(at + 7 * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info) + 4)] : 0;
            meanings = _mm512_set_epi64((long long)m7, (long long)m6, (long long)m5, (long long)m4, (long long)m3, (long long)m2, (long long)m1, (long long)m0);
        }
    }
    const __m512i classes = _mm512_srli_epi64(meanings, BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT);
    const __m512i held = _mm512_and_si512(meanings, value_mask);
    const __mmask8 placed = _mm512_mask_cmpeq_epi64_mask(symbolized, classes, _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_DEBUG_PLACE));
    const __mmask8 linked = _mm512_mask_cmpeq_epi64_mask(symbolized, classes, _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_DEBUG_SYMBOL)) & _mm512_test_epi64_mask(held, held);
    const __mmask8 addressed = _mm512_mask_cmplt_epu64_mask(linked, held, symbol_count);
    __m512i written = _mm512_mask_blend_epi64(absolute32, tombstone, tombstone32);
    written = _mm512_mask_mov_epi64(written, (__mmask8)~named, addends);
    written = _mm512_mask_add_epi64(written, placed, held, addends);
    if (addressed != 0)
    {
        const uint64_t* sym_addr = patch->addresses;
        const uint64_t a0 = (addressed & 0x01u) != 0 ? sym_addr[m0 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a1 = (addressed & 0x02u) != 0 ? sym_addr[m1 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a2 = (addressed & 0x04u) != 0 ? sym_addr[m2 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a3 = (addressed & 0x08u) != 0 ? sym_addr[m3 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a4 = (addressed & 0x10u) != 0 ? sym_addr[m4 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a5 = (addressed & 0x20u) != 0 ? sym_addr[m5 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a6 = (addressed & 0x40u) != 0 ? sym_addr[m6 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const uint64_t a7 = (addressed & 0x80u) != 0 ? sym_addr[m7 & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK] : 0;
        const __m512i addresses = _mm512_set_epi64((long long)a7, (long long)a6, (long long)a5, (long long)a4, (long long)a3, (long long)a2, (long long)a1, (long long)a0);
        written = _mm512_mask_add_epi64(written, addressed, addresses, addends);
    }
    b->unfit_base = _mm512_mask_cmpgt_epu64_mask((__mmask8)(((__mmask8)~named | placed | addressed) & absolute32), written, _mm512_set1_epi64(0xffffffff));
    _mm512_store_si512(b->val_lanes, written);
    const __mmask8 stringed = _mm512_mask_cmpeq_epi64_mask(symbolized, classes, _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_DEBUG_STRING));
    if (stringed != 0)
    {
        const __m512i own_bit = _mm512_set1_epi64((long long)BUSTER_EXECUTABLE_DEBUG_STRING_OWN);
        const __mmask8 own = _mm512_mask_test_epi64_mask(stringed, held, own_bit);
        const __m512i map = _mm512_srli_epi64(_mm512_andnot_si512(own_bit, held), BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT);
        const __m512i first_map_vec = _mm512_permutexvar_epi64(_mm512_set1_epi64(__builtin_ctz(stringed)), map);
        const uint64_t first_map = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(first_map_vec));
        if (first_map < patch->debug->string_count)
        {
            const ExecutableDebugStrings* strings = &patch->debug->strings[first_map];
            const __mmask8 mapped = _mm512_mask_cmpeq_epi64_mask(stringed, map, first_map_vec);
            const uint64_t str_size = strings->size;
            const uint32_t buck_shift = (uint32_t)__builtin_ctz(BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET);
            const uint64_t sym_place[8] = {
                m0 & UINT32_MAX, m1 & UINT32_MAX, m2 & UINT32_MAX, m3 & UINT32_MAX,
                m4 & UINT32_MAX, m5 & UINT32_MAX, m6 & UINT32_MAX, m7 & UINT32_MAX,
            };
            uint64_t inside = 0;
            for (uint32_t m = mapped; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint64_t at_val =
                    ((own >> lane) & 1u) != 0 ? sym_place[lane] : sym_place[lane] + executable_read_u64(at + (uint64_t)lane * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_addend));
                if (at_val < str_size)
                {
                    inside |= (__mmask8)(1u << lane);
                    b->at_lanes[lane] = at_val;
                    b->bucket_lanes[lane] = (uint32_t)(at_val >> buck_shift);
                    _mm_prefetch((const char*)&strings->index[b->bucket_lanes[lane]], _MM_HINT_T0);
                }
            }
            if (inside != 0)
            {
                b->strings_map = strings;
                b->own = own;
                b->inside = (__mmask8)inside;
            }
        }
    }
    b->present = present;
    b->absolute64 = absolute64;
    b->absolute32 = absolute32;
    b->named = named;
    b->symbolized = symbolized;
    b->placed = placed;
    b->linked = linked;
    b->addressed = addressed;
    b->stringed = stringed;
    b->before = before;
    b->reaching = reaching;
    b->whole = whole;
}

BUSTER_INLINE void executable_debug_prefetch_strings(ExecutableDebugBatch* b)
{
    if (b->inside != 0)
    {
        const ExecutableDebugStrings* strings = b->strings_map;
        const uint32_t* index = strings->index;
        if (strings->compact_strings != 0)
        {
            const uint32_t* compact = strings->compact_strings;
            for (uint32_t m = b->inside; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint32_t buck = b->bucket_lanes[lane];
                const uint32_t first_e = index[buck];
                const uint32_t limit_e = index[buck + 1];
                const uint32_t count_e = limit_e - first_e;
                const uint32_t rem = count_e < 16 ? count_e : 16;
                b->first_lanes[lane] = first_e;
                b->limit_lanes[lane] = limit_e;
                _mm_prefetch((const char*)&compact[first_e], _MM_HINT_T0);
                _mm_prefetch((const char*)&compact[first_e + (rem != 0 ? rem - 1 : 0)], _MM_HINT_T0);
            }
        }
        else
        {
            const uint64_t* entries64 = strings->strings;
            for (uint32_t m = b->inside; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint32_t buck = b->bucket_lanes[lane];
                b->first_lanes[lane] = index[buck];
                b->limit_lanes[lane] = index[buck + 1];
                _mm_prefetch((const char*)&entries64[b->first_lanes[lane]], _MM_HINT_T0);
            }
        }
    }
}

BUSTER_INLINE void executable_debug_finish_batch(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset,
                                                 uint8_t* bytes, uint64_t lo, uint64_t hi, ExecutableDebugBatch* b, ExecutableLaneError* error)
{
    __mmask8 started = 0;
    __mmask8 unfit = b->unfit_base;
    if (b->inside != 0)
    {
        const ExecutableDebugStrings* strings = b->strings_map;
        const uint64_t base = executable_debug_string_base(strings, patch->addresses);
        if (strings->compact_strings != 0)
        {
            const uint32_t* compact = strings->compact_strings;
            for (uint32_t m = b->inside; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint32_t first_entry = b->first_lanes[lane];
                const uint32_t count_entries = b->limit_lanes[lane] - first_entry;
                const uint32_t rem = count_entries < 16 ? count_entries : 16;
                const __mmask16 vmask = (__mmask16)_bzhi_u32(0xffff, rem);
                const __m512i sv = _mm512_loadu_si512(compact + first_entry);
                const __mmask16 eq = _mm512_mask_cmpeq_epi32_mask(vmask, _mm512_srli_epi32(sv, 25), _mm512_set1_epi32((int)(b->at_lanes[lane] & 127u)));
                if (eq != 0)
                {
                    const uint64_t place = compact[first_entry + (uint32_t)__builtin_ctz(eq)] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK;
                    const uint64_t val =
                        base + place + (((b->own >> lane) & 1u) != 0 ? executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_addend)) : 0);
                    b->val_lanes[lane] = val;
                    started |= (__mmask8)(1u << lane);
                    if (((b->absolute32 >> lane) & 1u) != 0 && val > 0xffffffffull)
                    {
                        unfit |= (__mmask8)(1u << lane);
                    }
                }
            }
        }
        else
        {
            const uint64_t* entries64 = strings->strings;
            for (uint32_t m = b->inside; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint32_t first_entry = b->first_lanes[lane];
                const uint32_t count_entries = b->limit_lanes[lane] - first_entry;
                const __mmask8 low = (__mmask8)_bzhi_u32(0xff, count_entries < 8 ? count_entries : 8);
                const __m512i key_start = _mm512_set1_epi64((long long)b->at_lanes[lane]);
                const __m512i s0 = _mm512_maskz_loadu_epi64(low, entries64 + first_entry);
                const __mmask8 eq0 = _mm512_mask_cmpeq_epi64_mask(low, _mm512_srli_epi64(s0, 32), key_start);
                uint64_t place = 0;
                bool matched = eq0 != 0;
                if (matched)
                {
                    place = entries64[first_entry + (uint32_t)__builtin_ctz(eq0)] & UINT32_MAX;
                }
                else if (count_entries > 8)
                {
                    const uint32_t rem = count_entries - 8 < 8 ? count_entries - 8 : 8;
                    const __mmask8 high = (__mmask8)_bzhi_u32(0xff, rem);
                    const __m512i s1 = _mm512_maskz_loadu_epi64(high, entries64 + first_entry + 8);
                    const __mmask8 eq1 = _mm512_mask_cmpeq_epi64_mask(high, _mm512_srli_epi64(s1, 32), key_start);
                    if (eq1 != 0)
                    {
                        matched = true;
                        place = entries64[first_entry + 8 + (uint32_t)__builtin_ctz(eq1)] & UINT32_MAX;
                    }
                }
                if (matched)
                {
                    const uint64_t val =
                        base + place + (((b->own >> lane) & 1u) != 0 ? executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_addend)) : 0);
                    b->val_lanes[lane] = val;
                    started |= (__mmask8)(1u << lane);
                    if (((b->absolute32 >> lane) & 1u) != 0 && val > 0xffffffffull)
                    {
                        unfit |= (__mmask8)(1u << lane);
                    }
                }
            }
        }
    }
    const __mmask8 taken = b->whole & (b->absolute64 | b->absolute32) & ((__mmask8)~b->named | b->symbolized) & (__mmask8)~(b->linked & (__mmask8)~b->addressed) &
                           (__mmask8)~unfit & (__mmask8)~(b->stringed & (__mmask8)~started);
    if ((taken & b->absolute32) == 0xff)
    {
        for (uint32_t lane = 0; lane < 8; lane += 1)
        {
            const uint64_t off = executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela));
            const uint32_t v = (uint32_t)b->val_lanes[lane];
            memcpy(bytes + off, &v, 4);
        }
    }
    else if ((taken & b->absolute64) == 0xff)
    {
        for (uint32_t lane = 0; lane < 8; lane += 1)
        {
            const uint64_t off = executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela));
            const uint64_t v = b->val_lanes[lane];
            memcpy(bytes + off, &v, 8);
        }
    }
    else
    {
        for (uint32_t m = taken & b->absolute64; m != 0; m &= m - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(m);
            const uint64_t off = executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela));
            const uint64_t v = b->val_lanes[lane];
            memcpy(bytes + off, &v, 8);
        }
        for (uint32_t m = taken & b->absolute32; m != 0; m &= m - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(m);
            const uint64_t off = executable_read_u64(b->at + (uint64_t)lane * sizeof(Elf64_Rela));
            const uint32_t v = (uint32_t)b->val_lanes[lane];
            memcpy(bytes + off, &v, 4);
        }
    }
    for (uint32_t rest = b->reaching & (__mmask8)~taken; rest != 0; rest &= rest - 1)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, b->at + (uint64_t)__builtin_ctz(rest) * sizeof(Elf64_Rela), sizeof(relocation));
        SymbolId symbol = 0;
        if (!executable_debug_exact(patch, part, section, relocation, bytes, lo, hi, &symbol))
        {
            executable_lane_fail_debug(error, file_offset + relocation.r_offset, symbol);
        }
    }
}

static uint64_t executable_debug_apply_compact_str_run(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset, uint8_t* bytes,
                                                       uint64_t lo, uint64_t hi, uint64_t i, uint64_t total, ExecutableLaneError* error)
{
    const uint8_t* entries = part->relocations;
    const uint64_t first_info = executable_read_u64(entries + i * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info));
    const uint32_t first_type = (uint32_t)first_info;
    const uint32_t first_sym = (uint32_t)(first_info >> 32);
    if (first_type == R_X86_64_32 && first_sym != 0 && first_sym < part->meaning_count)
    {
        const uint64_t meaning = part->meanings[first_sym];
        const uint64_t m_class = meaning >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
        const uint64_t m_held = meaning & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK;
        const uint64_t map_idx = m_held >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
        if (m_class == BUSTER_EXECUTABLE_DEBUG_STRING && (m_held & BUSTER_EXECUTABLE_DEBUG_STRING_OWN) == 0 && map_idx < patch->debug->string_count &&
            patch->debug->strings[map_idx].compact_strings != 0 && patch->debug->strings[map_idx].symbol == 0)
        {
            const ExecutableDebugStrings* strings = &patch->debug->strings[map_idx];
            const uint32_t* str_index = strings->index;
            const uint32_t* compact = strings->compact_strings;
            const uint32_t buck_shift = (uint32_t)__builtin_ctz(BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET);
            const uint64_t sym_base = m_held & UINT32_MAX;
            const __m512i first_info_vec = _mm512_set1_epi64((long long)first_info);
            const __m512i range_low = _mm512_set1_epi64((long long)lo);
            const __m512i range_high = _mm512_set1_epi64((long long)hi);
            const __m512i four_vec = _mm512_set1_epi64(4);
            const __m512i sym_base_vec = _mm512_set1_epi64((long long)sym_base);
            const __m512i str_size_vec = _mm512_set1_epi64((long long)strings->size);
            const __m512i offsets_first = _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0);
            const __m512i offsets_last = _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0);
            const __m512i infos_first = _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1);
            const __m512i infos_last = _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0);
            const __m512i addends_first = _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2);
            const __m512i addends_last = _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0);
            const __m512i low127 = _mm512_set1_epi64(127);
            uint64_t off_buf[4][8];
            uint32_t key_buf[4][8];
            uint32_t buck_buf[4][8];
            uint32_t first_buf[4][8];
            uint32_t rem_buf[4][8];
            while (i + 32 <= total)
            {
                uint32_t ok_batches = 0;
                for (uint32_t s = 0; s < 4; s += 1)
                {
                    const uint8_t* at = entries + (i + (uint64_t)s * 8) * sizeof(Elf64_Rela);
                    const __m512i r0 = _mm512_loadu_si512(at);
                    const __m512i r1 = _mm512_loadu_si512(at + 64);
                    const __m512i r2 = _mm512_loadu_si512(at + 128);
                    const __m512i infos = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(r0, infos_first, r1), infos_last, r2);
                    const __m512i offsets = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(r0, offsets_first, r1), offsets_last, r2);
                    const __m512i addends = _mm512_permutex2var_epi64(_mm512_permutex2var_epi64(r0, addends_first, r1), addends_last, r2);
                    const __m512i at_vec = _mm512_add_epi64(sym_base_vec, addends);
                    const __mmask8 uniform = _mm512_cmpeq_epi64_mask(infos, first_info_vec);
                    const __mmask8 inside = _mm512_cmpge_epu64_mask(offsets, range_low) & _mm512_cmple_epu64_mask(_mm512_add_epi64(offsets, four_vec), range_high);
                    const __mmask8 valid_at = _mm512_cmplt_epu64_mask(at_vec, str_size_vec);
                    if ((uniform & inside & valid_at) != 0xff)
                    {
                        break;
                    }
                    _mm512_storeu_si512(off_buf[s], offsets);
                    _mm256_storeu_si256((__m256i*)buck_buf[s], _mm512_cvtepi64_epi32(_mm512_srli_epi64(at_vec, buck_shift)));
                    _mm256_storeu_si256((__m256i*)key_buf[s], _mm512_cvtepi64_epi32(_mm512_and_si512(at_vec, low127)));
                    for (uint32_t lane = 0; lane < 8; lane += 1)
                    {
                        _mm_prefetch((const char*)&str_index[buck_buf[s][lane]], _MM_HINT_T0);
                    }
                    ok_batches += 1;
                }
                if (ok_batches == 0)
                {
                    break;
                }
                for (uint32_t s = 0; s < ok_batches; s += 1)
                {
                    for (uint32_t lane = 0; lane < 8; lane += 1)
                    {
                        const uint32_t buck = buck_buf[s][lane];
                        const uint32_t first_e = str_index[buck];
                        const uint32_t count_e = str_index[buck + 1] - first_e;
                        const uint32_t rem = count_e < 16 ? count_e : 16;
                        first_buf[s][lane] = first_e;
                        rem_buf[s][lane] = rem;
                        _mm_prefetch((const char*)&compact[first_e], _MM_HINT_T0);
                        _mm_prefetch((const char*)&compact[first_e + (rem != 0 ? rem - 1 : 0)], _MM_HINT_T0);
                    }
                }
                for (uint32_t s = 0; s < ok_batches; s += 1)
                {
                    for (uint32_t lane = 0; lane < 8; lane += 1)
                    {
                        const uint32_t first_entry = first_buf[s][lane];
                        const uint32_t rem = rem_buf[s][lane];
                        const __mmask16 vmask = (__mmask16)_bzhi_u32(0xffff, rem);
                        const __m512i sv = _mm512_loadu_si512(compact + first_entry);
                        const __mmask16 eq = _mm512_mask_cmpeq_epi32_mask(vmask, _mm512_srli_epi32(sv, 25), _mm512_set1_epi32((int)key_buf[s][lane]));
                        if (eq != 0)
                        {
                            const uint32_t resolved = compact[first_entry + (uint32_t)__builtin_ctz(eq)] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK;
                            memcpy(bytes + off_buf[s][lane], &resolved, 4);
                        }
                        else
                        {
                            const uint8_t* entry = entries + (i + (uint64_t)s * 8 + lane) * sizeof(Elf64_Rela);
                            Elf64_Rela relocation;
                            memcpy(&relocation, entry, sizeof(relocation));
                            SymbolId sym = 0;
                            if (!executable_debug_exact(patch, part, section, relocation, bytes, lo, hi, &sym))
                            {
                                executable_lane_fail_debug(error, file_offset + relocation.r_offset, sym);
                            }
                        }
                    }
                }
                i += (uint64_t)ok_batches * 8;
                if (ok_batches < 4)
                {
                    break;
                }
            }
        }
    }
    return i;
}

// Applies the relocations of `part` (in `section`, its first byte at `file_offset` of the file) whose fields have bytes
// in [lo, hi) of it, to `bytes`, where the part's byte at offset o is bytes[o]: only the bytes in the range are written.
// When `reloc_cursor` is non-null, reuses *reloc_cursor on entry (when != UINT64_MAX) and updates it for the next
// monotonically increasing tile, rewinding across any relocation overlapping `hi`.
static void executable_debug_apply_cursor(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset, uint8_t* bytes,
                                          uint64_t lo, uint64_t hi, uint64_t* reloc_cursor, ExecutableLaneError* error)
{
    const uint8_t* entries = part->relocations;
    const uint64_t total = part->relocation_count;
    uint64_t low = 0;
    if (reloc_cursor != 0 && *reloc_cursor != UINT64_MAX)
    {
        low = *reloc_cursor < total ? *reloc_cursor : total;
    }
    else
    {
        // A field is at most 8 bytes: the relocations before the first whose offset is within 8 of lo end before it.
        uint64_t high = total;
        while (low < high)
        {
            const uint64_t middle = low + (high - low) / 2;
            const uint64_t offset = executable_read_u64(entries + middle * sizeof(Elf64_Rela));
            const bool ends_before = offset < lo && lo - offset >= 8;
            low = ends_before ? middle + 1 : low;
            high = ends_before ? high : middle;
        }
    }
    const __m512i low32 = _mm512_set1_epi64(UINT32_MAX);
    uint64_t i = low;
    bool more = true;
    uint64_t stop_idx = total;
    ExecutableDebugBatch batches[4];
    for (; more && i < total;)
    {
        if (i + 32 <= total && part->meaning_count != 0)
        {
            const uint64_t info0 = executable_read_u64(entries + i * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info));
            const uint64_t info1 = executable_read_u64(entries + (i + 1) * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info));
            if ((uint32_t)info0 == R_X86_64_32 && info0 == info1)
            {
                const uint64_t after_str = executable_debug_apply_compact_str_run(patch, part, section, file_offset, bytes, lo, hi, i, total, error);
                if (after_str != i)
                {
                    i = after_str;
                    continue;
                }
            }
        }
        if (i + 32 <= total)
        {
            uint32_t active = 0;
            for (uint32_t s = 0; more && s < 4; s += 1)
            {
                const uint64_t base_idx = i + (uint64_t)s * 8;
                executable_debug_prepare_batch(patch, part, section, entries + base_idx * sizeof(Elf64_Rela), 8, lo, hi, &batches[s], low32);
                active += 1;
                if (batches[s].before != 0xff)
                {
                    stop_idx = base_idx + (uint32_t)__builtin_ctz((uint32_t)(0xffu & ~(uint32_t)batches[s].before));
                    more = false;
                }
            }
            for (uint32_t s = 0; s < active; s += 1)
            {
                executable_debug_prefetch_strings(&batches[s]);
            }
            for (uint32_t s = 0; s < active; s += 1)
            {
                executable_debug_finish_batch(patch, part, section, file_offset, bytes, lo, hi, &batches[s], error);
            }
            i += 32;
        }
        else
        {
            const uint32_t count = total - i < 8 ? (uint32_t)(total - i) : 8;
            executable_debug_prepare_batch(patch, part, section, entries + i * sizeof(Elf64_Rela), count, lo, hi, &batches[0], low32);
            executable_debug_prefetch_strings(&batches[0]);
            executable_debug_finish_batch(patch, part, section, file_offset, bytes, lo, hi, &batches[0], error);
            if (batches[0].before != batches[0].present)
            {
                stop_idx = i + (uint32_t)__builtin_ctz((uint32_t)(batches[0].present & ~(uint32_t)batches[0].before));
                more = false;
            }
            i += 8;
        }
    }
    if (reloc_cursor != 0)
    {
        uint64_t next = stop_idx;
        while (next > low)
        {
            const uint64_t prev_off = executable_read_u64(entries + (next - 1) * sizeof(Elf64_Rela));
            if (prev_off < hi && hi - prev_off < 8)
            {
                next -= 1;
            }
            else
            {
                break;
            }
        }
        *reloc_cursor = next;
    }
}

static BUSTER_MAYBE_UNUSED void executable_debug_apply(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset,
                                                           uint8_t* bytes, uint64_t lo, uint64_t hi, ExecutableLaneError* error)
{
    executable_debug_apply_cursor(patch, part, section, file_offset, bytes, lo, hi, 0, error);
}

// The relocations of the producer's debug sections' parts whose fields have bytes in [begin, end) of the file, applied
// starting from piece `piece_start` and reusing `cached_reloc` when the active `cached_part` continues across tiles.
static void executable_debug_chunk_from(const ExecutableDebugPatch* patch, const ExecutablePiece* pieces, uint64_t piece_count, uint64_t piece_start,
                                        uint32_t* cached_part, uint64_t* cached_reloc, uint64_t begin, uint64_t end, uint8_t* staged, ExecutableLaneError* error)
{
    const ExecutableDebugSections* debug = patch->debug;
    uint32_t kind = 0;
    for (uint64_t i = piece_start; i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        const ExecutableDebugPart* part = piece->part != 0 ? &debug->parts[piece->part - 1] : 0;
        if (part != 0 && part->relocation_count != 0 && piece->offset + piece->size > begin)
        {
            // The part's kind: the first whose parts end past it (pieces walk sections in kind order).
            if (kind > 0 && debug->part_begin[kind] >= piece->part)
            {
                kind = 0;
            }
            while (kind + 1 < BUSTER_EXECUTABLE_DEBUG_KINDS && debug->part_begin[kind + 1] < piece->part)
            {
                kind += 1;
            }
            const uint64_t from = piece->offset > begin ? piece->offset : begin;
            const uint64_t to = piece->offset + piece->size < end ? piece->offset + piece->size : end;
            uint64_t* reloc_cursor = 0;
            if (cached_part != 0 && cached_reloc != 0)
            {
                if (*cached_part != piece->part)
                {
                    *cached_part = piece->part;
                    *cached_reloc = UINT64_MAX;
                }
                reloc_cursor = cached_reloc;
            }
            // The part's start in the staged bytes, before them for a part the chunk cuts: only the bytes in the chunk
            // are written.
            uint8_t* bytes = staged != 0 ? (uint8_t*)(uintptr_t)((uintptr_t)staged + piece->offset - begin) : piece->bytes;
            executable_debug_apply_cursor(patch, part, EXECUTABLE_SECTION_DEBUG_INFO + kind, piece->offset, bytes, from - piece->offset, to - piece->offset, reloc_cursor,
                                          error);
        }
    }
}

// Lane 0, for an output written in order, whose chunks are patched in place before any is written: a copy from `arena`
// of each part, which its piece's bytes then are, so that the relocations are applied to bytes that are the writer's
// own, and no part is written from bytes that an atom's patch in place has changed (an input whose sections share
// bytes). Returns false if the arena can't hold them.
static bool executable_debug_copies(Arena* arena, ExecutableShared* shared, const ExecutableLayout* layout)
{
    const ExecutableDebugSections* debug = shared->debug_sections;
    bool result = true;
    for (uint32_t kind = 0; result && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        const uint64_t first = layout->section_piece[EXECUTABLE_SECTION_DEBUG_INFO + kind];
        for (uint32_t p = debug->part_begin[kind]; result && first != 0 && p < debug->part_begin[kind + 1]; p += 1)
        {
            const ExecutableDebugPart* part = &debug->parts[p];
            uint8_t* copy = arena_push(arena, part->size, 1);
            result = copy != 0;
            if (result)
            {
                memcpy(copy, part->bytes, part->size);
                shared->pieces[first + (p - debug->part_begin[kind])].bytes = copy;
            }
        }
    }
    return result;
}

// Lane 0, for an output whose chunks are patched in place (one written in order, or any without ExecutableOptions.stage):
// a copy from `arena` of .eh_frame's bytes in a link that pools its CIEs, which its pieces' bytes then are, so that the
// FDEs' CIE pointers are patched in the writer's own bytes: the link's still point to the CIEs of their atoms, by which
// another write counts them. Returns false if the arena can't hold them.
static bool executable_frame_copies(Arena* arena, ExecutableShared* shared, const ExecutableLayout* layout)
{
    const ExecutableFramePool* pool = shared->frame_pool;
    uint8_t* copy = arena_push(arena, layout->sections[EXECUTABLE_SECTION_EH_FRAME].size, 1);
    for (uint64_t i = 0; copy != 0 && i < pool->piece_count; i += 1)
    {
        ExecutablePiece* piece = &shared->pieces[pool->piece + i];
        uint8_t* bytes = copy + (piece->offset - layout->sections[EXECUTABLE_SECTION_EH_FRAME].offset);
        memcpy(bytes, piece->bytes, piece->size);
        piece->bytes = bytes;
    }
    return copy != 0;
}

// Whether a piece in [begin, end) of the file has its bytes in the `borrowed_bytes` from `borrowed`
// (ExecutableOptions.borrowed): two pieces a vector, their offsets in lanes 0 and 4 and their bytes in lanes 2 and 6.
static bool executable_chunk_borrows(const ExecutablePiece* pieces, uint64_t piece_count, uint64_t begin, uint64_t end, const uint8_t* borrowed,
                                     uint64_t borrowed_bytes)
{
    const __m512i base = _mm512_set1_epi64((long long)(uintptr_t)borrowed);
    const __m512i size = _mm512_set1_epi64((long long)borrowed_bytes);
    const __m512i limit = _mm512_set1_epi64((long long)end);
    bool result = false;
    bool more = borrowed_bytes != 0;
    for (uint64_t i = borrowed_bytes != 0 ? executable_piece_after(pieces, piece_count, begin) : piece_count; more && i < piece_count; i += 2)
    {
        const __mmask8 lanes = piece_count - i >= 2 ? 0xff : 0x0f;
        const __m512i records = _mm512_maskz_loadu_epi64(lanes, pieces + i);
        // A piece is in the chunk when its offset is below `end` (the first is, by executable_piece_after, and the
        // pieces are in file order); its bytes are borrowed when their distance from `borrowed` is below the size.
        const __mmask8 within = _mm512_mask_cmplt_epu64_mask(lanes & 0x11, records, limit);
        const __mmask8 inside = _mm512_mask_cmplt_epu64_mask(lanes & 0x44, _mm512_sub_epi64(records, base), size);
        result = (inside & (__mmask8)(within << 2)) != 0;
        more = !result && within == (lanes & 0x11);
    }
    return result;
}

static void executable_copy_debug_tile(const ExecutablePiece* pieces, uint64_t piece_count, uint64_t* piece_idx, uint64_t tile_begin, uint64_t tile_end,
                                       uint8_t* dst)
{
    uint64_t cursor = tile_begin;
    uint64_t i = *piece_idx;
    while (i < piece_count && pieces[i].offset + pieces[i].size <= tile_begin)
    {
        i += 1;
    }
    *piece_idx = i;
    for (; i < piece_count && pieces[i].offset < tile_end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        const uint64_t from = piece->offset > tile_begin ? piece->offset : tile_begin;
        const uint64_t to = piece->offset + piece->size < tile_end ? piece->offset + piece->size : tile_end;
        if (from > cursor)
        {
            memset(dst + (cursor - tile_begin), 0, from - cursor);
        }
        executable_copy_small(dst + (from - tile_begin), piece->bytes + (from - piece->offset), to - from);
        cursor = to;
        if (piece->offset + piece->size <= tile_end)
        {
            *piece_idx = i + 1;
        }
    }
    if (cursor < tile_end)
    {
        memset(dst + (cursor - tile_begin), 0, tile_end - cursor);
    }
}

static bool executable_chunk_needs_patch(const Link* link, const ExecutableDebugPatch* debug, const ExecutablePiece* pieces, uint64_t piece_count,
                                         uint64_t piece_start, uint64_t begin, uint64_t end, uint64_t* out_hits)
{
    bool needs = false;
    uint64_t hits = 0;
    for (uint64_t i = piece_start; i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        if (piece->offset + piece->size > begin)
        {
            hits += 1;
            const bool fixups = piece->atom != 0 && link->atoms.fixup_count[piece->atom] != 0;
            const bool relocs = piece->part != 0 && debug->debug != 0 && debug->debug->parts[piece->part - 1].relocation_count != 0;
            if (fixups || relocs)
            {
                needs = true;
                break;
            }
        }
    }
    *out_hits = hits;
    return needs;
}

static bool executable_chunk_all_unpatched(const Link* link, const ExecutableDebugPatch* debug, const ExecutablePiece* pieces, uint64_t piece_count,
                                           uint64_t piece_start, uint64_t begin, uint64_t end)
{
    bool clean = true;
    for (uint64_t i = piece_start; clean && i < piece_count && pieces[i].offset < end; i += 1)
    {
        const ExecutablePiece* piece = &pieces[i];
        if (piece->offset + piece->size > begin)
        {
            const bool has_bytes = piece->bytes != 0;
            const bool fixups = piece->atom != 0 && link->atoms.fixup_count[piece->atom] != 0;
            const bool relocs = piece->part != 0 && debug->debug != 0 && debug->debug->parts[piece->part - 1].relocation_count != 0;
            clean = has_bytes && !fixups && !relocs;
        }
    }
    return clean;
}

// Patches and hashes chunk `chunk`, and writes it while it is in L2, unless `file` is -1: patched in place and written
// from its pieces, or staged (with ExecutableOptions.stage, a piece of ExecutableOptions.borrowed's in the chunk, or
// bytes of a producer's debug sections, whose parts' relocations are applied to the staged bytes), copied into the
// lane's persistent buffer, patched, hashed and written from there.
static void executable_chunk(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutablePatch* patch, const ExecutableDebugPatch* debug,
                             uint64_t chunk, int file, const ExecutableOptions* options, uint8_t* persistent_stage, uint64_t* piece_cursor, ExecutableLaneError* error)
{
    const uint64_t begin = shared->boundaries[chunk];
    const uint64_t end = shared->boundaries[chunk + 1];
    const ExecutablePiece* pieces = shared->pieces;
    uint64_t piece_start = *piece_cursor;
    while (piece_start < layout->piece_count && pieces[piece_start].offset + pieces[piece_start].size <= begin)
    {
        piece_start += 1;
    }
    *piece_cursor = piece_start;
    const bool parts = debug->debug != 0 && begin < shared->debug_end && end > shared->debug_begin;
    const bool staged = file >= 0 &&
                        (options->stage || parts || executable_chunk_borrows(pieces, layout->piece_count, begin, end, options->borrowed, options->borrowed_bytes));
    uint64_t piece_hits = 0;
    const bool skip_stage = staged && !executable_chunk_needs_patch(link, debug, pieces, layout->piece_count, piece_start, begin, end, &piece_hits) && piece_hits <= 64;
    const bool do_stage = staged && !skip_stage;
    Arena* workspace = lane_count() == 1 && do_stage ? options->workspace : NULL;
    const bool use_persistent = do_stage && persistent_stage != 0 && end - begin <= BUSTER_EXECUTABLE_STAGE_LIMIT;
    const uint64_t room = !use_persistent && workspace != NULL ? workspace->capacity - workspace->length : 0;
    const bool reuse = room >= 64 + _Alignof(struct iovec) + sizeof(struct iovec) && end - begin <= room - 64 - _Alignof(struct iovec) - sizeof(struct iovec);
    Scratch scratch = use_persistent ? (Scratch){ 0 } : reuse ? (Scratch){ .arena = workspace, .length = workspace->length } : scratch_begin(0);
    uint8_t* staged_bytes = use_persistent ? persistent_stage : do_stage ? arena_push(scratch.arena, end - begin, 64) : 0;
    const bool debug_tiled = do_stage && staged_bytes != 0 && parts && begin >= shared->debug_begin && end <= shared->debug_end;
    const ExecutableFramePool* pool = shared->frame_pool;
    const FixupId failed = !do_stage ? (skip_stage ? 0 : executable_patch_chunk(link, patch, pool, pieces, layout->piece_count, begin, end))
                                     : (staged_bytes == 0 || debug_tiled ? 0
                                                                         : executable_stage_chunk(link, layout, patch, pool, pieces, layout->piece_count, piece_start, begin, end, staged_bytes));
    if (!skip_stage && !debug_tiled && parts && (!do_stage || staged_bytes != 0))
    {
        executable_debug_chunk_from(debug, pieces, layout->piece_count, piece_start, 0, 0, begin, end, staged_bytes, error);
    }
    if (failed != 0)
    {
        // The smallest fixup that failed, which doesn't depend on the parts' order; it replaces another failure whole.
        const FixupId smallest = error->error == EXECUTABLE_ERROR_FIXUP && error->fixup < failed ? error->fixup : failed;
        *error = (ExecutableLaneError){
            .error = EXECUTABLE_ERROR_FIXUP,
            .fixup = smallest,
        };
    }
    struct iovec single_run;
    const uint64_t capacity = do_stage ? 1 : executable_run_capacity(pieces, layout->piece_count, piece_start, begin, end);
    struct iovec* runs = do_stage ? &single_run : BUSTER_ARENA_PUSH_ARRAY(scratch.arena, struct iovec, capacity);
    if (runs == 0 || (do_stage && staged_bytes == 0))
    {
        executable_lane_fail(error, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    else
    {
        if (do_stage)
        {
            single_run = (struct iovec){
                .iov_base = staged_bytes,
                .iov_len = end - begin,
            };
        }
        const uint64_t count = do_stage ? (end > begin ? 1 : 0) : executable_chunk_runs(layout, pieces, layout->piece_count, piece_start, begin, end, runs);
        ExecutableHash hash;
        executable_hash_begin(&hash);
        if (debug_tiled)
        {
            uint64_t tile_piece = piece_start;
            uint32_t cached_part = 0;
            uint64_t cached_reloc = UINT64_MAX;
            for (uint64_t t_lo = begin; t_lo < end; t_lo += BUSTER_EXECUTABLE_DEBUG_TILE_BYTES)
            {
                const uint64_t t_hi = end - t_lo < BUSTER_EXECUTABLE_DEBUG_TILE_BYTES ? end : t_lo + BUSTER_EXECUTABLE_DEBUG_TILE_BYTES;
                uint8_t* tile_dst = staged_bytes + (t_lo - begin);
                const uint64_t dbg_piece = tile_piece;
                executable_copy_debug_tile(pieces, layout->piece_count, &tile_piece, t_lo, t_hi, tile_dst);
                executable_debug_chunk_from(debug, pieces, layout->piece_count, dbg_piece, &cached_part, &cached_reloc, t_lo, t_hi, tile_dst, error);
                executable_hash_bytes(&hash, tile_dst, t_hi - t_lo);
            }
            *piece_cursor = tile_piece;
        }
        else
        {
            for (uint64_t run = 0; run < count; run += 1)
            {
                executable_hash_bytes(&hash, runs[run].iov_base, runs[run].iov_len);
            }
        }
        executable_hash_end(&hash, shared->hashes + BUSTER_EXECUTABLE_BUILD_ID_BYTES * chunk);
        const int written = file >= 0 && error->error == EXECUTABLE_ERROR_NONE ? executable_write_all(file, runs, count, begin, false) : 0;
        if (written != 0)
        {
            executable_lane_fail_write(error, written);
        }
    }
    if (scratch.arena != 0)
    {
        scratch_end(scratch);
    }
}

// Writes the whole file in order, a chunk at a time, for an output that is written in order. Returns 0, or the errno of
// the write that failed.
static int executable_write_in_order(int file, const ExecutableLayout* layout, const ExecutableShared* shared)
{
    int result = 0;
    uint64_t piece_cursor = 0;
    for (uint64_t chunk = 0; result == 0 && chunk < layout->chunk_count; chunk += 1)
    {
        const uint64_t begin = shared->boundaries[chunk];
        const uint64_t end = shared->boundaries[chunk + 1];
        while (piece_cursor < layout->piece_count && shared->pieces[piece_cursor].offset + shared->pieces[piece_cursor].size <= begin)
        {
            piece_cursor += 1;
        }
        Scratch scratch = scratch_begin(0);
        const uint64_t capacity = executable_run_capacity(shared->pieces, layout->piece_count, piece_cursor, begin, end);
        struct iovec* runs = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, struct iovec, capacity);
        result = runs == 0 ? ENOMEM : executable_write_all(file, runs, executable_chunk_runs(layout, shared->pieces, layout->piece_count, piece_cursor, begin, end, runs), begin, true);
        scratch_end(scratch);
    }
    return result;
}

// Stages, patches, and hashes one chunk into mapped output memory, using 1-pass streaming on unpatched chunks,
// L2 staging for warm (non_temporal) chunks, and direct-to-dest writes/patches on fresh files.
static void executable_chunk_mapped(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutablePatch* patch, const ExecutableDebugPatch* debug,
                                    uint64_t chunk, uint8_t* mapped, uint8_t* stage, uint64_t* piece_cursor, uint32_t* cached_part, uint64_t* cached_reloc, bool* streamed,
                                    ExecutableLaneError* error)
{
    const uint64_t begin = shared->boundaries[chunk];
    const uint64_t end = shared->boundaries[chunk + 1];
    const uint64_t length = end - begin;
    uint8_t* dest = mapped + begin;
    const ExecutablePiece* pieces = shared->pieces;
    uint64_t piece_start = *piece_cursor;
    while (piece_start < layout->piece_count && pieces[piece_start].offset + pieces[piece_start].size <= begin)
    {
        piece_start += 1;
    }
    *piece_cursor = piece_start;
    const bool parts = debug->debug != 0 && begin < shared->debug_end && end > shared->debug_begin;
    const bool non_temporal = end <= shared->mapped_existing;
    ExecutableHash hash;
    executable_hash_begin(&hash);
    if (executable_chunk_all_unpatched(link, debug, pieces, layout->piece_count, piece_start, begin, end))
    {
        const ExecutableSectionLayout* text = &layout->code;
        uint64_t cursor = begin;
        uint64_t next_piece = piece_start;
        for (uint64_t i = piece_start; i < layout->piece_count && pieces[i].offset < end; i += 1)
        {
            const ExecutablePiece* piece = &pieces[i];
            const uint64_t from = piece->offset > begin ? piece->offset : begin;
            const uint64_t to = piece->offset + piece->size < end ? piece->offset + piece->size : end;
            if (from > cursor)
            {
                const uint8_t fill = cursor >= text->offset && cursor < text->offset + text->size ? BUSTER_EXECUTABLE_INT3 : 0;
                executable_hash_stream_fill(&hash, dest + (cursor - begin), fill, from - cursor, non_temporal);
            }
            if (to > from)
            {
                executable_hash_stream_any(&hash, dest + (from - begin), piece->bytes + (from - piece->offset), to - from, non_temporal);
            }
            cursor = to;
            if (piece->offset + piece->size <= end)
            {
                next_piece = i + 1;
            }
        }
        if (cursor < end)
        {
            const uint8_t fill = cursor >= text->offset && cursor < text->offset + text->size ? BUSTER_EXECUTABLE_INT3 : 0;
            executable_hash_stream_fill(&hash, dest + (cursor - begin), fill, end - cursor, non_temporal);
        }
        *piece_cursor = next_piece;
        if (non_temporal)
        {
            *streamed = true;
        }
    }
    else if (parts && begin >= shared->debug_begin && end <= shared->debug_end)
    {
        uint64_t next_piece = piece_start;
        if (non_temporal && stage != 0 && length >= 4096 && length <= BUSTER_EXECUTABLE_STAGE_LIMIT)
        {
            uint8_t* target = stage + (begin & 63);
            executable_copy_debug_tile(pieces, layout->piece_count, &next_piece, begin, end, target);
            executable_debug_chunk_from(debug, pieces, layout->piece_count, piece_start, cached_part, cached_reloc, begin, end, target, error);
            executable_hash_stream_any(&hash, dest, target, length, true);
            *streamed = true;
        }
        else
        {
            executable_copy_debug_tile(pieces, layout->piece_count, &next_piece, begin, end, dest);
            executable_debug_chunk_from(debug, pieces, layout->piece_count, piece_start, cached_part, cached_reloc, begin, end, dest, error);
            executable_hash_bytes(&hash, dest, length);
        }
        *piece_cursor = next_piece;
    }
    else
    {
        const bool use_stage = non_temporal && stage != 0 && length >= 4096 && length <= BUSTER_EXECUTABLE_STAGE_LIMIT;
        uint8_t* target = use_stage ? stage + (begin & 63) : dest;
        const FixupId failed = executable_stage_chunk(link, layout, patch, shared->frame_pool, pieces, layout->piece_count, piece_start, begin, end, target);
        if (parts)
        {
            executable_debug_chunk_from(debug, pieces, layout->piece_count, piece_start, cached_part, cached_reloc, begin, end, target, error);
        }
        if (failed != 0)
        {
            const FixupId smallest = error->error == EXECUTABLE_ERROR_FIXUP && error->fixup < failed ? error->fixup : failed;
            *error = (ExecutableLaneError){
                .error = EXECUTABLE_ERROR_FIXUP,
                .fixup = smallest,
            };
        }
        if (use_stage)
        {
            executable_hash_stream_any(&hash, dest, target, length, non_temporal);
            if (non_temporal)
            {
                *streamed = true;
            }
        }
        else
        {
            executable_hash_bytes(&hash, dest, length);
        }
    }
    executable_hash_end(&hash, shared->hashes + BUSTER_EXECUTABLE_BUILD_ID_BYTES * chunk);
}

// Patches, hashes and writes the chunks of the parts this lane takes, directly into mapped output or via executable_chunk.
static void executable_chunks(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutablePatch* patch, int file, const ExecutableOptions* options,
                              uint32_t lane, uint32_t lanes)
{
    uint32_t* order = shared->orders + lane * BUSTER_LANE_PARTS_PER_LANE * (uint64_t)lanes;
    const ExecutableDebugPatch debug = {
        .link = link,
        .layout = layout,
        .debug = shared->debug_sections,
        .addresses = shared->debug_addresses,
    };
    uint8_t* mapped = shared->mapped_output;
    const uint64_t max_parts = BUSTER_LANE_PARTS_PER_LANE * (uint64_t)lanes;
    const uint64_t pmds = (layout->file_size + (2ull << 20) - 1) >> 21;
    const bool pmd_mode = mapped != 0 && lanes > 1 && pmds >= 16 * (uint64_t)lanes && layout->chunk_count > 1;
    uint64_t parts = 0;
    if (pmd_mode)
    {
        if (lane == 0)
        {
            const uint64_t desired = pmds < max_parts ? pmds : max_parts;
            const uint64_t pmds_per_part = (pmds + desired - 1) / desired;
            const uint64_t part_bytes = pmds_per_part << 21;
            shared->part_boundaries[0] = 0;
            uint64_t count = 1;
            uint64_t prev_c = 0;
            for (uint64_t p = 1; count < max_parts; p += 1)
            {
                const uint64_t target_off = p * part_bytes;
                if (target_off >= layout->file_size)
                {
                    break;
                }
                uint64_t lo = prev_c + 1;
                uint64_t hi = layout->chunk_count;
                while (lo < hi)
                {
                    const uint64_t mid = lo + (hi - lo) / 2;
                    if (shared->boundaries[mid] < target_off)
                    {
                        lo = mid + 1;
                    }
                    else
                    {
                        hi = mid;
                    }
                }
                if (lo < layout->chunk_count && lo > prev_c)
                {
                    shared->part_boundaries[count] = lo;
                    count += 1;
                    prev_c = lo;
                    const uint64_t jumped = shared->boundaries[lo] / part_bytes;
                    if (jumped > p)
                    {
                        p = jumped;
                    }
                }
            }
            shared->part_boundaries[count] = layout->chunk_count;
            parts = count;
        }
        parts = lane_broadcast(parts, 0);
    }
    else
    {
        parts = lane_parts_by_cost(shared->boundaries + 1, layout->chunk_count, shared->part_boundaries, order);
    }
    Scratch scratch = scratch_begin(0);
    uint8_t* stage = mapped != 0 ? (uint8_t*)arena_push(scratch.arena, BUSTER_EXECUTABLE_STAGE_LIMIT + 64, 64)
                                 : (file >= 0 ? (uint8_t*)arena_push(scratch.arena, BUSTER_EXECUTABLE_STAGE_LIMIT, 64) : 0);
    bool streamed = false;
    ExecutableLaneError* error = executable_error(shared, EXECUTABLE_PHASE_CHUNKS, lane, lanes);
    for (uint64_t taken = lane_take(parts); taken < parts; taken = lane_take(parts))
    {
        const uint32_t part = pmd_mode ? (uint32_t)taken : order[taken];
        const uint64_t first_chunk = shared->part_boundaries[part];
        const uint64_t last_chunk = shared->part_boundaries[part + 1];
        if (mapped != 0 && first_chunk < last_chunk)
        {
            const uint64_t part_begin = shared->boundaries[first_chunk];
            const uint64_t part_end = shared->boundaries[last_chunk];
            const uint64_t page_begin = (part_begin + 4095) & ~UINT64_C(4095);
            const uint64_t warm_end = shared->mapped_existing & ~UINT64_C(4095);
            const uint64_t page_end = (part_end & ~UINT64_C(4095)) < warm_end ? (part_end & ~UINT64_C(4095)) : warm_end;
            uint64_t piece_cursor = executable_piece_after(shared->pieces, layout->piece_count, part_begin);
            uint32_t cached_part = 0;
            uint64_t cached_reloc = UINT64_MAX;
            bool populated = true;
            if (page_end > page_begin && madvise(mapped + page_begin, page_end - page_begin, MADV_POPULATE_WRITE) != 0 && errno != EINVAL)
            {
                executable_lane_fail_write(error, errno == ENOMEM ? ENOSPC : errno);
                populated = false;
            }
            for (uint64_t chunk = first_chunk; populated && chunk < last_chunk; chunk += 1)
            {
                executable_chunk_mapped(link, shared, layout, patch, &debug, chunk, mapped, stage, &piece_cursor, &cached_part, &cached_reloc, &streamed, error);
            }
        }
        else if (first_chunk < last_chunk)
        {
            uint64_t piece_cursor = executable_piece_after(shared->pieces, layout->piece_count, shared->boundaries[first_chunk]);
            for (uint64_t chunk = first_chunk; chunk < last_chunk; chunk += 1)
            {
                executable_chunk(link, shared, layout, patch, &debug, chunk, file, options, stage, &piece_cursor, error);
            }
        }
    }
    if (streamed)
    {
        _mm_sfence();
    }
    scratch_end(scratch);
}

// This lane's part of .eh_frame_hdr's table (see "Unwind tables"): the entries of its share of the .eh_frame atoms'
// FDEs, which executable_count_frames counted, from the lanes' before it, each atom's from its fixups
// (executable_eh_frame_entries), by its marks if the walk read it; an atom with an entry that doesn't fit fails the link.
// An atom of a link that pools its CIEs gives them run by run. And lane 0 the header's first 12 bytes.
static void executable_eh_frame_table(const Link* link, ExecutableShared* shared, const ExecutableLayout* layout, const ExecutableFrames* frames, uint32_t lane,
                                      uint32_t lanes, ExecutableLaneError* error)
{
    const ExecutableSectionLayout* header = &layout->sections[EXECUTABLE_SECTION_EH_FRAME_HDR];
    uint8_t* bytes = shared->section_bytes[EXECUTABLE_SECTION_EH_FRAME_HDR];
    int32_t* table = (int32_t*)(bytes + BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES);
    uint64_t index = 0;
    uint64_t fdes = 0;
    uint64_t marks = 0;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        index += other < lane ? shared->counts[other].fdes : 0;
        fdes += shared->counts[other].fdes;
    }
    const ExecutableFramePool* pool = shared->frame_pool;
    const ExecutableFrameRun* run = pool != 0 ? pool->runs : 0;
    for (uint32_t other = 0; pool != 0 && other < lane; other += 1)
    {
        run += shared->counts[other].pieces[executable_bucket(BUSTER_LINK_CLASS_EH_FRAME, 0)];
    }
    for (uint32_t f = 0; pool != 0 && f < frames->count; f += 1)
    {
        for (uint32_t r = 0; r < frames->pieces[f]; r += 1)
        {
            if (!executable_eh_frame_entries(link, run->fixup, run->fixup_count, run->fdes, run->marks, table + 2 * index, header->address, run->address))
            {
                executable_lane_fail_detail(error, EXECUTABLE_ERROR_UNWIND, EXECUTABLE_CAUSE_UNWIND_RANGE, header->address, INT32_MAX, frames->atoms[f], 0, 0);
            }
            index += run->fdes;
            run += 1;
        }
    }
    for (uint32_t f = 0; pool == 0 && f < frames->count; f += 1)
    {
        const AtomId atom = frames->atoms[f];
        const uint32_t count = frames->fdes[f] & ~BUSTER_EXECUTABLE_FRAMES_WALKED;
        const uint64_t address = link->atoms.address[atom];
        const bool walked = (frames->fdes[f] & BUSTER_EXECUTABLE_FRAMES_WALKED) != 0;
        const uint32_t fixup_count = link->atoms.fixup_count[atom];
        const bool fits = executable_eh_frame_entries(link, link->atoms.fixup_begin[atom], fixup_count, count, walked ? frames->marks + marks : 0, table + 2 * index, header->address,
                                                      address);
        marks += walked ? (uint64_t)fixup_count + 1 : 0;
        if (!fits)
        {
            executable_lane_fail_detail(error, EXECUTABLE_ERROR_UNWIND, EXECUTABLE_CAUSE_UNWIND_RANGE, header->address, INT32_MAX, atom, 0, 0);
        }
        index += count;
    }
    if (lane == 0)
    {
        const int32_t pointer = (int32_t)(layout->sections[EXECUTABLE_SECTION_EH_FRAME].address - (header->address + 4));
        const uint32_t count = (uint32_t)fdes;
        bytes[0] = 1;
        bytes[1] = BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA4;
        bytes[2] = BUSTER_EXECUTABLE_EH_PE_UDATA4;
        bytes[3] = BUSTER_EXECUTABLE_EH_PE_DATAREL_SDATA4;
        memcpy(bytes + 4, &pointer, sizeof(pointer));
        memcpy(bytes + 8, &count, sizeof(count));
    }
}

// Lane 0: whether .eh_frame_hdr's `fdes` entries are sorted by initial location (as signed values, the table's sdata4),
// 16 at a time, the even words of two vectors; if they aren't, sorts them, stably, by initial location
// (an LSD radix sort, 8 bits a pass). Their order is .eh_frame's, so equal initial locations stay in address order
// either way. Returns false if the arena has no room for the sort.
static bool executable_eh_frame_sort(uint8_t* bytes, uint64_t fdes, Arena* arena, bool* in_order)
{
    uint8_t* table = bytes + BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES;
    const __m512i evens = _mm512_set_epi32(30, 28, 26, 24, 22, 20, 18, 16, 14, 12, 10, 8, 6, 4, 2, 0);
    bool sorted = true;
    // The last group's initial locations, whose last lane the next group's first must be at or after.
    __m512i last = _mm512_set1_epi32(INT32_MIN);
    for (uint64_t i = 0; sorted && i < fdes; i += 16)
    {
        const uint32_t n = fdes - i < 16 ? (uint32_t)(fdes - i) : 16;
        const uint32_t words = 2 * n;
        const uint8_t* group = table + 8 * i;
        const __m512i first = _mm512_maskz_loadu_epi32((__mmask16)_bzhi_u32(0xffff, words), group);
        const __m512i second = words > 16 ? _mm512_maskz_loadu_epi32((__mmask16)_bzhi_u32(0xffff, words - 16), group + 64) : _mm512_setzero_si512();
        const __m512i initial = _mm512_permutex2var_epi32(first, evens, second);
        const __m512i before = _mm512_alignr_epi32(initial, last, 15);
        sorted = _mm512_mask_cmpgt_epi32_mask((__mmask16)_bzhi_u32(0xffff, n), before, initial) == 0;
        last = initial;
    }
    *in_order = sorted;
    bool result = true;
    if (!sorted)
    {
        // The table follows a 12-byte header. Move entries as bytes: each has a little-endian sdata4 key followed
        // by its FDE offset. Four passes put the entries back in the table.
        uint8_t* from = table;
        uint8_t* to = arena_push_array(arena, fdes, sizeof(uint64_t), _Alignof(uint64_t));
        result = to != 0;
        for (uint32_t pass = 0; result && pass < 4; pass += 1)
        {
            uint64_t starts[257] = { 0 };
            const uint32_t sign = pass == 3 ? 0x80 : 0;
            for (uint64_t e = 0; e < fdes; e += 1)
            {
                const uint32_t digit = from[8 * e + pass] ^ sign;
                starts[digit + 1] += 1;
            }
            for (uint32_t digit = 0; digit < 256; digit += 1)
            {
                starts[digit + 1] += starts[digit];
            }
            for (uint64_t e = 0; e < fdes; e += 1)
            {
                const uint8_t* entry = from + 8 * e;
                const uint32_t digit = entry[pass] ^ sign;
                memcpy(to + 8 * starts[digit], entry, 8);
                starts[digit] += 1;
            }
            uint8_t* swapped = from;
            from = to;
            to = swapped;
        }
    }
    return result;
}

// Validate the producer's counted library/version metadata before any lane indexes it. ELF string offsets are
// 32-bit and the high version bit is visibility, so malformed or overflowing metadata must fail before output.
// The small library descriptors stay scalar; the symbol columns are already read by the normal batched passes.
static bool executable_dynamic_valid(const Link* link, const ExecutableDynamic* dynamic)
{
    bool valid = dynamic == 0 || ((dynamic->library_count == 0 || dynamic->libraries != 0) &&
                                (dynamic->version_count == 0 || dynamic->versions != 0) &&
                                dynamic->library_count <= UINT32_MAX - BUSTER_EXECUTABLE_MAX_DYNAMIC_ENTRIES && dynamic->version_count < 0x8000 &&
                                (dynamic->copy_count == 0 || (dynamic->copies != 0 && dynamic->export_versions != 0 && !dynamic->shared)) &&
                                !(dynamic->position_dependent && dynamic->shared) &&
                                dynamic->copy_count <= dynamic->export_count);
    // A copy is an export defined at the start of a BSS or DATA_RELRO atom of the link, which the loader fills
    // whole (a read-only source's copy goes to DATA_RELRO, #5040): one of the exports, found 16 at a time.
    for (uint32_t c = 0; valid && dynamic != 0 && c < dynamic->copy_count; c += 1)
    {
        const SymbolId copy = dynamic->copies[c];
        const AtomId atom = copy != 0 && copy < link->symbols.count ? link->symbols.atom[copy] : 0;
        valid = atom != 0 && (link->atoms.class[atom] == BUSTER_LINK_CLASS_BSS || link->atoms.class[atom] == BUSTER_LINK_CLASS_DATA_RELRO) &&
                link->symbols.value[copy] == 0 && link->symbols.size[copy] != 0 && link->symbols.size[copy] <= link->atoms.size[atom];
        bool exported = false;
        for (uint32_t first = 0; valid && !exported && first < dynamic->export_count; first += 16)
        {
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, dynamic->export_count - first < 16 ? dynamic->export_count - first : 16);
            exported = _mm512_mask_cmpeq_epi32_mask(lanes, _mm512_maskz_loadu_epi32(lanes, dynamic->exports + first), _mm512_set1_epi32((int)copy)) != 0;
        }
        valid = valid && exported;
    }
    uint64_t names = 0;
    if (valid && dynamic != NULL)
    {
        const String8 path = dynamic->runpath;
        valid = path.length < UINT32_MAX && (path.length == 0 || path.pointer != NULL);
        if (valid && path.pointer != NULL)
        {
            valid = memchr(path.pointer, 0, path.length) == NULL;
            names = path.length + 1;
        }
    }
    uint32_t previous_library = 0;
    uint64_t indices[0x8000 / 64] = { 0 };
    for (uint32_t l = 0; valid && dynamic != 0 && l < dynamic->library_count; l += 1)
    {
        const ExecutableLibrary* library = &dynamic->libraries[l];
        valid = library->name.length <= UINT32_MAX && (library->name.length == 0 ? !library->required : library->name.pointer != 0);
        if (valid && library->name.length != 0)
        {
            valid = memchr(library->name.pointer, 0, library->name.length) == 0;
        }
        names += library->name.length + 1;
        valid = valid && names <= UINT32_MAX;
    }
    for (uint32_t v = 0; valid && dynamic != 0 && v < dynamic->version_count; v += 1)
    {
        const ExecutableVersion* version = &dynamic->versions[v];
        valid = version->library < dynamic->library_count && version->library >= previous_library &&
                version->index > VER_NDX_GLOBAL && version->index < 0x8000 &&
                version->name.length != 0 && version->name.length <= UINT32_MAX && version->name.pointer != 0;
        if (valid)
        {
            const uint64_t bit = 1ull << (version->index % 64);
            valid = (indices[version->index / 64] & bit) == 0 && dynamic->libraries[version->library].name.length != 0 &&
                    memchr(version->name.pointer, 0, version->name.length) == 0;
            indices[version->index / 64] |= bit;
            previous_library = version->library;
            names += version->name.length + 1;
            valid = valid && names <= UINT32_MAX;
        }
    }
    return valid;
}

static ExecutableSymbols executable_symbol_list(const ExecutableOptions* options)
{
    const ExecutableSymbols result = options->symbols != 0 ? *options->symbols : (ExecutableSymbols){ 0 };
    return result;
}

// The vector path checks IDs sixteen at a time before dereferencing any column. Every load stays within this
// descriptor's logical length; a lane's first ID also compares with the preceding lane's final ID.
static bool executable_symbol_ids_valid(const ExecutableSymbols* symbols, uint32_t limit, Range64 range, bool ordered)
{
    bool valid = true;
    for (uint64_t first = range.begin; valid && first < range.end; first += 16)
    {
        const uint32_t count = range.end - first < 16 ? (uint32_t)(range.end - first) : 16;
        const __mmask16 active = (__mmask16)((1u << count) - 1);
        const __m512i ids = _mm512_maskz_loadu_epi32(active, symbols->ids + first);
        const __m512i previous = first != 0 ? _mm512_maskz_loadu_epi32(active, symbols->ids + first - 1) :
                                _mm512_maskz_permutexvar_epi32(active & 0xfffeu, _mm512_setr_epi32(0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14), ids);
        const __mmask16 nonzero = _mm512_cmpneq_epi32_mask(ids, _mm512_setzero_si512());
        const __mmask16 bounded = _mm512_cmplt_epu32_mask(ids, _mm512_set1_epi32((int)limit));
        const __mmask16 increasing = ordered ? _mm512_cmpgt_epu32_mask(ids, previous) : active;
        valid = (active & nonzero & bounded & increasing) == active;
    }
    return valid;
}

// Whether a symbol goes among .symtab's locals: a local one, and as GNU ld and lld write them, a hidden or internal one
// (lld's computeBinding), which keeps its visibility with a local binding.
static bool executable_symbol_is_local(uint8_t flags)
{
    const uint8_t visibility = flags & BUSTER_LINK_SYMBOL_VISIBILITY;
    return (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL || visibility == BUSTER_LINK_SYMBOL_HIDDEN || visibility == BUSTER_LINK_SYMBOL_INTERNAL;
}

// Inline AVX-512 NUL-byte check replacing libc memchr in executable_symbols_valid.
static inline bool executable_has_zero_byte(const uint8_t* bytes, uint32_t length)
{
    bool found = false;
    const __m512i zero = _mm512_setzero_si512();
    for (uint32_t offset = 0; !found && offset < length; offset += 64)
    {
        const uint32_t left = length - offset;
        const __mmask64 lanes = left >= 64 ? ~0ull : _bzhi_u64(~0ull, left);
        const __m512i block = _mm512_maskz_loadu_epi8(lanes, bytes + offset);
        found = _mm512_mask_cmpeq_epi8_mask(lanes, block, zero) != 0;
    }
    return found;
}

// Validate/count disjoint selections once, each lane its range; layout and emission consume each lane's published
// counts.
static bool executable_symbols_valid(const Link* link, const ExecutableSymbols* symbols, bool ordered, bool names_nul_free, ExecutableShared* shared, uint32_t lane)
{
    bool valid = symbols->count == 0 || symbols->ids != 0;
    const Range64 range = lane_range(symbols->count);
    valid = valid && executable_symbol_ids_valid(symbols, link->symbols.count, range, ordered);
    uint64_t names = 0;
    uint32_t locals = 0;
    uint32_t tls_classes = 0;
    for (uint64_t i = range.begin; valid && i < range.end; i += 1)
    {
        if (i + 16 < range.end)
        {
            const SymbolId pf16 = symbols->ids[i + 16];
            _mm_prefetch((const char*)(link->symbols.name + pf16), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.atom + pf16), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.flags + pf16), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.source + pf16), _MM_HINT_T0);
        }
        if (i + 8 < range.end)
        {
            const SymbolId pf8 = symbols->ids[i + 8];
            const NameId pf8_name = link->symbols.name[pf8];
            const AtomId pf8_atom = link->symbols.atom[pf8];
            if (pf8_name < link->names.count)
            {
                _mm_prefetch((const char*)(link->names.length + pf8_name), _MM_HINT_T0);
            }
            if (pf8_atom != 0 && pf8_atom < link->atoms.count)
            {
                _mm_prefetch((const char*)(link->atoms.class + pf8_atom), _MM_HINT_T0);
            }
        }
        const SymbolId symbol = symbols->ids[i];
        const NameId name = link->symbols.name[symbol];
        const uint8_t type = link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE;
        const bool boundary_tls = link->symbols.source[symbol] == BUSTER_LINK_SOURCE_LINKER && type == BUSTER_LINK_SYMBOL_TLS;
        valid = name < link->names.count && (!boundary_tls || executable_is_tls_module_base(link, symbol));
        if (valid)
        {
            const uint32_t length = link->names.length[name];
            valid = length == 0 || (link->names.bytes[name] != 0 && (names_nul_free || !executable_has_zero_byte(link->names.bytes[name], length)));
            names += (uint64_t)length + 1;
            valid &= names <= UINT32_MAX;
            locals += executable_symbol_is_local(link->symbols.flags[symbol]);
            const AtomId atom = link->symbols.atom[symbol];
            if (atom != 0 && link_class_is_tls(link->atoms.class[atom]))
            {
                tls_classes |= 1u << link->atoms.class[atom];
            }
        }
    }
    if (valid)
    {
        shared->symbol_counts[lane] = (ExecutableSymbolCounts){
            .name_bytes = names,
            .locals = locals,
            .tls_classes = tls_classes,
        };
    }
    return valid;
}

// Linker-defined image boundaries are relocatable with the image. Associate a boundary with its preceding allocated
// section (or the first allocated section for an ELF-header address), rather than falsely marking a PIE address ABS.
static uint16_t executable_boundary_section(const ExecutableLayout* layout, uint64_t address)
{
    uint16_t result = SHN_ABS;
    uint64_t nearest = 0;
    bool before = false;
    for (uint32_t section = 0; section < EXECUTABLE_SECTION_COUNT; section += 1)
    {
        const ExecutableSectionLayout* placed = &layout->sections[section];
        if (layout->section_index[section] != 0 && (executable_section_flags[section] & (SHF_ALLOC | SHF_TLS)) == SHF_ALLOC)
        {
            const bool precedes = placed->address <= address;
            if (result == SHN_ABS || (precedes && (!before || placed->address >= nearest)) ||
                (!precedes && !before && placed->address < nearest))
            {
                result = layout->section_index[section];
                nearest = placed->address;
                before = precedes;
            }
        }
    }
    return result;
}

// Whether a section carries a section symbol in .symtab (--emit-relocs': every present section but the tables
// and the rela sections themselves, in enum order; layout->section_symbol_count counts them).
static bool executable_has_section_symbol(const ExecutableLayout* layout, uint32_t section)
{
    return section < EXECUTABLE_SECTION_RELA_RODATA && section != EXECUTABLE_SECTION_SYMTAB && section != EXECUTABLE_SECTION_STRTAB &&
           layout->sections[section].size != 0;
}

static void executable_symbol_sections(const Link* link, const ExecutableLayout* layout, ExecutableShared* shared, const ExecutableSymbols* selected, uint32_t lane)
{
    Elf64_Sym* symbols = (Elf64_Sym*)shared->section_bytes[EXECUTABLE_SECTION_SYMTAB];
    uint8_t* strings = shared->section_bytes[EXECUTABLE_SECTION_STRTAB];
    if (lane == 0)
    {
        memset(symbols, 0, sizeof(*symbols));
        strings[0] = 0;
        // --emit-relocs' section symbols, one per present section but the tables and the rela sections, in
        // section order (executable_has_section_symbol's set, the same order the rela fill indexes).
        uint32_t entry = 1;
        for (uint32_t section = 0; layout->section_symbol_count != 0 && section < EXECUTABLE_SECTION_COUNT; section += 1)
        {
            if (executable_has_section_symbol(layout, section))
            {
                symbols[entry] = (Elf64_Sym){
                    .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                    .st_shndx = (uint16_t)layout->section_index[section],
                    .st_value = (executable_section_flags[section] & SHF_ALLOC) != 0 ? layout->base + layout->sections[section].address : 0,
                };
                entry += 1;
            }
        }
    }
    const Range64 range = lane_range(selected->count);
    uint32_t name_offset = 1;
    uint32_t local = 1 + layout->section_symbol_count;
    uint32_t before_locals = 0;
    for (uint32_t other = 0; other < lane; other += 1)
    {
        name_offset += (uint32_t)shared->symbol_counts[other].name_bytes;
        before_locals += shared->symbol_counts[other].locals;
    }
    local += before_locals;
    uint32_t global = 1 + layout->symbol_local_count + (uint32_t)range.begin - before_locals;
    for (uint64_t i = range.begin; i < range.end; i += 1)
    {
        if (i + 24 < range.end)
        {
            const SymbolId pf24 = selected->ids[i + 24];
            _mm_prefetch((const char*)(link->symbols.name + pf24), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.atom + pf24), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.value + pf24), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.size + pf24), _MM_HINT_T0);
            _mm_prefetch((const char*)(link->symbols.flags + pf24), _MM_HINT_T0);
        }
        if (i + 12 < range.end)
        {
            const SymbolId pf12 = selected->ids[i + 12];
            const NameId pf12_name = link->symbols.name[pf12];
            const AtomId pf12_atom = link->symbols.atom[pf12];
            if (pf12_name < link->names.count && link->names.length[pf12_name] != 0)
            {
                _mm_prefetch((const char*)link->names.bytes[pf12_name], _MM_HINT_T0);
            }
            if (pf12_atom != 0 && pf12_atom < link->atoms.count)
            {
                _mm_prefetch((const char*)(link->atoms.class + pf12_atom), _MM_HINT_T0);
                _mm_prefetch((const char*)(link->atoms.address + pf12_atom), _MM_HINT_T0);
            }
        }
        const SymbolId symbol = selected->ids[i];
        const NameId name = link->symbols.name[symbol];
        const uint32_t length = link->names.length[name];
        if (length != 0)
        {
            memcpy(strings + name_offset, link->names.bytes[name], length);
        }
        strings[name_offset + length] = 0;
        const AtomId atom = link->symbols.atom[symbol];
        const uint8_t source = link->symbols.source[symbol];
        uint64_t address = 0;
        uint16_t section = SHN_UNDEF;
        if (atom != 0)
        {
            const uint8_t class = link->atoms.class[atom];
            const uint8_t output_section = executable_atom_section(layout, class, link->atoms.address[atom], layout->crt);
            address = link->atoms.address[atom] + link->symbols.value[symbol];
            address = link_class_is_tls(class) ? address - layout->sections[EXECUTABLE_SECTION_TDATA].address : layout->base + address;
            section = output_section < EXECUTABLE_SECTION_COUNT ? layout->section_index[output_section] : SHN_ABS;
            if (section == SHN_UNDEF && !link_class_is_tls(class))
            {
                section = executable_boundary_section(layout, link->atoms.address[atom] + link->symbols.value[symbol]);
            }
            // A non-alloc run's symbol (#5199) is its offset in its run's section, which has no address, and an inserted
            // section's (#5848) is in that section.
            const uint64_t placed = link->atoms.address[atom];
            uint64_t start = 0;
            const uint16_t run = layout->runs_apart && executable_run_is_apart(layout, placed) ? executable_run_section(layout, &link->atoms, atom, &start) : SHN_UNDEF;
            address = run != SHN_UNDEF && start != 0 ? placed - start + link->symbols.value[symbol] : address;
            section = run != SHN_UNDEF ? run : section;
        }
        else if (source == BUSTER_LINK_SOURCE_ABSOLUTE)
        {
            address = link->symbols.value[symbol];
            section = SHN_ABS;
        }
        else if (executable_is_tls_module_base(link, symbol))
        {
            // The gnu2 module base (#5579): a local hidden TLS symbol at offset 0 of the TLS segment, as lld's is.
            address = 0;
            section = SHN_ABS;
        }
        else if (source == BUSTER_LINK_SOURCE_LINKER)
        {
            uint64_t offset = 0;
            const bool named = executable_linker_value(link, layout, symbol, &offset);
            address = layout->base + (named ? offset : 0);
            section = named ? executable_boundary_section(layout, offset) : SHN_UNDEF;
        }
        else if (shared->canonical_marks != 0 && shared->stub_marks != 0 && executable_bit(shared->canonical_marks, symbol) &&
                 executable_bit(shared->stub_marks, symbol))
        {
            // A canonical PLT entry (#5553): undefined with its stub's address as its value, as lld and GNU ld
            // write it, so a JUMP_SLOT lookup skips it while the library's own reference binds to its stub.
            address = layout->base + (uint64_t)(int32_t)link->symbols.reference[symbol];
            section = SHN_UNDEF;
        }
        const uint8_t flags = link->symbols.flags[symbol];
        const bool is_local = executable_symbol_is_local(flags);
        const uint32_t index = is_local ? local : global;
        local += is_local ? 1 : 0;
        global += is_local ? 0 : 1;
        symbols[index] = (Elf64_Sym){
            .st_name = name_offset,
            .st_info = is_local ? ELF64_ST_TYPE(link_symbol_elf_info(flags)) : link_symbol_elf_info(flags),
            .st_other = link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT,
            .st_shndx = section,
            .st_value = address,
            // An undefined symbol has no size of its own here, as in GNU ld's and lld's tables: an import's is its
            // library's definition's.
            .st_size = section != SHN_UNDEF ? link->symbols.size[symbol] : 0,
        };
        name_offset += length + 1;
    }
}

// The --build-id=sha1/=md5 digest (#5044): over the whole output with the descriptor zeroed. A sequential output
// (a FIFO) is digested from its pieces before they are written -- its chunks were patched in place, so the pieces
// hold final bytes, in file order, with .text gaps as the int3 fill they will read as. A mapped or pwritten output
// is already complete at finalization, so it is digested from the mapping or the file. GNU ld hashes only the
// normative parts instead (its ids therefore differ from these even on identical bytes, and ours differ from its
// anyway).
static inline void executable_digest_feed(uint32_t style, ExecutableSha1* sha1, ExecutableMd5* md5, const uint8_t* bytes, uint64_t length)
{
    if (style == 1)
    {
        executable_sha1_bytes(sha1, bytes, length);
    }
    else
    {
        executable_md5_bytes(md5, bytes, length);
    }
}

static inline void executable_digest_begin(uint32_t style, ExecutableSha1* sha1, ExecutableMd5* md5, uint8_t* output)
{
    if (style == 1)
    {
        executable_sha1_begin(sha1);
    }
    else
    {
        executable_md5_begin(md5);
    }
}

static inline void executable_digest_end(uint32_t style, ExecutableSha1* sha1, ExecutableMd5* md5, uint8_t* output)
{
    if (style == 1)
    {
        executable_sha1_end(sha1, output);
    }
    else
    {
        executable_md5_end(md5, output);
    }
}

static void executable_build_id_digest_pieces(const ExecutableLayout* layout, const ExecutableShared* shared, uint32_t style, uint8_t* output)
{
    static const uint8_t zeros[4096] = { 0 };
    static const uint8_t fills[4096] = { [0 ... 4095] = BUSTER_EXECUTABLE_INT3 };
    const ExecutableSectionLayout* text = &layout->code;
    const uint64_t descriptor = layout->sections[EXECUTABLE_SECTION_BUILD_ID].offset + sizeof(Elf64_Nhdr) + 4;
    const uint64_t descriptor_end = layout->sections[EXECUTABLE_SECTION_BUILD_ID].offset + layout->sections[EXECUTABLE_SECTION_BUILD_ID].size;
    ExecutableSha1 sha1;
    ExecutableMd5 md5;
    executable_digest_begin(style, &sha1, &md5, output);
    uint64_t cursor = 0;
    for (uint64_t piece = 0; piece < layout->piece_count; piece += 1)
    {
        const ExecutablePiece* const placed = &shared->pieces[piece];
        while (cursor < placed->offset)
        {
            const uint8_t* const fill = cursor >= text->offset && cursor < text->offset + text->size ? fills : zeros;
            const uint64_t take = placed->offset - cursor < sizeof(zeros) ? placed->offset - cursor : sizeof(zeros);
            executable_digest_feed(style, &sha1, &md5, fill, take);
            cursor += take;
        }
        uint64_t at = 0;
        while (at < placed->size)
        {
            const uint64_t offset = placed->offset + at;
            uint64_t take = placed->size - at;
            const uint8_t* bytes = placed->bytes + at;
            if (offset < descriptor_end && offset + take > descriptor)
            {
                if (offset < descriptor)
                {
                    take = descriptor - offset;
                }
                else
                {
                    bytes = zeros;
                    const uint64_t room = descriptor_end - offset;
                    take = take < room ? take : room;
                }
            }
            executable_digest_feed(style, &sha1, &md5, bytes, take);
            at += take;
            cursor = offset + take;
        }
    }
    while (cursor < layout->file_size)
    {
        const uint8_t* const fill = cursor >= text->offset && cursor < text->offset + text->size ? fills : zeros;
        const uint64_t take = layout->file_size - cursor < sizeof(zeros) ? layout->file_size - cursor : sizeof(zeros);
        executable_digest_feed(style, &sha1, &md5, fill, take);
        cursor += take;
    }
    executable_digest_end(style, &sha1, &md5, output);
}

// The digest over `bytes` bytes of which [descriptor, descriptor_end) reads as zeros: three segments.
static void executable_build_id_digest_span(const uint8_t* bytes, uint64_t length, uint64_t descriptor, uint64_t descriptor_end, uint32_t style, uint8_t* output)
{
    static const uint8_t zeros[4096] = { 0 };
    ExecutableSha1 sha1;
    ExecutableMd5 md5;
    executable_digest_begin(style, &sha1, &md5, output);
    const uint64_t head = descriptor < length ? descriptor : length;
    executable_digest_feed(style, &sha1, &md5, bytes, head);
    uint64_t at = head;
    while (at < descriptor_end && at < length)
    {
        const uint64_t take = descriptor_end - at < sizeof(zeros) ? descriptor_end - at : sizeof(zeros);
        executable_digest_feed(style, &sha1, &md5, zeros, take);
        at += take;
    }
    if (length > descriptor_end)
    {
        executable_digest_feed(style, &sha1, &md5, bytes + descriptor_end, length - descriptor_end);
    }
    executable_digest_end(style, &sha1, &md5, output);
}

static void executable_build_id_digest_file(int file, uint64_t file_size, uint64_t descriptor, uint64_t descriptor_end, uint32_t style, uint8_t* output)
{
    uint8_t buffer[8192];
    ExecutableSha1 sha1;
    ExecutableMd5 md5;
    executable_digest_begin(style, &sha1, &md5, output);
    uint64_t at = 0;
    while (at < file_size)
    {
        const uint64_t wanted = file_size - at < sizeof(buffer) ? file_size - at : sizeof(buffer);
        const ssize_t took = pread(file, buffer, wanted, (off_t)at);
        if (took <= 0)
        {
            break;
        }
        uint64_t done = 0;
        while (done < (uint64_t)took)
        {
            const uint64_t offset = at + done;
            uint64_t take = (uint64_t)took - done;
            const uint8_t* bytes = buffer + done;
            static const uint8_t zeros[8192] = { 0 };
            if (offset < descriptor_end && offset + take > descriptor)
            {
                if (offset < descriptor)
                {
                    take = descriptor - offset;
                }
                else
                {
                    bytes = zeros;
                    const uint64_t room = descriptor_end - offset;
                    take = take < room ? take : room;
                }
            }
            executable_digest_feed(style, &sha1, &md5, bytes, take);
            done += take;
        }
        at += (uint64_t)took;
    }
    executable_digest_end(style, &sha1, &md5, output);
}

BUSTER_INLINE bool executable_write_kind(Link* link, const ExecutableOptions* options, ExecutableResult* result, bool plain_static)
{
    const ExecutableSymbols selected = executable_symbol_list(options);
    const bool symbols = options->symbols != 0;
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    const ExecutableDynamic* dynamic_options = plain_static ? NULL : options->dynamic;
    // A PIE (dynamic, or with the static runtime a static PIE), and the static runtime (a static executable with the C
    // runtime, or a static PIE): its IFUNCs, its TLS accesses' relaxation and the names its startup looks for.
    const bool dynamic = dynamic_options != 0;
    const bool runtime = plain_static || options->runtime != 0;
    Scratch scratch = scratch_begin(0);
    Arena* workspace = lanes == 1 ? options->workspace : NULL;
    const uint64_t workspace_mark = workspace != NULL ? workspace->length : 0;
    ExecutableShared* allocated = 0;
    if (lane == 0)
    {
        *result = (ExecutableResult){ 0 };
        result->start_time = executable_now();
        // A position-dependent image is an executable's alone, and the static runtime's image is a static PIE.
        const bool valid = executable_dynamic_valid(link, dynamic_options) && (dynamic_options == 0 || !dynamic_options->position_dependent || options->runtime == 0);
        if (valid && workspace != NULL)
        {
            allocated = executable_allocate(workspace, link, lanes, options);
            if (allocated == NULL)
            {
                arena_pop_to(workspace, workspace_mark);
            }
        }
        if (valid && allocated == NULL)
        {
            allocated = executable_allocate(scratch.arena, link, lanes, options);
        }
        if (allocated != 0 && allocated->atom_places != 0)
        {
            // The identity, which executable_bound_sections replaces when it reorders the atoms.
            for (AtomId atom = 0; atom < link->atoms.count; atom += 1)
            {
                allocated->atom_places[atom] = atom;
            }
        }
        if (allocated != 0)
        {
            const bool sections = (!link->has_section_names && link->order_links == 0 && !options->link_order && options->placement == 0) || executable_bound_sections(link, dynamic_options != 0 || options->runtime != 0, scratch.arena, allocated, result, options->link_order, options->placement);
            allocated = sections && result->error == EXECUTABLE_ERROR_NONE ? allocated : 0;
        }
        result->error = !valid                            ? EXECUTABLE_ERROR_UNSUPPORTED
                      : result->error != EXECUTABLE_ERROR_NONE ? result->error
                      : allocated == 0                    ? EXECUTABLE_ERROR_MEMORY
                                                          : EXECUTABLE_ERROR_NONE;
    }
    ExecutableShared* shared = (ExecutableShared*)lane_broadcast((uint64_t)allocated, 0);
    bool ok = shared != 0;
    if (ok && shared->moved_atoms != 0)
    {
        executable_move_symbols(link, shared->moved_atoms);
        lane_sync();
    }

    // The IFUNCs first (an executable that takes them), then a PIE's symbols, then the relaxable ones (the RELATIVE ones
    // but the IFUNCs): the bitsets and the filters that the count's tests and the reduction read. Then count the atoms and
    // the GOT's targets (and a PIE's fixups, and the IFUNCs' stubs), then reduce the GOT's marks (and classify a PIE's
    // ABS64 fixups, and lane 0 numbers a dynamic PIE's versions). Lane 0 checks the entry point first, so that a bad one
    // is the error reported with any number of lanes.
    if (ok && (dynamic || runtime))
    {
        shared->dynamic_counts[lane] = (ExecutableDynamicCounts){ 0 };
    }
    if (ok)
    {
        executable_mark_all(link, shared, lane, dynamic);
        const Range64 part = lane_range(link->fixups.count - 1);
        const FixupId part_end = (FixupId)part.end + 1;
        if (executable_next_of_kind(&link->fixups, BUSTER_LINK_FIXUP_GOTPC32_TLSDESC, (FixupId)part.begin + 1, part_end) < part_end)
        {
            __atomic_store_n(&shared->tlsdesc, true, __ATOMIC_RELAXED);
        }
    }
    if (ok && dynamic)
    {
        executable_hash_exports(link, shared, dynamic_options, lane);
    }
    if (dynamic || runtime)
    {
        lane_sync();
    }
    if (ok && dynamic && shared->tlsdesc && shared->scope != BUSTER_EXECUTABLE_SCOPE_SHARED && dynamic_options->interpreter.length != 0)
    {
        if (lane == 0 && !executable_allocate_pairs(scratch.arena, link, shared, lanes))
        {
            executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        lane_sync();
        ok = !executable_any_failed(shared, EXECUTABLE_PHASE_COUNT, lanes);
    }
    // Whether it defines an IFUNC, which its fixups' targets are then tested for.
    uint64_t ifunc_count = 0;
    for (uint32_t other = 0; ok && shared->ifuncs && other < lanes; other += 1)
    {
        ifunc_count += shared->dynamic_counts[other].ifuncs;
    }
    const bool ifuncs = ifunc_count != 0;
    const ExecutableFilter filter = ok && dynamic ? executable_filter(shared, lanes, 0, false) : (ExecutableFilter){ 0 };
    const ExecutableFilter ifunc_filter = ok && ifuncs ? executable_filter(shared, lanes, shared->ifunc_filter, true) : (ExecutableFilter){ 0 };
    const SymbolId entry = options->entry;
    const AtomId entry_atom = entry != 0 && entry < link->symbols.count ? link->symbols.atom[entry] : 0;
    // A shared library needs none: without one, its e_entry is 0, as lld's is without _start.
    const bool library = dynamic && dynamic_options->shared;
    if (ok && lane == 0 && (entry != 0 || !library) && (entry_atom == 0 || link->atoms.class[entry_atom] != BUSTER_LINK_CLASS_TEXT))
    {
        const uint64_t value = entry_atom == 0 ? 0 : link->atoms.class[entry_atom];
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes), EXECUTABLE_ERROR_ENTRY,
                                    entry_atom == 0 ? EXECUTABLE_CAUSE_ENTRY_UNDEFINED : EXECUTABLE_CAUSE_ENTRY_NOT_TEXT, value, BUSTER_LINK_CLASS_TEXT, 0, entry, 0);
    }
    if (ok && dynamic && shared->dynamic_counts[lane].unknown_version != 0)
    {
        const SymbolId unknown = shared->dynamic_counts[lane].unknown_version;
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED, EXECUTABLE_CAUSE_UNSUPPORTED_VERSION,
                                    link->symbols.version[unknown], 0x8000, 0, unknown, 0);
    }
    if (ok && lane == 0 && !executable_debug_sections_valid(options))
    {
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED, EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG, 0, 0, 0, 0, 0);
    }
    if (ok && symbols && !executable_symbols_valid(link, &selected, options->symbols != 0, options->names_nul_free, shared, lane))
    {
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED, EXECUTABLE_CAUSE_UNSUPPORTED_SYMBOLS, 0, 0, 0, 0, 0);
    }
    ExecutableFrames frames = { 0 };
    if (ok)
    {
        executable_count(link, shared, lane, dynamic, ifuncs, &filter, &ifunc_filter, executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes));
        executable_count_frames(link, shared, lane, lanes, &frames, scratch.arena, executable_error(shared, EXECUTABLE_PHASE_COUNT, lane, lanes));
    }
    lane_sync();
    ok = ok && !executable_any_failed(shared, EXECUTABLE_PHASE_COUNT, lanes);
    const bool pools = ok && shared->frame_pool != 0;
    if (pools)
    {
        bool sections = false;
        for (uint32_t other = 0; other < lanes; other += 1)
        {
            sections = sections || shared->frame_pool->shares[other].section_symbols;
        }
        if (sections)
        {
            executable_frame_references(link, shared->frame_pool);
            lane_sync();
        }
        executable_pool_frames(link, shared, &frames, lane, lanes, scratch.arena, executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes));
    }
    if (ok)
    {
        executable_reduce_got(link, shared, lane, lanes);
    }
    if (ok && dynamic)
    {
        executable_classify(link, shared, &filter, lane);
    }
    if (ok && dynamic && lane == 0)
    {
        executable_number_versions(shared, dynamic_options, lanes);
    }
    lane_sync();
    ok = ok && !(pools && shared->frame_pool->failed);
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_COUNT] = executable_now();
    }

    // Lay out (every lane alike), place each lane's atoms, slots and stubs, and have lane 0 allocate what the layout
    // sizes. A lane without room for the layout fails in its error slot, so that the sync below stops every lane. Lane 0
    // first looks for the fixups a dynamic PIE can't relocate, when the counts say there are some.
    if (ok && lane == 0 && shared->dynamic_counts != 0)
    {
        // A static image's walk too (#4944), where its counts exist: its counts refuse only what the walk
        // then reports before any output is opened, where the patch's own failure would leave a truncated
        // output behind.
        executable_check_relocations(link, shared, lanes, executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes));
    }
    if (ok && lane == 0 && shared->tlsgd_slots == 0 && shared->tlsdesc)
    {
        // A plain static link has no descriptor pairs (#4944): its own TLS symbols' descriptor accesses relax to
        // local-exec, and any other is refused here, before the output is opened, naming the first one's fixup.
        for (FixupId f = executable_next_of_kind(&link->fixups, BUSTER_LINK_FIXUP_GOTPC32_TLSDESC, 1, link->fixups.count); f < link->fixups.count;
             f = executable_next_of_kind(&link->fixups, BUSTER_LINK_FIXUP_GOTPC32_TLSDESC, f + 1, link->fixups.count))
        {
            if (!executable_tlsdesc_relaxes(shared, link->fixups.target[f]))
            {
                executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_RELOCATION,
                                            EXECUTABLE_CAUSE_RELOCATION_DYNAMIC, 0, 0, 0, link->fixups.target[f], f);
                break;
            }
        }
    }
    // An undefined static __tls_get_addr requires every reference to belong to an access. With a definition, and in a
    // dynamic PIE, each access still needs its call, but ordinary references to the function are preserved.
    const bool relaxes_tls = ok && shared->relaxes_tls;
    uint64_t tls_accesses = 0;
    uint64_t relaxed_calls = 0;
    for (uint32_t other = 0; relaxes_tls && other < lanes; other += 1)
    {
        tls_accesses += shared->dynamic_counts[other].tls_accesses;
        relaxed_calls += shared->dynamic_counts[other].relaxed_calls;
    }
    if (relaxes_tls && lane == 0 && tls_accesses != relaxed_calls)
    {
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED, EXECUTABLE_CAUSE_UNSUPPORTED_TLS_CALL,
                                    tls_accesses, relaxed_calls, 0, shared->relaxed, 0);
    }
    ExecutableLayout* layout = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ExecutableLayout, 1);
    if (ok && layout == 0)
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    ok = ok && layout != 0;
    uint64_t got_slots = 0;
    uint64_t magnitude = 0;
    for (uint32_t other = 0; ok && other < lanes; other += 1)
    {
        got_slots += shared->got_counts[other];
        magnitude = shared->addend_magnitudes[other] > magnitude ? shared->addend_magnitudes[other] : magnitude;
    }
    ExecutableDynamicTotals totals = { 0 };
    if (ok && dynamic)
    {
        uint64_t* library_data = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, 2 * (uint64_t)dynamic_options->library_count + 1);
        if (library_data != 0)
        {
            executable_dynamic_totals(link, shared, dynamic_options, lanes, library_data, &totals);
        }
        else
        {
            executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
            ok = false;
        }
    }
    // A static executable's .rela.iplt and .iplt, with the C runtime (a static PIE's are in executable_dynamic_totals).
    for (uint32_t other = 0; ok && runtime && !dynamic && other < lanes; other += 1)
    {
        totals.stubs += shared->dynamic_counts[other].stubs;
        totals.ifunc_stubs += shared->dynamic_counts[other].ifunc_stubs;
        totals.irelatives += shared->dynamic_counts[other].irelatives;
    }
    if (runtime && !dynamic)
    {
        // An IRELATIVE relocation for each stub's slot, and for each IFUNC's GOT slot without one.
        totals.irelatives += totals.ifunc_stubs;
        totals.linker_bytes[EXECUTABLE_SECTION_ABI_NOTE] = options->runtime->note.length;
        totals.linker_bytes[EXECUTABLE_SECTION_RELA_IPLT] = totals.irelatives * sizeof(Elf64_Rela);
        totals.linker_bytes[EXECUTABLE_SECTION_PLT_GOT] = totals.stubs * BUSTER_EXECUTABLE_STUB_BYTES;
    }
    totals.linker_bytes[EXECUTABLE_SECTION_GNU_PROPERTY] = options->gnu_property.length;
    // .eh_frame_hdr's size: an executable with .eh_frame atoms has one, with an entry per FDE.
    uint64_t fdes = 0;
    bool unwind = false;
    for (uint32_t other = 0; ok && other < lanes; other += 1)
    {
        fdes += shared->counts[other].fdes;
        unwind = unwind || shared->counts[other].bytes[executable_bucket(BUSTER_LINK_CLASS_EH_FRAME, 0)] != 0;
    }
    totals.linker_bytes[EXECUTABLE_SECTION_EH_FRAME_HDR] = unwind && !options->no_eh_frame_hdr ? BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES + 8 * fdes : 0;
    for (uint32_t kind = 0; ok && options->debug_sections != 0 && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        totals.linker_bytes[EXECUTABLE_SECTION_DEBUG_INFO + kind] = options->debug_sections->sizes[kind];
        totals.linker_alignments[EXECUTABLE_SECTION_DEBUG_INFO + kind] = options->debug_sections->alignments[kind];
        totals.linker_pieces[EXECUTABLE_SECTION_DEBUG_INFO + kind] = options->debug_sections->part_begin[kind + 1] - options->debug_sections->part_begin[kind];
    }
    uint64_t symbol_names = 1;
    uint32_t symbol_locals = 0;
    uint32_t symbol_tls_classes = 0;
    for (uint32_t other = 0; ok && symbols && other < lanes; other += 1)
    {
        symbol_names += shared->symbol_counts[other].name_bytes;
        symbol_locals += shared->symbol_counts[other].locals;
        symbol_tls_classes |= shared->symbol_counts[other].tls_classes;
    }
    if (ok && symbols && symbol_names > UINT32_MAX)
    {
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED, EXECUTABLE_CAUSE_UNSUPPORTED_STRING_TABLE,
                                    symbol_names, UINT32_MAX, 0, 0, 0);
        ok = false;
    }
    if (ok && symbols)
    {
        totals.linker_bytes[EXECUTABLE_SECTION_SYMTAB] = (1 + (uint64_t)selected.count) * sizeof(Elf64_Sym);
        totals.linker_bytes[EXECUTABLE_SECTION_STRTAB] = symbol_names;
    }
    if (layout != 0 && shared != 0)
    {
        layout->bound_sections = &shared->bound_sections;
    }
    // --emit-relocs: the .rela.* sections' sizes from the imported fixups (and the debug parts' relocations),
    // validated now so the fill in executable_prepare_relas cannot refuse; .symtab grows by the section symbols,
    // counted from a probe layout (the real one's sizes, before it runs).
    uint32_t emitted_sections = 0;
    if (ok && symbols && options->emit_relocs)
    {
        const bool crt = dynamic || runtime;
        uint64_t rela_counts[EXECUTABLE_SECTION_COUNT] = { 0 };
        uint8_t* const in_selected = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, link->symbols.count != 0 ? link->symbols.count : 1);
        ok = in_selected != 0;
        for (uint32_t i = 0; ok && i < selected.count; i += 1)
        {
            in_selected[selected.ids[i]] = 1;
        }
        for (AtomId atom = 1; ok && atom < link->atoms.count; atom += 1)
        {
            // A note atom's output section is its own (per alignment), which no rela section names: refused here
            // rather than miscounted (the fill resolves by class, as the counts do).
            const String8 input_name = link->atoms.section[atom];
            const bool note_atom = input_name.length >= 5 && memcmp(input_name.pointer, ".note", 5) == 0;
            const uint32_t begin = link->atoms.fixup_begin[atom];
            for (uint32_t at = 0; ok && at < link->atoms.fixup_count[atom]; at += 1)
            {
                const FixupId fixup = begin + at;
                if (link->fixups.elf_type[fixup] == 0)
                {
                    continue;
                }
                const ExecutableRelaResolution resolution = executable_rela_resolve(link, crt, atom, fixup);
                const SymbolId target = link->fixups.target[fixup];
                if (note_atom || resolution.unsupported || (!resolution.folded && in_selected[target] == 0))
                {
                    executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED,
                                                EXECUTABLE_CAUSE_UNSUPPORTED_EMIT_RELOCS, atom, 0, 0, target, 0);
                    ok = false;
                }
                else if (!resolution.drop)
                {
                    rela_counts[resolution.rela_section] += 1;
                }
            }
        }
        const ExecutableDebugSections* debug = options->debug_sections;
        for (uint32_t kind = 0; ok && debug != 0 && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
        {
            for (uint32_t part = debug->part_begin[kind]; part < debug->part_begin[kind + 1]; part += 1)
            {
                // Every debug relocation is written back (the fill resolves each meaning; a SYMBOL meaning whose
                // symbol the symtab does not hold falls back to its computed value, as executable_debug_exact).
                rela_counts[EXECUTABLE_SECTION_RELA_DEBUG_INFO + kind] += debug->parts[part].relocation_count;
            }
        }
        if (ok)
        {
            for (uint32_t section = EXECUTABLE_SECTION_RELA_RODATA; section < EXECUTABLE_SECTION_COUNT; section += 1)
            {
                totals.linker_bytes[section] = rela_counts[section] * sizeof(Elf64_Rela);
                totals.linker_alignments[section] = 8;
            }
            ExecutableLayout* const probe = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ExecutableLayout, 1);
            if (probe != 0)
            {
                memcpy(probe, layout, sizeof(*probe));
                const bool probed = executable_lay_out(probe, shared->counts, lanes, got_slots + totals.ifunc_stubs + 2 * totals.tlsgd_pairs + (totals.tlsld ? 2 : 0), dynamic,
                                                       shared->pie, dynamic || runtime, runtime, totals.linker_bytes, totals.linker_alignments, totals.linker_pieces,
                                                       shared->note_names, shared->inserted_names, options->max_page_size, options->common_page_size, options->noseparate_code, options->no_relro,
                                                       executable_build_id_bytes(options),
                                                       options->image_base, options->has_image_base, options->text_base, options->has_text_base, &link->atoms, &shared->bound_sections);
                for (uint32_t section = 0; probed && section < EXECUTABLE_SECTION_RELA_RODATA; section += 1)
                {
                    emitted_sections += probe->sections[section].size != 0 && section != EXECUTABLE_SECTION_SYMTAB && section != EXECUTABLE_SECTION_STRTAB ? 1 : 0;
                }
            }
            if (probe == 0)
            {
                executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                ok = false;
            }
            else if (emitted_sections != 0)
            {
                totals.linker_bytes[EXECUTABLE_SECTION_SYMTAB] += (uint64_t)emitted_sections * sizeof(Elf64_Sym);
            }
        }
    }
    const bool laid_out =
        ok && executable_lay_out(layout, shared->counts, lanes, got_slots + totals.ifunc_stubs + 2 * totals.tlsgd_pairs + (totals.tlsld ? 2 : 0), dynamic,
                                 shared->pie, dynamic || runtime, runtime, totals.linker_bytes, totals.linker_alignments, totals.linker_pieces, shared->note_names,
                                 shared->inserted_names, options->max_page_size, options->common_page_size, options->noseparate_code, options->no_relro,
                                 executable_build_id_bytes(options),
                                 options->image_base, options->has_image_base, options->text_base, options->has_text_base, &link->atoms, &shared->bound_sections);
    if (laid_out)
    {
        layout->executable_stack = options->executable_stack;
        layout->bound_sections = &shared->bound_sections;
        executable_linker_values(layout);
        // The IFUNCs' stubs' slots, after the GOT kinds'.
        layout->stub_slot = shared->ifuncs ? got_slots + 1 : 0;
        layout->tlsgd_slot = got_slots + 1;
        layout->tlsld_slot = totals.tlsld ? layout->tlsgd_slot + 2 * totals.tlsgd_pairs : 0;
        layout->section_symbol_count = emitted_sections;
        layout->emit_relocs = options->emit_relocs && symbols;
        layout->symbol_local_count = symbol_locals + layout->section_symbol_count;
        layout->stack_size = options->stack_size;
        // A zero-sized TLS definition needs an actual TLS section index. Until empty sections are retained, refuse
        // this optional attachment before publication instead of assigning a TLS offset to an ordinary section.
        const bool missing_tdata = (symbol_tls_classes & (1u << BUSTER_LINK_CLASS_TDATA)) != 0 &&
                                   layout->section_index[EXECUTABLE_SECTION_TDATA] == 0;
        const bool missing_tbss = (symbol_tls_classes & (1u << BUSTER_LINK_CLASS_TBSS)) != 0 &&
                                  layout->section_index[EXECUTABLE_SECTION_TBSS] == 0;
        if (lane == 0 && (missing_tdata || missing_tbss))
        {
            executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_UNSUPPORTED,
                                        EXECUTABLE_CAUSE_UNSUPPORTED_TLS_SECTION, missing_tdata ? BUSTER_LINK_CLASS_TDATA : BUSTER_LINK_CLASS_TBSS, 0, 0, 0, 0);
        }
    }
    if (ok && !laid_out)
    {
        executable_lane_fail_detail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_LAYOUT, layout->failure_cause, layout->failure_value,
                                    layout->failure_limit, 0, 0, 0);
    }
    if (laid_out)
    {
        executable_place(link, shared, layout, lane, executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes));
        if (pools)
        {
            executable_place_frames(link, shared, layout, &frames, lane, executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes));
        }
    }
    // The sort's memory goes back before executable_prepare takes what stays.
    const uint64_t sorted = scratch.arena->length;
    if (laid_out && lane == 0 && !executable_place_prioritized(link, layout, shared->pieces, scratch.arena))
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    arena_pop_to(scratch.arena, sorted);
    if (laid_out && lane == 0 && !executable_prepare(scratch.arena, link, shared, layout, lanes))
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    if (laid_out && dynamic && !executable_place_exports(link, shared, dynamic_options, totals.undefined, lane, lanes, scratch.arena))
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    // --hash-style=sysv|both: the .hash table (nbucket, nchain, buckets, chains) over every .dynsym entry's
    // index, by its name's SysV hash, inserted at the bucket head. Lane 0, after the exports are numbered and
    // before the chunks write; undefined entries' chains stay 0 (their indices are assigned in the chunk phase,
    // and nothing looks a name up by them here).
    if (ok && shared != 0 && shared->hash_style != 0 && layout->sections[EXECUTABLE_SECTION_HASH].size != 0)
    {
        uint32_t* const table = (uint32_t*)shared->section_bytes[EXECUTABLE_SECTION_HASH];
        const uint64_t entries = layout->sections[EXECUTABLE_SECTION_DYNSYM].size / sizeof(Elf64_Sym);
        const uint32_t buckets = entries / 2 != 0 ? (uint32_t)(entries / 2) : 1;
        memset(table, 0, layout->sections[EXECUTABLE_SECTION_HASH].size);
        table[0] = buckets;
        table[1] = (uint32_t)entries;
        uint32_t* const bucket_words = table + 2;
        uint32_t* const chain_words = bucket_words + buckets;
        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
        {
            const uint32_t index = link->symbols.dynamic_index[symbol];
            if (index == 0 || index >= entries)
            {
                continue;
            }
            const NameId name = link->symbols.name[symbol];
            const uint32_t bucket = executable_sysv_hash(link->names.bytes[name], link->names.length[name]) % buckets;
            chain_words[index] = bucket_words[bucket];
            bucket_words[bucket] = index;
        }
    }
    lane_sync();
    // A link that reaches the 32-bit references' limit: lane 0 checks each fixup to a farther symbol, after every lane
    // has placed its atoms, and publishes the full addresses the 64-bit and GOT-mediated fixups use.
    if (ok && laid_out && shared->far_addresses != 0)
    {
        if (lane == 0)
        {
            executable_check_far(link, shared, layout, executable_error(shared, EXECUTABLE_PHASE_LAYOUT, lane, lanes));
        }
        lane_sync();
    }
    ok = ok && !executable_any_failed(shared, EXECUTABLE_PHASE_LAYOUT, lanes);
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_LAYOUT] = executable_now();
    }

    // The symbols' references, the GOT, the stubs and the undefined dynamic symbols, the chunks' boundaries, and lane 0
    // the headers.
    if (ok)
    {
        executable_resolve(link, shared, layout, lane, executable_error(shared, EXECUTABLE_PHASE_SYMBOLS, lane, lanes));
    }
    if (ok && lane == 0)
    {
        executable_write_headers(&shared->headers, layout, link, entry_atom != 0 ? link->atoms.address[entry_atom] + link->symbols.value[entry] : 0, (uint32_t)totals.verneed_files,
                             (uint32_t)totals.version_defs);
    }
    lane_sync();
    ok = ok && !executable_any_failed(shared, EXECUTABLE_PHASE_SYMBOLS, lanes);
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_SYMBOLS] = executable_now();
    }

    // .eh_frame_hdr's table, each lane its atoms' entries; a dynamic PIE's relocations and exports, and lane 0 its other
    // dynamic sections.
    const bool indexed = ok && layout->sections[EXECUTABLE_SECTION_EH_FRAME_HDR].size != 0;
    if (indexed)
    {
        executable_eh_frame_table(link, shared, layout, &frames, lane, lanes, executable_error(shared, EXECUTABLE_PHASE_DYNAMIC, lane, lanes));
    }
    if (ok && dynamic)
    {
        executable_dynamic_relocations(link, shared, layout, dynamic_options, &totals, &filter, lane);
        executable_relr_relocations(link, shared, layout, &filter, lane, lanes);
        executable_write_exports(link, shared, layout, dynamic_options, &totals, lane, lanes);
    }
    if (ok && dynamic && lane == 0 && !executable_dynamic_sections(link, shared, layout, dynamic_options, &totals))
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_DYNAMIC, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    // The IRELATIVE relocations of an executable that takes IFUNCs, a static executable's in .rela.iplt and a PIE's last
    // in .rela.dyn; and lane 0 copies a static executable's ABI note (a PIE's is ExecutableDynamic.note).
    if (ok && shared->ifuncs)
    {
        Elf64_Rela* rela_dyn = (Elf64_Rela*)shared->section_bytes[EXECUTABLE_SECTION_RELA_DYN];
        const uint64_t before = totals.got_relative + totals.got_symbolic + totals.got_tpoff + totals.abs64_relative + totals.abs64_symbolic + totals.tlsgd_relocations +
                                (totals.tlsld ? 1 : 0) + totals.copies;
        Elf64_Rela* irelative = dynamic ? (rela_dyn != 0 ? rela_dyn + before : 0) : (Elf64_Rela*)shared->section_bytes[EXECUTABLE_SECTION_RELA_IPLT];
        executable_irelative_relocations(link, shared, layout, irelative, lanes, lane);
    }
    if (ok && runtime && !dynamic && lane == 0 && options->runtime->note.length != 0)
    {
        memcpy(shared->section_bytes[EXECUTABLE_SECTION_ABI_NOTE], options->runtime->note.pointer, options->runtime->note.length);
    }
    if (ok && lane == 0 && options->gnu_property.length != 0)
    {
        memcpy(shared->section_bytes[EXECUTABLE_SECTION_GNU_PROPERTY], options->gnu_property.pointer, options->gnu_property.length);
    }
    if (ok && shared->debug_addresses != 0)
    {
        executable_debug_addresses(link, shared, layout);
    }
    if (ok && symbols)
    {
        executable_symbol_sections(link, layout, shared, &selected, lane);
    }
    if (ok && layout->emit_relocs && lane == 0)
    {
        const uint64_t rela_mark = scratch.arena->length;
        if (!executable_prepare_relas(scratch.arena, link, layout, shared, &selected))
        {
            executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_DYNAMIC, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        arena_pop_to(scratch.arena, rela_mark);
    }
    if (dynamic || indexed || runtime || options->debug_sections != 0 || symbols)
    {
        lane_sync();
    }
    ok = ok && !executable_any_failed(shared, EXECUTABLE_PHASE_DYNAMIC, lanes);
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_DYNAMIC] = executable_now();
    }

    // Lane 0 sorts .eh_frame_hdr's table if it must, then opens the output, once nothing can fail but a fixup's value or
    // the file.
    ExecutableFile* file = 0;
    bool opened = false;
    bool copied = true;
    bool in_order = true;
    if (ok && lane == 0 && indexed && !executable_eh_frame_sort(shared->section_bytes[EXECUTABLE_SECTION_EH_FRAME_HDR], fdes, scratch.arena, &in_order))
    {
        executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_OPEN, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        ok = false;
    }
    if (ok && lane == 0)
    {
        file = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ExecutableFile, 1);
        opened = file != 0 && executable_open(file, options->path, dynamic && options->dynamic->shared, result);
        if (!opened)
        {
            executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_OPEN, lane, lanes), file == 0 ? EXECUTABLE_ERROR_MEMORY : EXECUTABLE_ERROR_FILE, 0, 0, 0);
        }
        shared->sequential = opened && file->write == EXECUTABLE_WRITE_SEQUENTIAL;
        // An output written in order has its chunks patched in place: a producer's debug sections' parts in copies.
        copied = !shared->sequential || shared->debug_sections == 0 || executable_debug_copies(scratch.arena, shared, layout);
        copied = copied && (!pools || (options->stage && !shared->sequential) || executable_frame_copies(scratch.arena, shared, layout));
        if (!copied)
        {
            executable_lane_fail(executable_error(shared, EXECUTABLE_PHASE_OPEN, lane, lanes), EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        if (opened && copied && !shared->sequential && lanes > 1 && layout->file_size >= BUSTER_EXECUTABLE_MAP_MIN_BYTES)
        {
            struct statvfs vfs;
            const uint64_t existing = file->write == EXECUTABLE_WRITE_IN_PLACE ? file->old_size : 0;
            const uint64_t growth = layout->file_size > existing ? layout->file_size - existing : 0;
            const uint64_t headroom = 64ull * 1024 * 1024;
            const bool space_ok = growth == 0 || (growth <= UINT64_MAX - headroom && fstatvfs(file->descriptor, &vfs) == 0 && vfs.f_frsize != 0 &&
                                  (uint64_t)vfs.f_bavail >= (growth + headroom) / (uint64_t)vfs.f_frsize + 1);
            if (space_ok)
            {
                const bool sized = (file->write == EXECUTABLE_WRITE_IN_PLACE && file->old_size == layout->file_size) ||
                                   ftruncate(file->descriptor, (off_t)layout->file_size) == 0;
                if (sized)
                {
                    if (file->write == EXECUTABLE_WRITE_IN_PLACE)
                    {
                        file->old_size = layout->file_size;
                    }
                    void* mapped = mmap(0, layout->file_size, PROT_READ | PROT_WRITE, MAP_SHARED, file->descriptor, 0);
                    if (mapped != MAP_FAILED)
                    {
                        file->mapped = (uint8_t*)mapped;
                        file->mapped_size = layout->file_size;
                        shared->mapped_output = file->mapped;
                        shared->mapped_existing = existing;
                    }
                }
            }
        }
    }
    // Every lane writes its chunks to lane 0's descriptor, which is -1 if the link failed before or the output couldn't
    // be opened; but none does to an output written in order, which lane 0 writes at the end.
    const int descriptor = (int)(int64_t)lane_broadcast((uint64_t)(int64_t)(ok && opened && copied ? file->descriptor : -1), 0);
    ok = descriptor >= 0;
    const bool sequential = ok && shared->sequential;
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_OPEN] = executable_now();
    }

    // Patch, hash and write the chunks. Every S + A - P of CALL and PC32 fits in int32 when the image's span from the
    // lowest reference to its end, and from its start to the highest reference, do with the largest addend: S is in
    // the image, address 0 (a weak symbol defined nowhere, at minus the base) or, in a static executable, an absolute
    // symbol's value; P is in the image.
    int64_t lowest = ok ? -(int64_t)layout->base : 0;
    int64_t highest = ok ? (int64_t)layout->image_size : 0;
    for (uint32_t other = 0; ok && other < lanes; other += 1)
    {
        lowest = shared->absolute_bounds[2 * other] < lowest ? shared->absolute_bounds[2 * other] : lowest;
        highest = shared->absolute_bounds[2 * other + 1] > highest ? shared->absolute_bounds[2 * other + 1] : highest;
    }
    const bool proven = ok && layout->image_size < BUSTER_EXECUTABLE_MAX_ADDRESS && highest + (int64_t)magnitude < (int64_t)BUSTER_EXECUTABLE_MAX_ADDRESS &&
                        (int64_t)layout->image_size + (int64_t)magnitude - lowest < (int64_t)BUSTER_EXECUTABLE_MAX_ADDRESS;
    const ExecutablePatch patch = {
        .offsets = link->fixups.offset,
        .targets = link->fixups.target,
        .addends = link->fixups.addend,
        .kinds = link->fixups.kind,
        .wide_addends = link->fixups.wide_addends,
        .reference = link->symbols.reference,
        .far_addresses = shared != 0 ? shared->far_addresses : 0,
        .got_slots = link->symbols.got_slot,
        .tlsgd_slots = shared != 0 ? shared->tlsgd_slots : 0,
        .tlsld_slot = ok ? layout->tlsld_slot : 0,
        .tls_block = ok && totals.shared ? layout->tls_block : 0,
        .sizes = link->symbols.size,
        .base = ok ? layout->base : 0,
        .got = ok ? layout->sections[EXECUTABLE_SECTION_GOT].address : 0,
        .relaxed = shared != 0 ? shared->relaxed : 0,
        .imports = shared != 0 && shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS ? shared->dynamic_bits : 0,
        .tlsdesc_local = shared != 0 && shared->scope == BUSTER_EXECUTABLE_SCOPE_STATIC,
        .relaxable = shared != 0 ? shared->relaxable_bits : 0,
        .canonical = shared != 0 ? shared->canonical_bits : 0,
        .zero_abs64 = shared != 0 && shared->scope == BUSTER_EXECUTABLE_SCOPE_IMPORTS && !shared->pie ? shared->dynamic_bits : 0,
        .checked = !proven || (shared != 0 && shared->far_absolutes),
    };
    if (ok)
    {
        executable_chunks(link, shared, layout, &patch, sequential ? -1 : descriptor, options, lane, lanes);
    }
    lane_sync();
    // The lanes drop the shared output mapping's pages in parallel, each its 2 MB blocks, so that lane 0's munmap in
    // executable_close, which no link leaves to its process's exit (#5055), has only the mapping itself left to remove.
    if (ok && lanes > 1 && shared->mapped_output != 0 && layout->file_size >= BUSTER_EXECUTABLE_MAP_MIN_BYTES)
    {
        const uint64_t mb2_blocks = layout->file_size >> 21;
        const Range64 drop = lane_range(mb2_blocks);
        if (drop.begin < drop.end)
        {
            const uint64_t lo = drop.begin << 21;
            const uint64_t hi = drop.end == mb2_blocks ? (layout->file_size & ~UINT64_C(4095)) : (drop.end << 21);
            if (hi > lo)
            {
                madvise(shared->mapped_output + lo, hi - lo, MADV_DONTNEED);
            }
        }
        lane_sync();
    }
    const bool patched = ok && !executable_any_failed(shared, EXECUTABLE_PHASE_CHUNKS, lanes);
    if (lane == 0)
    {
        result->phase_times[EXECUTABLE_PHASE_CHUNKS] = executable_now();
    }

    // Lane 0: the lanes' first failure, which is from the one phase that failed (the lowest lane's, since lanes take
    // ranges in order, but the smallest fixup's, since parts are taken in any order); then the build ID (the tree's
    // root), written last, and the file closed.
    bool succeeded = false;
    if (lane == 0)
    {
        for (uint64_t slot = 0; shared != 0 && slot < (uint64_t)EXECUTABLE_PHASES * lanes; slot += 1)
        {
            const ExecutableLaneError* error = &shared->errors[slot];
            // The chunks' failures don't come in the lanes' order: the smallest fixup's, else the debug relocation's
            // whose field is first in the file.
            const bool fixup = error->error == EXECUTABLE_ERROR_FIXUP;
            const bool held_fixup = result->error == EXECUTABLE_ERROR_FIXUP;
            const bool chunks = slot / lanes == EXECUTABLE_PHASE_CHUNKS;
            const bool debug = chunks && error->error == EXECUTABLE_ERROR_UNSUPPORTED && error->cause == EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG_SYMBOL;
            const bool held_debug = result->phase == EXECUTABLE_PHASE_CHUNKS && result->error == EXECUTABLE_ERROR_UNSUPPORTED && result->cause == EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG_SYMBOL;
            const bool first = result->error == EXECUTABLE_ERROR_NONE || (fixup && held_fixup && error->fixup < result->fixup) || (fixup && held_debug) ||
                               (debug && held_debug && error->value < result->value);
            if (error->error == EXECUTABLE_ERROR_FILE)
            {
                executable_fail_file(result, "pwritev", error->system_error);
            }
            else if (error->error != EXECUTABLE_ERROR_NONE && first)
            {
                result->error = error->error;
                result->atom = error->atom;
                result->symbol = error->symbol;
                result->fixup = error->fixup;
                result->cause = error->cause;
                result->phase = (ExecutablePhase)(slot / lanes);
                result->value = error->value;
                result->limit = error->limit;
            }
        }
        if (result->error == EXECUTABLE_ERROR_MEMORY && result->cause == EXECUTABLE_CAUSE_NONE)
        {
            result->cause = shared == 0            ? EXECUTABLE_CAUSE_MEMORY_SHARED
                            : result->phase == EXECUTABLE_PHASE_COUNT   ? EXECUTABLE_CAUSE_MEMORY_COUNT
                            : result->phase == EXECUTABLE_PHASE_DYNAMIC ? EXECUTABLE_CAUSE_MEMORY_DYNAMIC
                            : result->phase == EXECUTABLE_PHASE_OPEN    ? EXECUTABLE_CAUSE_MEMORY_OPEN
                            : result->phase == EXECUTABLE_PHASE_CHUNKS  ? EXECUTABLE_CAUSE_MEMORY_CHUNKS
                                                                        : EXECUTABLE_CAUSE_MEMORY_LAYOUT;
        }
        result->error = shared == 0 && result->error == EXECUTABLE_ERROR_NONE ? EXECUTABLE_ERROR_MEMORY : result->error;
        bool written = patched && result->error == EXECUTABLE_ERROR_NONE;
        if (written)
        {
            uint8_t* build_id = shared->headers.note + sizeof(Elf64_Nhdr) + 4;
            const uint64_t descriptor_bytes = executable_build_id_bytes(options);
            if (descriptor_bytes == 0)
            {
                // --build-id=none: no note to fill.
            }
            else if (options->build_id_style == 1 || options->build_id_style == 2)
            {
                const uint64_t descriptor = layout->sections[EXECUTABLE_SECTION_BUILD_ID].offset + sizeof(Elf64_Nhdr) + 4;
                const uint64_t descriptor_end = descriptor + descriptor_bytes;
                if (sequential)
                {
                    executable_build_id_digest_pieces(layout, shared, options->build_id_style, build_id);
                }
                else if (file->mapped != 0)
                {
                    executable_build_id_digest_span(file->mapped, layout->file_size, descriptor, descriptor_end, options->build_id_style, build_id);
                }
                else
                {
                    executable_build_id_digest_file(file->descriptor, layout->file_size, descriptor, descriptor_end, options->build_id_style, build_id);
                }
            }
            else if (options->build_id_style == 4 && options->build_id != 0)
            {
                memcpy(build_id, options->build_id, descriptor_bytes < options->build_id_length ? descriptor_bytes : options->build_id_length);
            }
            else if (options->build_id_style == 3)
            {
                // uuid: random bytes, as GNU ld's; an unreadable /dev/urandom falls back to the own hash below.
                const int random = open("/dev/urandom", O_RDONLY);
                uint64_t got = 0;
                while (random >= 0 && got < descriptor_bytes)
                {
                    const ssize_t took = read(random, build_id + got, descriptor_bytes - got);
                    got = took > 0 ? got + (uint64_t)took : descriptor_bytes;
                }
                if (random >= 0)
                {
                    close(random);
                }
                if (got < descriptor_bytes)
                {
                    ExecutableHash hash;
                    executable_hash_begin(&hash);
                    executable_hash_bytes(&hash, shared->hashes, BUSTER_EXECUTABLE_BUILD_ID_BYTES * layout->chunk_count);
                    executable_hash_end(&hash, build_id);
                }
            }
            else
            {
                ExecutableHash hash;
                executable_hash_begin(&hash);
                executable_hash_bytes(&hash, shared->hashes, BUSTER_EXECUTABLE_BUILD_ID_BYTES * layout->chunk_count);
                executable_hash_end(&hash, build_id);
            }
            memcpy(result->build_id, build_id, descriptor_bytes < BUSTER_EXECUTABLE_BUILD_ID_BYTES ? descriptor_bytes : BUSTER_EXECUTABLE_BUILD_ID_BYTES);
            const uint64_t build_id_offset = layout->sections[EXECUTABLE_SECTION_BUILD_ID].offset + sizeof(Elf64_Nhdr) + 4;
            if (file->mapped != 0)
            {
                const struct iovec piece = {
                    .iov_base = build_id,
                    .iov_len = descriptor_bytes,
                };
                const int error = descriptor_bytes != 0 ? executable_write_all(file->descriptor, &piece, 1, build_id_offset, false) : 0;
                written = error == 0;
                if (!written)
                {
                    executable_fail_file(result, "pwritev", error);
                }
            }
            else
            {
                const struct iovec piece = {
                    .iov_base = build_id,
                    .iov_len = descriptor_bytes,
                };
                // An output written in order gets every chunk now, the note's hash in place; another, the hash alone.
                const int error = sequential              ? executable_write_in_order(file->descriptor, layout, shared)
                                  : descriptor_bytes != 0 ? executable_write_all(file->descriptor, &piece, 1, build_id_offset, false)
                                                          : 0;
                written = error == 0;
                if (!written)
                {
                    executable_fail_file(result, sequential ? "writev" : "pwritev", error);
                }
            }
        }
        if (opened)
        {
            result->write = file->write;
            succeeded = executable_close(file, layout->file_size, written, result) && written;
            if (succeeded && options->capture != 0)
            {
                executable_capture_write(link, options, layout, shared, &selected, &totals, lanes, !proven);
            }
        }
        if (ok && options->boundaries != 0)
        {
            const uint64_t count = layout->chunk_count + 1 < options->boundary_capacity ? layout->chunk_count + 1 : options->boundary_capacity;
            memcpy(options->boundaries, shared->boundaries, count * sizeof(uint64_t));
        }
        if (ok)
        {
            result->file_size = layout->file_size;
            result->image_size = layout->image_size;
            result->chunks = layout->chunk_count;
            result->got_slots = layout->got_slots;
            result->dynamic_symbols = totals.undefined + totals.exports;
            result->relocations = totals.got_relative + totals.got_symbolic + totals.got_tpoff + totals.abs64_relative + totals.abs64_symbolic + totals.irelatives +
                                  totals.tlsgd_relocations + (totals.tlsld ? 1 : 0);
            result->relative_relocations = totals.got_relative + totals.abs64_relative;
            result->relr_relocations = totals.relr_relocations;
            result->relr_words = totals.relr_words;
            result->stubs = totals.stubs;
            result->fdes = indexed ? fdes : 0;
            result->fdes_in_order = in_order;
        }
        result->phase_times[EXECUTABLE_PHASE_FINISH] = executable_now();
    }
    succeeded = lane_broadcast(succeeded, 0) != 0;
    if (workspace != NULL)
    {
        arena_pop_to(workspace, workspace_mark);
    }
    scratch_end(scratch);
    return succeeded;
}

// Keep the serial static executable's hot path independent of the dynamic loader's symbol and relocation tables.
// ---------------------------------------------------------------------------------------------------------------------
// A scripted layout (#4963): the linker script evaluated over the link in place of the fixed class layout, for a
// static executable alone. Serial on lane 0 (the other lanes return at once): parse-time types are
// linker/script.c's; everything here reads the link's atoms (by their input section names), symbols and fixups.

typedef struct ExecutableScriptPiece ExecutableScriptPiece;
struct ExecutableScriptPiece
{
    uint64_t offset;
    uint64_t size;
    // A DATA piece's bytes (little-endian, `size` of them); an atom piece's bytes are its atom's, patched.
    uint64_t data;
    // The fill in force where the piece starts: the gap before it is filled with its repeating bytes.
    uint64_t fill;
    AtomId atom;
    bool is_data;
};

typedef struct ExecutableScriptOutSection ExecutableScriptOutSection;
struct ExecutableScriptOutSection
{
    String8 name;
    const LinkerScriptSection* script;
    uint64_t vma;
    uint64_t lma;
    uint64_t size;
    uint64_t align;
    uint64_t file_offset;
    uint32_t type;
    uint64_t flags;
    uint64_t entsize;
    bool alloc;
    bool discarded;
    // The writer-generated .symtab/.strtab/.shstrtab slot this is (its size and links are the tables').
    bool generated;
    // The build-id note is appended at this section's end (the first PT_NOTE section), as GNU ld appends it there.
    bool build_id_note;
    uint32_t link_index;
    uint32_t info;
    ExecutableScriptPiece* pieces;
    uint32_t piece_count;
    uint32_t piece_capacity;
};

typedef struct ExecutableScriptSegment ExecutableScriptSegment;
struct ExecutableScriptSegment
{
    String8 name;
    uint32_t type;
    uint32_t flags;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t offset;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
    bool from_script;
    // A PHDRS entry's explicit FLAGS(n): kept as declared; without one the flags derive from the sections.
    bool has_flags;
};

typedef struct ExecutableScriptValue ExecutableScriptValue;
struct ExecutableScriptValue
{
    String8 name;
    uint64_t value;
    // A __start_ or __stop_ name's output section, its slot plus one (executable_script_bounds); 0 for another value, and
    // where the layout drops the empty section.
    uint32_t bound_section;
    bool bound;
};

typedef struct ExecutableScriptDeferred ExecutableScriptDeferred;
struct ExecutableScriptDeferred
{
    uint8_t kind;
    String8 name;
    bool plus;
    const LinkerScriptExpr* expr;
    // The dot where the statement stands, which its expression reads however late it is evaluated.
    uint64_t dot;
};
typedef struct ExecutableScriptLayout ExecutableScriptLayout;
struct ExecutableScriptLayout
{
    const Link* link;
    const ExecutableOptions* options;
    ExecutableResult* result;
    Arena* arena;
    ExecutableScriptOutSection* sections;
    uint32_t section_count;
    uint32_t section_capacity;
    ExecutableScriptSegment* segments;
    uint32_t segment_count;
    uint32_t segment_capacity;
    // Per atom: 0 unplaced, 1 placed, 2 discarded by the script.
    uint8_t* placed;
    // --emit-relocs: each section slot's .rela entries (null where the section has none), filled after the tables.
    Elf64_Rela** rela_entries;
    // A shared scripted image's generated dynamic sections' bytes, by section slot (null elsewhere).
    uint8_t** dyn_entries;
    // A scripted image's DWARF sections by debug kind (0: none), appended by the tables phase.
    uint32_t debug_slots[BUSTER_EXECUTABLE_DEBUG_KINDS];
    // .eh_frame_hdr's FDE count over every EH_FRAME atom, counted before the walk sizes its section (0: no header).
    uint32_t eh_frame_hdr_count;
    // The script names an .eh_frame output section but no .eh_frame_hdr: the header is synthesized in a slot of
    // its own right after the first .eh_frame, as GNU ld places it as an orphan (#5201).
    bool eh_frame_hdr_orphan;
    // eh_frame_hdr_count is counted (it is counted at most once, before the walk or at an orphan .eh_frame).
    bool eh_frame_hdr_counted;
    // A script's section holds the build-id note, after its contents (executable_script_place_section).
    bool build_id_noted;
    ExecutableScriptValue* values;
    uint32_t value_count;
    uint32_t value_capacity;
    // Assignments and PROVIDEs deferred until after orphan placement: they read a symbol whose atom the
    // script's sections have not placed yet (the realmode script's `pa_intcall = intcall;` over an orphan
    // .inittext), which GNU ld resolves once its orphans are placed.
    ExecutableScriptDeferred* late;
    uint32_t late_count;
    uint32_t late_capacity;
    bool late_flushing;
    uint64_t dot;
    uint64_t last_delta;
    uint64_t headers_end;
    uint64_t section_headers_offset;
    bool failed;
};

static void executable_script_fail(ExecutableScriptLayout* layout, ExecutableError error, SymbolId symbol, FixupId fixup, AtomId atom)
{
    if (!layout->failed)
    {
        layout->failed = true;
        layout->result->error = error;
        layout->result->symbol = symbol;
        layout->result->fixup = fixup;
        layout->result->atom = atom;
        layout->result->cause = EXECUTABLE_CAUSE_NONE;
    }
}

static bool executable_script_reserve(ExecutableScriptLayout* layout, void** array, uint32_t* count, uint32_t* capacity, uint32_t item)
{
    bool result = true;
    if (*count == *capacity)
    {
        const uint32_t next = *capacity != 0 ? *capacity * 2 : 8;
        void* grown = next > *capacity ? arena_push(layout->arena, (uint64_t)next * item, 8) : NULL;
        result = grown != NULL;
        if (result)
        {
            if (*array != NULL)
            {
                memcpy(grown, *array, (uint64_t)*count * item);
            }
            *array = grown;
            *capacity = next;
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
    }
    return result;
}

static bool executable_script_align_up(uint64_t value, uint64_t alignment, uint64_t* out)
{
    bool result = true;
    *out = value;
    if (alignment > 1)
    {
        const uint64_t rest = value % alignment;
        if (rest != 0)
        {
            const uint64_t pad = alignment - rest;
            result = value <= UINT64_MAX - pad;
            *out = result ? value + pad : value;
        }
    }
    return result;
}

// The name id of `name` in the link's names, or 0.
static NameId executable_script_find_name(const Link* link, String8 name)
{
    NameId result = 0;
    const uint64_t hash = link_hash((const uint8_t*)name.pointer, name.length);
    for (uint32_t i = 1; result == 0 && i < link->names.count; i += 1)
    {
        result = link->names.hash[i] == hash && link->names.length[i] == name.length &&
                         (name.length == 0 || memcmp(link->names.bytes[i], name.pointer, name.length) == 0)
                     ? i
                     : 0;
    }
    return result;
}

// The canonical symbol of `name` (an absolute one first, as the conversion leaves script names), or 0.
static SymbolId executable_script_find_symbol(const Link* link, String8 name)
{
    SymbolId result = 0;
    const NameId named = executable_script_find_name(link, name);
    for (uint32_t i = 1; named != 0 && result == 0 && i < link->symbols.count; i += 1)
    {
        result = link->symbols.name[i] == named && link->symbols.source[i] == BUSTER_LINK_SOURCE_ABSOLUTE ? i : 0;
    }
    for (uint32_t i = 1; named != 0 && result == 0 && i < link->symbols.count; i += 1)
    {
        result = link->symbols.name[i] == named ? i : 0;
    }
    return result;
}

// The index of `name`'s recorded value, or UINT32_MAX when it has none yet.
static uint32_t executable_script_value_index(const ExecutableScriptLayout* layout, String8 name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0; result == UINT32_MAX && i < layout->value_count; i += 1)
    {
        const String8 assigned = layout->values[i].name;
        result = assigned.length == name.length && (name.length == 0 || memcmp(assigned.pointer, name.pointer, name.length) == 0) ? i : UINT32_MAX;
    }
    return result;
}

// The recorded value of `name`, a script's assignment or a section's bound, or false when it has none yet.
static bool executable_script_value_get(const ExecutableScriptLayout* layout, String8 name, uint64_t* value)
{
    const uint32_t found = executable_script_value_index(layout, name);
    if (found != UINT32_MAX)
    {
        *value = layout->values[found].value;
    }
    return found != UINT32_MAX;
}

static bool executable_script_value_set(ExecutableScriptLayout* layout, String8 name, uint64_t value)
{
    bool result = false;
    const uint32_t found = executable_script_value_index(layout, name);
    if (found != UINT32_MAX)
    {
        layout->values[found].value = value;
        result = true;
    }
    else
    {
        result = executable_script_reserve(layout, (void**)&layout->values, &layout->value_count, &layout->value_capacity,
                                           sizeof(ExecutableScriptValue));
        if (result)
        {
            layout->values[layout->value_count++] = (ExecutableScriptValue){ .name = name, .value = value };
        }
    }
    return result;
}

// Whether the layout is the one to define the __start_ or __stop_ name `name`, as GNU ld decides it: an object's
// definition, a --defsym and a script's assignment come first, an absolute 0 too, while a PROVIDE doesn't.
static bool executable_script_bound_open(const ExecutableScriptLayout* layout, String8 name)
{
    const Link* link = layout->link;
    const SymbolId symbol = executable_script_find_symbol(link, name);
    const bool undefined = symbol == 0 || (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE && link->symbols.atom[symbol] == 0);
    return undefined && !linker_script_defines(layout->options->script, name);
}

// Whether `name` is a __start_ or __stop_ name that the layout defines, but hasn't placed the section of yet: an
// expression that reads it waits for the orphans.
static bool executable_script_bound_awaited(const ExecutableScriptLayout* layout, String8 name)
{
    const bool named = name.length <= UINT32_MAX && link_bound_suffix_bytes((const uint8_t*)name.pointer, (uint32_t)name.length, NULL).length != 0;
    return named && executable_script_value_index(layout, name) == UINT32_MAX && executable_script_bound_open(layout, name);
}

// Records __start_NAME and __stop_NAME, `start` and `stop`, for the output section NAME, a C identifier, that holds the
// input sections NAME. `slot` is the section's, or UINT32_MAX for one that the layout drops as empty. That is GNU ld's
// rule where several output sections have the name: one of other inputs or of data alone doesn't count (lld takes the
// first). One pattern takes every input of that name, or they are orphans and stay together, so only one output section
// holds them, and a bound gets its value once.
static bool executable_script_bounds(ExecutableScriptLayout* layout, String8 name, uint32_t slot, uint64_t start, uint64_t stop)
{
    static const String8 prefixes[2] = { { .pointer = (char*)"__start_", .length = 8 }, { .pointer = (char*)"__stop_", .length = 7 } };
    const uint64_t values[2] = { start, stop };
    bool result = true;
    if (link_c_identifier((const uint8_t*)name.pointer, name.length))
    {
        for (uint32_t i = 0; result && i < 2; i += 1)
        {
            const String8 bound = { .pointer = arena_push(layout->arena, prefixes[i].length + name.length, 1), .length = prefixes[i].length + name.length };
            result = bound.pointer != NULL;
            if (result)
            {
                memcpy(bound.pointer, prefixes[i].pointer, prefixes[i].length);
                memcpy(bound.pointer + prefixes[i].length, name.pointer, name.length);
                if (executable_script_bound_open(layout, bound))
                {
                    result = executable_script_value_set(layout, bound, values[i]);
                    if (result)
                    {
                        ExecutableScriptValue* value = &layout->values[executable_script_value_index(layout, bound)];
                        value->bound = true;
                        value->bound_section = slot != UINT32_MAX ? slot + 1 : 0;
                    }
                }
            }
            else
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
            }
        }
    }
    return result;
}

// The output section named `name`'s index, or UINT32_MAX.
static uint32_t executable_script_section_index(const ExecutableScriptLayout* layout, String8 name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0; result == UINT32_MAX && i < layout->section_count; i += 1)
    {
        const String8 section = layout->sections[i].name;
        result = section.length == name.length && (name.length == 0 || memcmp(section.pointer, name.pointer, name.length) == 0) ? i : UINT32_MAX;
    }
    return result;
}

// A link symbol's final value: its atom's address plus its offset, an absolute's own, an undefined weak's 0.
// A script-assigned name's symbol is absolute here (the conversion left it so, valued in the values table first).
// The GOT base a _GLOBAL_OFFSET_TABLE_ reference names: the placed .got/.got.plt piece's address, as GNU ld
// defines the symbol at the GOT's start. `section_at` (when given) is that piece's output section slot.
static bool executable_script_got_base(const ExecutableScriptLayout* layout, uint64_t* value, uint32_t* section_at)
{
    bool result = false;
    const Link* link = layout->link;
    for (uint32_t s = 0; !result && s < layout->section_count; s += 1)
    {
        const ExecutableScriptOutSection* section = &layout->sections[s];
        for (uint32_t p = 0; !result && p < section->piece_count; p += 1)
        {
            if (section->pieces[p].is_data)
            {
                continue;
            }
            const String8 name = link->atoms.section[section->pieces[p].atom];
            const bool got = (name.length == 4 && memcmp(name.pointer, ".got", 4) == 0) ||
                             (name.length == 8 && memcmp(name.pointer, ".got.plt", 8) == 0);
            if (got)
            {
                *value = section->vma + section->pieces[p].offset;
                if (section_at != NULL)
                {
                    *section_at = s;
                }
                result = true;
            }
        }
    }
    return result;
}

static bool executable_script_is_got_symbol(const Link* link, SymbolId symbol)
{
    const NameId named = link->symbols.name[symbol];
    return named != 0 && link->names.length[named] == 21 && memcmp(link->names.bytes[named], "_GLOBAL_OFFSET_TABLE_", 21) == 0;
}

// The script's value for the name of `symbol`, UINT32_MAX for none. A name with a version of its own (name@VERSION) has the text of the
// bare name and another hash, as in executable_script_find_name: what the script assigns to the bare name isn't its.
static uint32_t executable_script_symbol_index(const ExecutableScriptLayout* layout, SymbolId symbol)
{
    const LinkNames* names = &layout->link->names;
    const NameId named = layout->link->symbols.name[symbol];
    const String8 text = named != 0 ? (String8){ .pointer = (char*)names->bytes[named], .length = names->length[named] } : (String8){ 0 };
    const uint32_t found = named != 0 ? executable_script_value_index(layout, text) : UINT32_MAX;
    return found != UINT32_MAX && names->hash[named] == link_hash((const uint8_t*)text.pointer, text.length) ? found : UINT32_MAX;
}

static bool executable_script_symbol_value(ExecutableScriptLayout* layout, SymbolId symbol, uint64_t* value)
{
    bool result = true;
    const Link* link = layout->link;
    // A name the script assigned (a PROVIDE's pecompat_fsize included) carries its script value, as the
    // evaluator's own resolution reads it: patching a fixup against it takes the same value.
    const NameId named = link->symbols.name[symbol];
    const uint32_t index = executable_script_symbol_index(layout, symbol);
    const bool assigned = index != UINT32_MAX;
    *value = assigned ? layout->values[index].value : *value;
    const uint8_t source = link->symbols.source[symbol];
    if (!assigned && executable_script_is_got_symbol(link, symbol))
    {
        // The linker-defined GOT base: a scripted image has no GOT slots of its own to name, but GOTPC and
        // GOTOFF references still measure from the placed .got (0 before placement).
        if (!executable_script_got_base(layout, value, NULL))
        {
            *value = 0;
        }
    }
    else if (!assigned)
    {
        if (source == BUSTER_LINK_SOURCE_ABSOLUTE)
        {
            *value = link->symbols.value[symbol];
        }
        else if (link->symbols.atom[symbol] != 0)
        {
            const AtomId atom = link->symbols.atom[symbol];
            if (layout->placed[atom] == 1)
            {
                *value = link->atoms.address[atom] + link->symbols.value[symbol];
            }
            else
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, symbol, 0, atom);
                result = false;
            }
        }
        else if (source == BUSTER_LINK_SOURCE_NONE)
        {
            // An undefined weak symbol is 0. A strong one got here because an input section has the name that its
            // __start_ or __stop_ bounds; undefined, since the script discards that section or gives it another name.
            *value = 0;
            result = (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK || link_bound_suffix(link, named, NULL).length == 0;
            if (!result)
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_UNDEFINED, symbol, 0, 0);
            }
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, symbol, 0, 0);
            result = false;
        }
    }
    return result;
}

// One expression tree this deep at most when evaluated or tested for readiness (a long operator chain's
// left-deep tree included): the recursion over a script's expressions stays within a thousand-odd frames.
#define BUSTER_EXECUTABLE_SCRIPT_MAX_DEPTH 1024

static bool executable_script_eval(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr, uint64_t dot, uint32_t depth, uint64_t* out);

// One binary operator on evaluated operands (logical ones short-circuit in the caller, never reaching here).
static bool executable_script_apply(ExecutableScriptLayout* layout, uint32_t op, uint64_t left, uint64_t right, uint64_t* out)
{
    const bool result = linker_script_apply(op, left, right, out);
    if (!result)
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
    }
    return result;
}

static bool executable_script_eval_call(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr, uint64_t dot, uint32_t depth, uint64_t* out)
{
    bool result = true;
    *out = dot;
    if (linker_script_name_is(expr->name, "ADDR") || linker_script_name_is(expr->name, "SIZEOF") || linker_script_name_is(expr->name, "LOADADDR"))
    {
        const uint32_t index = executable_script_section_index(layout, expr->text);
        if (index == UINT32_MAX)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            result = false;
        }
        else if (linker_script_name_is(expr->name, "ADDR"))
        {
            *out = layout->sections[index].vma;
            result = *out != UINT64_MAX;
        }
        else if (linker_script_name_is(expr->name, "SIZEOF"))
        {
            *out = layout->sections[index].size;
        }
        else
        {
            *out = layout->sections[index].lma;
            result = *out != UINT64_MAX;
        }
        if (!result && index != UINT32_MAX)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        }
    }
    else if (linker_script_name_is(expr->name, "ASSERT"))
    {
        uint64_t condition = 0;
        result = executable_script_eval(layout, expr->a, dot, depth + 1, &condition);
        if (result && condition == 0)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            result = false;
        }
        *out = dot;
    }
    else if (linker_script_name_is(expr->name, "CONSTANT"))
    {
        // MAXPAGESIZE and COMMONPAGESIZE (#5053): the page size in effect (the parse checks the name).
        *out = layout->options->max_page_size != 0 ? layout->options->max_page_size : 0x1000;
    }
    else if (linker_script_name_is(expr->name, "DEFINED"))
    {
        uint64_t ignored_value = 0;
        const SymbolId symbol = executable_script_find_symbol(layout->link, expr->text);
        *out = executable_script_value_get(layout, expr->text, &ignored_value) ||
               (symbol != 0 && (layout->link->symbols.atom[symbol] != 0 || layout->link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE))
                   ? 1 : 0;
    }
    else if (linker_script_name_is(expr->name, "SEGMENT_START"))
    {
        // No -Ttext-segment in this subset (#5053): always the default argument.
        result = executable_script_eval(layout, expr->a, dot, depth + 1, out);
    }
    else
    {
        uint64_t first = 0;
        result = executable_script_eval(layout, expr->a, dot, depth + 1, &first);
        if (result && linker_script_name_is(expr->name, "ALIGN"))
        {
            // ALIGN(exp, align) aligns exp up to align; the one-argument ALIGN(align) aligns the dot.
            uint64_t alignment = first;
            if (expr->b != NULL)
            {
                result = executable_script_eval(layout, expr->b, dot, depth + 1, &alignment);
            }
            result = result && executable_script_align_up(expr->b != NULL ? first : dot, alignment, out);
            if (!result)
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            }
        }
        else if (result && linker_script_name_is(expr->name, "ABSOLUTE"))
        {
            *out = first;
        }
        else if (result)
        {
            uint64_t second = 0;
            result = executable_script_eval(layout, expr->b, dot, depth + 1, &second);
            if (result)
            {
                *out = linker_script_name_is(expr->name, "MAX") ? (first > second ? first : second) : (first < second ? first : second);
            }
        }
    }
    return result;
}

static bool executable_script_eval(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr, uint64_t dot, uint32_t depth, uint64_t* out)
{
    bool result = true;
    *out = 0;
    if (expr == NULL || depth > BUSTER_EXECUTABLE_SCRIPT_MAX_DEPTH)
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        result = false;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_NUMBER)
    {
        *out = expr->number;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_DOT)
    {
        *out = dot;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_HEADERS)
    {
        *out = layout->headers_end;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_SYMBOL)
    {
        if (!executable_script_value_get(layout, expr->name, out))
        {
            const SymbolId symbol = executable_script_find_symbol(layout->link, expr->name);
            bool resolved = symbol != 0 && executable_script_symbol_value(layout, symbol, out);
            if (!resolved && symbol == 0)
            {
                // A PROVIDE no object references defines its name only for the script's own later uses
                // (the vDSO's vdso_u_data): evaluate its expression now and remember it.
                const LinkerScript* script = layout->options->script;
                for (uint32_t i = 0; !resolved && i < script->item_count; i += 1)
                {
                    const LinkerScriptItem* item = &script->items[i];
                    if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE && item->name.length == expr->name.length &&
                        memcmp(item->name.pointer, expr->name.pointer, expr->name.length) == 0)
                    {
                        resolved = executable_script_eval(layout, item->expr, layout->dot, depth + 1, out) &&
                                   executable_script_value_set(layout, expr->name, *out);
                    }
                    else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
                    {
                        for (uint32_t t = 0; !resolved && t < item->stmt_count; t += 1)
                        {
                            const LinkerScriptStmt* stmt = &item->stmts[t];
                            if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE && stmt->name.length == expr->name.length &&
                                memcmp(stmt->name.pointer, expr->name.pointer, expr->name.length) == 0)
                            {
                                resolved = executable_script_eval(layout, stmt->expr, layout->dot, depth + 1, out) &&
                                           executable_script_value_set(layout, expr->name, *out);
                            }
                        }
                    }
                }
            }
            if (!resolved)
            {
                // A section's own name as a symbol is its address (the vDSO's .altinstructions).
                for (uint32_t section_at = 0; section_at < layout->section_count && !resolved; section_at += 1)
                {
                    const ExecutableScriptOutSection* section = &layout->sections[section_at];
                    if (section->name.length == expr->name.length && memcmp(section->name.pointer, expr->name.pointer, expr->name.length) == 0 &&
                        section->vma != UINT64_MAX)
                    {
                        *out = section->vma;
                        resolved = true;
                    }
                }
            }
            if (!resolved)
            {
                if (!layout->failed)
                {
                    executable_script_fail(layout, EXECUTABLE_ERROR_UNDEFINED, symbol, 0, 0);
                }
                result = false;
            }
        }
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY)
    {
        uint64_t operand = 0;
        result = executable_script_eval(layout, expr->a, dot, depth + 1, &operand);
        if (result)
        {
            *out = expr->op == '-' ? 0 - operand : expr->op == '~' ? ~operand : operand == 0;
        }
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY)
    {
        uint64_t left = 0;
        result = executable_script_eval(layout, expr->a, dot, depth + 1, &left);
        if (result && expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LAND && left == 0)
        {
            *out = 0;
        }
        else if (result && expr->op == BUSTER_LINKER_SCRIPT_TOKEN_LOR && left != 0)
        {
            *out = 1;
        }
        else if (result)
        {
            uint64_t right = 0;
            result = executable_script_eval(layout, expr->b, dot, depth + 1, &right) && executable_script_apply(layout, expr->op, left, right, out);
        }
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
    {
        uint64_t condition = 0;
        result = executable_script_eval(layout, expr->a, dot, depth + 1, &condition);
        if (result)
        {
            result = executable_script_eval(layout, condition != 0 ? expr->b : expr->c, dot, depth + 1, out);
        }
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
    {
        result = executable_script_eval_call(layout, expr, dot, depth + 1, out);
    }
    else
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
        result = false;
    }
    return result;
}

static bool executable_script_append_section(ExecutableScriptLayout* layout, String8 name, const LinkerScriptSection* script,
                                             uint32_t* index)
{
    bool result = executable_script_reserve(layout, (void**)&layout->sections, &layout->section_count, &layout->section_capacity,
                                            sizeof(ExecutableScriptOutSection));
    if (result)
    {
        *index = layout->section_count;
        layout->sections[layout->section_count++] = (ExecutableScriptOutSection){
            .name = name,
            .script = script,
            .vma = UINT64_MAX,
            .lma = UINT64_MAX,
            .align = 1,
        };
    }
    return result;
}

static bool executable_script_append_piece(ExecutableScriptLayout* layout, ExecutableScriptOutSection* section, const ExecutableScriptPiece* piece)
{
    bool result = executable_script_reserve(layout, (void**)&section->pieces, &section->piece_count, &section->piece_capacity,
                                            sizeof(ExecutableScriptPiece));
    if (result)
    {
        section->pieces[section->piece_count++] = *piece;
    }
    return result;
}

// An atom class's output section flags (SHF_*), as the fixed layout's classes map to segments.
static uint64_t executable_script_class_flags(uint8_t atom_class)
{
    uint64_t result = 0;
    if (atom_class == BUSTER_LINK_CLASS_TEXT || atom_class == BUSTER_LINK_CLASS_INIT || atom_class == BUSTER_LINK_CLASS_FINI)
    {
        result = SHF_ALLOC | SHF_EXECINSTR;
    }
    else if (atom_class == BUSTER_LINK_CLASS_RODATA || atom_class == BUSTER_LINK_CLASS_STRINGS || atom_class == BUSTER_LINK_CLASS_EH_FRAME ||
             atom_class == BUSTER_LINK_CLASS_DATA_RELRO || atom_class == BUSTER_LINK_CLASS_EXCEPT_TABLE)
    {
        result = SHF_ALLOC;
    }
    else if (atom_class == BUSTER_LINK_CLASS_DATA || atom_class == BUSTER_LINK_CLASS_BSS || atom_class == BUSTER_LINK_CLASS_TDATA ||
             atom_class == BUSTER_LINK_CLASS_INIT_ARRAY || atom_class == BUSTER_LINK_CLASS_FINI_ARRAY || atom_class == BUSTER_LINK_CLASS_PREINIT_ARRAY)
    {
        result = SHF_ALLOC | SHF_WRITE;
    }
    else if (atom_class == BUSTER_LINK_CLASS_TBSS)
    {
        result = SHF_ALLOC | SHF_WRITE | SHF_TLS;
    }
    return result;
}

static bool executable_script_atom_nobits(const Link* link, AtomId atom)
{
    const uint8_t atom_class = link->atoms.class[atom];
    return atom_class == BUSTER_LINK_CLASS_BSS || atom_class == BUSTER_LINK_CLASS_TBSS;
}

typedef struct ExecutableScriptAtoms ExecutableScriptAtoms;
struct ExecutableScriptAtoms
{
    AtomId* atoms;
    uint32_t count;
    uint32_t capacity;
};

static bool executable_script_atoms_push(ExecutableScriptLayout* layout, ExecutableScriptAtoms* list, AtomId atom)
{
    bool result = executable_script_reserve(layout, (void**)&list->atoms, &list->count, &list->capacity, sizeof(AtomId));
    if (result)
    {
        list->atoms[list->count++] = atom;
    }
    return result;
}

static bool executable_script_atom_before(const ExecutableScriptLayout* layout, AtomId a, AtomId b, uint32_t sort)
{
    bool result = false;
    const Link* link = layout->link;
    if (sort == 3)
    {
        // Alignment descending, ties in input order, as GNU ld's sort leaves them.
        const uint32_t align_a = link->atoms.alignment_log2[a];
        const uint32_t align_b = link->atoms.alignment_log2[b];
        result = align_a != align_b ? align_a > align_b : a < b;
    }
    else
    {
        const String8 name_a = link->atoms.section[a];
        const String8 name_b = link->atoms.section[b];
        const uint64_t min_length = name_a.length < name_b.length ? name_a.length : name_b.length;
        const int compared = min_length != 0 ? memcmp(name_a.pointer, name_b.pointer, min_length) : 0;
        result = compared != 0 ? compared < 0 : name_a.length != name_b.length ? name_a.length < name_b.length : a < b;
    }
    return result;
}

// Insertion-sorts list[begin, end) by `sort` (1 name, 3 alignment): segments are one pattern's matches, in id order.
static void executable_script_atoms_sort(const ExecutableScriptLayout* layout, ExecutableScriptAtoms* list, uint32_t begin, uint32_t end, uint32_t sort)
{
    for (uint32_t i = begin + 1; i < end; i += 1)
    {
        const AtomId atom = list->atoms[i];
        uint32_t j = i;
        while (j > begin && executable_script_atom_before(layout, atom, list->atoms[j - 1], sort))
        {
            list->atoms[j] = list->atoms[j - 1];
            j -= 1;
        }
        list->atoms[j] = atom;
    }
}

// Appends the unplaced atoms matching each pattern of `content` in order (each pattern's group sorted as it
// asks), marking them `mark` (1 placed, 2 discarded) as appended so a later pattern cannot take them again.
static bool executable_script_collect(ExecutableScriptLayout* layout, const LinkerScriptContent* content, uint8_t mark, ExecutableScriptAtoms* out)
{
    bool result = !layout->failed;
    const Link* link = layout->link;
    for (uint32_t p = 0; result && p < content->pattern_count; p += 1)
    {
        const LinkerScriptPattern* pattern = &content->patterns[p];
        const uint32_t begin = out->count;
        for (AtomId atom = 1; result && atom < link->atoms.count; atom += 1)
        {
            const String8 section = link->atoms.section[atom];
            if (layout->placed[atom] == 0 && section.length != 0 && linker_script_glob(pattern->text, section))
            {
                result = executable_script_atoms_push(layout, out, atom);
                if (result)
                {
                    layout->placed[atom] = mark;
                }
            }
        }
        if (result && pattern->sort != 0)
        {
            executable_script_atoms_sort(layout, out, begin, out->count, pattern->sort);
        }
    }
    return result;
}

// One assignment evaluated at the layout's dot: the location counter's own, or a name's recorded value.
// Whether `expr` reads a symbol of an atom nothing has placed yet (placed[] 0; a discarded atom is 2 and
// never resolves): another pass, after the orphans, places it.
static bool executable_script_expr_pending(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr, uint32_t depth)
{
    bool result = false;
    if (expr != NULL && depth <= BUSTER_EXECUTABLE_SCRIPT_MAX_DEPTH && layout->placed != NULL)
    {
        if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_SYMBOL)
        {
            const SymbolId symbol = executable_script_find_symbol(layout->link, expr->name);
            uint64_t ignored = 0;
            if (symbol != 0 && layout->link->symbols.atom[symbol] != 0)
            {
                result = layout->placed[layout->link->symbols.atom[symbol]] == 0;
            }
            else if (executable_script_bound_awaited(layout, expr->name))
            {
                result = true;
            }
            else if (!executable_script_value_get(layout, expr->name, &ignored))
            {
                // A script-assigned name (setup_size, assigned below its PROVIDE in the same SECTIONS) that
                // no assignment has reached yet: its value, and an object symbol's, are not there to read.
                const LinkerScript* script = layout->options->script;
                for (uint32_t d = 0; !result && script != NULL && d < script->defined_count; d += 1)
                {
                    result = script->defined[d].length == expr->name.length &&
                             (expr->name.length == 0 || memcmp(script->defined[d].pointer, expr->name.pointer, expr->name.length) == 0);
                }
                for (uint32_t d = 0; !result && script != NULL && d < script->provided_count; d += 1)
                {
                    result = script->provided[d].length == expr->name.length &&
                             (expr->name.length == 0 || memcmp(script->provided[d].pointer, expr->name.pointer, expr->name.length) == 0);
                }
            }
        }
        else
        {
            result = executable_script_expr_pending(layout, expr->a, depth + 1) || executable_script_expr_pending(layout, expr->b, depth + 1) ||
                     executable_script_expr_pending(layout, expr->c, depth + 1);
        }
    }
    return result;
}

// Defers one assignment, assert or PROVIDE (kind 1, 2 or 3) whose expression is pending to the after-orphans list.
static bool executable_script_defer_late(ExecutableScriptLayout* layout, uint8_t kind, String8 name, bool plus, const LinkerScriptExpr* expr)
{
    bool result = executable_script_reserve(layout, (void**)&layout->late, &layout->late_count, &layout->late_capacity, sizeof(ExecutableScriptDeferred));
    if (result)
    {
        layout->late[layout->late_count++] = (ExecutableScriptDeferred){ .kind = kind, .name = name, .plus = plus, .expr = expr, .dot = layout->dot };
    }
    return result;
}

static bool executable_script_assign(ExecutableScriptLayout* layout, String8 name, bool plus, const LinkerScriptExpr* expr)
{
    bool result = false;
    uint64_t value = 0;
    if (!layout->late_flushing && !linker_script_name_is(name, ".") && executable_script_expr_pending(layout, expr, 0))
    {
        result = executable_script_defer_late(layout, 1, name, plus, expr);
    }
    else if (executable_script_eval(layout, expr, layout->dot, 0, &value))
    {
        if (linker_script_name_is(name, "."))
        {
            layout->dot = plus ? layout->dot + value : value;
            result = true;
        }
        else if (plus)
        {
            uint64_t old = 0;
            if (!executable_script_value_get(layout, name, &old))
            {
                const SymbolId symbol = executable_script_find_symbol(layout->link, name);
                result = symbol != 0 && executable_script_symbol_value(layout, symbol, &old);
            }
            else
            {
                result = true;
            }
            result = result && executable_script_value_set(layout, name, old + value);
        }
        else
        {
            result = executable_script_value_set(layout, name, value);
        }
    }
    return result;
}

// One PROVIDE: recorded only where nothing defines the name yet (an object definition wins, as GNU ld).
static bool executable_script_provide(ExecutableScriptLayout* layout, String8 name, const LinkerScriptExpr* expr)
{
    bool result = true;
    uint64_t existing = 0;
    if (!executable_script_value_get(layout, name, &existing))
    {
        const SymbolId symbol = executable_script_find_symbol(layout->link, name);
        // An unreferenced PROVIDE defines nothing and its expression is not evaluated, as GNU ld leaves it. An absolute
        // symbol is a definition, of 0 too: the conversion leaves the names that are the PROVIDE's undefined.
        const bool defined = symbol == 0 || layout->link->symbols.atom[symbol] != 0 || layout->link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE;
        if (!defined && !layout->late_flushing && executable_script_expr_pending(layout, expr, 0))
        {
            result = executable_script_defer_late(layout, 3, name, false, expr);
        }
        else if (!defined)
        {
            uint64_t value = 0;
            result = executable_script_eval(layout, expr, layout->dot, 0, &value) && executable_script_value_set(layout, name, value);
        }
    }
    return result;
}

static bool executable_script_assert(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr)
{
    bool result = false;
    uint64_t condition = 0;
    if (!layout->late_flushing && executable_script_expr_pending(layout, expr, 0))
    {
        result = executable_script_defer_late(layout, 2, (String8){ 0 }, false, expr);
    }
    else if (executable_script_eval(layout, expr, layout->dot, 0, &condition))
    {
        result = condition != 0;
        if (!result)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        }
    }
    return result;
}

// One section command laid out into its pre-registered slot `index`: inputs collected first (for the section's
// alignment), then contents walked at the location counter. A /DISCARD/ command only marks its inputs.
// A shared image's generated section's size by name (0 where the name is none of them), as
// executable_script_tables sizes them and executable_script_dynamic_fill fills them: dynsym and its
// strings, the hash tables the style asks for, the version tables, and .dynamic itself.
static uint64_t executable_script_dyn_size(const ExecutableScriptLayout* layout, String8 name)
{
    uint64_t result = 0;
    const ExecutableDynamic* shared = layout->options->dynamic;
    if (shared != NULL && shared->shared)
    {
        const Link* link = layout->link;
        const uint64_t exports = shared->export_count;
        const bool sysv_hash = layout->options->hash_style == 1 || layout->options->hash_style == 2;
        const bool gnu_hash = layout->options->hash_style != 1;
        if (name.length == 7 && memcmp(name.pointer, ".dynsym", 7) == 0)
        {
            result = (1 + exports) * (layout->options->elf32 ? sizeof(Elf32_Sym) : sizeof(Elf64_Sym));
        }
        else if (name.length == 7 && memcmp(name.pointer, ".dynstr", 7) == 0)
        {
            result = 1 + (shared->soname.length != 0 ? shared->soname.length + 1 : 0);
            for (uint32_t e = 0; e < exports; e += 1)
            {
                result += link->names.length[link->symbols.name[shared->exports[e]]] + 1;
            }
            for (uint32_t d = 0; d < shared->version_def_count; d += 1)
            {
                result += shared->version_defs[d].name.length + 1 +
                          (shared->version_defs[d].parent.length != 0 ? shared->version_defs[d].parent.length + 1 : 0);
            }
        }
        else if (sysv_hash && name.length == 5 && memcmp(name.pointer, ".hash", 5) == 0)
        {
            result = (2ull + (exports / 2 + 1) + 1 + exports) * 4;
        }
        else if (gnu_hash && name.length == 9 && memcmp(name.pointer, ".gnu.hash", 9) == 0)
        {
            uint64_t words = 1;
            while (exports != 0 && words <= exports * 12 / 64)
            {
                words *= 2;
            }
            result = 16 + (layout->options->elf32 ? 4 : 8) * words + 4ull * executable_gnu_hash_buckets(exports) + 4 * exports;
        }
        else if (shared->version_def_count != 0 && name.length == 12 && memcmp(name.pointer, ".gnu.version", 12) == 0)
        {
            result = (1 + exports) * 2;
        }
        else if (shared->version_def_count != 0 && name.length == 14 && memcmp(name.pointer, ".gnu.version_d", 14) == 0)
        {
            uint64_t auxiliaries = 0;
            for (uint32_t d = 0; d < shared->version_def_count; d += 1)
            {
                auxiliaries += 1 + (shared->version_defs[d].parent.length != 0 ? 1 : 0);
            }
            result = (uint64_t)shared->version_def_count * sizeof(Elf64_Verdef) + auxiliaries * sizeof(Elf64_Verdaux);
        }
        else if (name.length == 8 && memcmp(name.pointer, ".dynamic", 8) == 0)
        {
            uint32_t entries = 1 + 4;
            entries += shared->soname.length != 0 ? 1 : 0;
            entries += shared->symbolic == 3 ? 2 : 0;
            entries += shared->flags_1 != 0 ? 1 : 0;
            entries += sysv_hash ? 1 : 0;
            entries += gnu_hash ? 1 : 0;
            entries += shared->version_def_count != 0 ? 3 : 0;
            result = (uint64_t)entries * (layout->options->elf32 ? sizeof(Elf32_Dyn) : sizeof(Elf64_Dyn));
        }
    }
    return result;
}

// .eh_frame_hdr's FDE count over the link's EH_FRAME atoms, before the walk sizes its section: the walk
// advances the dot by it, the fill writes that many entries (fewer if the script discards some atoms).
static uint32_t executable_script_eh_frame_hdr_count(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    uint32_t result = 0;
    ExecutableCieCache cache = { 0 };
    for (AtomId atom = 1; result != UINT32_MAX && atom < link->atoms.count; atom += 1)
    {
        if (link->atoms.class[atom] != BUSTER_LINK_CLASS_EH_FRAME)
        {
            continue;
        }
        uint8_t* marks = arena_push(layout->arena, (uint64_t)link->atoms.fixup_count[atom] + 1, 1);
        bool plain = false;
        const uint32_t count = marks != NULL ? executable_eh_frame(link, atom, marks, &plain, &cache) : UINT32_MAX;
        if (count == UINT32_MAX)
        {
            executable_script_fail(layout, marks == NULL || cache.out_of_memory ? EXECUTABLE_ERROR_MEMORY : EXECUTABLE_ERROR_UNWIND, 0, 0, atom);
            result = UINT32_MAX;
        }
        else
        {
            result += count;
        }
    }
    return result;
}

// .eh_frame_hdr's FDE count, counted once (false on an atom whose records the header can't index).
static bool executable_script_eh_frame_hdr_counted(ExecutableScriptLayout* layout)
{
    if (!layout->eh_frame_hdr_counted)
    {
        layout->eh_frame_hdr_counted = true;
        layout->eh_frame_hdr_count = executable_script_eh_frame_hdr_count(layout);
    }
    return layout->eh_frame_hdr_count != UINT32_MAX;
}

// The build-id note: its header, "GNU" and the digest.
#define BUSTER_EXECUTABLE_SCRIPT_NOTE_BYTES (sizeof(Elf64_Nhdr) + 4 + BUSTER_EXECUTABLE_BUILD_ID_BYTES)

// The script's first PT_NOTE program header, which the build-id note goes to, or null for no such header or no note.
static const LinkerScriptPhdr* executable_script_note_phdr(const ExecutableScriptLayout* layout)
{
    const LinkerScript* script = layout->options->script;
    const LinkerScriptPhdr* result = NULL;
    for (uint32_t i = 0; layout->options->build_id_style != BUSTER_EXECUTABLE_BUILD_ID_NONE && result == NULL && i < script->phdr_count; i += 1)
    {
        result = script->phdrs[i].type == PT_NOTE ? &script->phdrs[i] : NULL;
    }
    return result;
}

// Whether `section`'s own :phdr list names `phdr`.
static bool executable_script_lists_phdr(const LinkerScriptSection* section, const LinkerScriptPhdr* phdr)
{
    bool result = false;
    for (uint32_t p = 0; phdr != NULL && !result && p < section->phdr_count; p += 1)
    {
        const String8 name = section->phdrs[p];
        result = name.length == phdr->name.length && (name.length == 0 || memcmp(name.pointer, phdr->name.pointer, name.length) == 0);
    }
    return result;
}

static bool executable_script_name_is_eh_frame_hdr(String8 name)
{
    return name.length == 13 && memcmp(name.pointer, ".eh_frame_hdr", 13) == 0;
}

static bool executable_script_name_is_eh_frame(String8 name)
{
    return name.length == 9 && memcmp(name.pointer, ".eh_frame", 9) == 0;
}

// The .eh_frame_hdr the script doesn't name, synthesized in slot `index` at the dot right after an .eh_frame output
// section (#5201): GNU ld adds it as an orphan where --eh-frame-hdr finds that section holding records, 4-aligned,
// and none where the section is empty (then the slot stays empty and the fill is off).
static bool executable_script_eh_frame_hdr_place(ExecutableScriptLayout* layout, uint32_t index, bool present)
{
    bool result = !layout->failed;
    ExecutableScriptOutSection* out = &layout->sections[index];
    uint64_t vma = layout->dot;
    if (result && present && layout->eh_frame_hdr_count != 0)
    {
        result = executable_script_align_up(vma, 4, &vma);
        if (result)
        {
            out->vma = vma;
            out->lma = vma - layout->last_delta;
            out->align = 4;
            out->size = BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES + 8 * (uint64_t)layout->eh_frame_hdr_count;
            out->type = SHT_PROGBITS;
            out->flags = SHF_ALLOC;
            out->alloc = true;
            out->generated = true;
            layout->dot = vma + out->size;
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        }
    }
    else if (result)
    {
        out->vma = vma;
        out->lma = vma - layout->last_delta;
        out->type = SHT_PROGBITS;
        layout->eh_frame_hdr_count = 0;
    }
    return result && !layout->failed;
}

// One debug relocation's symbol value in a scripted layout, as executable_debug_symbol_value gives it in
// the fixed one (whose atom addresses are image-relative; here they are the absolute VMAs assigned).
static bool executable_script_debug_symbol(ExecutableScriptLayout* layout, SymbolId symbol, uint8_t kind, uint32_t section, int64_t addend,
                                           uint64_t* value)
{
    const Link* link = layout->link;
    bool valid = kind <= BUSTER_EXECUTABLE_DEBUG_DTPOFF64 && symbol < link->symbols.count;
    const AtomId atom = valid && symbol != 0 ? link->symbols.atom[symbol] : 0;
    const bool tls = atom != 0 && link_class_is_tls(link->atoms.class[atom]);
    const bool module_offset = kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 || kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    const bool wide = kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64;
    uint64_t result = 0;
    if (valid && symbol == 0)
    {
        result = executable_debug_tombstone(section, kind);
    }
    else if (valid && module_offset)
    {
        valid = tls || (atom == 0 && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE);
        if (tls)
        {
            uint64_t address = 0;
            uint64_t tls_base = 0;
            bool placed = executable_script_symbol_value(layout, symbol, &address);
            for (uint32_t seg = 0; placed && seg < layout->segment_count; seg += 1)
            {
                if (layout->segments[seg].type == PT_TLS)
                {
                    tls_base = layout->segments[seg].vaddr;
                    break;
                }
            }
            valid = placed;
            result = (address - tls_base) + (uint64_t)addend;
        }
        else
        {
            result = (uint64_t)addend;
        }
    }
    else if (valid)
    {
        valid = executable_script_symbol_value(layout, symbol, &result);
        result += (uint64_t)addend;
    }
    const bool fits = kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 ? result + UINT64_C(0x80000000) <= UINT32_MAX : result <= UINT32_MAX;
    *value = result;
    return valid && (wide || fits);
}

// The DWARF sections' fill, after the tables: each kind's parts concatenated with their relocations resolved
// by their meanings, as the fixed writer's lanes do (executable_debug_apply), here one relocation at a time
// against the scripted layout's addresses.
static bool executable_script_debug_fill(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    const ExecutableDebugSections* debug = layout->options->debug_sections;
    const bool active = debug != NULL;
    bool result = !layout->failed;
    if (active && layout->dyn_entries == NULL && result)
    {
        layout->dyn_entries = arena_push(layout->arena, sizeof(uint8_t*) * layout->section_count, 8);
        if (layout->dyn_entries == NULL)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        result = layout->dyn_entries != NULL;
        if (result)
        {
            memset(layout->dyn_entries, 0, sizeof(uint8_t*) * layout->section_count);
        }
    }
    for (uint32_t kind = 0; active && result && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
    {
        const uint32_t slot = layout->debug_slots[kind];
        if (slot == 0)
        {
            continue;
        }
        uint8_t* buffer = arena_push(layout->arena, layout->sections[slot].size, 8);
        if (buffer == NULL)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
        result = buffer != NULL;
        if (result)
        {
            memset(buffer, 0, layout->sections[slot].size);
            for (uint32_t part_at = debug->part_begin[kind]; result && part_at < debug->part_begin[kind + 1]; part_at += 1)
            {
                const ExecutableDebugPart* part = &debug->parts[part_at];
                if (part->bytes != NULL && part->size != 0)
                {
                    memcpy(buffer + part->offset, part->bytes, (size_t)part->size);
                }
                for (uint64_t r = 0; result && r < part->relocation_count; r += 1)
                {
                    Elf64_Rela relocation;
                    memcpy(&relocation, part->relocations + r * sizeof(Elf64_Rela), sizeof(relocation));
                    const uint32_t type = ELF64_R_TYPE(relocation.r_info);
                    const uint64_t index = ELF64_R_SYM(relocation.r_info);
                    const uint8_t debug_kind = type == R_X86_64_64 ? BUSTER_EXECUTABLE_DEBUG_ABS64
                                               : type == R_X86_64_32
                                                   ? BUSTER_EXECUTABLE_DEBUG_ABS32
                                                   : type == R_X86_64_DTPOFF32
                                                       ? BUSTER_EXECUTABLE_DEBUG_DTPOFF32
                                                       : type == R_X86_64_DTPOFF64 ? BUSTER_EXECUTABLE_DEBUG_DTPOFF64 : BUSTER_EXECUTABLE_DEBUG_KINDS;
                    const uint64_t width = debug_kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || debug_kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF64 ? 8 : 4;
                    bool valid = debug_kind <= BUSTER_EXECUTABLE_DEBUG_DTPOFF64 && relocation.r_offset <= part->size && width <= part->size - relocation.r_offset &&
                                 (index == 0 || index < part->meaning_count);
                    const uint64_t meaning = valid && index != 0 ? part->meanings[index] : 0;
                    const uint64_t meaning_class = meaning >> BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT;
                    const uint64_t held = meaning & BUSTER_EXECUTABLE_DEBUG_VALUE_MASK;
                    uint64_t value = 0;
                    SymbolId symbol = 0;
                    if (valid && (index == 0 || meaning_class == BUSTER_EXECUTABLE_DEBUG_PLACE))
                    {
                        value = held + (uint64_t)relocation.r_addend;
                        valid = width == 8 || (debug_kind == BUSTER_EXECUTABLE_DEBUG_DTPOFF32 ? value + UINT64_C(0x80000000) <= UINT32_MAX : value <= UINT32_MAX);
                    }
                    else if (valid && meaning_class == BUSTER_EXECUTABLE_DEBUG_SYMBOL)
                    {
                        symbol = held < link->symbols.count ? (SymbolId)held : 0;
                        valid = held < link->symbols.count &&
                                executable_script_debug_symbol(layout, (SymbolId)held, debug_kind, EXECUTABLE_SECTION_DEBUG_INFO + kind,
                                                               relocation.r_addend, &value);
                    }
                    else if (valid && meaning_class == BUSTER_EXECUTABLE_DEBUG_STRING)
                    {
                        const bool own = (held & BUSTER_EXECUTABLE_DEBUG_STRING_OWN) != 0;
                        const uint64_t map = (held & ~BUSTER_EXECUTABLE_DEBUG_STRING_OWN) >> BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
                        const uint64_t at = (held & UINT32_MAX) + (own ? 0 : (uint64_t)relocation.r_addend);
                        valid = (debug_kind == BUSTER_EXECUTABLE_DEBUG_ABS64 || debug_kind == BUSTER_EXECUTABLE_DEBUG_ABS32) && map < debug->string_count &&
                                executable_debug_string_place(&debug->strings[map], at, &value);
                        value += own ? (uint64_t)relocation.r_addend : 0;
                        valid = valid && (width == 8 || value <= UINT32_MAX);
                    }
                    else if (valid)
                    {
                        value = executable_debug_tombstone(EXECUTABLE_SECTION_DEBUG_INFO + kind, debug_kind);
                    }
                    if (!valid)
                    {
                        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, symbol, 0, 0);
                        result = false;
                    }
                    else
                    {
                        memcpy(buffer + part->offset + relocation.r_offset, &value, (size_t)width);
                    }
                }
            }
            layout->dyn_entries[slot] = buffer;
        }
    }
    return result && !layout->failed;
}

// The references executable_eh_frame_entries_from reads for the placed EH_FRAME atoms' fixup targets in a scripted layout,
// whose addresses are absolute and 64-bit (link->symbols.reference is the fixed layout's): each target's address less
// `base`, 2^31 below the header's, so a target within int32 of the header has a 32-bit reference and the header's is
// 2^31. Null if a target is farther (the atom's link fails, as the fixed layout refuses it) or the arena is full. A
// target in a section the script discards reads as address 0.
static uint32_t* executable_script_eh_frame_references(ExecutableScriptLayout* layout, uint64_t base)
{
    const Link* link = layout->link;
    uint32_t* result = arena_push(layout->arena, sizeof(uint32_t) * (link->symbols.count != 0 ? link->symbols.count : 1), 4);
    if (result == NULL)
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
    }
    else
    {
        memset(result, 0, sizeof(uint32_t) * (link->symbols.count != 0 ? link->symbols.count : 1));
    }
    for (AtomId atom = 1; result != NULL && atom < link->atoms.count; atom += 1)
    {
        if (link->atoms.class[atom] != BUSTER_LINK_CLASS_EH_FRAME || layout->placed[atom] != 1)
        {
            continue;
        }
        const FixupId first = link->atoms.fixup_begin[atom];
        for (uint32_t f = 0; result != NULL && f < link->atoms.fixup_count[atom]; f += 1)
        {
            const SymbolId target = link->fixups.target[first + f];
            const AtomId target_atom = link->symbols.atom[target];
            uint64_t value = 0;
            const bool known = target == 0 || (target_atom != 0 && layout->placed[target_atom] != 1) || executable_script_symbol_value(layout, target, &value);
            const uint64_t reference = value - base;
            if (!known)
            {
                // executable_script_symbol_value failed the layout.
                result = NULL;
            }
            else if (reference > UINT32_MAX)
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_UNWIND, target, first + f, atom);
                result = NULL;
            }
            else
            {
                result[target] = (uint32_t)reference;
            }
        }
    }
    return result;
}

// .eh_frame_hdr's fill, after the tables: entries from the placed EH_FRAME atoms (their FDEs' pc_begins
// and addresses by executable_eh_frame_entries), sorted, the header pointing at .eh_frame.
static bool executable_script_eh_frame_hdr_fill_active(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    bool result = true;
    const uint32_t slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".eh_frame_hdr", .length = 13 });
    result = slot != UINT32_MAX && layout->sections[slot].vma != UINT64_MAX;
    const uint64_t base = result ? layout->sections[slot].vma - 0x80000000ull : 0;
    const uint32_t* references = result ? executable_script_eh_frame_references(layout, base) : NULL;
    result = result && references != NULL;
    uint8_t* bytes = 0;
    if (result)
    {
        if (layout->dyn_entries == NULL)
        {
            layout->dyn_entries = arena_push(layout->arena, sizeof(uint8_t*) * layout->section_count, 8);
            result = layout->dyn_entries != NULL;
            if (result)
            {
                memset(layout->dyn_entries, 0, sizeof(uint8_t*) * layout->section_count);
            }
        }
        bytes = result ? arena_push(layout->arena, layout->sections[slot].size, 8) : 0;
        result = bytes != NULL;
    }
    uint64_t written = 0;
    if (result)
    {
        memset(bytes, 0, layout->sections[slot].size);
        ExecutableCieCache cache = { 0 };
        int32_t* table = (int32_t*)(bytes + BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES);
        for (AtomId atom = 1; result && atom < link->atoms.count; atom += 1)
        {
            if (link->atoms.class[atom] != BUSTER_LINK_CLASS_EH_FRAME || layout->placed[atom] != 1)
            {
                continue;
            }
            uint8_t* marks = arena_push(layout->arena, (uint64_t)link->atoms.fixup_count[atom] + 1, 1);
            bool plain = false;
            const uint32_t count = marks != NULL ? executable_eh_frame(link, atom, marks, &plain, &cache) : UINT32_MAX;
            result = count != UINT32_MAX;
            if (!result)
            {
                executable_script_fail(layout, marks == NULL || cache.out_of_memory ? EXECUTABLE_ERROR_MEMORY : EXECUTABLE_ERROR_UNWIND, 0, 0, atom);
            }
            if (result && count != 0)
            {
                result = executable_eh_frame_entries_from(link, references, link->atoms.fixup_begin[atom], link->atoms.fixup_count[atom], count, plain ? NULL : marks,
                                                          table + 2 * written, 0x80000000ull, link->atoms.address[atom] - base);
                written += count;
            }
        }
        if (result)
        {
            uint64_t eh_frame = layout->sections[slot].vma;
            for (uint32_t s = 0; s < layout->section_count; s += 1)
            {
                const ExecutableScriptOutSection* section = &layout->sections[s];
                if (section->name.length == 9 && memcmp(section->name.pointer, ".eh_frame", 9) == 0 && section->vma != UINT64_MAX)
                {
                    eh_frame = section->vma;
                    break;
                }
            }
            const int32_t pointer = (int32_t)(eh_frame - (layout->sections[slot].vma + 4));
            const uint32_t count = (uint32_t)written;
            bytes[0] = 1;
            bytes[1] = BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA4;
            bytes[2] = BUSTER_EXECUTABLE_EH_PE_UDATA4;
            bytes[3] = BUSTER_EXECUTABLE_EH_PE_DATAREL_SDATA4;
            memcpy(bytes + 4, &pointer, sizeof(pointer));
            memcpy(bytes + 8, &count, sizeof(count));
            bool in_order = true;
            result = executable_eh_frame_sort(bytes, written, layout->arena, &in_order);
            layout->dyn_entries[slot] = bytes;
        }
    }
    return result && !layout->failed;
}

// The .eh_frame_hdr fill, where the link has one to write; otherwise only the layout's state.
static bool executable_script_eh_frame_hdr_fill(ExecutableScriptLayout* layout)
{
    bool result = !layout->failed;
    if (!layout->failed && !layout->options->no_eh_frame_hdr && layout->eh_frame_hdr_count != 0)
    {
        result = executable_script_eh_frame_hdr_fill_active(layout);
    }
    return result;
}

static bool executable_script_section_emitted(const ExecutableScriptOutSection* section)
{
    return !section->discarded && (section->size != 0 || section->piece_count != 0 || section->generated);
}

// Whether an input section of the output section's own name is in it, for its bounds (executable_script_bounds).
static bool executable_script_holds_its_name(const ExecutableScriptLayout* layout, const ExecutableScriptOutSection* section)
{
    bool result = false;
    for (uint32_t p = 0; !result && p < section->piece_count; p += 1)
    {
        const String8 input = section->pieces[p].is_data ? (String8){ 0 } : layout->link->atoms.section[section->pieces[p].atom];
        result = input.length != 0 && input.length == section->name.length && memcmp(input.pointer, section->name.pointer, input.length) == 0;
    }
    return result;
}

// The section type of an atom, by its class where that has none in the file.
static uint32_t executable_script_atom_type(const Link* link, AtomId atom)
{
    const uint32_t named = link->atoms.type[atom] != 0 ? link->atoms.type[atom] : SHT_PROGBITS;
    return executable_script_atom_nobits(link, atom) ? SHT_NOBITS : named;
}

// Whether the orphans `name` go into the script's section of that name, as GNU ld decides it: into one that has nothing
// yet, but not into one of data statements alone (`data`), nor into one whose first input, `first`, has another type or
// isn't loaded where they are. So NOBITS and PROGBITS aren't mixed, and (NOLOAD) drops no contents. All of them or none:
// the section with the inputs of its name is the one that has the bounds (executable_script_bounds).
static bool executable_script_orphans_fit(const ExecutableScriptLayout* layout, String8 name, AtomId first, bool data, bool noload)
{
    const Link* link = layout->link;
    bool result = first == 0 ? !data : !noload;
    for (AtomId atom = 1; first != 0 && result && atom < link->atoms.count; atom += 1)
    {
        const String8 section = link->atoms.section[atom];
        if (layout->placed[atom] == 0 && section.length == name.length && memcmp(section.pointer, name.pointer, name.length) == 0)
        {
            const uint64_t alloc = executable_script_class_flags(link->atoms.class[atom]) ^ executable_script_class_flags(link->atoms.class[first]);
            result = executable_script_atom_type(link, atom) == executable_script_atom_type(link, first) && (alloc & SHF_ALLOC) == 0;
        }
    }
    return result;
}

// `section` with an input description of its own name after its contents, for the orphans of that name (`.foo : {
// *(.bar) }` and inputs `.foo`), which GNU ld and lld place there; `section` itself where a pattern of the script
// matches the name, or --orphan-handling=error refuses orphans; or null without memory.
static const LinkerScriptSection* executable_script_with_orphans(ExecutableScriptLayout* layout, const LinkerScriptSection* section)
{
    const LinkerScriptSection* result = section;
    const String8 name = section->name;
    bool takes = layout->options->orphan_handling != 2 && !linker_script_name_is(name, "/DISCARD/") && !linker_script_matches_name(layout->options->script, name);
    for (uint32_t i = 0; takes && i < name.length; i += 1)
    {
        // A pattern of the name matches the name alone.
        takes = name.pointer[i] != '*' && name.pointer[i] != '?' && name.pointer[i] != '[' && name.pointer[i] != '\\';
    }
    if (takes)
    {
        LinkerScriptSection* copy = arena_push(layout->arena, sizeof(LinkerScriptSection), 8);
        LinkerScriptContent* contents = arena_push(layout->arena, sizeof(LinkerScriptContent) * ((uint64_t)section->content_count + 1), 8);
        LinkerScriptPattern* pattern = arena_push(layout->arena, sizeof(LinkerScriptPattern), 8);
        result = NULL;
        if (copy != NULL && contents != NULL && pattern != NULL)
        {
            if (section->content_count != 0)
            {
                memcpy(contents, section->contents, sizeof(LinkerScriptContent) * (uint64_t)section->content_count);
            }
            *pattern = (LinkerScriptPattern){ .text = name };
            contents[section->content_count] = (LinkerScriptContent){
                .kind = BUSTER_LINKER_SCRIPT_CONTENT_INPUT,
                .patterns = pattern,
                .pattern_count = 1,
            };
            *copy = *section;
            copy->contents = contents;
            copy->content_count = section->content_count + 1;
            result = copy;
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
    }
    return result;
}

static bool executable_script_place_section(ExecutableScriptLayout* layout, uint32_t index, const LinkerScriptSection* script_section)
{
    const LinkerScriptSection* section = executable_script_with_orphans(layout, script_section);
    bool result = section != NULL && !layout->failed;
    ExecutableScriptOutSection* out = &layout->sections[index];
    const Link* link = layout->link;
    if (linker_script_name_is(out->name, "/DISCARD/"))
    {
        out->discarded = true;
        ExecutableScriptAtoms discarded = { 0 };
        for (uint32_t i = 0; result && i < section->content_count; i += 1)
        {
            if (section->contents[i].kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
            {
                result = executable_script_collect(layout, &section->contents[i], 2, &discarded);
            }
        }
    }
    else
    {
        const uint64_t incoming_dot = layout->dot;
        ExecutableScriptAtoms* lists = arena_push(layout->arena, sizeof(ExecutableScriptAtoms) * (section->content_count != 0 ? section->content_count : 1), 8);
        result = lists != NULL;
        if (result)
        {
            memset(lists, 0, sizeof(ExecutableScriptAtoms) * (section->content_count != 0 ? section->content_count : 1));
        }
        uint64_t max_align = 1;
        uint64_t flags = 0;
        bool any_progbits = false;
        bool has_data = false;
        bool uniform = true;
        bool seen_atom = false;
        AtomId first_atom = 0;
        uint32_t uniform_type = SHT_PROGBITS;
        uint64_t uniform_entsize = 0;
        for (uint32_t i = 0; result && i < section->content_count; i += 1)
        {
            const LinkerScriptContent* content = &section->contents[i];
            const bool orphans = section != script_section && i + 1 == section->content_count;
            if (orphans && !executable_script_orphans_fit(layout, out->name, first_atom, has_data, section->noload))
            {
                // They stay orphans, in an output section of their own.
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
            {
                result = executable_script_collect(layout, content, 1, &lists[i]);
                first_atom = first_atom == 0 && lists[i].count != 0 ? lists[i].atoms[0] : first_atom;
                for (uint32_t a = 0; result && a < lists[i].count; a += 1)
                {
                    const AtomId atom = lists[i].atoms[a];
                    const uint64_t alignment = 1ull << link->atoms.alignment_log2[atom];
                    max_align = alignment > max_align ? alignment : max_align;
                    flags |= link->atoms.flags[atom] != 0 ? link->atoms.flags[atom] : executable_script_class_flags(link->atoms.class[atom]);
                    if ((executable_script_class_flags(link->atoms.class[atom]) & SHF_ALLOC) != 0)
                    {
                        flags |= SHF_ALLOC;
                    }
                    any_progbits = any_progbits || !executable_script_atom_nobits(link, atom);
                    const uint32_t atom_type = link->atoms.type[atom] != 0 ? link->atoms.type[atom] : SHT_PROGBITS;
                    if (!seen_atom)
                    {
                        uniform_type = atom_type;
                        uniform_entsize = link->atoms.entsize[atom];
                        seen_atom = true;
                    }
                    else if (atom_type != uniform_type || link->atoms.entsize[atom] != uniform_entsize)
                    {
                        uniform = false;
                    }
                }
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_DATA)
            {
                any_progbits = true;
                has_data = true;
            }
        }
        if (!layout->options->no_eh_frame_hdr && layout->eh_frame_hdr_count != 0 && executable_script_name_is_eh_frame_hdr(out->name))
        {
            // The synthesized header's fields are 4-byte words, as GNU ld aligns the section.
            max_align = max_align > 4 ? max_align : 4;
        }
        uint64_t vma = layout->dot;
        if (result && section->address != NULL)
        {
            result = executable_script_eval(layout, section->address, layout->dot, 0, &vma);
        }
        uint64_t section_align = max_align;
        if (result && section->align != NULL)
        {
            uint64_t wanted = 0;
            result = executable_script_eval(layout, section->align, vma, 0, &wanted);
            section_align = wanted > section_align ? wanted : section_align;
            result = result && executable_script_align_up(vma, wanted, &vma);
        }
        if (result && section->address == NULL)
        {
            result = executable_script_align_up(vma, max_align, &vma);
            if (!result)
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            }
        }
        out->vma = vma;
        out->align = section_align;
        uint64_t lma = vma;
        if (result && section->at != NULL)
        {
            result = executable_script_eval(layout, section->at, vma, 0, &lma);
        }
        else if (result)
        {
            lma = vma - layout->last_delta;
        }
        if (result && section->at != NULL)
        {
            layout->last_delta = vma - lma;
        }
        out->lma = lma;
        layout->dot = vma;
        uint64_t fill = 0;
        if (result && section->fill != NULL)
        {
            result = executable_script_eval(layout, section->fill, vma, 0, &fill);
        }
        for (uint32_t i = 0; result && i < section->content_count; i += 1)
        {
            const LinkerScriptContent* content = &section->contents[i];
            if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN)
            {
                result = executable_script_assign(layout, content->name, content->plus, content->expr);
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE)
            {
                result = content->conditional ? executable_script_provide(layout, content->name, content->expr) :
                                                executable_script_assign(layout, content->name, false, content->expr);
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_INPUT)
            {
                for (uint32_t a = 0; result && a < lists[i].count; a += 1)
                {
                    const AtomId atom = lists[i].atoms[a];
                    uint64_t aligned = layout->dot;
                    result = executable_script_align_up(aligned, 1ull << link->atoms.alignment_log2[atom], &aligned);
                    if (result)
                    {
                        link->atoms.address[atom] = aligned;
                        const ExecutableScriptPiece piece = {
                            .offset = aligned - vma,
                            .size = link->atoms.size[atom],
                            .fill = fill,
                            .atom = atom,
                        };
                        result = executable_script_append_piece(layout, out, &piece);
                        layout->dot = aligned + link->atoms.size[atom];
                    }
                    else
                    {
                        executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, atom);
                    }
                }
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_DATA)
            {
                uint64_t value = 0;
                result = executable_script_eval(layout, content->expr, layout->dot, 0, &value);
                if (result)
                {
                    const ExecutableScriptPiece piece = {
                        .offset = layout->dot - vma,
                        .size = content->data_size,
                        .data = value,
                        .fill = fill,
                        .is_data = true,
                    };
                    result = executable_script_append_piece(layout, out, &piece);
                    layout->dot += content->data_size;
                }
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_FILL)
            {
                result = executable_script_eval(layout, content->expr, layout->dot, 0, &fill);
            }
            else if (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSERT)
            {
                result = executable_script_assert(layout, content->expr);
            }
        }
        if (result)
        {
            // A generated dynamic section's bytes are not pieces: its size (known before the walk's dot moves
            // past it, and written again by the tables) advances the dot here, as its contents will occupy.
            uint64_t generated = executable_script_dyn_size(layout, out->name);
            if (generated == 0 && !layout->options->no_eh_frame_hdr && layout->eh_frame_hdr_count != 0 && out->name.length == 13 &&
                memcmp(out->name.pointer, ".eh_frame_hdr", 13) == 0)
            {
                generated = BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES + 8 * (uint64_t)layout->eh_frame_hdr_count;
            }
            if (generated != 0)
            {
                out->generated = true;
                layout->dot += generated;
            }
            // The build-id note ends the first section of the PT_NOTE that has contents, laid out with it: what follows
            // starts after the note.
            if (!layout->build_id_noted && (out->piece_count != 0 || layout->dot != vma) && executable_script_lists_phdr(section, executable_script_note_phdr(layout)))
            {
                result = executable_script_align_up(layout->dot, 4, &layout->dot);
                layout->dot += BUSTER_EXECUTABLE_SCRIPT_NOTE_BYTES;
                out->build_id_note = true;
                layout->build_id_noted = true;
            }
        }
        if (result)
        {
            out->size = layout->dot - vma;
            out->flags = out->piece_count != 0 ? flags | (has_data ? SHF_ALLOC : 0) : (section->address != NULL && vma == 0 ? 0 : SHF_ALLOC);
            out->alloc = out->piece_count != 0 ? (flags & SHF_ALLOC) != 0 || has_data
                                               : section->address == NULL || vma != 0;
            if (section->info)
            {
                // (INFO): the inputs' type without the allocatable flag, as GNU ld marks it (its .modinfo is PROGBITS).
                out->type = uniform && seen_atom && !has_data ? uniform_type : SHT_PROGBITS;
                out->flags &= ~SHF_ALLOC;
                out->alloc = false;
            }
            else if (out->generated && out->name.length == 13 && memcmp(out->name.pointer, ".eh_frame_hdr", 13) == 0)
            {
                // The synthesized header's bytes are written from its dyn_entries buffer, not pieces.
                out->type = SHT_PROGBITS;
            }
            else if (section->noload || out->piece_count == 0)
            {
                out->type = out->size != 0 && out->alloc ? SHT_NOBITS : SHT_PROGBITS;
            }
            else if (!any_progbits)
            {
                out->type = SHT_NOBITS;
            }
            else if (uniform && !has_data)
            {
                out->type = uniform_type;
                out->entsize = uniform_entsize;
            }
            else
            {
                out->type = SHT_PROGBITS;
            }
        }
        if (result && executable_script_holds_its_name(layout, out))
        {
            result = executable_script_bounds(layout, out->name, index, out->vma, out->vma + out->size);
        }
        if (result && !out->alloc)
        {
            // A non-allocatable section does not move the location counter for what follows, as GNU ld leaves it.
            layout->dot = incoming_dot;
        }
    }
    return result;
}

// One deferred statement (kind 1 assignment, 2 assert, 3 PROVIDE) evaluated after the sections it reads.

// Whether every symbol and section `expr` reads already has its value (an assigned name, an absolute, a placed
// atom's symbol, a laid-out section): a forward reference (phys_startup_64 before .text) defers its statement.
static bool executable_script_expr_ready(ExecutableScriptLayout* layout, const LinkerScriptExpr* expr, uint32_t depth)
{
    bool result = true;
    if (expr == NULL || depth > BUSTER_EXECUTABLE_SCRIPT_MAX_DEPTH)
    {
        result = false;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_SYMBOL)
    {
        uint64_t ignored = 0;
        if (!executable_script_value_get(layout, expr->name, &ignored))
        {
            const SymbolId symbol = executable_script_find_symbol(layout->link, expr->name);
            result = symbol != 0 &&
                     (layout->link->symbols.atom[symbol] == 0 || layout->placed[layout->link->symbols.atom[symbol]] == 1) &&
                     !executable_script_bound_awaited(layout, expr->name);
        }
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_UNARY)
    {
        result = executable_script_expr_ready(layout, expr->a, depth + 1);
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_BINARY)
    {
        result = executable_script_expr_ready(layout, expr->a, depth + 1) && executable_script_expr_ready(layout, expr->b, depth + 1);
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_TERNARY)
    {
        result = executable_script_expr_ready(layout, expr->a, depth + 1) && executable_script_expr_ready(layout, expr->b, depth + 1) &&
                 executable_script_expr_ready(layout, expr->c, depth + 1);
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_HEADERS)
    {
        result = layout->headers_end != 0;
    }
    else if (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL)
    {
        if (linker_script_name_is(expr->name, "CONSTANT") || linker_script_name_is(expr->name, "DEFINED"))
        {
            result = true;
        }
        else if (linker_script_name_is(expr->name, "ADDR") || linker_script_name_is(expr->name, "SIZEOF") ||
                 linker_script_name_is(expr->name, "LOADADDR"))
        {
            const uint32_t index = executable_script_section_index(layout, expr->text);
            result = index != UINT32_MAX && layout->sections[index].vma != UINT64_MAX;
        }
        else
        {
            result = executable_script_expr_ready(layout, expr->a, depth + 1) && (expr->b == NULL || executable_script_expr_ready(layout, expr->b, depth + 1));
        }
    }
    return result;
}

// Evaluates a deferred statement at the dot where it stands, as GNU ld and lld do, unless it sets the dot itself.
static bool executable_script_run_deferred(ExecutableScriptLayout* layout, const ExecutableScriptDeferred* deferred)
{
    bool result = false;
    const uint64_t dot = layout->dot;
    const bool sets_dot = deferred->kind == 1 && linker_script_name_is(deferred->name, ".");
    layout->dot = sets_dot ? dot : deferred->dot;
    if (deferred->kind == 1)
    {
        result = executable_script_assign(layout, deferred->name, deferred->plus, deferred->expr);
    }
    else if (deferred->kind == 2)
    {
        result = executable_script_assert(layout, deferred->expr);
    }
    else
    {
        result = executable_script_provide(layout, deferred->name, deferred->expr);
    }
    layout->dot = sets_dot ? layout->dot : dot;
    return result;
}

static bool executable_script_flush_deferred(ExecutableScriptLayout* layout, const ExecutableScriptDeferred* deferred, uint32_t count)
{
    bool result = !layout->failed;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        result = executable_script_run_deferred(layout, &deferred[i]);
    }
    return result;
}

// The deferred assignments, asserts and PROVIDEs, once the orphans are placed.
static bool executable_script_flush_late(ExecutableScriptLayout* layout)
{
    bool result = !layout->failed;
    uint8_t* done = arena_push(layout->arena, layout->late_count != 0 ? layout->late_count : 1, 1);
    result = result && done != NULL;
    if (result)
    {
        memset(done, 0, layout->late_count);
    }
    layout->late_flushing = true;
    // Passes until nothing is pending or a pass evaluates nothing: a deferred name may read another deferred
    // name assigned later in the list, as a PROVIDE reads the setup_size assigned below it.
    bool progress = true;
    while (result && progress)
    {
        progress = false;
        for (uint32_t i = 0; result && i < layout->late_count; i += 1)
        {
            if (!done[i] && !executable_script_expr_pending(layout, layout->late[i].expr, 0))
            {
                result = executable_script_run_deferred(layout, &layout->late[i]);
                done[i] = result;
                progress = result;
            }
        }
    }
    for (uint32_t i = 0; result && i < layout->late_count; i += 1)
    {
        if (!done[i])
        {
            result = executable_script_run_deferred(layout, &layout->late[i]);
        }
    }
    layout->late_flushing = false;
    return result;
}

static bool executable_script_process_item(ExecutableScriptLayout* layout, const LinkerScriptItem* item)
{
    bool result = true;
    if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN)
    {
        result = executable_script_assign(layout, item->name, item->plus, item->expr);
    }
    else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSERT)
    {
        result = executable_script_assert(layout, item->expr);
    }
    else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE)
    {
        result = executable_script_provide(layout, item->name, item->expr);
    }
    else
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
        result = false;
    }
    return result;
}

// The script walked in order: section slots pre-registered (so ADDR of a laid-out section resolves), assignments
// and asserts before the SECTIONS block deferred until it is laid out (they read its symbols), the rest in place.
// String dedup for mergeable-string atoms in a scripted link, before the walk: GNU ld pools the identical
// strings of SHF_MERGE|SHF_STRINGS sections into one output section, and the kernel's .rodata is ~0x21000
// smaller for it. Groups are the atoms of one section name at one alignment; each distinct string (exact
// bytes, suffix sharing aside) is placed once, aligned as the group is, and every symbol and fixup into the
// group's atoms is remapped to the pool. The merged atom replaces them; the old atoms leave the walk.
typedef struct ExecutableScriptStringMap ExecutableScriptStringMap;
struct ExecutableScriptStringMap
{
    AtomId atom;
    uint32_t* starts;
    uint32_t* pool;
    uint32_t count;
};

static uint64_t executable_script_string_hash(const uint8_t* bytes, uint32_t length)
{
    uint64_t hash = 1469598103934665603ull;
    for (uint32_t i = 0; i < length; i += 1)
    {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

static bool executable_script_dedup_strings(ExecutableScriptLayout* layout)
{
    Link* link = (Link*)layout->link;
    bool result = !layout->failed;
    const uint32_t atom_count = link->atoms.count;
    uint8_t* grouped = result ? arena_push(layout->arena, atom_count != 0 ? atom_count : 1, 1) : NULL;
    result = result && grouped != NULL;
    if (result && atom_count != 0)
    {
        memset(grouped, 0, atom_count);
    }
    for (AtomId first = 1; result && first < atom_count; first += 1)
    {
        if (grouped[first] != 0 || link->atoms.class[first] != BUSTER_LINK_CLASS_STRINGS || link->atoms.entsize[first] != 1 ||
            link->atoms.bytes[first] == NULL || link->atoms.size[first] == 0 || link->atoms.section[first].length == 0)
        {
            continue;
        }
        // The group: same section name and alignment.
        uint32_t group_count = 0;
        for (AtomId atom = first; atom < atom_count; atom += 1)
        {
            const String8 name = link->atoms.section[atom];
            if (link->atoms.class[atom] == BUSTER_LINK_CLASS_STRINGS && link->atoms.entsize[atom] == 1 && link->atoms.bytes[atom] != NULL &&
                link->atoms.size[atom] != 0 && name.length == link->atoms.section[first].length &&
                (name.length == 0 || memcmp(name.pointer, link->atoms.section[first].pointer, name.length) == 0) &&
                link->atoms.alignment_log2[atom] == link->atoms.alignment_log2[first])
            {
                group_count += 1;
            }
        }
        if (group_count < 2)
        {
            grouped[first] = 1;
            continue;
        }
        const uint64_t alignment = 1ull << link->atoms.alignment_log2[first];
        uint64_t total = 0;
        for (AtomId atom = first; atom < atom_count; atom += 1)
        {
            const String8 name = link->atoms.section[atom];
            if (link->atoms.class[atom] == BUSTER_LINK_CLASS_STRINGS && link->atoms.entsize[atom] == 1 && link->atoms.bytes[atom] != NULL &&
                name.length == link->atoms.section[first].length &&
                (name.length == 0 || memcmp(name.pointer, link->atoms.section[first].pointer, name.length) == 0) &&
                link->atoms.alignment_log2[atom] == link->atoms.alignment_log2[first])
            {
                total += link->atoms.size[atom];
            }
        }
        ExecutableScriptStringMap* maps = arena_push(layout->arena, sizeof(*maps) * group_count, 8);
        uint8_t* pool = arena_push(layout->arena, total != 0 ? total : 1, 8);
        uint64_t slots64 = 16;
        while (slots64 < total + 16)
        {
            slots64 *= 2;
        }
        uint32_t* table = arena_push(layout->arena, sizeof(uint32_t) * (slots64 != 0 ? slots64 : 1), 4);
        result = result && maps != NULL && pool != NULL && table != NULL;
        if (result)
        {
            memset(pool, 0, (size_t)total);
            memset(table, 0, sizeof(uint32_t) * (size_t)slots64);
            uint64_t pool_size = 0;
            uint32_t map_count = 0;
            for (AtomId atom = first; result && atom < atom_count; atom += 1)
            {
                const String8 name = link->atoms.section[atom];
                if (link->atoms.class[atom] != BUSTER_LINK_CLASS_STRINGS || link->atoms.entsize[atom] != 1 || link->atoms.bytes[atom] == NULL ||
                    link->atoms.size[atom] == 0 || name.length != link->atoms.section[first].length ||
                    (name.length != 0 && memcmp(name.pointer, link->atoms.section[first].pointer, name.length) != 0) ||
                    link->atoms.alignment_log2[atom] != link->atoms.alignment_log2[first])
                {
                    continue;
                }
                grouped[atom] = 1;
                const uint8_t* bytes = link->atoms.bytes[atom];
                const uint64_t size = link->atoms.size[atom];
                uint32_t starts_count = 0;
                for (uint64_t at = 0; at < size;)
                {
                    starts_count += 1;
                    while (at < size && bytes[at] != 0)
                    {
                        at += 1;
                    }
                    at += 1;
                }
                uint32_t* starts = arena_push(layout->arena, sizeof(uint32_t) * (starts_count != 0 ? starts_count : 1), 4);
                uint32_t* pooled = arena_push(layout->arena, sizeof(uint32_t) * (starts_count != 0 ? starts_count : 1), 4);
                result = starts != NULL && pooled != NULL;
                if (result)
                {
                    uint32_t at_index = 0;
                    for (uint64_t at = 0; at < size;)
                    {
                        const uint64_t start = at;
                        while (at < size && bytes[at] != 0)
                        {
                            at += 1;
                        }
                        at += 1;
                        const uint32_t length = (uint32_t)(at - start);
                        const uint64_t hash = executable_script_string_hash(bytes + start, length);
                        uint64_t slot = (hash ^ (hash >> 32)) & (slots64 - 1);
                        uint32_t found = UINT32_MAX;
                        while (table[slot] != 0)
                        {
                            const uint32_t candidate = table[slot] - 1;
                            if (candidate < pool_size && length + 1 <= pool_size &&
                                memcmp(pool + candidate, bytes + start, length) == 0)
                            {
                                found = candidate;
                                break;
                            }
                            slot = (slot + 1) & (slots64 - 1);
                        }
                        if (found == UINT32_MAX)
                        {
                            pool_size = (pool_size + alignment - 1) & ~(alignment - 1);
                            if (pool_size + length > total)
                            {
                                // Alignment padding past the input total: dedup is an optimization, never a
                                // link failure - abandon this group unmutated.
                                pool_size = total;
                                break;
                            }
                            found = (uint32_t)pool_size;
                            memcpy(pool + pool_size, bytes + start, length);
                            pool_size += length;
                            table[slot] = found + 1;
                        }
                        starts[at_index] = (uint32_t)start;
                        pooled[at_index] = found;
                        at_index += 1;
                    }
                    maps[map_count++] = (ExecutableScriptStringMap){ .atom = atom, .starts = starts, .pool = pooled, .count = at_index };
                }
            }
            if (result && pool_size >= total)
            {
                continue;
            }
            uint32_t* sym_map = NULL;
            bool skip_group = false;
            if (result)
            {
                // Snapshot each symbol's group map (UINT32_MAX: not in the group), then validate globally:
                // every symbol into the group inside its strings, and every fixup against one of its section
                // symbols (wherever the fixup lives) with its addend inside that section.
                sym_map = arena_push(layout->arena, sizeof(uint32_t) * (link->symbols.count != 0 ? link->symbols.count : 1), 4);
                if (sym_map == NULL)
                {
                    executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                }
                result = sym_map != NULL;
                if (result)
                {
                    memset(sym_map, 0xff, sizeof(uint32_t) * link->symbols.count);
                    for (uint32_t m = 0; m < map_count; m += 1)
                    {
                        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
                        {
                            if (link->symbols.atom[symbol] == maps[m].atom)
                            {
                                sym_map[symbol] = m;
                                if (link->symbols.value[symbol] > link->atoms.size[maps[m].atom])
                                {
                                    skip_group = true;
                                }
                            }
                        }
                    }
                    for (FixupId fixup = 0; result && fixup < link->fixups.count; fixup += 1)
                    {
                        const SymbolId target = link->fixups.target[fixup];
                        if (target == 0 || target >= link->symbols.count || sym_map[target] == UINT32_MAX)
                        {
                            continue;
                        }
                        const uint8_t type = (uint8_t)(link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE);
                        if (type == STT_SECTION)
                        {
                            const int64_t addend = (link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0
                                                       ? link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]]
                                                       : (int64_t)link->fixups.addend[fixup];
                            skip_group = skip_group || !(addend >= 0 && (uint64_t)addend <= link->atoms.size[maps[sym_map[target]].atom]);
                        }
                    }
                }
            }
            if (result && !skip_group)
            {
                const AtomId merged_atom = link_add_atom(link, BUSTER_LINK_CLASS_STRINGS, link->atoms.alignment_log2[first], pool_size, pool, BUSTER_LINK_UNIT_SHARED);
                if (merged_atom == 0)
                {
                    executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                }
                result = merged_atom != 0;
                if (result)
                {
                    link->atoms.type[merged_atom] = link->atoms.type[first];
                    link->atoms.entsize[merged_atom] = 1;
                    link->atoms.flags[merged_atom] = link->atoms.flags[first];
                    (void)link_set_atom_section(link, merged_atom, link->atoms.section[first]);
                    const uint32_t old_symbols = link->symbols.count;
                    const SymbolId section_symbol = link_add_symbol(link, 0, merged_atom, 0, 0,
                                                                    BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_NOTYPE, BUSTER_LINK_SOURCE_FOREIGN_OBJECT);
                    if (section_symbol == 0)
                    {
                        executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                    }
                    result = section_symbol != 0;
                    for (uint32_t m = 0; result && m < map_count; m += 1)
                    {
                        for (SymbolId symbol = 1; result && symbol < old_symbols; symbol += 1)
                        {
                            if (sym_map[symbol] != m)
                            {
                                continue;
                            }
                            const uint8_t type = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE);
                            if (type == STT_SECTION)
                            {
                                link->symbols.atom[symbol] = merged_atom;
                                link->symbols.value[symbol] = 0;
                                continue;
                            }
                            uint32_t lo = 0;
                            uint32_t hi = maps[m].count;
                            while (lo < hi)
                            {
                                const uint32_t mid = (lo + hi) / 2;
                                if (maps[m].starts[mid] <= link->symbols.value[symbol])
                                {
                                    lo = mid + 1;
                                }
                                else
                                {
                                    hi = mid;
                                }
                            }
                            const uint32_t at = lo - 1;
                            link->symbols.value[symbol] = maps[m].pool[at] + (link->symbols.value[symbol] - maps[m].starts[at]);
                            link->symbols.atom[symbol] = merged_atom;
                        }
                    }
                    for (FixupId fixup = 0; result && fixup < link->fixups.count; fixup += 1)
                    {
                        const SymbolId target = link->fixups.target[fixup];
                        if (target == 0 || target >= old_symbols || sym_map[target] == UINT32_MAX)
                        {
                            continue;
                        }
                        const uint8_t type = (uint8_t)(link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE);
                        if (type != STT_SECTION)
                        {
                            continue;
                        }
                        const ExecutableScriptStringMap* map = &maps[sym_map[target]];
                        const bool wide = (link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0;
                        const int64_t addend = wide ? link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]]
                                                    : (int64_t)link->fixups.addend[fixup];
                        uint32_t lo = 0;
                        uint32_t hi = map->count;
                        while (lo < hi)
                        {
                            const uint32_t mid = (lo + hi) / 2;
                            if (map->starts[mid] <= (uint32_t)addend)
                            {
                                lo = mid + 1;
                            }
                            else
                            {
                                hi = mid;
                            }
                        }
                        const uint32_t at = lo - 1;
                        const int64_t mapped = (int64_t)(map->pool[at] + ((uint32_t)addend - map->starts[at]));
                        if (wide)
                        {
                            link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]] = mapped;
                        }
                        else
                        {
                            link->fixups.addend[fixup] = (int32_t)mapped;
                        }
                        link->fixups.target[fixup] = section_symbol;
                    }
                    for (uint32_t m = 0; m < map_count; m += 1)
                    {
                        const AtomId atom = maps[m].atom;
                        // Keep the name (the walk still collects the husk, zero-size) so orphan
                        // handling and section typing see the atom the symbols left.
                        link->atoms.size[atom] = 0;
                        link->atoms.bytes[atom] = NULL;
                    }
                }
            }
        }
    }
    return result && !layout->failed;
}

static bool executable_script_walk(ExecutableScriptLayout* layout)
{
    const LinkerScript* script = layout->options->script;
    const Link* link = layout->link;
    bool result = true;
    bool orphan_header = layout->eh_frame_hdr_orphan;
    for (uint32_t i = 0; result && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            for (uint32_t j = 0; result && j < item->stmt_count; j += 1)
            {
                if (item->stmts[j].kind == BUSTER_LINKER_SCRIPT_STMT_SECTION)
                {
                    uint32_t index = 0;
                    result = executable_script_append_section(layout, item->stmts[j].section.name, &item->stmts[j].section, &index);
                    if (result && orphan_header && executable_script_name_is_eh_frame(item->stmts[j].section.name))
                    {
                        // The orphan .eh_frame_hdr's slot, after the first .eh_frame (the place loop below fills it).
                        result = executable_script_append_section(layout, (String8){ .pointer = (char*)".eh_frame_hdr", .length = 13 }, NULL, &index);
                        orphan_header = false;
                    }
                }
            }
        }
    }
    if (result && link->atoms.count > 1)
    {
        layout->placed = arena_push(layout->arena, link->atoms.count, 1);
        result = layout->placed != NULL;
        if (result)
        {
            memset(layout->placed, 0, link->atoms.count);
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
    }
    ExecutableScriptDeferred* deferred = NULL;
    uint32_t deferred_count = 0;
    uint32_t deferred_capacity = 0;
    uint32_t slot = 0;
    orphan_header = layout->eh_frame_hdr_orphan;
    bool seen_sections = false;
    // SIZEOF_HEADERS (#5053) reads before the segments pass computes the exact count: seed an upper bound (every
    // PHDRS entry plus the writer's own program headers) so no assignment places a section over the headers; the
    // segments pass recomputes the exact end for emission.
    if (layout->headers_end == 0)
    {
        layout->headers_end = (layout->options->elf32 ? sizeof(Elf32_Ehdr) : sizeof(Elf64_Ehdr)) +
                              (uint64_t)(script->phdr_count + 8) * (layout->options->elf32 ? sizeof(Elf32_Phdr) : sizeof(Elf64_Phdr));
    }
    for (uint32_t i = 0; result && i < script->item_count; i += 1)
    {
        const LinkerScriptItem* item = &script->items[i];
        if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
        {
            seen_sections = true;
            for (uint32_t j = 0; result && j < item->stmt_count; j += 1)
            {
                const LinkerScriptStmt* stmt = &item->stmts[j];
                if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION)
                {
                    result = executable_script_place_section(layout, slot++, &stmt->section);
                    if (result && orphan_header && executable_script_name_is_eh_frame(stmt->section.name))
                    {
                        result = executable_script_eh_frame_hdr_place(layout, slot, layout->sections[slot - 1].size != 0);
                        slot += 1;
                        orphan_header = false;
                    }
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN && executable_script_expr_ready(layout, stmt->expr, 0))
                {
                    result = executable_script_assign(layout, stmt->name, stmt->plus, stmt->expr);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT && executable_script_expr_ready(layout, stmt->expr, 0))
                {
                    result = executable_script_assert(layout, stmt->expr);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE && executable_script_expr_ready(layout, stmt->expr, 0))
                {
                    result = stmt->conditional ? executable_script_provide(layout, stmt->name, stmt->expr) :
                                                  executable_script_assign(layout, stmt->name, false, stmt->expr);
                }
                else if (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN || stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT ||
                         stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE)
                {
                    // A forward reference (phys_startup_64 before .text): evaluated after the sections.
                    const ExecutableScriptDeferred entry = {
                        .kind = stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN || (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_PROVIDE && !stmt->conditional)
                                    ? 1
                                    : stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSERT ? 2 : 3,
                        .name = stmt->name,
                        .plus = stmt->plus,
                        .expr = stmt->expr,
                        .dot = layout->dot,
                    };
                    result = executable_script_reserve(layout, (void**)&deferred, &deferred_count, &deferred_capacity, sizeof(ExecutableScriptDeferred));
                    if (result)
                    {
                        deferred[deferred_count++] = entry;
                    }
                }
            }
            result = result && executable_script_flush_deferred(layout, deferred, deferred_count);
            deferred_count = 0;
        }
        else if (!seen_sections)
        {
            const ExecutableScriptDeferred entry = {
                .kind = item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN || (item->kind == BUSTER_LINKER_SCRIPT_ITEM_PROVIDE && !item->conditional)
                            ? 1
                            : item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSERT ? 2 : 3,
                .name = item->name,
                .plus = item->plus,
                .expr = item->expr,
                .dot = layout->dot,
            };
            result = executable_script_reserve(layout, (void**)&deferred, &deferred_count, &deferred_capacity, sizeof(ExecutableScriptDeferred));
            if (result)
            {
                deferred[deferred_count++] = entry;
            }
        }
        else
        {
            result = executable_script_process_item(layout, item);
        }
    }
    result = result && executable_script_flush_deferred(layout, deferred, deferred_count);
    return result && !layout->failed;
}

static bool executable_script_symbol_emitted(const ExecutableScriptLayout* layout, SymbolId symbol)
{
    const Link* link = layout->link;
    const AtomId atom = link->symbols.atom[symbol];
    bool result = !(atom != 0 && layout->placed != NULL && layout->placed[atom] == 2);
    if (result)
    {
        // Section and file symbols are the writer's own (one section symbol per output section, no file symbols), and
        // an unnamed symbol (an input section's own) is the section symbols' business, not a table entry.
        const uint32_t type = link->symbols.flags[symbol] & 0xf;
        const NameId name = link->symbols.name[symbol];
        result = type != STT_SECTION && type != STT_FILE && name < link->names.count && link->names.length[name] != 0;
    }
    if (result && link->symbols.source[symbol] == BUSTER_LINK_SOURCE_NONE)
    {
        result = (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK;
    }
    return result;
}

static const char* executable_script_class_name(uint8_t atom_class)
{
    const char* result = ".orphan";
    if (atom_class == BUSTER_LINK_CLASS_BSS)
    {
        result = ".bss";
    }
    else if (atom_class == BUSTER_LINK_CLASS_TBSS)
    {
        result = ".tbss";
    }
    else if (atom_class == BUSTER_LINK_CLASS_TEXT)
    {
        result = ".text";
    }
    else if (atom_class == BUSTER_LINK_CLASS_DATA)
    {
        result = ".data";
    }
    else if (atom_class == BUSTER_LINK_CLASS_RODATA)
    {
        result = ".rodata";
    }
    return result;
}

// Orphan input sections (unmatched by every pattern, undiscarded) grouped by name after the scripted sections,
// as GNU ld places them at --orphan-handling=warn/place; at =error the first is refused by name's atom.
static bool executable_script_orphans(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    bool result = !layout->failed;
    typedef struct ExecutableScriptGroup ExecutableScriptGroup;
    struct ExecutableScriptGroup
    {
        String8 name;
        ExecutableScriptAtoms atoms;
    };
    ExecutableScriptGroup* groups = NULL;
    uint32_t group_count = 0;
    uint32_t group_capacity = 0;
    for (AtomId atom = 1; result && atom < link->atoms.count; atom += 1)
    {
        if (layout->placed == NULL || layout->placed[atom] != 0)
        {
            continue;
        }
        if (layout->options->orphan_handling == 2)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, atom);
            result = false;
        }
        else
        {
            String8 name = link->atoms.section[atom];
            if (name.length == 0)
            {
                const char* text = executable_script_class_name(link->atoms.class[atom]);
                name = (String8){ .pointer = (char*)text, .length = strlen(text) };
            }
            uint32_t group = UINT32_MAX;
            for (uint32_t g = 0; group == UINT32_MAX && g < group_count; g += 1)
            {
                const String8 grouped = groups[g].name;
                group = grouped.length == name.length && (name.length == 0 || memcmp(grouped.pointer, name.pointer, name.length) == 0) ? g : UINT32_MAX;
            }
            if (group == UINT32_MAX)
            {
                result = executable_script_reserve(layout, (void**)&groups, &group_count, &group_capacity, sizeof(ExecutableScriptGroup));
                if (result)
                {
                    group = group_count;
                    groups[group_count++] = (ExecutableScriptGroup){ .name = name };
                }
            }
            result = result && group != UINT32_MAX && executable_script_atoms_push(layout, &groups[group].atoms, atom);
            if (result)
            {
                layout->placed[atom] = 1;
            }
        }
    }
    for (uint32_t g = 0; result && g < group_count; g += 1)
    {
        uint64_t total = 0;
        uint64_t group_align = 1;
        for (uint32_t a = 0; a < groups[g].atoms.count; a += 1)
        {
            const AtomId atom = groups[g].atoms.atoms[a];
            total += link->atoms.size[atom];
            const uint64_t alignment = 1ull << link->atoms.alignment_log2[atom];
            group_align = alignment > group_align ? alignment : group_align;
        }
        if (total == 0)
        {
            // An empty orphan group gets addresses at the aligned dot and no section, as GNU ld drops it.
            uint64_t aligned = layout->dot;
            result = executable_script_align_up(aligned, group_align, &aligned);
            if (result)
            {
                for (uint32_t a = 0; a < groups[g].atoms.count; a += 1)
                {
                    link->atoms.address[groups[g].atoms.atoms[a]] = aligned;
                }
                result = executable_script_bounds(layout, groups[g].name, UINT32_MAX, aligned, aligned);
            }
            else
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            }
            continue;
        }
        uint32_t index = 0;
        result = executable_script_append_section(layout, groups[g].name, NULL, &index);
        ExecutableScriptOutSection* out = result ? &layout->sections[index] : NULL;
        uint64_t max_align = 1;
        uint64_t flags = 0;
        bool any_progbits = false;
        bool uniform = true;
        bool seen_atom = false;
        uint32_t uniform_type = SHT_PROGBITS;
        uint64_t uniform_entsize = 0;
        for (uint32_t a = 0; result && a < groups[g].atoms.count; a += 1)
        {
            const AtomId atom = groups[g].atoms.atoms[a];
            const uint64_t alignment = 1ull << link->atoms.alignment_log2[atom];
            max_align = alignment > max_align ? alignment : max_align;
            flags |= link->atoms.flags[atom] != 0 ? link->atoms.flags[atom] : executable_script_class_flags(link->atoms.class[atom]);
            if ((executable_script_class_flags(link->atoms.class[atom]) & SHF_ALLOC) != 0)
            {
                flags |= SHF_ALLOC;
            }
            any_progbits = any_progbits || !executable_script_atom_nobits(link, atom);
            const uint32_t atom_type = link->atoms.type[atom] != 0 ? link->atoms.type[atom] : SHT_PROGBITS;
            if (!seen_atom)
            {
                uniform_type = atom_type;
                uniform_entsize = link->atoms.entsize[atom];
                seen_atom = true;
            }
            else if (atom_type != uniform_type || link->atoms.entsize[atom] != uniform_entsize)
            {
                uniform = false;
            }
        }
        uint64_t vma = layout->dot;
        result = result && executable_script_align_up(vma, max_align, &vma);
        if (result)
        {
            out->vma = vma;
            out->lma = vma - layout->last_delta;
            out->align = max_align;
            layout->dot = vma;
            for (uint32_t a = 0; result && a < groups[g].atoms.count; a += 1)
            {
                const AtomId atom = groups[g].atoms.atoms[a];
                uint64_t aligned = layout->dot;
                result = executable_script_align_up(aligned, 1ull << link->atoms.alignment_log2[atom], &aligned);
                if (result)
                {
                    link->atoms.address[atom] = aligned;
                    const ExecutableScriptPiece piece = {
                        .offset = aligned - vma,
                        .size = link->atoms.size[atom],
                        .fill = 0,
                        .atom = atom,
                    };
                    result = executable_script_append_piece(layout, out, &piece);
                    layout->dot = aligned + link->atoms.size[atom];
                }
            }
        }
        if (result)
        {
            out->size = layout->dot - vma;
            out->flags = flags;
            out->alloc = (flags & SHF_ALLOC) != 0;
            if (!any_progbits)
            {
                out->type = SHT_NOBITS;
            }
            else if (uniform)
            {
                out->type = uniform_type;
                out->entsize = uniform_entsize;
            }
            else
            {
                out->type = SHT_PROGBITS;
            }
            result = executable_script_bounds(layout, groups[g].name, index, vma, layout->dot);
        }
        const String8 header_name = { .pointer = (char*)".eh_frame_hdr", .length = 13 };
        if (result && !layout->options->no_eh_frame_hdr && executable_script_name_is_eh_frame(groups[g].name) &&
            executable_script_section_index(layout, header_name) == UINT32_MAX)
        {
            // An orphan .eh_frame (the script names neither section): its header follows it, as GNU ld places both.
            uint32_t header = 0;
            result = executable_script_eh_frame_hdr_counted(layout) && executable_script_append_section(layout, header_name, NULL, &header) &&
                     executable_script_eh_frame_hdr_place(layout, header, true);
        }
    }
    return result && !layout->failed;
}

// One --emit-relocs entry for `fixup` of `atom`, as GNU ld writes them all (the fixed writer folds a
// same-section PC-relative local away; a scripted image's consumers read the full set). `atom_section` maps
// atoms to their output section slot (UINT32_MAX unplaced); `section_symbols`/`symbol_indexes` (null while
// counting, when only the entry's existence matters) name the entry's symbol as .symtab holds it: a local's
// section symbol with the addend folded, else the symbol's own index. False only on an unnamed target.
static bool executable_script_rela_entry(const ExecutableScriptLayout* layout, const uint32_t* atom_section, const uint32_t* section_symbols,
                                         const uint32_t* symbol_indexes, AtomId atom, FixupId fixup, Elf64_Rela* entry)
{
    const Link* link = layout->link;
    bool result = true;
    const SymbolId target = link->fixups.target[fixup];
    *entry = (Elf64_Rela){
        .r_offset = link->atoms.address[atom] + link->fixups.offset[fixup],
        .r_info = ELF64_R_INFO(0, link->fixups.elf_type[fixup]),
        .r_addend = link_fixup_addend(link, fixup),
    };
    const AtomId target_atom = link->symbols.atom[target];
    const uint32_t target_slot = target_atom != 0 ? atom_section[target_atom] : UINT32_MAX;
    if (executable_symbol_is_local(link->symbols.flags[target]) && target_slot != UINT32_MAX)
    {
        if (section_symbols != 0)
        {
            entry->r_info = ELF64_R_INFO(section_symbols[target_slot], link->fixups.elf_type[fixup]);
            entry->r_addend += (int64_t)link->symbols.value[target] + (int64_t)(link->atoms.address[target_atom] - layout->sections[target_slot].vma);
        }
    }
    else if (symbol_indexes != 0)
    {
        const uint32_t index = symbol_indexes[target];
        if (index == 0)
        {
            executable_script_fail((ExecutableScriptLayout*)layout, EXECUTABLE_ERROR_UNSUPPORTED, target, fixup, atom);
            result = false;
        }
        else
        {
            entry->r_info = ELF64_R_INFO(index, link->fixups.elf_type[fixup]);
        }
    }
    return result;
}

// The atoms' output section slots, from the sections' pieces (UINT32_MAX where no emitted section holds the atom).
static uint32_t* executable_script_atom_sections(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    uint32_t* result = arena_push(layout->arena, sizeof(uint32_t) * (link->atoms.count != 0 ? link->atoms.count : 1), 8);
    if (result != NULL)
    {
        for (uint32_t i = 0; i < link->atoms.count; i += 1)
        {
            result[i] = UINT32_MAX;
        }
        for (uint32_t i = 0; i < layout->section_count; i += 1)
        {
            const ExecutableScriptOutSection* section = &layout->sections[i];
            if (executable_script_section_emitted(section))
            {
                for (uint32_t p = 0; p < section->piece_count; p += 1)
                {
                    if (!section->pieces[p].is_data)
                    {
                        result[section->pieces[p].atom] = i;
                    }
                }
            }
        }
    }
    return result;
}

// --emit-relocs' sections: one generated .rela<name> per output section holding an imported fixup, sized from
// the entries the fill (executable_script_rela_fill) writes by the same resolution. Runs before the tables so
// the rela sections count among the emitted ones .symtab's section symbols cover.
// The R_386 relocation type a fixup kind names (the reverse of import.c's import_elf32_kind), or UINT32_MAX
// for a kind a 32-bit image has no type for.
static uint32_t executable_script_r386_type(uint32_t kind)
{
    uint32_t result = UINT32_MAX;
    switch (kind)
    {
    case BUSTER_LINK_FIXUP_NONE: result = 0; break;
    case BUSTER_LINK_FIXUP_ABS32: result = 1; break;
    case BUSTER_LINK_FIXUP_PC32: result = 2; break;
    case BUSTER_LINK_FIXUP_GOT32: result = 3; break;
    case BUSTER_LINK_FIXUP_CALL: result = 4; break;
    case BUSTER_LINK_FIXUP_GOTPC32: result = 10; break;
    case BUSTER_LINK_FIXUP_GOTOFF32: result = 9; break;
    case BUSTER_LINK_FIXUP_GOTTPOFF: result = 15; break;
    case BUSTER_LINK_FIXUP_TPOFF32: result = 37; break;
    case BUSTER_LINK_FIXUP_TLSGD: result = 24; break;
    case BUSTER_LINK_FIXUP_TLSLD: result = 28; break;
    case BUSTER_LINK_FIXUP_DTPOFF32: result = 36; break;
    case BUSTER_LINK_FIXUP_SIZE32: result = 38; break;
    case BUSTER_LINK_FIXUP_ABS16: result = 20; break;
    case BUSTER_LINK_FIXUP_PC16: result = 21; break;
    case BUSTER_LINK_FIXUP_ABS8: result = 22; break;
    case BUSTER_LINK_FIXUP_PC8: result = 23; break;
    default: break;
    }
    return result;
}

static bool executable_script_rela_sections_active(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    bool result = true;
    uint32_t* atom_section = executable_script_atom_sections(layout);
    uint32_t* counts = arena_push(layout->arena, sizeof(uint32_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    result = atom_section != NULL && counts != NULL;
    if (result)
    {
        memset(counts, 0, sizeof(uint32_t) * layout->section_count);
        const uint32_t sections = layout->section_count;
        for (uint32_t i = 0; result && i < sections; i += 1)
        {
            const ExecutableScriptOutSection* section = &layout->sections[i];
            for (uint32_t p = 0; result && p < section->piece_count; p += 1)
            {
                if (section->pieces[p].is_data)
                {
                    continue;
                }
                const AtomId atom = section->pieces[p].atom;
                const uint32_t begin = link->atoms.fixup_begin[atom];
                for (uint32_t at = 0; at < link->atoms.fixup_count[atom]; at += 1)
                {
                    const FixupId fixup = begin + at;
                    Elf64_Rela entry;
                    if (link->fixups.elf_type[fixup] != 0 && executable_script_rela_entry(layout, atom_section, 0, 0, atom, fixup, &entry))
                    {
                        counts[i] += 1;
                    }
                    else if (link->fixups.elf_type[fixup] == 0)
                    {
                    }
                }
            }
        }
        for (uint32_t i = 0; result && i < sections; i += 1)
        {
            if (counts[i] == 0)
            {
                continue;
            }
            char* name = arena_push(layout->arena, layout->sections[i].name.length + 6, 1);
            result = name != NULL;
            if (result)
            {
                const uint32_t prefix = layout->options->elf32 ? 4 : 5;
                memcpy(name, layout->options->elf32 ? ".rel" : ".rela", prefix);
                memcpy(name + prefix, layout->sections[i].name.pointer, layout->sections[i].name.length);
                name[layout->sections[i].name.length + prefix] = 0;
                uint32_t index = 0;
                result = executable_script_append_section(layout, (String8){ .pointer = name, .length = layout->sections[i].name.length + prefix }, NULL, &index);
                if (result)
                {
                    ExecutableScriptOutSection* rela = &layout->sections[index];
                    rela->generated = true;
                    rela->alloc = false;
                    rela->vma = 0;
                    rela->lma = 0;
                    rela->type = layout->options->elf32 ? SHT_REL : SHT_RELA;
                    rela->entsize = layout->options->elf32 ? sizeof(Elf32_Rel) : sizeof(Elf64_Rela);
                    rela->align = layout->options->elf32 ? 4 : 8;
                    rela->size = (uint64_t)counts[i] * (layout->options->elf32 ? sizeof(Elf32_Rel) : sizeof(Elf64_Rela));
                    rela->info = i;
                }
            }
        }
    }
    return result && !layout->failed;
}

// The --emit-relocs sections, under that option alone; otherwise only the layout's state.
static bool executable_script_rela_sections(ExecutableScriptLayout* layout)
{
    bool result = !layout->failed;
    if (!layout->failed && layout->options->emit_relocs)
    {
        result = executable_script_rela_sections_active(layout);
    }
    return result;
}

// --emit-relocs' fill: each .rela section's entries, sorted by field offset, naming .symtab's symbols as
// executable_script_tables_data lays them out (section symbols, then locals, then globals).
static bool executable_script_rela_fill_active(ExecutableScriptLayout* layout)
{
    const Link* link = layout->link;
    bool result = true;
    uint32_t* atom_section = executable_script_atom_sections(layout);
    uint32_t* section_symbols = arena_push(layout->arena, sizeof(uint32_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    uint32_t* symbol_indexes = arena_push(layout->arena, sizeof(uint32_t) * (link->symbols.count != 0 ? link->symbols.count : 1), 8);
    layout->rela_entries = arena_push(layout->arena, sizeof(Elf64_Rela*) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    result = atom_section != NULL && section_symbols != NULL && symbol_indexes != NULL && layout->rela_entries != NULL;
    if (result)
    {
        memset(section_symbols, 0, sizeof(uint32_t) * layout->section_count);
        memset(symbol_indexes, 0, sizeof(uint32_t) * link->symbols.count);
        memset(layout->rela_entries, 0, sizeof(Elf64_Rela*) * layout->section_count);
        uint32_t next = 1;
        for (uint32_t i = 0; i < layout->section_count; i += 1)
        {
            if (executable_script_section_emitted(&layout->sections[i]))
            {
                section_symbols[i] = next++;
            }
        }
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
            {
                if (executable_script_symbol_emitted(layout, symbol) &&
                    (executable_symbol_is_local(link->symbols.flags[symbol]) ? 0 : 1) == pass)
                {
                    symbol_indexes[symbol] = next++;
                }
            }
        }
        const uint32_t symtab_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".symtab", .length = 7 });
        const uint32_t sections = layout->section_count;
        for (uint32_t i = 0; result && i < sections; i += 1)
        {
            ExecutableScriptOutSection* rela = &layout->sections[i];
            const bool elf32 = layout->options->elf32;
            if (!rela->generated || rela->type != (elf32 ? SHT_REL : SHT_RELA))
            {
                continue;
            }
            rela->link_index = symtab_slot;
            const uint32_t field = rela->info;
            const uint64_t count = rela->size / (elf32 ? sizeof(Elf32_Rel) : sizeof(Elf64_Rela));
            Elf64_Rela* entries = arena_push(layout->arena, elf32 ? sizeof(Elf64_Rela) * (count != 0 ? count : 1) : (rela->size != 0 ? rela->size : sizeof(Elf64_Rela)), 8);
            uint32_t* types32 = elf32 ? arena_push(layout->arena, sizeof(uint32_t) * (count != 0 ? count : 1), 8) : NULL;
            result = entries != NULL && (!elf32 || types32 != NULL);
            if (!elf32)
            {
                layout->rela_entries[i] = entries;
            }
            uint64_t written = 0;
            const ExecutableScriptOutSection* target = &layout->sections[field];
            for (uint32_t p = 0; result && p < target->piece_count; p += 1)
            {
                if (target->pieces[p].is_data)
                {
                    continue;
                }
                const AtomId atom = target->pieces[p].atom;
                const uint32_t begin = link->atoms.fixup_begin[atom];
                for (uint32_t at = 0; result && at < link->atoms.fixup_count[atom]; at += 1)
                {
                    const FixupId fixup = begin + at;
                    if (link->fixups.elf_type[fixup] != 0 &&
                        executable_script_rela_entry(layout, atom_section, section_symbols, symbol_indexes, atom, fixup, &entries[written]))
                    {
                        if (elf32)
                        {
                            types32[written] = executable_script_r386_type(link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND);
                        }
                        written += 1;
                    }
                }
            }
            result = result && written == count;
            if (result && count > 1)
            {
                uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(layout->arena, uint32_t, count);
                uint32_t* spare = BUSTER_ARENA_PUSH_ARRAY(layout->arena, uint32_t, count);
                Elf64_Rela* sorted = BUSTER_ARENA_PUSH_ARRAY(layout->arena, Elf64_Rela, count);
                result = order != 0 && spare != 0 && sorted != 0;
                if (result)
                {
                    for (uint64_t at = 0; at < count; at += 1)
                    {
                        order[at] = (uint32_t)at;
                    }
                    const String8 bytes = { .pointer = (char*)entries, .length = count * sizeof(Elf64_Rela) };
                    const uint32_t* indices = import_sort_relocations(bytes, order, spare, count);
                    for (uint64_t at = 0; at < count; at += 1)
                    {
                        sorted[at] = entries[indices[at]];
                    }
                    memcpy(entries, sorted, count * sizeof(Elf64_Rela));
                    if (elf32)
                    {
                        uint32_t* types_order = BUSTER_ARENA_PUSH_ARRAY(layout->arena, uint32_t, count);
                        result = result && types_order != NULL;
                        if (result)
                        {
                            for (uint64_t at = 0; at < count; at += 1)
                            {
                                types_order[at] = types32[indices[at]];
                            }
                            memcpy(types32, types_order, count * sizeof(uint32_t));
                        }
                    }
                }
            }
            if (result && elf32)
            {
                Elf32_Rel* rels = arena_push(layout->arena, rela->size != 0 ? rela->size : sizeof(Elf32_Rel), 8);
                result = rels != NULL;
                if (result)
                {
                    for (uint64_t at = 0; result && at < count; at += 1)
                    {
                        if (entries[at].r_offset > 0xffffffffull || types32[at] == UINT32_MAX)
                        {
                            executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
                            result = false;
                        }
                        else
                        {
                            rels[at] = (Elf32_Rel){
                                .r_offset = (uint32_t)entries[at].r_offset,
                                .r_info = ELF32_R_INFO((uint32_t)ELF64_R_SYM(entries[at].r_info), types32[at]),
                            };
                        }
                    }
                    layout->rela_entries[i] = (Elf64_Rela*)rels;
                }
            }
        }
    }
    return result && !layout->failed;
}

// The --emit-relocs entries, under that option alone; otherwise only the layout's state.
static bool executable_script_rela_fill(ExecutableScriptLayout* layout)
{
    bool result = !layout->failed;
    if (!layout->failed && layout->options->emit_relocs)
    {
        result = executable_script_rela_fill_active(layout);
    }
    return result;
}

// A shared scripted image's dynamic sections' fill, after the tables: .dynsym in .gnu.hash bucket order
// (the exports' order without a GNU hash), its strings, both hash tables, the version tables, and .dynamic.
// Refuses what the scripted writer cannot express: needed libraries, copy relocations, GOT/PLT/TLS-dynamic
// fixups, strong undefined symbols, and defined IFUNCs (all of which need the fixed writer's machinery).
static bool executable_script_dynamic_fill_active(ExecutableScriptLayout* layout, const uint32_t* header_index)
{
    const Link* link = layout->link;
    const ExecutableDynamic* dynamic = layout->options->dynamic;
    bool result = !layout->failed;
    for (uint32_t l = 0; result && l < dynamic->library_count; l += 1)
    {
        result = !dynamic->libraries[l].required;
    }
    result = result && dynamic->copy_count == 0;
    uint32_t* atom_section = result ? executable_script_atom_sections(layout) : 0;
    result = result && atom_section != NULL;
    for (uint32_t s = 0; result && s < layout->section_count; s += 1)
    {
        const ExecutableScriptOutSection* section = &layout->sections[s];
        for (uint32_t p = 0; result && p < section->piece_count; p += 1)
        {
            if (section->pieces[p].is_data)
            {
                continue;
            }
            const AtomId atom = section->pieces[p].atom;
            const uint32_t begin = link->atoms.fixup_begin[atom];
            for (uint32_t at = 0; result && at < link->atoms.fixup_count[atom]; at += 1)
            {
                const FixupId fixup = begin + at;
                const uint32_t kind = link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_KIND;
                if (kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTTPOFF || kind == BUSTER_LINK_FIXUP_GOT32 || kind == BUSTER_LINK_FIXUP_GOT64 || kind == BUSTER_LINK_FIXUP_GOTOFF64 || kind == BUSTER_LINK_FIXUP_GOTPC64 || kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC || kind == BUSTER_LINK_FIXUP_PLTOFF64 || kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL)
                {
                }
                switch (kind)
                {
                case BUSTER_LINK_FIXUP_CALL_GOT:
                case BUSTER_LINK_FIXUP_LOAD_GOT:
                case BUSTER_LINK_FIXUP_GOTPCREL:
                case BUSTER_LINK_FIXUP_GOTTPOFF:
                case BUSTER_LINK_FIXUP_GOT32:
                case BUSTER_LINK_FIXUP_GOT64:
                case BUSTER_LINK_FIXUP_GOTOFF64:
                case BUSTER_LINK_FIXUP_GOTPC64:
                case BUSTER_LINK_FIXUP_GOTPC32_TLSDESC:
                case BUSTER_LINK_FIXUP_PLTOFF64:
                case BUSTER_LINK_FIXUP_TLSGD:
                case BUSTER_LINK_FIXUP_TLSLD:
                case BUSTER_LINK_FIXUP_TLSDESC_CALL:
                    executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, link->fixups.target[fixup], fixup, atom);
                    result = false;
                    break;
                default:
                    break;
                }
                if (result)
                {
                    const SymbolId target = link->fixups.target[fixup];
                    const AtomId target_atom = link->symbols.atom[target];
                    const bool strong_undefined = target_atom == 0 && link->symbols.source[target] == BUSTER_LINK_SOURCE_NONE &&
                                                  (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_WEAK;
                    const bool ifunc = target_atom != 0 && (link->symbols.flags[target] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_IFUNC;
                    if (strong_undefined || ifunc)
                    {
                        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, target, fixup, atom);
                        result = false;
                    }
                }
            }
        }
    }
    const uint32_t dynsym_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".dynsym", .length = 7 });
    const uint32_t dynstr_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".dynstr", .length = 7 });
    const uint32_t hash_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".hash", .length = 5 });
    const uint32_t gnu_hash_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".gnu.hash", .length = 9 });
    const uint32_t versym_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".gnu.version", .length = 12 });
    const uint32_t verdef_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".gnu.version_d", .length = 14 });
    const uint32_t dynamic_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".dynamic", .length = 8 });
    result = result && dynsym_slot != UINT32_MAX && dynstr_slot != UINT32_MAX && dynamic_slot != UINT32_MAX;
    if (result)
    {
        if (layout->dyn_entries == NULL)
        {
            layout->dyn_entries = arena_push(layout->arena, sizeof(uint8_t*) * layout->section_count, 8);
            result = layout->dyn_entries != NULL;
            if (result)
            {
                memset(layout->dyn_entries, 0, sizeof(uint8_t*) * layout->section_count);
            }
        }
    }
    // The exports in .dynsym order: by GNU hash bucket when there is a GNU hash, else as given.
    const uint32_t exports = dynamic->export_count;
    const bool gnu_hash = layout->options->hash_style != 1;
    const bool sysv_hash = layout->options->hash_style == 1 || layout->options->hash_style == 2;
    uint32_t* order = 0;
    uint32_t* hashes = 0;
    uint32_t* name_offsets = 0;
    if (result)
    {
        order = arena_push(layout->arena, sizeof(uint32_t) * (exports != 0 ? exports : 1), 8);
        hashes = arena_push(layout->arena, sizeof(uint32_t) * (exports != 0 ? exports : 1), 8);
        name_offsets = arena_push(layout->arena, sizeof(uint32_t) * (exports != 0 ? exports : 1), 8);
        result = order != 0 && hashes != 0 && name_offsets != 0;
    }
    const uint32_t gnu_buckets = gnu_hash ? executable_gnu_hash_buckets(exports) : 0;
    if (result)
    {
        for (uint32_t e = 0; e < exports; e += 1)
        {
            const NameId name = link->symbols.name[dynamic->exports[e]];
            hashes[e] = gnu_hash ? executable_gnu_hash(link->names.bytes[name], link->names.length[name]) : 0;
            order[e] = e;
        }
        if (gnu_hash && exports > 1)
        {
            // A counting sort by bucket, stable in the exports' order within one.
            uint32_t* counts = arena_push(layout->arena, sizeof(uint32_t) * (gnu_buckets + 1), 8);
            uint32_t* sorted = arena_push(layout->arena, sizeof(uint32_t) * exports, 8);
            result = counts != 0 && sorted != 0;
            if (result)
            {
                memset(counts, 0, sizeof(uint32_t) * (gnu_buckets + 1));
                for (uint32_t e = 0; e < exports; e += 1)
                {
                    counts[hashes[e] % gnu_buckets] += 1;
                }
                uint32_t at = 0;
                for (uint32_t b = 0; b < gnu_buckets; b += 1)
                {
                    const uint32_t count = counts[b];
                    counts[b] = at;
                    at += count;
                }
                counts[gnu_buckets] = at;
                for (uint32_t e = 0; e < exports; e += 1)
                {
                    sorted[counts[hashes[e] % gnu_buckets]++] = e;
                }
                memcpy(order, sorted, sizeof(uint32_t) * exports);
            }
        }
    }
    uint8_t* dynstr = 0;
    uint8_t* dynsym = 0;
    uint8_t* hash_bytes = 0;
    uint8_t* gnu_hash_bytes = 0;
    uint8_t* versym_bytes = 0;
    uint8_t* verdef_bytes = 0;
    uint8_t* dynamic_bytes = 0;
    uint64_t dynstr_at = 0;
    uint32_t soname_offset = 0;
    if (result)
    {
        dynstr = arena_push(layout->arena, layout->sections[dynstr_slot].size, 1);
        dynsym = arena_push(layout->arena, layout->sections[dynsym_slot].size, 8);
        hash_bytes = sysv_hash ? arena_push(layout->arena, layout->sections[hash_slot].size, 8) : 0;
        gnu_hash_bytes = gnu_hash ? arena_push(layout->arena, layout->sections[gnu_hash_slot].size, 8) : 0;
        versym_bytes = versym_slot != UINT32_MAX ? arena_push(layout->arena, layout->sections[versym_slot].size, 2) : 0;
        verdef_bytes = verdef_slot != UINT32_MAX ? arena_push(layout->arena, layout->sections[verdef_slot].size, 8) : 0;
        dynamic_bytes = arena_push(layout->arena, layout->sections[dynamic_slot].size, 8);
        result = dynstr != 0 && dynsym != 0 && dynamic_bytes != 0 && (!sysv_hash || hash_bytes != 0) && (!gnu_hash || gnu_hash_bytes != 0) &&
                 (versym_slot == UINT32_MAX || versym_bytes != 0) && (verdef_slot == UINT32_MAX || verdef_bytes != 0);
    }
    if (result)
    {
        memset(dynstr, 0, layout->sections[dynstr_slot].size);
        memset(dynsym, 0, layout->sections[dynsym_slot].size);
        if (hash_bytes != 0)
        {
            memset(hash_bytes, 0, layout->sections[hash_slot].size);
        }
        if (gnu_hash_bytes != 0)
        {
            memset(gnu_hash_bytes, 0, layout->sections[gnu_hash_slot].size);
        }
        if (versym_bytes != 0)
        {
            memset(versym_bytes, 0, layout->sections[versym_slot].size);
        }
        if (verdef_bytes != 0)
        {
            memset(verdef_bytes, 0, layout->sections[verdef_slot].size);
        }
        memset(dynamic_bytes, 0, layout->sections[dynamic_slot].size);
        dynstr_at = 1;
        if (dynamic->soname.length != 0)
        {
            soname_offset = (uint32_t)dynstr_at;
            memcpy(dynstr + dynstr_at, dynamic->soname.pointer, dynamic->soname.length);
            dynstr_at += dynamic->soname.length + 1;
        }
        for (uint32_t pos = 0; pos < exports; pos += 1)
        {
            const uint32_t e = order[pos];
            const NameId name = link->symbols.name[dynamic->exports[e]];
            name_offsets[e] = (uint32_t)dynstr_at;
            memcpy(dynstr + dynstr_at, link->names.bytes[name], link->names.length[name]);
            dynstr_at += link->names.length[name] + 1;
        }
        // .dynsym entries and .gnu.version, in the order above.
        Elf64_Sym* dynsym_out = (Elf64_Sym*)dynsym;
        uint64_t* bloom = gnu_hash_bytes != 0 ? (uint64_t*)(gnu_hash_bytes + 16) : 0;
        const uint64_t bloom_words =
            gnu_hash ? (layout->sections[gnu_hash_slot].size - 16 - 4ull * gnu_buckets - 4ull * exports) / (layout->options->elf32 ? 4 : 8) : 0;
        uint32_t* const gnu_buckets_at =
            gnu_hash_bytes != 0 ? (uint32_t*)(gnu_hash_bytes + 16 + (layout->options->elf32 ? 4 : 8) * bloom_words) : 0;
        uint32_t* const gnu_chain = gnu_hash_bytes != 0 ? gnu_buckets_at + gnu_buckets : 0;
        if (gnu_hash_bytes != 0)
        {
            const uint32_t header[4] = { gnu_buckets, 1, (uint32_t)bloom_words, 26 };
            memcpy(gnu_hash_bytes, header, sizeof(header));
        }
        uint32_t* const sysv_buckets_at = hash_bytes != 0 ? (uint32_t*)(hash_bytes + 8) : 0;
        const uint32_t sysv_buckets_count = sysv_hash ? (uint32_t)(exports / 2 + 1) : 0;
        uint32_t* const sysv_chain = hash_bytes != 0 ? sysv_buckets_at + sysv_buckets_count : 0;
        if (hash_bytes != 0)
        {
            const uint32_t header[2] = { sysv_buckets_count, 1 + exports };
            memcpy(hash_bytes, header, sizeof(header));
        }
        for (uint32_t pos = 0; pos < exports; pos += 1)
        {
            const uint32_t e = order[pos];
            const SymbolId symbol = dynamic->exports[e];
            const AtomId atom = link->symbols.atom[symbol];
            uint16_t shndx = SHN_UNDEF;
            uint64_t value = 0;
            if (atom != 0 && atom_section[atom] != UINT32_MAX)
            {
                shndx = (uint16_t)header_index[atom_section[atom]];
                value = link->atoms.address[atom] + link->symbols.value[symbol];
            }
            else if (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE || atom == 0)
            {
                uint64_t absolute = link->symbols.value[symbol];
                bool placed = false;
                if (atom == 0 && link->symbols.source[symbol] != BUSTER_LINK_SOURCE_ABSOLUTE)
                {
                    placed = executable_script_symbol_value(layout, symbol, &absolute);
                }
                if (placed || link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE)
                {
                    value = absolute;
                    for (uint32_t s2 = 0; s2 < layout->section_count && shndx == SHN_UNDEF; s2 += 1)
                    {
                        const ExecutableScriptOutSection* section = &layout->sections[s2];
                        if (section->alloc && header_index[s2] != 0 && absolute >= section->vma && absolute - section->vma <= section->size)
                        {
                            shndx = (uint16_t)header_index[s2];
                            value = absolute - section->vma;
                        }
                    }
                    if (shndx == SHN_UNDEF)
                    {
                        shndx = SHN_ABS;
                    }
                }
                else
                {
                    result = false;
                }
            }
            if (result && layout->options->elf32 &&
                ((int64_t)(int32_t)value != (int64_t)value || (int64_t)(int32_t)link->symbols.size[symbol] != (int64_t)link->symbols.size[symbol]))
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, symbol, 0, 0);
                result = false;
            }
            if (result)
            {
                if (layout->options->elf32)
                {
                    Elf32_Sym* out32 = (Elf32_Sym*)dynsym;
                    out32[1 + pos] = (Elf32_Sym){
                        .st_name = name_offsets[e],
                        .st_value = (uint32_t)value,
                        .st_size = (uint32_t)link->symbols.size[symbol],
                        .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
                        .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                        .st_shndx = shndx,
                    };
                }
                else
                {
                    dynsym_out[1 + pos] = (Elf64_Sym){
                        .st_name = name_offsets[e],
                        .st_info = (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
                        .st_other = (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT),
                        .st_shndx = shndx,
                        .st_value = value,
                        .st_size = link->symbols.size[symbol],
                    };
                }
                if (versym_bytes != 0)
                {
                    const uint16_t version = dynamic->export_versions != 0 ? dynamic->export_versions[e] : 0;
                    const uint16_t ndx = (uint16_t)(version & 0x7fff);
                    ((uint16_t*)versym_bytes)[1 + pos] = ndx > VER_NDX_GLOBAL ? version : VER_NDX_GLOBAL;
                }
                if (gnu_hash_bytes != 0)
                {
                    const uint32_t hash = hashes[e];
                    const uint32_t bucket = hash % gnu_buckets;
                    if (gnu_buckets_at[bucket] == 0)
                    {
                        gnu_buckets_at[bucket] = 1 + pos;
                    }
                    const bool last = pos + 1 == exports || hashes[order[pos + 1]] % gnu_buckets != bucket;
                    gnu_chain[pos] = last ? hash | 1 : hash & ~1u;
                    if (layout->options->elf32)
                    {
                        uint32_t* const bloom32 = (uint32_t*)(gnu_hash_bytes + 16);
                        bloom32[(hash / 32) % bloom_words] |= (1u << (hash % 32)) | (1u << ((hash >> 26) % 32));
                    }
                    else
                    {
                        bloom[(hash / 64) % bloom_words] |= (1ull << (hash % 64)) | (1ull << ((hash >> 26) % 64));
                    }
                }
                if (hash_bytes != 0)
                {
                    const NameId name = link->symbols.name[symbol];
                    const String8 text = { .pointer = (char*)link->names.bytes[name], .length = link->names.length[name] };
                    const uint32_t bucket = executable_elf_hash(text) % sysv_buckets_count;
                    sysv_chain[1 + pos] = sysv_buckets_at[bucket];
                    sysv_buckets_at[bucket] = 1 + pos;
                }
            }
        }
        // .gnu.version_d, as the fixed writer lays it out.
        if (result && verdef_bytes != 0)
        {
            const uint64_t first_at = (uint64_t)dynamic->version_def_count * sizeof(Elf64_Verdef);
            uint32_t auxiliary = 0;
            for (uint32_t d = 0; result && d < dynamic->version_def_count; d += 1)
            {
                const ExecutableVersionDef* definition = &dynamic->version_defs[d];
                const bool has_parent = definition->parent.length != 0;
                const uint32_t name_offset = (uint32_t)dynstr_at;
                memcpy(dynstr + dynstr_at, definition->name.pointer, definition->name.length);
                dynstr_at += definition->name.length + 1;
                uint32_t parent_offset = 0;
                if (has_parent)
                {
                    parent_offset = (uint32_t)dynstr_at;
                    memcpy(dynstr + dynstr_at, definition->parent.pointer, definition->parent.length);
                    dynstr_at += definition->parent.length + 1;
                }
                const Elf64_Verdef entry = {
                    .vd_version = VER_DEF_CURRENT,
                    .vd_flags = definition->flags,
                    .vd_ndx = (uint16_t)(d + 1),
                    .vd_cnt = (uint16_t)(has_parent ? 2 : 1),
                    .vd_hash = executable_elf_hash(definition->name),
                    .vd_aux = (uint32_t)(first_at + (uint64_t)auxiliary * sizeof(Elf64_Verdaux) - (uint64_t)d * sizeof(Elf64_Verdef)),
                    .vd_next = d + 1 < dynamic->version_def_count ? sizeof(Elf64_Verdef) : 0,
                };
                memcpy(verdef_bytes + (uint64_t)d * sizeof(Elf64_Verdef), &entry, sizeof(entry));
                const Elf64_Verdaux name_aux = { .vda_name = name_offset, .vda_next = has_parent ? sizeof(Elf64_Verdaux) : 0 };
                memcpy(verdef_bytes + first_at + (uint64_t)auxiliary * sizeof(Elf64_Verdaux), &name_aux, sizeof(name_aux));
                auxiliary += 1;
                if (has_parent)
                {
                    const Elf64_Verdaux parent_aux = { .vda_name = parent_offset, .vda_next = 0 };
                    memcpy(verdef_bytes + first_at + (uint64_t)auxiliary * sizeof(Elf64_Verdaux), &parent_aux, sizeof(parent_aux));
                    auxiliary += 1;
                }
            }
        }
        // .dynamic, in GNU ld's order for this shape.
        if (result && layout->options->elf32)
        {
            Elf32_Dyn* entries = (Elf32_Dyn*)dynamic_bytes;
            uint32_t at = 0;
            const ExecutableScriptOutSection* dynsym_section = &layout->sections[dynsym_slot];
            const ExecutableScriptOutSection* dynstr_section = &layout->sections[dynstr_slot];
            if (dynamic->soname.length != 0)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_SONAME, .d_un.d_val = soname_offset };
            }
            if (dynamic->symbolic == 3)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_SYMBOLIC, .d_un.d_val = 0 };
            }
            if (sysv_hash)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_HASH, .d_un.d_ptr = (Elf32_Addr)layout->sections[hash_slot].vma };
            }
            if (gnu_hash)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_GNU_HASH, .d_un.d_ptr = (Elf32_Addr)layout->sections[gnu_hash_slot].vma };
            }
            entries[at++] = (Elf32_Dyn){ .d_tag = DT_STRTAB, .d_un.d_ptr = (Elf32_Addr)dynstr_section->vma };
            entries[at++] = (Elf32_Dyn){ .d_tag = DT_SYMTAB, .d_un.d_ptr = (Elf32_Addr)dynsym_section->vma };
            entries[at++] = (Elf32_Dyn){ .d_tag = DT_STRSZ, .d_un.d_val = (Elf32_Word)dynstr_section->size };
            entries[at++] = (Elf32_Dyn){ .d_tag = DT_SYMENT, .d_un.d_val = sizeof(Elf32_Sym) };
            if (versym_slot != UINT32_MAX)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_VERDEF, .d_un.d_ptr = (Elf32_Addr)layout->sections[verdef_slot].vma };
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_VERDEFNUM, .d_un.d_val = dynamic->version_def_count };
            }
            if (dynamic->symbolic == 3)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_FLAGS, .d_un.d_val = DF_SYMBOLIC };
            }
            if (dynamic->flags_1 != 0)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_FLAGS_1, .d_un.d_val = (Elf32_Word)dynamic->flags_1 };
            }
            if (versym_slot != UINT32_MAX)
            {
                entries[at++] = (Elf32_Dyn){ .d_tag = DT_VERSYM, .d_un.d_ptr = (Elf32_Addr)layout->sections[versym_slot].vma };
            }
            entries[at++] = (Elf32_Dyn){ .d_tag = DT_NULL, .d_un.d_val = 0 };
            result = at * sizeof(Elf32_Dyn) <= layout->sections[dynamic_slot].size;
        }
        else if (result)
        {
            Elf64_Dyn* entries = (Elf64_Dyn*)dynamic_bytes;
            uint32_t at = 0;
            const ExecutableScriptOutSection* dynsym_section = &layout->sections[dynsym_slot];
            const ExecutableScriptOutSection* dynstr_section = &layout->sections[dynstr_slot];
            if (dynamic->soname.length != 0)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_SONAME, .d_un.d_val = soname_offset };
            }
            if (dynamic->symbolic == 3)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_SYMBOLIC, .d_un.d_val = 0 };
            }
            if (sysv_hash)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_HASH, .d_un.d_ptr = layout->sections[hash_slot].vma };
            }
            if (gnu_hash)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_GNU_HASH, .d_un.d_ptr = layout->sections[gnu_hash_slot].vma };
            }
            entries[at++] = (Elf64_Dyn){ .d_tag = DT_STRTAB, .d_un.d_ptr = dynstr_section->vma };
            entries[at++] = (Elf64_Dyn){ .d_tag = DT_SYMTAB, .d_un.d_ptr = dynsym_section->vma };
            entries[at++] = (Elf64_Dyn){ .d_tag = DT_STRSZ, .d_un.d_val = dynstr_section->size };
            entries[at++] = (Elf64_Dyn){ .d_tag = DT_SYMENT, .d_un.d_val = sizeof(Elf64_Sym) };
            if (versym_slot != UINT32_MAX)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_VERDEF, .d_un.d_ptr = layout->sections[verdef_slot].vma };
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_VERDEFNUM, .d_un.d_val = dynamic->version_def_count };
            }
            if (dynamic->symbolic == 3)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_FLAGS, .d_un.d_val = DF_SYMBOLIC };
            }
            if (dynamic->flags_1 != 0)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_FLAGS_1, .d_un.d_val = dynamic->flags_1 };
            }
            if (versym_slot != UINT32_MAX)
            {
                entries[at++] = (Elf64_Dyn){ .d_tag = DT_VERSYM, .d_un.d_ptr = layout->sections[versym_slot].vma };
            }
            entries[at++] = (Elf64_Dyn){ .d_tag = DT_NULL, .d_un.d_val = 0 };
            result = at * sizeof(Elf64_Dyn) <= layout->sections[dynamic_slot].size;
        }
        if (result)
        {
            layout->dyn_entries[dynsym_slot] = dynsym;
            layout->dyn_entries[dynstr_slot] = dynstr;
            if (sysv_hash)
            {
                layout->dyn_entries[hash_slot] = hash_bytes;
            }
            if (gnu_hash)
            {
                layout->dyn_entries[gnu_hash_slot] = gnu_hash_bytes;
            }
            if (versym_slot != UINT32_MAX)
            {
                layout->dyn_entries[versym_slot] = versym_bytes;
                layout->dyn_entries[verdef_slot] = verdef_bytes;
            }
            layout->dyn_entries[dynamic_slot] = dynamic_bytes;
        }
    }
    return result && !layout->failed;
}

// A shared image's dynamic contents; an image with none keeps only the layout's state.
static bool executable_script_dynamic_fill(ExecutableScriptLayout* layout, const uint32_t* header_index)
{
    bool result = !layout->failed;
    if (layout->options->dynamic != NULL && layout->options->dynamic->shared)
    {
        result = executable_script_dynamic_fill_active(layout, header_index);
    }
    return result;
}

// The generated tables' sizes: .symtab/.strtab/.shstrtab slots found or appended at their script places, after a section
// of its own for the build-id note where the script's PT_NOTE has no section to hold it.
static bool executable_script_tables(ExecutableScriptLayout* layout)
{
    const LinkerScript* script = layout->options->script;
    const Link* link = layout->link;
    bool result = !layout->failed;
    // No PT_NOTE in the script (the kernel's setup script has no PHDRS at all): GNU ld writes no build-id
    // there, and an appended note section past .bss would push setup.bin past its setup_size.
    if (!layout->build_id_noted && executable_script_note_phdr(layout) != NULL)
    {
        uint32_t index = 0;
        result = result && executable_script_append_section(layout, (String8){ .pointer = (char*)".note.gnu.build-id", .length = strlen(".note.gnu.build-id") }, NULL, &index);
        if (result)
        {
            ExecutableScriptOutSection* section = &layout->sections[index];
            uint64_t vma = layout->dot;
            result = executable_script_align_up(vma, 4, &vma);
            if (result)
            {
                section->vma = vma;
                section->lma = vma - layout->last_delta;
                section->size = BUSTER_EXECUTABLE_SCRIPT_NOTE_BYTES;
                section->align = 4;
                section->type = SHT_NOTE;
                section->flags = SHF_ALLOC;
                section->alloc = true;
                section->build_id_note = true;
                layout->dot = vma + BUSTER_EXECUTABLE_SCRIPT_NOTE_BYTES;
            }
        }
    }
    static const char* const table_names[] = { ".symtab", ".strtab", ".shstrtab" };
    for (uint32_t t = 0; result && t < 3; t += 1)
    {
        const String8 name = { .pointer = (char*)table_names[t], .length = strlen(table_names[t]) };
        uint32_t index = executable_script_section_index(layout, name);
        if (index == UINT32_MAX)
        {
            result = executable_script_append_section(layout, name, NULL, &index);
        }
        if (result)
        {
            ExecutableScriptOutSection* section = &layout->sections[index];
            section->generated = true;
            section->alloc = false;
            section->vma = 0;
            section->lma = 0;
            section->type = t == 0 ? SHT_SYMTAB : SHT_STRTAB;
            section->align = t == 0 ? 8 : 1;
        }
    }
    // A shared image's dynamic sections, generated here and filled by executable_script_dynamic_fill: the
    // exports' .dynsym and .dynstr, the hash tables the style asks for, the version tables, and .dynamic.
    const ExecutableDynamic* shared = layout->options->dynamic != NULL && layout->options->dynamic->shared ? layout->options->dynamic : 0;
    if (result && shared != 0)
    {
        const bool sysv_hash = layout->options->hash_style == 1 || layout->options->hash_style == 2;
        const bool gnu_hash = layout->options->hash_style != 1;
        const bool versions = shared->version_def_count != 0;
        struct
        {
            const char* name;
            uint32_t type;
            uint64_t entsize;
            uint64_t align;
            uint64_t size;
            uint32_t* slot;
        } dyn_specs[7];
        uint32_t dyn_count = 0;
        uint32_t dynsym_slot = UINT32_MAX;
        uint32_t dynstr_slot = UINT32_MAX;
        uint32_t hash_slot = UINT32_MAX;
        uint32_t gnu_hash_slot = UINT32_MAX;
        uint32_t versym_slot = UINT32_MAX;
        uint32_t verdef_slot = UINT32_MAX;
        uint32_t dynamic_slot = UINT32_MAX;
        uint64_t dynstr_size = 1 + (shared->soname.length != 0 ? shared->soname.length + 1 : 0);
        for (uint32_t e = 0; e < shared->export_count; e += 1)
        {
            dynstr_size += link->names.length[link->symbols.name[shared->exports[e]]] + 1;
        }
        uint64_t verdef_auxiliaries = 0;
        for (uint32_t d = 0; d < shared->version_def_count; d += 1)
        {
            dynstr_size += shared->version_defs[d].name.length + 1 + (shared->version_defs[d].parent.length != 0 ? shared->version_defs[d].parent.length + 1 : 0);
            verdef_auxiliaries += 1 + (shared->version_defs[d].parent.length != 0 ? 1 : 0);
        }
        const uint64_t exports = shared->export_count;
        const uint32_t gnu_buckets = gnu_hash ? executable_gnu_hash_buckets(exports) : 0;
        uint64_t bloom_words = 1;
        while (gnu_hash && exports != 0 && bloom_words <= exports * 12 / 64)
        {
            bloom_words *= 2;
        }
        const uint32_t sysv_buckets = sysv_hash ? (uint32_t)(exports / 2 + 1) : 0;
        uint32_t dyn_entries = 1 + 4;
        dyn_entries += shared->soname.length != 0 ? 1 : 0;
        dyn_entries += shared->symbolic == 3 ? 2 : 0;
        dyn_entries += shared->flags_1 != 0 ? 1 : 0;
        dyn_entries += sysv_hash ? 1 : 0;
        dyn_entries += gnu_hash ? 1 : 0;
        dyn_entries += versions ? 3 : 0;
        dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".dynsym", SHT_DYNSYM, layout->options->elf32 ? sizeof(Elf32_Sym) : sizeof(Elf64_Sym),
                                                        layout->options->elf32 ? 4 : 8,
                                                        (1 + exports) * (layout->options->elf32 ? sizeof(Elf32_Sym) : sizeof(Elf64_Sym)), &dynsym_slot };
        dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".dynstr", SHT_STRTAB, 0, 1, dynstr_size, &dynstr_slot };
        if (sysv_hash)
        {
            dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".hash", SHT_HASH, 4, layout->options->elf32 ? 4 : 8, (2ull + sysv_buckets + 1 + exports) * 4, &hash_slot };
        }
        if (gnu_hash)
        {
            dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".gnu.hash", SHT_GNU_HASH, 0, layout->options->elf32 ? 4 : 8,
                                                            16 + (layout->options->elf32 ? 4 : 8) * bloom_words + 4ull * gnu_buckets + 4 * exports, &gnu_hash_slot };
        }
        if (versions)
        {
            dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".gnu.version", 0x6fffffff /* SHT_GNU_versym */, 2, 2, (1 + exports) * 2, &versym_slot };
            dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".gnu.version_d", 0x6ffffffd /* SHT_GNU_verdef */, 0, layout->options->elf32 ? 4 : 8,
                                                              (uint64_t)shared->version_def_count * sizeof(Elf64_Verdef) + verdef_auxiliaries * sizeof(Elf64_Verdaux),
                                                              &verdef_slot };
        }
        dyn_specs[dyn_count++] = (typeof(dyn_specs[0])){ ".dynamic", SHT_DYNAMIC, layout->options->elf32 ? sizeof(Elf32_Dyn) : sizeof(Elf64_Dyn),
                                                        layout->options->elf32 ? 4 : 8,
                                                        (uint64_t)dyn_entries * (layout->options->elf32 ? sizeof(Elf32_Dyn) : sizeof(Elf64_Dyn)), &dynamic_slot };
        for (uint32_t t = 0; result && t < dyn_count; t += 1)
        {
            const String8 name = { .pointer = (char*)dyn_specs[t].name, .length = strlen(dyn_specs[t].name) };
            uint32_t index = executable_script_section_index(layout, name);
            const bool fresh = index == UINT32_MAX;
            if (fresh)
            {
                result = executable_script_append_section(layout, name, NULL, &index);
            }
            if (result)
            {
                ExecutableScriptOutSection* section = &layout->sections[index];
                section->generated = true;
                section->alloc = true;
                if (fresh)
                {
                    section->vma = 0;
                    section->lma = 0;
                }
                section->type = dyn_specs[t].type;
                section->entsize = dyn_specs[t].entsize;
                section->align = dyn_specs[t].align;
                section->size = dyn_specs[t].size;
                *dyn_specs[t].slot = index;
            }
        }
        if (result)
        {
            layout->sections[dynsym_slot].link_index = dynstr_slot;
            layout->sections[dynsym_slot].info = 1;
            if (sysv_hash)
            {
                layout->sections[hash_slot].link_index = dynsym_slot;
            }
            if (gnu_hash)
            {
                layout->sections[gnu_hash_slot].link_index = dynsym_slot;
            }
            if (versions)
            {
                layout->sections[versym_slot].link_index = dynsym_slot;
                layout->sections[verdef_slot].link_index = dynstr_slot;
                layout->sections[verdef_slot].info = shared->version_def_count;
            }
            layout->sections[dynamic_slot].link_index = dynstr_slot;
        }
    }
    // DWARF sections, as GNU ld orphans them: one per debug kind the inputs produced, unless the script
    // discards the name. Their bytes are filled after the segments (executable_script_debug_fill).
    const ExecutableDebugSections* debug = layout->options->debug_sections;
    if (result && debug != NULL)
    {
        for (uint32_t kind = 0; result && kind < BUSTER_EXECUTABLE_DEBUG_KINDS; kind += 1)
        {
            if (debug->sizes[kind] == 0)
            {
                continue;
            }
            const char* text = executable_section_names[EXECUTABLE_SECTION_DEBUG_INFO + kind];
            const String8 name = { .pointer = (char*)text, .length = strlen(text) };
            bool discarded = false;
            for (uint32_t i = 0; !discarded && i < script->item_count; i += 1)
            {
                const LinkerScriptItem* item = &script->items[i];
                if (item->kind != BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
                {
                    continue;
                }
                for (uint32_t t = 0; !discarded && t < item->stmt_count; t += 1)
                {
                    const LinkerScriptStmt* stmt = &item->stmts[t];
                    if (stmt->kind != BUSTER_LINKER_SCRIPT_STMT_SECTION || !linker_script_name_is(stmt->section.name, "/DISCARD/"))
                    {
                        continue;
                    }
                    for (uint32_t c = 0; !discarded && c < stmt->section.content_count; c += 1)
                    {
                        const LinkerScriptContent* content = &stmt->section.contents[c];
                        for (uint32_t pat = 0; !discarded && pat < content->pattern_count; pat += 1)
                        {
                            discarded = linker_script_glob(content->patterns[pat].text, name);
                        }
                    }
                }
            }
            if (discarded)
            {
                continue;
            }
            uint32_t index = 0;
            result = executable_script_append_section(layout, name, NULL, &index);
            if (result)
            {
                ExecutableScriptOutSection* section = &layout->sections[index];
                section->generated = true;
                section->alloc = false;
                section->vma = 0;
                section->lma = 0;
                section->type = SHT_PROGBITS;
                section->align = debug->alignments[kind] != 0 ? debug->alignments[kind] : 1;
                section->size = debug->sizes[kind];
                layout->debug_slots[kind] = index;
            }
        }
    }
    uint64_t emitted_sections = 0;
    for (uint32_t i = 0; i < layout->section_count; i += 1)
    {
        emitted_sections += executable_script_section_emitted(&layout->sections[i]) ? 1 : 0;
    }
    uint64_t emitted_symbols = 0;
    uint64_t locals = 0;
    uint64_t strtab_size = 1;
    for (SymbolId symbol = 1; result && symbol < link->symbols.count; symbol += 1)
    {
        if (executable_script_symbol_emitted(layout, symbol))
        {
            emitted_symbols += 1;
            locals += executable_symbol_is_local(link->symbols.flags[symbol]) ? 1 : 0;
            strtab_size += link->names.length[link->symbols.name[symbol]] + 1;
        }
    }
    uint64_t shstrtab_size = 1;
    for (uint32_t i = 0; i < layout->section_count; i += 1)
    {
        if (executable_script_section_emitted(&layout->sections[i]))
        {
            shstrtab_size += layout->sections[i].name.length + 1;
            strtab_size += layout->sections[i].name.length + 1;
        }
    }
    const uint32_t symtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".symtab", .length = 7 });
    const uint32_t strtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".strtab", .length = 7 });
    const uint32_t shstrtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".shstrtab", .length = 9 });
    if (result)
    {
        ExecutableScriptOutSection* symtab = &layout->sections[symtab_index];
        symtab->size = (1 + emitted_sections + emitted_symbols) * (layout->options->elf32 ? sizeof(Elf32_Sym) : sizeof(Elf64_Sym));
        symtab->link_index = strtab_index;
        symtab->info = (uint32_t)(1 + emitted_sections + locals);
        layout->sections[strtab_index].size = strtab_size;
        layout->sections[shstrtab_index].size = shstrtab_size;
    }
    return result && !layout->failed;
}

// Segments and file offsets: the script's PHDRS first, unassigned alloc sections extending the load segment
// they continue (or starting a new one), file offsets congruent to each segment's virtual address.
static bool executable_script_segments(ExecutableScriptLayout* layout)
{
    const LinkerScript* script = layout->options->script;
    bool result = !layout->failed;
    for (uint32_t i = 0; result && i < script->phdr_count; i += 1)
    {
        result = executable_script_reserve(layout, (void**)&layout->segments, &layout->segment_count, &layout->segment_capacity,
                                           sizeof(ExecutableScriptSegment));
        if (result)
        {
            layout->segments[layout->segment_count++] = (ExecutableScriptSegment){
                .name = script->phdrs[i].name,
                .type = script->phdrs[i].type,
                .flags = script->phdrs[i].has_flags ? script->phdrs[i].flags : 0,
                .vaddr = UINT64_MAX,
                .paddr = UINT64_MAX,
                .from_script = true,
                .has_flags = script->phdrs[i].has_flags,
            };
        }
    }
    uint64_t* masks = arena_push(layout->arena, sizeof(uint64_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    uint64_t* vend = arena_push(layout->arena, sizeof(uint64_t) * 64, 8);
    uint64_t* lend = arena_push(layout->arena, sizeof(uint64_t) * 64, 8);
    uint64_t* seg_align = arena_push(layout->arena, sizeof(uint64_t) * 64, 8);
    result = result && masks != NULL && vend != NULL && lend != NULL && seg_align != NULL;
    if (result)
    {
        memset(masks, 0, sizeof(uint64_t) * layout->section_count);
        memset(vend, 0, sizeof(uint64_t) * 64);
        memset(lend, 0, sizeof(uint64_t) * 64);
        memset(seg_align, 0, sizeof(uint64_t) * 64);
    }
    // A section without a :phdr list takes the last one before it, as GNU ld and lld place it, also where the layout drops
    // the empty section that has the list. One before every list takes the first, and none takes a PT_INTERP (GNU ld's).
    // In a list, NONE stands for no segment: the section is in the file alone.
    const LinkerScriptSection* listed = NULL;
    for (uint32_t i = 0; listed == NULL && i < layout->section_count; i += 1)
    {
        const LinkerScriptSection* section = layout->sections[i].script;
        listed = section != NULL && section->phdr_count != 0 ? section : NULL;
    }
    for (uint32_t i = 0; result && i < layout->section_count; i += 1)
    {
        ExecutableScriptOutSection* section = &layout->sections[i];
        const bool lists = section->script != NULL && section->script->phdr_count != 0;
        listed = lists ? section->script : listed;
        if (!section->alloc || !executable_script_section_emitted(section))
        {
            continue;
        }
        bool has_load = false;
        bool unloaded = false;
        if (listed != NULL)
        {
            for (uint32_t p = 0; result && p < listed->phdr_count; p += 1)
            {
                const String8 name = listed->phdrs[p];
                uint32_t seg = UINT32_MAX;
                for (uint32_t s = 0; seg == UINT32_MAX && s < layout->segment_count; s += 1)
                {
                    const String8 segment_name = layout->segments[s].name;
                    seg = segment_name.length == name.length && (name.length == 0 || memcmp(segment_name.pointer, name.pointer, name.length) == 0) ? s
                                                                                                                                                 : UINT32_MAX;
                }
                if (seg == UINT32_MAX && linker_script_name_is(name, "NONE"))
                {
                    unloaded = true;
                }
                else if (seg == UINT32_MAX)
                {
                    executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
                    result = false;
                }
                else if (lists || layout->segments[seg].type != PT_INTERP)
                {
                    if (layout->segments[seg].type == PT_LOAD)
                    {
                        has_load = true;
                    }
                    if (seg >= 64)
                    {
                        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
                        result = false;
                    }
                    else
                    {
                        masks[i] |= 1ull << seg;
                    }
                }
            }
        }
        if (result && !has_load && !unloaded)
        {
            // The preceding load segment by address, gap or not, as GNU ld assigns unassigned sections to the
            // segment their address continues (the flags need not match: .init.text joins the RW data segment),
            // when the section's LMA continues that segment's LMA by the same delta: a section whose AT breaks
            // the delta starts its own load segment (#5054), its file offset following its VMA, not its LMA.
            uint32_t best = UINT32_MAX;
            for (uint32_t s = 0; s < layout->segment_count; s += 1)
            {
                if (layout->segments[s].type == PT_LOAD && layout->segments[s].vaddr != UINT64_MAX && layout->segments[s].vaddr <= section->vma &&
                    (int64_t)(section->lma - section->vma) == (int64_t)(layout->segments[s].paddr - layout->segments[s].vaddr) &&
                    (best == UINT32_MAX || layout->segments[s].vaddr > layout->segments[best].vaddr))
                {
                    best = s;
                }
            }
            if (best == UINT32_MAX)
            {
                if (layout->segment_count >= 64)
                {
                    executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
                    result = false;
                }
                else
                {
                    best = layout->segment_count;
                    result = executable_script_reserve(layout, (void**)&layout->segments, &layout->segment_count, &layout->segment_capacity,
                                                       sizeof(ExecutableScriptSegment));
                    if (result)
                    {
                        layout->segments[layout->segment_count++] = (ExecutableScriptSegment){
                            .type = PT_LOAD,
                            .flags = PF_R | ((section->flags & SHF_WRITE) != 0 ? PF_W : 0) | ((section->flags & SHF_EXECINSTR) != 0 ? PF_X : 0),
                            .vaddr = UINT64_MAX,
                            .paddr = UINT64_MAX,
                        };
                    }
                    else
                    {
                        best = UINT32_MAX;
                    }
                }
            }
            if (result && best != UINT32_MAX)
            {
                masks[i] |= 1ull << best;
            }
        }
        for (uint32_t s = 0; result && s < layout->segment_count; s += 1)
        {
            if ((masks[i] & (1ull << s)) != 0)
            {
                ExecutableScriptSegment* segment = &layout->segments[s];
                // The physical address is the first section's, as in GNU ld and lld: a later one's AT may break the delta.
                segment->paddr = section->vma < segment->vaddr ? section->lma : segment->paddr;
                segment->vaddr = section->vma < segment->vaddr ? section->vma : segment->vaddr;
                vend[s] = section->vma + section->size > vend[s] ? section->vma + section->size : vend[s];
                lend[s] = section->lma + section->size > lend[s] ? section->lma + section->size : lend[s];
                seg_align[s] = section->align > seg_align[s] ? section->align : seg_align[s];
                if (!segment->has_flags)
                {
                    // No declared FLAGS: the segment's flags are its sections', as GNU ld derives them.
                    segment->flags |= PF_R | ((section->flags & SHF_WRITE) != 0 ? PF_W : 0) |
                                      ((section->flags & SHF_EXECINSTR) != 0 ? PF_X : 0);
                }
            }
        }
    }
    const uint32_t header_slot = executable_script_section_index(layout, (String8){ .pointer = (char*)".eh_frame_hdr", .length = 13 });
    const ExecutableScriptOutSection* header = header_slot != UINT32_MAX ? &layout->sections[header_slot] : NULL;
    if (result && script->phdr_count == 0 && layout->eh_frame_hdr_count != 0 && header != NULL && header->generated && header->alloc &&
        executable_script_section_emitted(header))
    {
        // No PHDRS: the synthesized .eh_frame_hdr gets its PT_GNU_EH_FRAME, as GNU ld adds it (#5201). With PHDRS the
        // script declares it or goes without, as GNU ld leaves it.
        if (layout->segment_count >= 64)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
            result = false;
        }
        else
        {
            const uint32_t s = layout->segment_count;
            result = executable_script_reserve(layout, (void**)&layout->segments, &layout->segment_count, &layout->segment_capacity,
                                               sizeof(ExecutableScriptSegment));
            if (result)
            {
                layout->segments[layout->segment_count++] = (ExecutableScriptSegment){
                    .type = PT_GNU_EH_FRAME,
                    .flags = PF_R,
                    .vaddr = header->vma,
                    .paddr = header->lma,
                    .has_flags = true,
                };
                vend[s] = header->vma + header->size;
                lend[s] = header->lma + header->size;
                seg_align[s] = header->align;
                masks[header_slot] |= 1ull << s;
            }
        }
    }
    uint32_t emitted_segments = 0;
    for (uint32_t s = 0; s < layout->segment_count; s += 1)
    {
        // PT_GNU_STACK is empty by design (it names no sections) yet GNU ld emits it as declared.
        if (vend[s] == 0 && layout->segments[s].type != PT_PHDR && layout->segments[s].type != PT_GNU_STACK)
        {
            layout->segments[s].type = 0;
        }
        else
        {
            emitted_segments += 1;
            if (vend[s] == 0)
            {
                layout->segments[s].vaddr = 0;
                layout->segments[s].paddr = 0;
            }
            layout->segments[s].memsz = vend[s] - layout->segments[s].vaddr;
        }
    }
    layout->headers_end = (layout->options->elf32 ? sizeof(Elf32_Ehdr) : sizeof(Elf64_Ehdr)) +
                          (uint64_t)emitted_segments * (layout->options->elf32 ? sizeof(Elf32_Phdr) : sizeof(Elf64_Phdr));
    const uint64_t load_align = layout->options->max_page_size != 0 ? layout->options->max_page_size : 0x1000;
    uint32_t order[64];
    uint32_t order_count = 0;
    for (uint32_t s = 0; s < layout->segment_count && order_count < 64; s += 1)
    {
        if (layout->segments[s].type != 0 && layout->segments[s].type != PT_PHDR)
        {
            order[order_count++] = s;
        }
    }
    for (uint32_t i = 1; i < order_count; i += 1)
    {
        const uint32_t segment = order[i];
        uint32_t j = i;
        while (j > 0 && layout->segments[order[j - 1]].vaddr > layout->segments[segment].vaddr)
        {
            order[j] = order[j - 1];
            j -= 1;
        }
        order[j] = segment;
    }
    uint64_t cursor = layout->headers_end;
    uint8_t* file_placed = result ? arena_push(layout->arena, layout->section_count != 0 ? layout->section_count : 1, 1) : NULL;
    result = result && file_placed != NULL;
    if (result && layout->section_count != 0)
    {
        memset(file_placed, 0, layout->section_count);
    }
    for (uint32_t o = 0; result && o < order_count; o += 1)
    {
        ExecutableScriptSegment* segment = &layout->segments[order[o]];
        segment->align = segment->type == PT_LOAD ? load_align
                                                   : seg_align[order[o]] != 0
                                                         ? seg_align[order[o]]
                                                         : segment->type == PT_GNU_STACK && !layout->options->elf32 ? 8 : 4;
        uint64_t offset = cursor;
        result = executable_script_align_up(offset, segment->align, &offset);
        if (result)
        {
            // The smallest offset at or after the cursor congruent to the segment's VMA (#5054): a segment
            // starting mid-page after its predecessor stays in that page's file image, as GNU ld lays it out,
            // rather than padding to the next page (which would put a second image of the page in the file).
            const uint64_t want = segment->vaddr % segment->align;
            offset = cursor + (want + segment->align - cursor % segment->align) % segment->align;
            // A section in two segments (a .notes in its PT_LOAD and its PT_NOTE) keeps the file offset the
            // first segment gave it: a later segment overlapping it (PT_NOTE over the LOAD) takes that same
            // offset for its own, rather than a fresh cursor position past the section's end.
            for (uint32_t i = 0; i < layout->section_count; i += 1)
            {
                const ExecutableScriptOutSection* section = &layout->sections[i];
                if (file_placed[i] != 0 && (masks[i] & (1ull << order[o])) != 0)
                {
                    offset = section->file_offset - (section->vma - segment->vaddr);
                    break;
                }
            }
            segment->offset = offset;
            uint64_t filesz_end = offset;
            for (uint32_t i = 0; i < layout->section_count; i += 1)
            {
                ExecutableScriptOutSection* section = &layout->sections[i];
                if ((masks[i] & (1ull << order[o])) != 0)
                {
                    if (file_placed[i] == 0)
                    {
                        // By the address that the loader maps the byte at, not the LMA, whose delta an AT may break.
                        section->file_offset = offset + (section->vma - segment->vaddr);
                        file_placed[i] = 1;
                    }
                    if (section->type != SHT_NOBITS)
                    {
                        filesz_end = section->file_offset + section->size > filesz_end ? section->file_offset + section->size : filesz_end;
                    }
                }
            }
            segment->filesz = filesz_end - offset;
            cursor = filesz_end > cursor ? filesz_end : cursor;
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        }
    }
    for (uint32_t i = 0; result && i < layout->section_count; i += 1)
    {
        ExecutableScriptOutSection* section = &layout->sections[i];
        if (masks[i] == 0 && executable_script_section_emitted(section))
        {
            uint64_t offset = cursor;
            result = executable_script_align_up(offset, section->align, &offset);
            if (result)
            {
                section->file_offset = offset;
                if (section->type != SHT_NOBITS)
                {
                    cursor = offset + section->size;
                }
            }
            else
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
            }
        }
    }
    // The headers ride in the first load segment when it starts where they end (offset == VMA, the
    // SIZEOF_HEADERS case): extend it to the file's start, as GNU ld lays the headers into that segment
    // (the vDSO's single PT_LOAD at 0 is what its consumers require).
    {
        uint32_t first_load = UINT32_MAX;
        for (uint32_t s = 0; s < layout->segment_count; s += 1)
        {
            if (layout->segments[s].type == PT_LOAD && layout->segments[s].vaddr != UINT64_MAX &&
                (first_load == UINT32_MAX || layout->segments[s].vaddr < layout->segments[first_load].vaddr))
            {
                first_load = s;
            }
        }
        if (result && first_load != UINT32_MAX)
        {
            ExecutableScriptSegment* segment = &layout->segments[first_load];
            if (segment->offset == segment->vaddr && segment->vaddr >= layout->headers_end && segment->vaddr != 0)
            {
                segment->filesz += segment->vaddr;
                segment->memsz += segment->vaddr;
                if (segment->paddr >= segment->vaddr)
                {
                    segment->paddr -= segment->vaddr;
                }
                segment->vaddr = 0;
                segment->offset = 0;
            }
        }
    }
    for (uint32_t s = 0; s < layout->segment_count; s += 1)
    {
        if (layout->segments[s].type == PT_PHDR)
        {
            layout->segments[s].offset = 0;
            layout->segments[s].filesz = layout->headers_end;
            layout->segments[s].memsz = layout->headers_end;
            layout->segments[s].align = 8;
            for (uint32_t o = 0; o < order_count; o += 1)
            {
                if (layout->segments[order[o]].type == PT_LOAD)
                {
                    layout->segments[s].vaddr = layout->segments[order[o]].vaddr;
                    layout->segments[s].paddr = layout->segments[order[o]].paddr;
                    break;
                }
            }
        }
    }
    if (result && !executable_script_align_up(cursor, 8, &layout->section_headers_offset))
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, 0, 0, 0);
        result = false;
    }
    return result && !layout->failed;
}

// One atom's fixups applied to its copied bytes at full width: a static scripted link's addresses (kernel
// virtual and physical alike) do not fit the fixed layout's 32-bit image-relative patching.
static bool executable_script_patch_atom(ExecutableScriptLayout* layout, AtomId atom, uint8_t* bytes)
{
    const Link* link = layout->link;
    bool result = !layout->failed;
    const uint64_t address = link->atoms.address[atom];
    for (FixupId fixup = link->atoms.fixup_begin[atom]; result && fixup < link->atoms.fixup_begin[atom] + link->atoms.fixup_count[atom]; fixup += 1)
    {
        const uint32_t raw_kind = link->fixups.kind[fixup];
        const uint32_t kind = raw_kind & BUSTER_LINK_FIXUP_KIND;
        const SymbolId target = link->fixups.target[fixup];
        const uint32_t offset = link->fixups.offset[fixup];
        const uint64_t addend = (raw_kind & BUSTER_LINK_FIXUP_WIDE) != 0
                                    ? (uint64_t)(int64_t)link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]]
                                    : (uint64_t)(int64_t)link->fixups.addend[fixup];
        const uint64_t place = address + offset;
        uint64_t symbol = 0;
        if (kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64)
        {
            symbol = link->symbols.size[target];
        }
        else if (kind != BUSTER_LINK_FIXUP_NONE)
        {
            result = executable_script_symbol_value(layout, target, &symbol);
            if (!result)
            {
                layout->result->fixup = fixup;
                layout->result->atom = layout->result->atom != 0 ? layout->result->atom : atom;
            }
        }
        uint64_t value = symbol + addend;
        uint32_t width = 0;
        bool fits = true;
        if (!result)
        {
            // Already failing with the symbol set; keep the loop's stop.
        }
        else if (kind == BUSTER_LINK_FIXUP_NONE)
        {
            width = 0;
        }
        else if (kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PC32)
        {
            value -= place;
            width = 4;
            fits = value + 0x80000000ull <= 0xffffffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_PC64)
        {
            value -= place;
            width = 8;
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS64 || kind == BUSTER_LINK_FIXUP_SIZE64)
        {
            width = 8;
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS32 || kind == BUSTER_LINK_FIXUP_SIZE32)
        {
            width = 4;
            // A 32-bit image's field is its value truncated (a REL addend of -4096 at base 0, a 0x9b000000
            // addend at base 0, both link under GNU ld): fits when the value is a sign-extended 32-bit one.
            fits = layout->options->elf32 ? (int64_t)(int32_t)value == (int64_t)value : value <= 0xffffffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS32S)
        {
            width = 4;
            fits = layout->options->elf32 ? (int64_t)(int32_t)value == (int64_t)value : value + 0x80000000ull <= 0xffffffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_PC8)
        {
            value -= place;
            width = 1;
            fits = value + 0x80ull <= 0xffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_PC16)
        {
            value -= place;
            width = 2;
            fits = value + 0x8000ull <= 0xffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS8)
        {
            width = 1;
            fits = layout->options->elf32 ? (int64_t)(int8_t)value == (int64_t)value : value <= 0xffull || value + 0x80ull <= 0xffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_ABS16)
        {
            width = 2;
            fits = layout->options->elf32 ? (int64_t)(int16_t)value == (int64_t)value : value <= 0xffffull || value + 0x8000ull <= 0xffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_GOT32)
        {
            value = 8 * (uint64_t)link->symbols.got_slot[target] + addend;
            width = 4;
            fits = value <= 0xffffffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_GOTPC32)
        {
            // R_386_GOTPC: the GOT base (the target symbol itself) plus the addend, PC-relative.
            value -= place;
            width = 4;
            fits = value + 0x80000000ull <= 0xffffffffull;
        }
        else if (kind == BUSTER_LINK_FIXUP_GOTOFF32)
        {
            // R_386_GOTOFF: the target's offset from the GOT base.
            uint64_t got_base = 0;
            const SymbolId got_symbol = executable_script_find_symbol(link, (String8){ .pointer = (char*)"_GLOBAL_OFFSET_TABLE_", .length = 21 });
            result = result && (got_symbol == 0 || executable_script_symbol_value(layout, got_symbol, &got_base));
            value -= got_base;
            width = 4;
            fits = (int64_t)(int32_t)value == (int64_t)value;
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, target, fixup, atom);
            result = false;
        }
        if (result && width != 0)
        {
            if ((uint64_t)offset + width > link->atoms.size[atom])
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, target, fixup, atom);
                result = false;
            }
            else if (!fits)
            {
                executable_script_fail(layout, EXECUTABLE_ERROR_LAYOUT, target, fixup, atom);
                layout->result->value = value;
                result = false;
            }
            else
            {
                memcpy(bytes + offset, &value, width);
            }
        }
    }
    return result;
}

// The generated tables' bytes: section symbols for the emitted sections, then the link's locals and globals
// in id order (the fixed writer's order), with strtab and shstrtab built alongside. `header_index` maps each
// section slot to its section-header index (0 for the null header and dropped sections).
// Whether `expr` calls ABSOLUTE(...) anywhere: such an assignment's symbol stays absolute in GNU ld's
// symtab however its value falls inside a section (setup_size = ALIGN(ABSOLUTE(.), 4096)).
static bool executable_script_expr_has_absolute(const LinkerScriptExpr* expr, uint32_t depth)
{
    bool result = false;
    if (expr != NULL && depth <= BUSTER_EXECUTABLE_SCRIPT_MAX_DEPTH)
    {
        result = (expr->kind == BUSTER_LINKER_SCRIPT_EXPR_CALL && linker_script_name_is(expr->name, "ABSOLUTE")) ||
                 executable_script_expr_has_absolute(expr->a, depth + 1) || executable_script_expr_has_absolute(expr->b, depth + 1) ||
                 executable_script_expr_has_absolute(expr->c, depth + 1);
    }
    return result;
}

// Whether the script assigns `name` through an ABSOLUTE(...) expression, at top level or inside a section.
static bool executable_script_assignment_absolute(const LinkerScript* script, String8 name)
{
    bool result = false;
    if (script != NULL)
    {
        for (uint32_t i = 0; !result && i < script->item_count; i += 1)
        {
            const LinkerScriptItem* item = &script->items[i];
            if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_ASSIGN && item->name.length == name.length &&
                (name.length == 0 || memcmp(item->name.pointer, name.pointer, name.length) == 0))
            {
                result = executable_script_expr_has_absolute(item->expr, 0);
            }
            else if (item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS)
            {
                for (uint32_t t = 0; !result && t < item->stmt_count; t += 1)
                {
                    const LinkerScriptStmt* stmt = &item->stmts[t];
                    result = stmt->kind == BUSTER_LINKER_SCRIPT_STMT_ASSIGN && stmt->name.length == name.length &&
                             (name.length == 0 || memcmp(stmt->name.pointer, name.pointer, name.length) == 0) &&
                             executable_script_expr_has_absolute(stmt->expr, 0);
                    if (!result && stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION)
                    {
                        const LinkerScriptSection* section = &stmt->section;
                        for (uint32_t c = 0; !result && c < section->content_count; c += 1)
                        {
                            const LinkerScriptContent* content = &section->contents[c];
                            result = (content->kind == BUSTER_LINKER_SCRIPT_CONTENT_ASSIGN ||
                                      content->kind == BUSTER_LINKER_SCRIPT_CONTENT_PROVIDE) &&
                                     content->name.length == name.length &&
                                     (name.length == 0 || memcmp(content->name.pointer, name.pointer, name.length) == 0) &&
                                     executable_script_expr_has_absolute(content->expr, 0);
                        }
                    }
                }
            }
        }
    }
    return result;
}

// The names' and symbols' tables are sized before they are filled (executable_script_tables): one that comes out at
// another size is refused, not written past its end.
static bool executable_script_table_holds(ExecutableScriptLayout* layout, bool holds)
{
    if (!holds)
    {
        executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, 0, 0, 0);
        layout->result->cause = EXECUTABLE_CAUSE_UNSUPPORTED_SYMBOLS;
    }
    return holds;
}

// Appends `name` and its NUL, which the zeroed table has already, to a string table of `size` bytes at `*at`. Its
// offset goes to `offset`.
static bool executable_script_put_name(ExecutableScriptLayout* layout, uint8_t* table, uint64_t size, uint64_t* at, String8 name, uint32_t* offset)
{
    const bool result = executable_script_table_holds(layout, name.length < size - *at);
    if (result)
    {
        *offset = (uint32_t)*at;
        memcpy(table + *at, name.pointer, name.length);
        *at += name.length + 1;
    }
    return result;
}

// One .symtab entry in the image's class (Elf32_Sym's fields pack differently): a 32-bit image refuses a
// value or size that does not fit its entry.
static bool executable_script_put_sym(ExecutableScriptLayout* layout, uint8_t* symtab, uint64_t entry, uint32_t name, uint8_t info, uint8_t other,
                                      uint16_t shndx, uint64_t value, uint64_t size, SymbolId symbol)
{
    bool result = true;
    if (layout->options->elf32)
    {
        if ((int64_t)(int32_t)value != (int64_t)value || (int64_t)(int32_t)size != (int64_t)size)
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_UNSUPPORTED, symbol, 0, 0);
            result = false;
        }
        else
        {
            Elf32_Sym* out = (Elf32_Sym*)(symtab + entry * sizeof(Elf32_Sym));
            *out = (Elf32_Sym){
                .st_name = name,
                .st_value = (uint32_t)value,
                .st_size = (uint32_t)size,
                .st_info = info,
                .st_other = other,
                .st_shndx = shndx,
            };
        }
    }
    else
    {
        Elf64_Sym* out = (Elf64_Sym*)(symtab + entry * sizeof(Elf64_Sym));
        *out = (Elf64_Sym){
            .st_name = name,
            .st_info = info,
            .st_other = other,
            .st_shndx = shndx,
            .st_value = value,
            .st_size = size,
        };
    }
    return result;
}

// The output section for a symbol whose atom is placed but in no emitted section: an empty orphan group, which
// the layout drops as GNU ld does (crtbegin's __TMC_END__ in .tm_clone_table). GNU ld's
// _bfd_fix_excluded_sec_syms moves such a symbol to a nearby kept section, keeping its address; here the
// emitted allocated section with the highest address at or below it, else the lowest above it, else
// UINT32_MAX (SHN_ABS) when no allocated section is emitted.
static uint32_t executable_script_nearby_section(const ExecutableScriptLayout* layout, uint64_t address)
{
    uint32_t below = UINT32_MAX;
    uint32_t above = UINT32_MAX;
    for (uint32_t i = 0; i < layout->section_count; i += 1)
    {
        const ExecutableScriptOutSection* section = &layout->sections[i];
        if (section->alloc && !section->generated && executable_script_section_emitted(section))
        {
            if (section->vma <= address)
            {
                below = below == UINT32_MAX || section->vma > layout->sections[below].vma ? i : below;
            }
            else
            {
                above = above == UINT32_MAX || section->vma < layout->sections[above].vma ? i : above;
            }
        }
    }
    return below != UINT32_MAX ? below : above;
}

static bool executable_script_tables_data(ExecutableScriptLayout* layout, uint8_t** symtab_out, uint8_t** strtab_out, uint8_t** shstrtab_out,
                                          uint32_t** header_index_out, uint32_t** name_offsets_out)
{
    const Link* link = layout->link;
    bool result = !layout->failed;
    uint32_t* header_index = arena_push(layout->arena, sizeof(uint32_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    uint32_t* name_offsets = arena_push(layout->arena, sizeof(uint32_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    uint32_t* atom_section = arena_push(layout->arena, sizeof(uint32_t) * (link->atoms.count != 0 ? link->atoms.count : 1), 8);
    uint32_t* symbol_names = arena_push(layout->arena, sizeof(uint32_t) * (link->symbols.count != 0 ? link->symbols.count : 1), 8);
    uint32_t* section_names = arena_push(layout->arena, sizeof(uint32_t) * (layout->section_count != 0 ? layout->section_count : 1), 8);
    result = result && header_index != NULL && name_offsets != NULL && atom_section != NULL && symbol_names != NULL && section_names != NULL;
    if (result)
    {
        memset(header_index, 0, sizeof(uint32_t) * layout->section_count);
        memset(name_offsets, 0, sizeof(uint32_t) * layout->section_count);
        memset(section_names, 0, sizeof(uint32_t) * layout->section_count);
        memset(symbol_names, 0, sizeof(uint32_t) * link->symbols.count);
        for (uint32_t i = 0; i < link->atoms.count; i += 1)
        {
            atom_section[i] = UINT32_MAX;
        }
        uint32_t next_index = 0;
        for (uint32_t i = 0; i < layout->section_count; i += 1)
        {
            ExecutableScriptOutSection* section = &layout->sections[i];
            if (executable_script_section_emitted(section))
            {
                header_index[i] = ++next_index;
                for (uint32_t p = 0; p < section->piece_count; p += 1)
                {
                    if (!section->pieces[p].is_data)
                    {
                        atom_section[section->pieces[p].atom] = i;
                    }
                }
            }
        }
    }
    const uint32_t symtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".symtab", .length = 7 });
    const uint32_t strtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".strtab", .length = 7 });
    const uint32_t shstrtab_index = executable_script_section_index(layout, (String8){ .pointer = (char*)".shstrtab", .length = 9 });
    uint8_t* symtab = NULL;
    uint8_t* strtab = NULL;
    uint8_t* shstrtab = NULL;
    if (result)
    {
        symtab = arena_push(layout->arena, layout->sections[symtab_index].size, 8);
        strtab = arena_push(layout->arena, layout->sections[strtab_index].size, 1);
        shstrtab = arena_push(layout->arena, layout->sections[shstrtab_index].size, 1);
        result = symtab != NULL && strtab != NULL && shstrtab != NULL;
        if (result)
        {
            memset(symtab, 0, layout->sections[symtab_index].size);
            memset(strtab, 0, layout->sections[strtab_index].size);
            memset(shstrtab, 0, layout->sections[shstrtab_index].size);
        }
        else
        {
            executable_script_fail(layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
        }
    }
    if (result)
    {
        const uint64_t strtab_size = layout->sections[strtab_index].size;
        const uint64_t shstrtab_size = layout->sections[shstrtab_index].size;
        const uint64_t entries = layout->sections[symtab_index].size / (layout->options->elf32 ? sizeof(Elf32_Sym) : sizeof(Elf64_Sym));
        uint64_t strtab_at = 1;
        uint64_t shstrtab_at = 1;
        for (uint32_t i = 0; result && i < layout->section_count; i += 1)
        {
            if (header_index[i] != 0)
            {
                const String8 name = layout->sections[i].name;
                result = executable_script_put_name(layout, shstrtab, shstrtab_size, &shstrtab_at, name, &name_offsets[i]) &&
                         executable_script_put_name(layout, strtab, strtab_size, &strtab_at, name, &section_names[i]);
            }
        }
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            for (SymbolId symbol = 1; result && symbol < link->symbols.count; symbol += 1)
            {
                if (executable_script_symbol_emitted(layout, symbol) &&
                    (executable_symbol_is_local(link->symbols.flags[symbol]) ? 0 : 1) == pass)
                {
                    const String8 name = { .pointer = (char*)link->names.bytes[link->symbols.name[symbol]],
                                           .length = link->names.length[link->symbols.name[symbol]] };
                    result = executable_script_put_name(layout, strtab, strtab_size, &strtab_at, name, &symbol_names[symbol]);
                }
            }
        }
        uint64_t entry = 1;
        for (uint32_t i = 0; i < layout->section_count; i += 1)
        {
            if (header_index[i] != 0)
            {
                result = result && executable_script_table_holds(layout, entry < entries) &&
                         executable_script_put_sym(layout, symtab, entry, section_names[i], ELF64_ST_INFO(STB_LOCAL, STT_NOTYPE), 0,
                                                   (uint16_t)header_index[i], 0, 0, 0);
                entry += 1;
            }
        }
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            for (SymbolId symbol = 1; result && symbol < link->symbols.count; symbol += 1)
            {
                if (executable_script_symbol_emitted(layout, symbol) &&
                    (executable_symbol_is_local(link->symbols.flags[symbol]) ? 0 : 1) == pass)
                {
                    const AtomId atom = link->symbols.atom[symbol];
                    uint16_t shndx = SHN_UNDEF;
                    uint64_t value = 0;
                    if (atom == 0 && executable_script_is_got_symbol(link, symbol))
                    {
                        uint32_t got_section = UINT32_MAX;
                        if (executable_script_got_base(layout, &value, &got_section) && header_index[got_section] != 0)
                        {
                            shndx = (uint16_t)header_index[got_section];
                        }
                        else
                        {
                            value = 0;
                        }
                    }
                    else if (atom != 0)
                    {
                        value = link->atoms.address[atom] + link->symbols.value[symbol];
                        const uint32_t slot = atom_section[atom] != UINT32_MAX ? atom_section[atom] : executable_script_nearby_section(layout, value);
                        shndx = slot != UINT32_MAX ? (uint16_t)header_index[slot] : SHN_ABS;
                    }
                    else if (link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE)
                    {
                        shndx = SHN_ABS;
                        value = link->symbols.value[symbol];
                        // The walk's own value where the script assigned one (a PROVIDE's vdso_u_time_data):
                        // the conversion's placeholder is not the layout's dot. A value the walk computed
                        // differently from the conversion's (an ABSOLUTE() wrap like setup_size's ALIGN) stays
                        // absolute, as GNU ld leaves ABSOLUTE() assignments absolute.
                        const NameId named = link->symbols.name[symbol];
                        bool settled = false;
                        if (named != 0)
                        {
                            const String8 text = { .pointer = (char*)link->names.bytes[named], .length = link->names.length[named] };
                            const uint32_t walked = executable_script_symbol_index(layout, symbol);
                            const uint32_t bound_section = walked != UINT32_MAX ? layout->values[walked].bound_section : 0;
                            if (walked != UINT32_MAX)
                            {
                                value = layout->values[walked].value;
                            }
                            // A section's bound is in that section, though another one may end or start at its address.
                            shndx = bound_section != 0 ? (uint16_t)header_index[bound_section - 1] : shndx;
                            settled = bound_section != 0 || (walked != UINT32_MAX && executable_script_assignment_absolute(layout->options->script, text));
                        }
                        // A script assignment inside a section (an `= .` the conversion left absolute) is that
                        // section's symbol in GNU ld's symtab, not an absolute one: emitted so, consumers that
                        // relocate against it (the kernel's relocs tool) read its section. GNU ld keeps the
                        // symbol's value absolute beside the section index (nm and voffset.h read it so).
                        for (uint32_t s = 0; !settled && s < layout->section_count; s += 1)
                        {
                            const ExecutableScriptOutSection* section = &layout->sections[s];
                            if (section->alloc && header_index[s] != 0 && value >= section->vma && value - section->vma <= section->size)
                            {
                                shndx = (uint16_t)header_index[s];
                                break;
                            }
                        }
                    }
                    result = executable_script_table_holds(layout, entry < entries) &&
                             executable_script_put_sym(layout, symtab, entry, symbol_names[symbol],
                                                       (uint8_t)(link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_INFO),
                                                       (uint8_t)(link->symbols.flags[symbol] >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT), shndx, value,
                                                       link->symbols.size[symbol], symbol);
                    entry += 1;
                }
            }
        }
        result = result && executable_script_table_holds(layout, strtab_at == strtab_size && shstrtab_at == shstrtab_size && entry == entries);
    }
    *symtab_out = symtab;
    *strtab_out = strtab;
    *shstrtab_out = shstrtab;
    *header_index_out = header_index;
    *name_offsets_out = name_offsets;
    return result && !layout->failed;
}

// Hashes and writes one piece at `offset` (nothing for a zero length).
static bool executable_script_write_piece(ExecutableScriptLayout* layout, ExecutableFile* file, ExecutableHash* hash, const void* bytes, uint64_t length,
                                          uint64_t offset)
{
    bool result = true;
    if (length != 0)
    {
        executable_hash_bytes(hash, bytes, length);
        const struct iovec piece = {
            .iov_base = (void*)bytes,
            .iov_len = length,
        };
        const int error = executable_write_all(file->descriptor, &piece, 1, offset, false);
        result = error == 0;
        if (!result)
        {
            executable_fail_file(layout->result, "pwritev", error);
        }
    }
    return result;
}

// Writes `count` fill-pattern bytes (the fill value repeated, phased by the offset within the section).
static bool executable_script_write_fill(ExecutableScriptLayout* layout, ExecutableFile* file, ExecutableHash* hash, uint8_t* buffer, uint64_t fill,
                                         uint64_t section_offset, uint64_t count, uint64_t file_offset)
{
    bool result = true;
    uint64_t done = 0;
    while (result && done < count)
    {
        uint64_t chunk = count - done < 8192 ? count - done : 8192;
        for (uint64_t i = 0; i < chunk; i += 1)
        {
            buffer[i] = (uint8_t)(fill >> (8 * ((section_offset + done + i) % 8)));
        }
        result = executable_script_write_piece(layout, file, hash, buffer, chunk, file_offset + done);
        done += chunk;
    }
    return result;
}

// Gives the symbols that the script assigns and the sections' bounds their values, once every section is placed. Before
// the tables: their sizes count the symbols that are defined by then. A definition is global whatever its references'
// binding, and a section's bound protected, as GNU ld and lld define it.
static bool executable_script_define(ExecutableScriptLayout* layout, Link* link)
{
    for (uint32_t i = 0; !layout->failed && i < layout->value_count; i += 1)
    {
        const ExecutableScriptValue* value = &layout->values[i];
        const SymbolId symbol = executable_script_find_symbol(link, value->name);
        const uint8_t source = symbol != 0 ? link->symbols.source[symbol] : BUSTER_LINK_SOURCE_NONE;
        if (symbol != 0 && (source == BUSTER_LINK_SOURCE_ABSOLUTE || source == BUSTER_LINK_SOURCE_NONE))
        {
            uint8_t flags = link->symbols.flags[symbol];
            if (source == BUSTER_LINK_SOURCE_NONE && (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK)
            {
                flags = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_BINDING) | BUSTER_LINK_SYMBOL_GLOBAL);
            }
            if (value->bound && (flags & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_DEFAULT)
            {
                flags |= BUSTER_LINK_SYMBOL_PROTECTED;
            }
            link->symbols.source[symbol] = BUSTER_LINK_SOURCE_ABSOLUTE;
            link->symbols.value[symbol] = value->value;
            link->symbols.flags[symbol] = flags;
        }
    }
    return !layout->failed;
}

// The scripted write (lane 0 alone; the other lanes return at once): layout, values filled, then headers,
// sections in file order, tables, section headers, and the build-id patched into its note.
static bool executable_write_scripted(Link* link, const ExecutableOptions* options, ExecutableResult* result)
{
    bool ok = true;
    if (lane_index() == 0)
    {
        *result = (ExecutableResult){ 0 };
        result->start_time = executable_now();
        Scratch scratch = scratch_begin(0);
        ExecutableScriptLayout layout = {
            .link = link,
            .options = options,
            .result = result,
            .arena = scratch.arena,
        };
        if (ok && !options->no_eh_frame_hdr)
        {
            // .eh_frame_hdr indexes an .eh_frame output section, as GNU ld's --eh-frame-hdr builds it: where the script
            // names the header, in its section (the vDSO's); where it names only .eh_frame, right after that
            // (#5201); where it names neither, after an orphan .eh_frame (executable_script_orphans). A layout with no
            // .eh_frame output section has none.
            const LinkerScript* script = options->script;
            bool named = false;
            bool frame = false;
            for (uint32_t i = 0; i < script->item_count; i += 1)
            {
                const LinkerScriptItem* item = &script->items[i];
                for (uint32_t t = 0; item->kind == BUSTER_LINKER_SCRIPT_ITEM_SECTIONS && t < item->stmt_count; t += 1)
                {
                    const LinkerScriptStmt* stmt = &item->stmts[t];
                    named = named || (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && executable_script_name_is_eh_frame_hdr(stmt->section.name));
                    frame = frame || (stmt->kind == BUSTER_LINKER_SCRIPT_STMT_SECTION && executable_script_name_is_eh_frame(stmt->section.name));
                }
            }
            if (named || frame)
            {
                ok = executable_script_eh_frame_hdr_counted(&layout);
                layout.eh_frame_hdr_orphan = ok && !named && layout.eh_frame_hdr_count != 0;
            }
        }
        ok = ok && executable_script_dedup_strings(&layout) && executable_script_walk(&layout) && executable_script_orphans(&layout) && executable_script_flush_late(&layout) && executable_script_rela_sections(&layout) &&
             executable_script_define(&layout, link) && executable_script_tables(&layout) && executable_script_rela_fill(&layout) && executable_script_segments(&layout);
        uint64_t entry_value = 0;
        if (ok && options->entry == 0 && !(options->dynamic != NULL && options->dynamic->shared))
        {
            result->error = EXECUTABLE_ERROR_ENTRY;
            ok = false;
        }
        else if (ok)
        {
            ok = executable_script_symbol_value(&layout, options->entry, &entry_value);
        }
        uint8_t* symtab = NULL;
        uint8_t* strtab = NULL;
        uint8_t* shstrtab = NULL;
        uint32_t* header_index = NULL;
        uint32_t* name_offsets = NULL;
        if (ok)
        {
            ok = executable_script_tables_data(&layout, &symtab, &strtab, &shstrtab, &header_index, &name_offsets);
            ok = ok && executable_script_dynamic_fill(&layout, header_index);
            ok = ok && executable_script_eh_frame_hdr_fill(&layout);
            ok = ok && executable_script_debug_fill(&layout);
        }
        const uint32_t symtab_slot = executable_script_section_index(&layout, (String8){ .pointer = (char*)".symtab", .length = 7 });
        const uint32_t strtab_slot = executable_script_section_index(&layout, (String8){ .pointer = (char*)".strtab", .length = 7 });
        const uint32_t shstrtab_slot = executable_script_section_index(&layout, (String8){ .pointer = (char*)".shstrtab", .length = 9 });
        uint32_t emitted_count = 0;
        for (uint32_t i = 0; i < layout.section_count; i += 1)
        {
            emitted_count += header_index != NULL && header_index[i] != 0 ? 1 : 0;
        }
        ExecutableFile file = { 0 };
        bool opened = false;
        if (ok)
        {
            opened = executable_open(&file, options->path, true, result);
            ok = opened;
        }
        ExecutableHash hash;
        uint64_t build_id_offset = UINT64_MAX;
        uint8_t* fill_buffer = arena_push(scratch.arena, 8192, 1);
        ok = ok && fill_buffer != NULL;
        if (ok)
        {
            memset(fill_buffer, 0, 8192);
            executable_hash_begin(&hash);
            uint8_t* headers = arena_push(scratch.arena, layout.headers_end, 8);
            ok = headers != NULL;
            if (ok)
            {
                memset(headers, 0, layout.headers_end);
                uint32_t phdr = 0;
                if (options->elf32)
                {
                    Elf32_Ehdr* ehdr = (Elf32_Ehdr*)headers;
                    memcpy(ehdr->e_ident, ELFMAG, SELFMAG);
                    ehdr->e_ident[EI_CLASS] = ELFCLASS32;
                    ehdr->e_ident[EI_DATA] = ELFDATA2LSB;
                    ehdr->e_ident[EI_VERSION] = EV_CURRENT;
                    ehdr->e_ident[EI_OSABI] = ELFOSABI_SYSV;
                    ehdr->e_type = options->dynamic != NULL && !options->dynamic->position_dependent ? ET_DYN : ET_EXEC;
                    ehdr->e_machine = EM_386;
                    ehdr->e_version = EV_CURRENT;
                    ehdr->e_entry = (uint32_t)entry_value;
                    ehdr->e_phoff = sizeof(Elf32_Ehdr);
                    ehdr->e_shoff = (uint32_t)layout.section_headers_offset;
                    ehdr->e_flags = 0;
                    ehdr->e_ehsize = sizeof(Elf32_Ehdr);
                    ehdr->e_phentsize = sizeof(Elf32_Phdr);
                    ehdr->e_shentsize = sizeof(Elf32_Shdr);
                    ehdr->e_shnum = (uint16_t)(1 + emitted_count);
                    ehdr->e_shstrndx = (uint16_t)header_index[shstrtab_slot];
                    for (uint32_t s = 0; s < layout.segment_count; s += 1)
                    {
                        const ExecutableScriptSegment* segment = &layout.segments[s];
                        if (segment->type != 0)
                        {
                            Elf32_Phdr* out = (Elf32_Phdr*)(headers + sizeof(Elf32_Ehdr) + (uint64_t)phdr * sizeof(Elf32_Phdr));
                            *out = (Elf32_Phdr){
                                .p_type = segment->type,
                                .p_offset = (uint32_t)segment->offset,
                                .p_vaddr = (uint32_t)segment->vaddr,
                                .p_paddr = (uint32_t)segment->paddr,
                                .p_filesz = (uint32_t)segment->filesz,
                                .p_memsz = (uint32_t)segment->memsz,
                                .p_flags = segment->flags,
                                .p_align = (uint32_t)segment->align,
                            };
                            phdr += 1;
                        }
                    }
                    ehdr->e_phnum = (uint16_t)phdr;
                }
                else
                {
                Elf64_Ehdr* ehdr = (Elf64_Ehdr*)headers;
                memcpy(ehdr->e_ident, ELFMAG, SELFMAG);
                ehdr->e_ident[EI_CLASS] = ELFCLASS64;
                ehdr->e_ident[EI_DATA] = ELFDATA2LSB;
                ehdr->e_ident[EI_VERSION] = EV_CURRENT;
                ehdr->e_ident[EI_OSABI] = ELFOSABI_SYSV;
                ehdr->e_type = options->dynamic != NULL && !options->dynamic->position_dependent ? ET_DYN : ET_EXEC;
                ehdr->e_machine = EM_X86_64;
                ehdr->e_version = EV_CURRENT;
                ehdr->e_entry = entry_value;
                ehdr->e_phoff = sizeof(Elf64_Ehdr);
                ehdr->e_shoff = layout.section_headers_offset;
                ehdr->e_ehsize = sizeof(Elf64_Ehdr);
                ehdr->e_phentsize = sizeof(Elf64_Phdr);
                ehdr->e_shentsize = sizeof(Elf64_Shdr);
                ehdr->e_shnum = (uint16_t)(1 + emitted_count);
                ehdr->e_shstrndx = (uint16_t)header_index[shstrtab_slot];
                for (uint32_t s = 0; s < layout.segment_count; s += 1)
                {
                    const ExecutableScriptSegment* segment = &layout.segments[s];
                    if (segment->type != 0)
                    {
                        Elf64_Phdr* out = (Elf64_Phdr*)(headers + sizeof(Elf64_Ehdr) + (uint64_t)phdr * sizeof(Elf64_Phdr));
                        *out = (Elf64_Phdr){
                            .p_type = segment->type,
                            .p_flags = segment->flags,
                            .p_offset = segment->offset,
                            .p_vaddr = segment->vaddr,
                            .p_paddr = segment->paddr,
                            .p_filesz = segment->filesz,
                            .p_memsz = segment->memsz,
                            .p_align = segment->align,
                        };
                        phdr += 1;
                    }
                }
                ehdr->e_phnum = (uint16_t)phdr;
                }
                ok = executable_script_write_piece(&layout, &file, &hash, headers, layout.headers_end, 0);
            }
        }
        // Sections in file order: pieces with their gaps filled, generated tables at their slots, the build-id
        // note appended at its section's end (its digest patched in after the hash over everything written).
        const uint64_t note_size = BUSTER_EXECUTABLE_SCRIPT_NOTE_BYTES;
        uint32_t* order = arena_push(scratch.arena, sizeof(uint32_t) * (layout.section_count != 0 ? layout.section_count : 1), 8);
        uint32_t order_count = 0;
        ok = ok && order != NULL;
        if (ok)
        {
            for (uint32_t i = 0; i < layout.section_count; i += 1)
            {
                if (header_index[i] != 0)
                {
                    order[order_count++] = i;
                }
            }
            for (uint32_t i = 1; i < order_count; i += 1)
            {
                const uint32_t section = order[i];
                uint32_t j = i;
                while (j > 0 && layout.sections[order[j - 1]].file_offset > layout.sections[section].file_offset)
                {
                    order[j] = order[j - 1];
                    j -= 1;
                }
                order[j] = section;
            }
        }
        for (uint32_t o = 0; ok && o < order_count; o += 1)
        {
            const uint32_t index = order[o];
            ExecutableScriptOutSection* section = &layout.sections[index];
            if (section->type == SHT_NOBITS)
            {
                continue;
            }
            if (section->generated)
            {
                const uint8_t* buffer = index == symtab_slot ? symtab : index == strtab_slot ? strtab : index == shstrtab_slot ? shstrtab
                                                                                                                           : layout.rela_entries != NULL && layout.rela_entries[index] != 0
                                                                                                                                 ? (const uint8_t*)layout.rela_entries[index]
                                                                                                                                 : (const uint8_t*)layout.dyn_entries[index];
                ok = executable_script_write_piece(&layout, &file, &hash, buffer, section->size, section->file_offset);
                continue;
            }
            uint64_t cursor = 0;
            uint64_t last_fill = 0;
            for (uint32_t p = 0; ok && p < section->piece_count; p += 1)
            {
                const ExecutableScriptPiece* piece = &section->pieces[p];
                if (piece->offset > cursor)
                {
                    ok = executable_script_write_fill(&layout, &file, &hash, fill_buffer, piece->fill, cursor, piece->offset - cursor,
                                                      section->file_offset + cursor);
                    cursor = piece->offset;
                }
                last_fill = piece->fill;
                if (piece->is_data)
                {
                    const uint64_t value = piece->data;
                    ok = executable_script_write_piece(&layout, &file, &hash, &value, piece->size, section->file_offset + cursor);
                }
                else if (executable_script_atom_nobits(link, piece->atom))
                {
                    ok = executable_script_write_fill(&layout, &file, &hash, fill_buffer, 0, cursor, piece->size, section->file_offset + cursor);
                }
                else if (piece->size != 0)
                {
                    uint8_t* copy = arena_push(scratch.arena, piece->size, 8);
                    ok = copy != NULL && (memcpy(copy, link->atoms.bytes[piece->atom], piece->size), true);
                    ok = ok && executable_script_patch_atom(&layout, piece->atom, copy);
                    ok = ok && executable_script_write_piece(&layout, &file, &hash, copy, piece->size, section->file_offset + cursor);
                }
                cursor = piece->offset + piece->size;
            }
            const uint64_t content_end = section->size - (section->build_id_note ? note_size : 0);
            if (ok && content_end > cursor)
            {
                ok = executable_script_write_fill(&layout, &file, &hash, fill_buffer, last_fill, cursor, content_end - cursor,
                                                  section->file_offset + cursor);
            }
            if (ok && section->build_id_note)
            {
                uint8_t* note = arena_push(scratch.arena, note_size, 8);
                ok = note != NULL;
                if (ok)
                {
                    memset(note, 0, note_size);
                    Elf64_Nhdr* nhdr = (Elf64_Nhdr*)note;
                    nhdr->n_namesz = 4;
                    nhdr->n_descsz = BUSTER_EXECUTABLE_BUILD_ID_BYTES;
                    nhdr->n_type = 3;
                    memcpy(note + sizeof(Elf64_Nhdr), "GNU\0", 4);
                    build_id_offset = section->file_offset + content_end + sizeof(Elf64_Nhdr) + 4;
                    ok = executable_script_write_piece(&layout, &file, &hash, note, note_size, section->file_offset + content_end);
                }
                else
                {
                    executable_script_fail(&layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
                }
            }
        }
        if (ok)
        {
            const uint64_t shdr_size = options->elf32 ? sizeof(Elf32_Shdr) : sizeof(Elf64_Shdr);
            uint8_t* shdrs = arena_push(scratch.arena, shdr_size * (1 + emitted_count), 8);
            ok = shdrs != NULL;
            if (ok)
            {
                memset(shdrs, 0, shdr_size * (1 + emitted_count));
                for (uint32_t i = 0; i < layout.section_count; i += 1)
                {
                    if (header_index[i] != 0)
                    {
                        ExecutableScriptOutSection* section = &layout.sections[i];
                        if (options->elf32)
                        {
                            Elf32_Shdr* out = (Elf32_Shdr*)(shdrs + (uint64_t)header_index[i] * sizeof(Elf32_Shdr));
                            *out = (Elf32_Shdr){
                                .sh_name = name_offsets[i],
                                .sh_type = section->type,
                                .sh_flags = (uint32_t)section->flags,
                                .sh_addr = (uint32_t)section->vma,
                                .sh_offset = (uint32_t)section->file_offset,
                                .sh_size = (uint32_t)section->size,
                                .sh_link = i == symtab_slot || section->type == SHT_REL || section->type == SHT_RELA || section->type == SHT_DYNSYM || section->type == SHT_HASH ||
                                           section->type == SHT_GNU_HASH || section->type == 0x6fffffff /* SHT_GNU_versym */ || section->type == 0x6ffffffd /* SHT_GNU_verdef */ || section->type == SHT_DYNAMIC
                                               ? header_index[section->link_index]
                                               : 0,
                                .sh_info = i == symtab_slot || section->type == SHT_DYNSYM || section->type == 0x6ffffffd /* SHT_GNU_verdef */
                                               ? section->info
                                               : section->type == SHT_REL || section->type == SHT_RELA
                                                   ? header_index[section->info]
                                                   : 0,
                                .sh_addralign = (uint32_t)section->align,
                                .sh_entsize = (uint32_t)(section->type == SHT_SYMTAB ? sizeof(Elf32_Sym) : section->entsize),
                            };
                        }
                        else
                        {
                            Elf64_Shdr* out = (Elf64_Shdr*)(shdrs + (uint64_t)header_index[i] * sizeof(Elf64_Shdr));
                            *out = (Elf64_Shdr){
                                .sh_name = name_offsets[i],
                                .sh_type = section->type,
                                .sh_flags = section->flags,
                                .sh_addr = section->vma,
                                .sh_offset = section->file_offset,
                                .sh_size = section->size,
                                .sh_link = i == symtab_slot || section->type == SHT_RELA || section->type == SHT_DYNSYM || section->type == SHT_HASH ||
                                           section->type == SHT_GNU_HASH || section->type == 0x6fffffff /* SHT_GNU_versym */ || section->type == 0x6ffffffd /* SHT_GNU_verdef */ || section->type == SHT_DYNAMIC
                                               ? header_index[section->link_index]
                                               : 0,
                                .sh_info = i == symtab_slot || section->type == SHT_DYNSYM || section->type == 0x6ffffffd /* SHT_GNU_verdef */
                                               ? section->info
                                               : section->type == SHT_RELA ? header_index[section->info] : 0,
                                .sh_addralign = section->align,
                                .sh_entsize = section->type == SHT_SYMTAB ? sizeof(Elf64_Sym) : section->entsize,
                            };
                        }
                    }
                }
                const struct iovec piece = {
                    .iov_base = shdrs,
                    .iov_len = shdr_size * (1 + emitted_count),
                };
                const int error = executable_write_all(file.descriptor, &piece, 1, layout.section_headers_offset, false);
                ok = error == 0;
                if (!ok)
                {
                    executable_fail_file(result, "pwritev", error);
                }
            }
            else
            {
                executable_script_fail(&layout, EXECUTABLE_ERROR_MEMORY, 0, 0, 0);
            }
        }
        const uint64_t file_size = layout.section_headers_offset + sizeof(Elf64_Shdr) * (1 + emitted_count);
        if (ok)
        {
            uint8_t desc[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
            executable_hash_end(&hash, desc);
            memcpy(result->build_id, desc, BUSTER_EXECUTABLE_BUILD_ID_BYTES);
            if (build_id_offset != UINT64_MAX)
            {
                const struct iovec piece = {
                    .iov_base = desc,
                    .iov_len = BUSTER_EXECUTABLE_BUILD_ID_BYTES,
                };
                const int error = executable_write_all(file.descriptor, &piece, 1, build_id_offset, false);
                ok = error == 0;
                if (!ok)
                {
                    executable_fail_file(result, "pwritev", error);
                }
            }
            uint64_t image_begin = UINT64_MAX;
            uint64_t image_end = 0;
            for (uint32_t i = 0; i < layout.section_count; i += 1)
            {
                const ExecutableScriptOutSection* section = &layout.sections[i];
                if (section->alloc && executable_script_section_emitted(section))
                {
                    image_begin = section->vma < image_begin ? section->vma : image_begin;
                    image_end = section->vma + section->size > image_end ? section->vma + section->size : image_end;
                }
            }
            result->file_size = file_size;
            result->image_size = image_begin != UINT64_MAX ? image_end - image_begin : 0;
        }
        if (opened)
        {
            ok = executable_close(&file, file_size, ok, result) && ok;
        }
        scratch_end(scratch);
    }
    return ok;
}

BUSTER_LINKER_ENTRY bool executable_write(Link* link, const ExecutableOptions* options, ExecutableResult* result)
{
    bool ok = false;
    if (options->script != NULL && options->emit_relocs)
    {
        // The scripted layout has no .rela.* emission yet (the fixed writer's is in executable_prepare_relas).
        *result = (ExecutableResult){ .error = EXECUTABLE_ERROR_UNSUPPORTED, .cause = EXECUTABLE_CAUSE_UNSUPPORTED_EMIT_RELOCS };
    }
    else if (options->script != NULL)
    {
        ok = executable_write_scripted(link, options, result);
    }
    else if (options->runtime != NULL && options->dynamic == NULL)
    {
        ok = executable_write_kind(link, options, result, true);
    }
    else
    {
        ok = executable_write_kind(link, options, result, false);
    }
    return ok;
}
