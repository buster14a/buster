// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Black-box checks of .eh_frame through a partial link (linker/relink.c, #6598): what an unwinder finds after
// `link-foreign -r` and a final link is what it finds after a final link of the same objects. Three functions, each in an
// object of its own and called by the one before it, with records of a chosen length in the objects' sections; the last
// calls a function that walks the stack with libgcc's unwinder and asks for all three, by their first addresses. Each
// case is a way for the records of one object to end where the next one's don't start. Then C++ exceptions through frames
// of which the partial link dropped some. Include after tests/linker/driver_dedup.c.

// `hop` is a function that calls `next`: its CIE is 24 bytes and its FDE 24 and `nops` more, so that 4 of them end the
// section 4 bytes past a multiple of 8. `grouped` is a function of a COMDAT group, with its records, and `member` a section
// of one that has the same name in every group, as .debug_types has. `terminator` ends the section's records, and `label`
// is an empty section with a symbol, as crtbeginT.o's is.
static const char foreign_relink_frames_macros[] =
    ".section .note.GNU-stack,\"\",@progbits\n"
    ".macro frames name, first, last, length, align, type\n.section .eh_frame,\"a\",\\type\n.p2align \\align\n"
    ".Lcie_\\name:\n.long 20\n.long 0\n.byte 1\n.asciz \"zR\"\n.byte 1,0x78,16,1,0x1b,12,7,8,0x90,1,0,0\n"
    ".long \\length\n.long .-.Lcie_\\name\n.long \\first-.\n.long \\last-\\first\n.byte 0\n.endm\n"
    ".macro hop number, next, nops=0, align=3, type=@unwind\n.text\n.globl relink_hop_\\number\n.type relink_hop_\\number,@function\n"
    "relink_hop_\\number:\nsub $8,%rsp\n.Lin_\\number:\ncall \\next@PLT\nadd $8,%rsp\n.Lout_\\number:\nret\n.Lend_\\number:\n"
    ".size relink_hop_\\number,.-relink_hop_\\number\n"
    "frames \\number, relink_hop_\\number, .Lend_\\number, 20+\\nops, \\align, \\type\n"
    ".byte 0x40+.Lin_\\number-relink_hop_\\number,14,16,0x40+.Lout_\\number-.Lin_\\number,14,8\n.zero 1+\\nops\n.endm\n"
    ".macro grouped\n.section .text.relink_shared,\"axG\",@progbits,relink_shared,comdat\n.weak relink_shared\n.type relink_shared,@function\n"
    "relink_shared:\n.Lshared:\nret\n.Lshared_end:\n.size relink_shared,.-relink_shared\nframes shared, .Lshared, .Lshared_end, 20, 3, @unwind\n.zero 7\n.endm\n"
    ".macro member group\n.section .relink_member,\"G\",@progbits,\\group,comdat\n.quad .text\n.endm\n"
    ".macro terminator type=@unwind\n.section .eh_frame,\"a\",\\type\n.p2align 2\n.long 0\n.endm\n"
    ".macro label number, align, type=@unwind\n.section .eh_frame,\"a\",\\type\n.p2align \\align\n.globl relink_label_\\number\nrelink_label_\\number:\n.endm\n";

// The hops' instructions: after 4 bytes the CFA is 16 above the stack pointer, and after 9 more 8 again.
static const uint8_t foreign_relink_frames_instructions[] = { 0, 0x44, 14, 16, 0x49, 14, 8 };

// The program around them: 42 if the walk from relink_observe meets the three hops, the last called first, and main.
static const char foreign_relink_frames_entry[] =
    "#include <unwind.h>\n"
    "int relink_hop_1(void); int relink_hop_2(void); int relink_hop_3(void); int main(void);\n"
    "struct Walk { int frames; int found; };\n"
    "static _Unwind_Reason_Code visit(struct _Unwind_Context* context, void* data)\n"
    "{\n"
    "    int (*const chain[])(void) = { relink_hop_3, relink_hop_2, relink_hop_1, main };\n"
    "    struct Walk* walk = data;\n"
    "    const int at = walk->frames++ - 1;\n"
    "    if (at >= 0 && at < 4 && walk->found == at && _Unwind_GetRegionStart(context) == (_Unwind_Ptr)chain[at]) walk->found += 1;\n"
    "    return _URC_NO_REASON;\n"
    "}\n"
    "int relink_observe(void) { struct Walk walk = { 0, 0 }; _Unwind_Backtrace(visit, &walk); return walk.found == 4 ? 42 : 100 + walk.found; }\n"
    "int main(void) { int result = relink_hop_1(); __asm__ volatile(\"\"); return result; }\n";

typedef struct ForeignRelinkFramesCase ForeignRelinkFramesCase;
struct ForeignRelinkFramesCase
{
    const char* name;
    // The objects, in link order, a bit for each that GCC compiles, whose .eh_frame is then PROGBITS where it says so (clang's
    // is always X86_64_UNWIND), and how many of the first ones another -r merges before.
    const char* sources[5];
    uint32_t progbits;
    uint32_t earlier;
    // The -r's linker script, or null.
    const char* script;
    // What the merged object has: its .eh_frame sections, the FDEs and terminators a reader of each one meets, and the
    // labels, each of which has to be where a CIE starts, there and in the program.
    uint32_t sections;
    uint32_t fdes;
    uint32_t terminators;
    uint32_t labels;
    // Whether the final link refuses the objects themselves, for a record whose length isn't a multiple of 4; and whether
    // GNU ld, lld and our section GC refuse the frames of one of them.
    bool refused;
    bool stray;
};

static const ForeignRelinkFramesCase foreign_relink_frames_cases[] = {
    {
        // The sections' ends are 4 bytes past a multiple of 8, and their starts at one.
        .name = "padded",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 1,
        .fdes = 3,
    },
    {
        .name = "unaligned",
        .sources = {
            "hop 1, relink_hop_2, 5\n",
            "hop 2, relink_hop_3, 3\n",
            "hop 3, relink_observe\n",
        },
        .sections = 1,
        .fdes = 3,
        .refused = true,
    },
    {
        .name = "wide",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 0, 5\n",
            "hop 3, relink_observe, 0, 4\n",
        },
        .sections = 1,
        .fdes = 3,
    },
    {
        // The symbol of an empty section aligned to 4 has to name the second hop's CIE, not the padding before it.
        .name = "label",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "label 1, 2\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 2,
        .fdes = 3,
        .labels = 1,
    },
    {
        // So do those of several empty sections, before records aligned to more than any of them.
        .name = "wide_labels",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "label 1, 2\n",
            "label 2, 3\n",
            "hop 2, relink_hop_3, 4, 5\n",
            "hop 3, relink_observe, 4, 4\n",
        },
        .sections = 2,
        .fdes = 3,
        .labels = 2,
    },
    {
        // The labels first, which the records then follow in the same section, through an -r of an -r.
        .name = "again_labelled",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "label 1, 2\n",
            "hop 2, relink_hop_3, 4, 5\n",
            "label 2, 3\n",
            "hop 3, relink_observe, 4, 5\n",
        },
        .earlier = 2,
        .sections = 3,
        .fdes = 3,
        .labels = 2,
    },
    {
        // The C runtime's: GCC's empty section with a symbol first and its terminator last, around clang's records. A
        // reader that starts at the symbol, as crtbeginT.o's registration has libgcc do, has to meet the records first.
        .name = "around",
        .sources = {
            "label 1, 2, @progbits\n",
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
            "terminator @progbits\n",
        },
        .progbits = 1u << 0 | 1u << 4,
        .sections = 1,
        .fdes = 3,
        .terminators = 1,
        .labels = 1,
    },
    {
        .name = "last_terminator",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
            "terminator\n",
        },
        .sections = 1,
        .fdes = 3,
        .terminators = 1,
    },
    {
        .name = "first_terminator",
        .sources = {
            "terminator\n",
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 2,
        .fdes = 3,
        .terminators = 1,
    },
    {
        // Terminators after records in their own objects, at both places from a multiple of 8, and alone.
        .name = "terminators",
        .sources = {
            "hop 1, relink_hop_2, 4\nterminator\n",
            "terminator\n",
            "hop 2, relink_hop_3\nterminator\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 4,
        .fdes = 3,
        .terminators = 3,
    },
    {
        // An object whose own records go on after a terminator, as ld.lld -r writes them: those stay lost, the next
        // objects' don't.
        .name = "middle_terminator",
        .sources = {
            "hop 1, relink_hop_2, 4\nterminator\nhop 4, relink_observe, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 2,
        .fdes = 3,
        .terminators = 1,
        .stray = true,
    },
    {
        .name = "types",
        .sources = {
            "hop 1, relink_hop_2, 4, 3, @progbits\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4, 3, @progbits\n",
        },
        .progbits = 1u << 0 | 1u << 2,
        .sections = 1,
        .fdes = 3,
    },
    {
        // The script gives another section the frames' name, whose bytes would come between two objects' frames.
        .name = "script",
        .sources = {
            "hop 1, relink_hop_2, 4, 3, @progbits\n.section .other,\"a\",@progbits\n.p2align 2\n.long 0\n",
            "hop 2, relink_hop_3, 4, 3, @progbits\n",
            "hop 3, relink_observe, 4, 3, @progbits\n",
        },
        .script = "SECTIONS\n{\n    .eh_frame : { *(.eh_frame) *(.other) }\n}\n",
        .progbits = 7,
        .sections = 2,
        .fdes = 3,
        .terminators = 1,
    },
    {
        // The second object's copy of the function goes with its FDE and CIE, which leaves that object's frames 4 bytes
        // past a multiple of 8.
        .name = "discarded",
        .sources = {
            "grouped\nhop 1, relink_hop_2, 4\n",
            "grouped\nhop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .sections = 1,
        .fdes = 4,
    },
    {
        // Members of one name in four groups, one of them discarded, and an ungrouped section of that name.
        .name = "groups",
        .sources = {
            "member relink_group_1\nmember relink_group_2\nhop 1, relink_hop_2, 4\n",
            "member relink_group_2\nmember relink_group_3\nhop 2, relink_hop_3, 4\n",
            ".section .relink_member,\"\",@progbits\n.quad .text\nhop 3, relink_observe, 4\n",
        },
        .sections = 1,
        .fdes = 3,
    },
    {
        .name = "again",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "hop 3, relink_observe, 4\n",
        },
        .earlier = 2,
        .sections = 1,
        .fdes = 3,
    },
    {
        .name = "again_terminated",
        .sources = {
            "hop 1, relink_hop_2, 4\n",
            "hop 2, relink_hop_3, 4\n",
            "terminator\n",
            "hop 3, relink_observe, 4\n",
        },
        .earlier = 3,
        .sections = 2,
        .fdes = 3,
        .terminators = 1,
    },
};

// What a reader finds in an object's .eh_frame sections, each read to its first terminator or its end.
typedef struct ForeignRelinkFramesShape ForeignRelinkFramesShape;
struct ForeignRelinkFramesShape
{
    uint32_t sections;
    uint32_t fdes;
    uint32_t terminators;
    // Whether every record read is whole, and every FDE points back to a CIE and has a PC32 at its function's field.
    bool valid;
};

// How many symbols relink_label_N a file of ELF type `type` has where one of the fixtures' CIEs starts, or UINT32_MAX if one
// is elsewhere.
static uint32_t foreign_relink_frames_labels(String8 file, uint16_t type)
{
    static const char prefix[] = "relink_label_";
    const ExecutableTestImage image = executable_test_image_of(file, type);
    uint32_t found = 0;
    for (uint32_t s = 1; image.valid && s < image.header->e_shnum; s += 1)
    {
        const Elf64_Shdr* table = &image.section_headers[s];
        for (uint64_t i = 0; table->sh_type == SHT_SYMTAB && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, file.pointer + table->sh_offset + i * sizeof(symbol), sizeof(symbol));
            const char* name = file.pointer + image.section_headers[table->sh_link].sh_offset + symbol.st_name;
            if (strncmp(name, prefix, sizeof(prefix) - 1) == 0)
            {
                const Elf64_Shdr* section = symbol.st_shndx < image.header->e_shnum ? &image.section_headers[symbol.st_shndx] : &image.section_headers[0];
                const uint64_t at = symbol.st_value - section->sh_addr;
                const uint8_t* bytes = (const uint8_t*)file.pointer + section->sh_offset + at;
                const bool starts = strcmp(image.names + section->sh_name, ".eh_frame") == 0 && at <= section->sh_size && section->sh_size - at >= 24 &&
                                    executable_load32(bytes) == 20 && executable_load32(bytes + 4) == 0;
                found = starts && found != UINT32_MAX ? found + 1 : UINT32_MAX;
            }
        }
    }
    return image.valid ? found : UINT32_MAX;
}

// Whether an object's symbols before its table's sh_info are local and the others aren't, as every reader of one asks. A
// C++ object has hidden weak ones (DW.ref.__gxx_personality_v0), which are global in an object.
static bool foreign_relink_frames_locals_first(String8 file)
{
    const ExecutableTestImage image = executable_test_image_of(file, ET_REL);
    bool found = false;
    bool ordered = image.valid;
    for (uint32_t s = 1; image.valid && s < image.header->e_shnum; s += 1)
    {
        const Elf64_Shdr* table = &image.section_headers[s];
        for (uint64_t i = 0; table->sh_type == SHT_SYMTAB && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, file.pointer + table->sh_offset + i * sizeof(symbol), sizeof(symbol));
            found = true;
            ordered = ordered && (i < table->sh_info) == (ELF64_ST_BIND(symbol.st_info) == STB_LOCAL);
        }
    }
    return found && ordered;
}

static ForeignRelinkFramesShape foreign_relink_frames_shape(String8 file)
{
    ForeignRelinkFramesShape shape = { 0 };
    const ExecutableTestImage image = executable_test_image_of(file, ET_REL);
    shape.valid = image.valid;
    for (uint32_t s = 1; shape.valid && s < image.header->e_shnum; s += 1)
    {
        const Elf64_Shdr* section = &image.section_headers[s];
        if (strcmp(image.names + section->sh_name, ".eh_frame") == 0)
        {
            const uint8_t* bytes = (const uint8_t*)file.pointer + section->sh_offset;
            const Elf64_Shdr* relocations = 0;
            for (uint32_t r = 1; r < image.header->e_shnum; r += 1)
            {
                const Elf64_Shdr* other = &image.section_headers[r];
                relocations = other->sh_type == SHT_RELA && other->sh_info == s ? other : relocations;
            }
            const uint64_t relocation_count = relocations != 0 ? relocations->sh_size / sizeof(Elf64_Rela) : 0;
            shape.sections += 1;
            uint64_t at = 0;
            bool ended = false;
            while (shape.valid && !ended && at < section->sh_size)
            {
                const uint64_t left = section->sh_size - at;
                const uint32_t length = left >= 4 ? executable_load32(bytes + at) : UINT32_MAX;
                ended = length == 0;
                shape.terminators += ended ? 1 : 0;
                shape.valid = ended || (length >= 4 && length <= left - 4);
                if (shape.valid && !ended)
                {
                    const uint32_t pointer = executable_load32(bytes + at + 4);
                    if (pointer != 0)
                    {
                        bool placed = false;
                        for (uint64_t r = 0; r < relocation_count; r += 1)
                        {
                            Elf64_Rela relocation;
                            memcpy(&relocation, file.pointer + relocations->sh_offset + r * sizeof(relocation), sizeof(relocation));
                            placed = placed || (relocation.r_offset == at + 8 && ELF64_R_TYPE(relocation.r_info) == R_X86_64_PC32);
                        }
                        shape.fdes += 1;
                        shape.valid = placed && pointer <= at + 4 && executable_load32(bytes + at + 4 - pointer) == 20 && executable_load32(bytes + at + 8 - pointer) == 0;
                    }
                    at += 4 + (uint64_t)length;
                }
            }
        }
    }
    return shape;
}

// The entries of a PIE's .eh_frame_hdr, UINT64_MAX without one.
static uint64_t foreign_relink_frames_entries(String8 file)
{
    const ExecutableTestImage image = executable_test_image_of(file, ET_DYN);
    const Elf64_Shdr* header = image.valid ? executable_test_section(&image, ".eh_frame_hdr") : 0;
    return header != 0 && header->sh_size >= 12 ? (header->sh_size - 12) / 8 : UINT64_MAX;
}

// Whether a PIE's .eh_frame_hdr finds hop `number` as an unwinder looks it up, and its FDE has the function's range, its
// CIE and its instructions, with nothing but nops after them.
static bool foreign_relink_frames_indexed(String8 file, uint32_t number)
{
    char name[32];
    snprintf(name, sizeof(name), "relink_hop_%u", number);
    const ExecutableTestImage image = executable_test_image_of(file, ET_DYN);
    const Elf64_Shdr* header = image.valid ? executable_test_section(&image, ".eh_frame_hdr") : 0;
    const Elf64_Shdr* frames = image.valid ? executable_test_section(&image, ".eh_frame") : 0;
    const Elf64_Sym symbol = foreign_driver_test_symbol(file, name);
    const uint64_t entries = foreign_relink_frames_entries(file);
    const bool tables = header != 0 && frames != 0 && symbol.st_value != 0 && entries != UINT64_MAX;
    const uint8_t* table = tables ? (const uint8_t*)file.pointer + header->sh_offset + 12 : 0;
    const uint64_t index = tables ? executable_test_lookup(table, entries, header->sh_addr, (int64_t)symbol.st_value) : UINT64_MAX;
    bool found = false;
    if (index != UINT64_MAX)
    {
        int32_t entry[2];
        memcpy(entry, table + 8 * index, sizeof(entry));
        const uint64_t at = header->sh_addr + (uint64_t)(int64_t)entry[1] - frames->sh_addr;
        const uint64_t fixed = 16 + sizeof(foreign_relink_frames_instructions);
        found = header->sh_addr + (uint64_t)(int64_t)entry[0] == symbol.st_value && at <= frames->sh_size && frames->sh_size - at >= fixed;
        if (found)
        {
            const uint8_t* bytes = (const uint8_t*)file.pointer + frames->sh_offset;
            const uint64_t length = 4 + (uint64_t)executable_load32(bytes + at);
            const uint64_t cie = at + 4 - executable_load32(bytes + at + 4);
            found = length >= fixed && length <= frames->sh_size - at && cie < at && executable_load32(bytes + cie + 4) == 0 &&
                    executable_load32(bytes + at + 12) == symbol.st_size &&
                    memcmp(bytes + at + 16, foreign_relink_frames_instructions, sizeof(foreign_relink_frames_instructions)) == 0;
            for (uint64_t i = fixed; found && i < length; i += 1)
            {
                found = bytes[at + i] == 0;
            }
        }
    }
    return found;
}

// link-foreign -r of `count` objects on `lanes` lanes, by the script at `script` unless it is null, into `output`, the
// merged object.
static String8 foreign_relink_frames_merge(ForeignTestTally* tally, char* const* objects, uint32_t count, char* script, const char* lanes, char* output, const char* name, Arena* arena)
{
    char* arguments[16] = {
        (char*)"/proc/self/exe",
        (char*)"link-foreign",
        (char*)"-r",
        (char*)"--lanes",
        (char*)lanes,
        (char*)"-o",
        output,
    };
    memcpy(arguments + 7, objects, count * sizeof(char*));
    if (script != 0)
    {
        arguments[7 + count] = (char*)"-T";
        arguments[8 + count] = script;
    }
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s.err", output);
    unlink(output);
    const bool merged = test_run(arguments, "/dev/null", errors) == 0;
    foreign_test_expect(tally, merged, "-r merges the objects with frames", name);
    return merged ? foreign_test_read(arena, output) : (String8){ 0 };
}

// GCC's line for a PIE around `objects`, with the C++ library's if `cpp`; and `--lanes` last, whose value is at the
// returned place of the line's.
static uint32_t foreign_relink_frames_line(ForeignTestLine* line, ForeignTestSystem* system, char* const* objects, uint32_t count, bool cpp)
{
    *line = (ForeignTestLine){ 0 };
    foreign_test_add(line, (char*)"-pie", true, false);
    foreign_test_add(line, (char*)"--dynamic-linker", true, false);
    foreign_test_add(line, (char*)"/lib64/ld-linux-x86-64.so.2", true, false);
    foreign_test_pie_begin(line, system);
    foreign_test_add(line, (char*)"--eh-frame-hdr", false, true);
    for (uint32_t i = 0; i < count; i += 1)
    {
        foreign_test_add(line, objects[i], true, true);
    }
    if (cpp)
    {
        foreign_test_add(line, (char*)"-lstdc++", true, true);
        foreign_test_add(line, (char*)"-lm", true, true);
    }
    foreign_test_pie_end(line, system);
    foreign_test_add(line, (char*)"--lanes", true, false);
    foreign_test_add(line, (char*)"1", true, false);
    return line->our_count - 1;
}

// One set of objects between `around`'s two, null for none: linked as they are, unless `fixture` says that they are
// refused, and merged by -r and then linked, both on each count of lanes, whose bytes must be the first's. Every program
// must exit with 42, and have as many FDEs in its header as the first. A C++ set has no fixture.
static void foreign_relink_frames_test_links(ForeignTestTally* tally, const char* directory, char** objects, uint32_t count, char* const* around, const ForeignRelinkFramesCase* fixture,
                                             const char* name, bool cross_check, uint32_t reference, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t saved = arena->length;
    ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
    char output[80];
    char file[80];
    uint64_t entries = UINT64_MAX;
    char* inputs[8] = { around[0] };
    const uint32_t before = around[0] != 0 ? 1 : 0;
    const uint32_t after = around[1] != 0 ? 1 : 0;
    if (fixture == 0 || !fixture->refused)
    {
        memcpy(inputs + before, objects, count * sizeof(char*));
        inputs[before + count] = around[1];
        foreign_relink_frames_line(line, system, inputs, before + count + after, fixture == 0);
        snprintf(output, sizeof(output), "relink_%s_direct", name);
        entries = foreign_relink_frames_entries(foreign_driver_test_invoke(tally, directory, output, "-o", line->ours, line->our_count, true, 42, arena));
        foreign_test_expect(tally, entries != UINT64_MAX, "the direct link has a header of its FDEs", name);
    }
    const uint32_t earlier = fixture != 0 ? fixture->earlier : 0;
    char* script = 0;
    if (fixture != 0 && fixture->script != 0)
    {
        snprintf(file, sizeof(file), "relink_%s.lds", name);
        script = foreign_test_path(directory, file, arena);
        foreign_test_expect(tally, script != 0 && foreign_test_write(script, fixture->script, strlen(fixture->script)), "write the -r's script", name);
    }
    String8 first_merged = { 0 };
    String8 first_program = { 0 };
    char lanes[16];
    for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
    {
        snprintf(lanes, sizeof(lanes), "%u", foreign_test_lanes[l]);
        // An earlier -r's output stands for the objects it merged.
        char* rest[8] = { 0 };
        uint32_t rest_count = 0;
        if (earlier != 0)
        {
            snprintf(file, sizeof(file), "relink_%s_earlier_%u.o", name, foreign_test_lanes[l]);
            rest[0] = foreign_test_path(directory, file, arena);
            rest_count = 1;
            foreign_relink_frames_merge(tally, objects, earlier, 0, lanes, rest[0], name, arena);
        }
        memcpy(rest + rest_count, objects + earlier, (count - earlier) * sizeof(char*));
        rest_count += count - earlier;
        snprintf(file, sizeof(file), "relink_%s_%u.o", name, foreign_test_lanes[l]);
        inputs[before] = foreign_test_path(directory, file, arena);
        inputs[before + 1] = around[1];
        const String8 merged = foreign_relink_frames_merge(tally, rest, rest_count, script, lanes, inputs[before], name, arena);
        const uint32_t lanes_at = foreign_relink_frames_line(line, system, inputs, before + 1 + after, fixture == 0);
        line->ours[lanes_at] = lanes;
        snprintf(output, sizeof(output), "relink_%s_lanes%u", name, foreign_test_lanes[l]);
        const String8 program = foreign_driver_test_invoke(tally, directory, output, "-o", line->ours, line->our_count, true, 42, arena);
        if (l == 0)
        {
            first_merged = merged;
            first_program = program;
            foreign_test_expect(tally, entries == UINT64_MAX || foreign_relink_frames_entries(program) == entries, "the header has as many FDEs as without -r", name);
        }
        else
        {
            foreign_test_expect(tally, foreign_driver_test_same(first_merged, merged), "every lane count merges the same frames", output);
            foreign_test_expect(tally, foreign_driver_test_same(first_program, program), "every lane count links the same merged frames", output);
        }
    }
    if (fixture != 0)
    {
        const ForeignRelinkFramesShape shape = foreign_relink_frames_shape(first_merged);
        char detail[160];
        snprintf(detail, sizeof(detail), "%s: %u sections, %u FDEs, %u terminators%s", name, shape.sections, shape.fdes, shape.terminators, shape.valid ? "" : ", malformed");
        foreign_test_expect(tally, shape.valid && shape.sections == fixture->sections && shape.fdes == fixture->fdes && shape.terminators == fixture->terminators,
                            "a reader of the merged object's frames meets every FDE", detail);
        foreign_test_expect(tally, foreign_relink_frames_labels(first_merged, ET_REL) == fixture->labels, "an empty section's symbol names the next one's records in the merged object", name);
        foreign_test_expect(tally, foreign_relink_frames_labels(first_program, ET_DYN) == fixture->labels, "an empty section's symbol names the next one's records in the program", name);
        for (uint32_t hop = 1; hop <= 3; hop += 1)
        {
            foreign_test_expect(tally, foreign_relink_frames_indexed(first_program, hop), "the header finds each function's FDE, with nops alone added", name);
        }
    }
    foreign_test_expect(tally, foreign_relink_frames_locals_first(first_merged), "the merged object's local symbols come first, and no other", name);
    if (fixture == 0 || !fixture->stray)
    {
        // Section GC reads each FDE for the function that keeps it, from every .eh_frame section of the merged object.
        foreign_test_add(line, (char*)"--gc-sections", true, false);
        snprintf(output, sizeof(output), "relink_%s_gc", name);
        foreign_driver_test_invoke(tally, directory, output, "-o", line->ours, line->our_count, true, 42, arena);
        if (cross_check)
        {
            foreign_dynamic_test_oracles(tally, directory, line, reference, arena);
        }
    }
    arena_pop_to(arena, saved);
}

// More sections than a header's 16 bits can number, each a group's member, emit extended section numbers (#6674).
static void foreign_relink_frames_test_many(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char text[] =
        ".altmacro\n.macro one n\n.section .text.many_\\n,\"axG\",@progbits,many_\\n,comdat\n.weak many_\\n\nmany_\\n:\nret\n.endm\n"
        ".set at,0\n.rept 33000\none %at\n.set at,at+1\n.endr\n";
    char* object = foreign_driver_dedup_compile(tally, directory, "relink_many", "", text, "s", BUSTER_TEST_CC, arena);
    char* output = foreign_test_path(directory, "relink_many-r.o", arena);
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/relink_many.err", directory);
    char* arguments[] = {
        (char*)"/proc/self/exe",
        (char*)"link-foreign",
        (char*)"-r",
        (char*)"-o",
        output,
        object,
        0,
    };
    const int status = object != 0 && output != 0 ? test_run(arguments, "/dev/null", errors) : -1;
    const String8 bytes = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    bool ok = status == 0 && bytes.length >= sizeof(Elf64_Ehdr) && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE &&
              import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE && elf.section_count >= 66000;
    if (ok)
    {
        Elf64_Ehdr ehdr = { 0 };
        memcpy(&ehdr, bytes.pointer, sizeof(ehdr));
        const Elf64_Shdr sh0 = import_section_header(&elf, 0);
        ok = ehdr.e_shnum == 0 && sh0.sh_size == elf.section_count && ehdr.e_shstrndx == SHN_XINDEX &&
             sh0.sh_link == elf.section_count - 1 && symbols.extended.length == (uint64_t)symbols.count * sizeof(uint32_t);
    }
    foreign_test_expect(tally, ok, "-r writes valid extended section headers for 66,000+ COMDAT sections", errors);
}

static bool foreign_relink_frames_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = { .check = "foreign unwind through partial links" };
    foreign_test_expect(&tally, system->found, "find the system's runtime", 0);
    char* entry[2] = { 0 };
    entry[1] = system->found ? foreign_driver_dedup_compile(&tally, directory, "relink_entry", "", foreign_relink_frames_entry, "c", BUSTER_TEST_CC, arena) : 0;
    for (uint32_t c = 0; entry[1] != 0 && c < BUSTER_ARRAY_LENGTH(foreign_relink_frames_cases); c += 1)
    {
        const ForeignRelinkFramesCase* fixture = &foreign_relink_frames_cases[c];
        char* objects[BUSTER_ARRAY_LENGTH(fixture->sources)] = { 0 };
        uint32_t count = 0;
        bool ready = true;
        for (; count < BUSTER_ARRAY_LENGTH(fixture->sources) && fixture->sources[count] != 0; count += 1)
        {
            char name[64];
            snprintf(name, sizeof(name), "relink_%s_%u", fixture->name, count);
            objects[count] = foreign_driver_dedup_compile(&tally, directory, name, foreign_relink_frames_macros, fixture->sources[count], "s",
                                                          (fixture->progbits >> count & 1) != 0 ? "gcc" : BUSTER_TEST_CC, arena);
            ready = ready && objects[count] != 0;
        }
        if (ready)
        {
            foreign_relink_frames_test_links(&tally, directory, objects, count, entry, fixture, fixture->name, cross_check, 200 + c, system, arena);
        }
    }
    // The C++ objects of tests/linker/unwind_runtime.c, of which the second loses a function to the first with its FDE; and
    // an object before the merged one that has that function too, whose copy then stays: the merged object's references to
    // it, and to the personality's hidden weak pointer, have to go by name.
    static const char winner[] =
        "extern \"C\" int drops; struct Guard { ~Guard() { drops += 1; } };\n"
        "template<int N> __attribute__((noinline)) int shared_throw(int n) { Guard guard; if (n) throw n + N; return N; }\n"
        "template int shared_throw<7>(int);\n"
        "extern \"C\" int run_c() { try { return shared_throw<7>(1); } catch (int value) { return value; } }\n";
    char* objects[BUSTER_ARRAY_LENGTH(foreign_unwind_runtime_sources)] = { 0 };
    char* around[2] = { 0 };
    around[0] = system->found ? foreign_driver_dedup_compile(&tally, directory, "relink_cpp_winner", "", winner, "cpp", "g++", arena) : 0;
    bool ready = around[0] != 0;
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(objects); i += 1)
    {
        char name[32];
        snprintf(name, sizeof(name), "relink_cpp_%u", i);
        objects[i] = foreign_driver_dedup_compile(&tally, directory, name, "", foreign_unwind_runtime_sources[i], "cpp", "g++", arena);
        ready = objects[i] != 0;
    }
    if (ready)
    {
        char* const alone[2] = { 0 };
        foreign_relink_frames_test_links(&tally, directory, objects, BUSTER_ARRAY_LENGTH(objects), alone, 0, "cpp", cross_check, 198, system, arena);
        foreign_relink_frames_test_links(&tally, directory, objects, BUSTER_ARRAY_LENGTH(objects), around, 0, "cpp_loser", cross_check, 199, system, arena);
    }
    foreign_relink_frames_test_many(&tally, directory, arena);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
