// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Addresses in words (R_X86_64_64) of sections that nothing writes, as clang's -fno-pie C++ has them in its type
// information (#6147). Include from tests/linker/driver.c after its compiling and linking helpers; the copies are read by
// tests/linker/copy.c's. A library's variable that such a word names takes a copy relocation in a position-dependent
// executable, so that the program's word and the library's own reads are of one object: from .rodata, from code, out of
// order, between __start_ and __stop_, at the end of a table that the lanes share, and among more library symbols than an
// object's short list holds. Two versions of one name take one each. With -z notext the loader relocates the word instead, in every section and kind of output,
// also where RELR packs the data's. Nothing changes for what can't be copied: such a word is refused as a text relocation
// where it stays, and not where --gc-sections drops it. Nor does a function whose address only dropped code took stay
// exported at its PLT entry, which nothing made, or which would bind to itself. Each case links on one and on three lanes to the same bytes, and
// its program exits with 42 only if every address is right.

#include <tests/linker/driver_words.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/copy.h>
#include <tests/linker/driver.h>
#include <tests/linker/dynamic_image.h>
#include <tests/linker/resolve.h>
#include <elf.h>
#include <stdio.h>
#include <string.h>

typedef struct ForeignDriverWord ForeignDriverWord;
struct ForeignDriverWord
{
    const char* name;
    const char* options[5];
    // The assembly.
    const char* text;
    // Of a link that succeeds, how many COPY relocations it has, and whether DT_TEXTREL.
    uint32_t copies;
    bool textrel;
    // Whether the link has the C library, whose version RELR needs.
    bool libc;
    // The diagnostic of a refused link, or 0.
    const char* refusal;
};

static const char foreign_driver_words_library[] =
    "int fdriver_rw_data = 7;\n"
    "extern int fdriver_rw_alias __attribute__((alias(\"fdriver_rw_data\")));\n"
    "long fdriver_rw_wide[3] = { 1, 2, 3 };\n"
    "__attribute__((visibility(\"protected\"))) int fdriver_rw_protected = 42;\n"
    "__asm__(\".data\\n.globl fdriver_rw_empty\\n.type fdriver_rw_empty,@object\\n.size fdriver_rw_empty,0\\nfdriver_rw_empty: .long 42\\n.text\\n\");\n"
    "int fdriver_rw_1 = 1, fdriver_rw_2 = 2, fdriver_rw_3 = 3, fdriver_rw_4 = 4, fdriver_rw_5 = 5, fdriver_rw_6 = 6, fdriver_rw_7 = 7, fdriver_rw_8 = 8, fdriver_rw_9 = 6;\n"
    "int fdriver_rw_get(void) { return fdriver_rw_data; }\n"
    "int fdriver_rw_function(int x) { return x + 1; }\n"
    "int fdriver_rw_call(int x) { return fdriver_rw_function(x); }\n"
    "int fdriver_rw_old = 5, fdriver_rw_new = 6;\n"
    "__asm__(\".symver fdriver_rw_old,fdriver_rw_versioned@V1,remove\\n.symver fdriver_rw_new,fdriver_rw_versioned@@V2,remove\\n\");\n"
    "int fdriver_rw_get_versions(void) { return 2 * fdriver_rw_old + fdriver_rw_new; }\n";

static const char foreign_driver_words_versions[] = "V1 { };\nV2 { } V1;\n";

// Writes 30 through a word, reads it back by the library, and adds the 3 of another word's object and 9; a third word's
// name, the first's alias, and a word that the loader does write must be the first's address.
#define BUSTER_DRIVER_WORDS_RODATA \
    ".section .rodata,\"a\"\n.p2align 3\nwords: .quad fdriver_rw_data, fdriver_rw_wide+16, fdriver_rw_alias\n" \
    ".data\n.p2align 3\nwritten: .quad fdriver_rw_data\n" \
    ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovq words(%rip),%rax\nmovl $30,(%rax)\ncall fdriver_rw_get\n" \
    "movq written(%rip),%rcx\ncmpq words(%rip),%rcx\njne 1f\ncmpq words+16(%rip),%rcx\njne 1f\n" \
    "movq words+8(%rip),%rcx\naddl (%rcx),%eax\naddl $9,%eax\n1: addq $8,%rsp\nret\n"

// Reads one word's object.
#define BUSTER_DRIVER_WORDS_ONE(name) \
    ".section .rodata,\"a\"\n.p2align 3\nword: .quad " name "\n.text\n.globl main\nmain:\nmovq word(%rip),%rax\nmovl (%rax),%eax\nret\n"

#define BUSTER_DRIVER_WORDS_DEAD(name) \
    ".section .rodata.dead,\"a\"\n.p2align 3\n.quad " name "\n.section .text.main,\"ax\"\n.globl main\nmain:\nmovl $42,%eax\nret\n"

static const ForeignDriverWord foreign_driver_words[] = {
    {
        .name = "rodata",
        .options = { "-no-pie" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .copies = 2,
    },
    {
        .name = "text",
        .options = { "-no-pie" },
        .text = ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovabsq $fdriver_rw_data,%rax\nmovl $42,(%rax)\ncall fdriver_rw_get\naddq $8,%rsp\nret\n",
        .copies = 1,
    },
    {
        .name = "unordered",
        .options = { "-no-pie" },
        .text = ".section .rodata,\"a\"\n.p2align 3\nwords: .quad 0, 0\n"
                ".reloc words+8, R_X86_64_64, fdriver_rw_wide+16\n.reloc words, R_X86_64_64, fdriver_rw_data\n"
                ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovq words(%rip),%rax\nmovl $39,(%rax)\ncall fdriver_rw_get\nmovq words+8(%rip),%rcx\naddl (%rcx),%eax\naddq $8,%rsp\nret\n",
        .copies = 2,
    },
    {
        .name = "bounds",
        .options = { "-no-pie" },
        .text = ".section fdriver_rw_set,\"a\"\n.p2align 3\n.quad fdriver_rw_data\n.section fdriver_rw_set,\"a\"\n.quad fdriver_rw_wide+16\n"
                ".text\n.globl main\nmain:\nsubq $8,%rsp\nleaq __start_fdriver_rw_set(%rip),%rdx\nmovq (%rdx),%rax\nmovl $39,(%rax)\ncall fdriver_rw_get\n"
                "leaq __stop_fdriver_rw_set(%rip),%rdx\nmovq -8(%rdx),%rcx\naddl (%rcx),%eax\naddq $8,%rsp\nret\n",
        .copies = 2,
    },
    {
        // Two slices of a table's relocations at least, on more than one lane, and the library's word in the last.
        .name = "slices",
        .options = { "-no-pie" },
        .text = ".data\nown: .long 1\n.section .rodata,\"a\"\n.p2align 3\nwords:\n.rept 40000\n.quad own\n.endr\nlast: .quad fdriver_rw_data\n"
                ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovq last(%rip),%rax\nmovl $41,(%rax)\ncall fdriver_rw_get\nmovq words(%rip),%rcx\naddl (%rcx),%eax\naddq $8,%rsp\nret\n",
        .copies = 1,
    },
    {
        // More library symbols than the eight that the import compares with (ImportFixupCheck.obj_special_sym).
        .name = "many",
        .options = { "-no-pie" },
        .text = ".section .rodata,\"a\"\n.p2align 3\nwords: .quad fdriver_rw_1, fdriver_rw_2, fdriver_rw_3, fdriver_rw_4, fdriver_rw_5, fdriver_rw_6, fdriver_rw_7, fdriver_rw_8, fdriver_rw_9\n"
                ".text\n.globl main\nmain:\nxorl %eax,%eax\nxorl %edx,%edx\nleaq words(%rip),%rsi\n1: movq (%rsi,%rdx,8),%rcx\naddl (%rcx),%eax\nincl %edx\ncmpl $9,%edx\njne 1b\nret\n",
        .copies = 9,
    },
    {
        // Two versions of one name are two variables with a copy each (#6408), which the library's own reads reach.
        .name = "versions",
        .options = { "-no-pie" },
        .text = ".symver fdriver_rw_first,fdriver_rw_versioned@V1\n.section .rodata,\"a\"\n.p2align 3\nwords: .quad fdriver_rw_first, fdriver_rw_versioned\n"
                ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovq words(%rip),%rax\nmovq words+8(%rip),%rcx\nmovl (%rax),%edx\naddl %edx,%edx\naddl (%rcx),%edx\n"
                "movl $1,%eax\ncmpl $16,%edx\njne 1f\nmovq words(%rip),%rax\nmovl $20,(%rax)\nmovl $2,(%rcx)\ncall fdriver_rw_get_versions\n1: addq $8,%rsp\nret\n",
        .copies = 2,
    },
    {
        .name = "collected",
        .options = { "-no-pie", "--gc-sections" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .copies = 2,
    },
    {
        .name = "dead_protected",
        .options = { "-no-pie", "--gc-sections" },
        .text = BUSTER_DRIVER_WORDS_DEAD("fdriver_rw_protected"),
    },
    {
        .name = "dead_empty",
        .options = { "-no-pie", "--gc-sections" },
        .text = BUSTER_DRIVER_WORDS_DEAD("fdriver_rw_empty"),
    },
    {
        .name = "dead_nocopyreloc",
        .options = { "-no-pie", "--gc-sections", "-z", "nocopyreloc" },
        .text = BUSTER_DRIVER_WORDS_DEAD("fdriver_rw_data"),
    },
    {
        // The program's own pointer and the library's call reach the function, which the dead code had exported.
        .name = "dead_function",
        .options = { "-no-pie", "--gc-sections" },
        .text = ".section .text.dead,\"ax\"\nmovq $fdriver_rw_function,%rax\nmovabsq $fdriver_rw_function,%rax\n.data\n.p2align 3\npointer: .quad fdriver_rw_function\n"
                ".section .text.main,\"ax\"\n.globl main\nmain:\nsubq $8,%rsp\nmovl $40,%edi\ncall *pointer(%rip)\nmovl %eax,%edi\ncall fdriver_rw_call\naddq $8,%rsp\nret\n",
    },
    {
        // A call makes the entry, which the export then had jump to itself.
        .name = "dead_function_called",
        .options = { "-no-pie", "--gc-sections" },
        .text = ".section .text.dead,\"ax\"\nmovq $fdriver_rw_function,%rax\n"
                ".section .text.main,\"ax\"\n.globl main\nmain:\nsubq $8,%rsp\nmovl $41,%edi\ncall fdriver_rw_function\naddq $8,%rsp\nret\n",
    },
    {
        .name = "live_function",
        .options = { "-no-pie", "--gc-sections" },
        .text = ".section .rodata.live,\"a\"\n.p2align 3\nword: .quad fdriver_rw_function\n.data\n.p2align 3\npointer: .quad fdriver_rw_function\n"
                ".section .text.main,\"ax\"\n.globl main\nmain:\nsubq $8,%rsp\nxorl %eax,%eax\nmovq word(%rip),%rcx\ncmpq pointer(%rip),%rcx\njne 1f\n"
                "movl $40,%edi\ncall *%rcx\nmovl %eax,%edi\ncall fdriver_rw_call\n1: addq $8,%rsp\nret\n",
    },
    {
        .name = "protected",
        .options = { "-no-pie" },
        .text = BUSTER_DRIVER_WORDS_ONE("fdriver_rw_protected"),
        .refusal = "(text relocation): fdriver_rw_protected in ",
    },
    {
        .name = "empty",
        .options = { "-no-pie" },
        .text = BUSTER_DRIVER_WORDS_ONE("fdriver_rw_empty"),
        .refusal = "(text relocation): fdriver_rw_empty in ",
    },
    {
        .name = "nocopyreloc",
        .options = { "-no-pie", "-z", "nocopyreloc" },
        .text = BUSTER_DRIVER_WORDS_ONE("fdriver_rw_data"),
        .refusal = "(text relocation): fdriver_rw_data in ",
    },
    {
        .name = "pie",
        .options = { "-pie" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .refusal = "(text relocation): fdriver_rw_data in ",
    },
    {
        // What reads the variable directly needs the copy that it can't have, whatever words name it too.
        .name = "protected_direct",
        .options = { "-no-pie" },
        .text = BUSTER_DRIVER_WORDS_ONE("fdriver_rw_protected") "movl fdriver_rw_protected(%rip),%eax\n",
        .refusal = "copy relocation against non-copyable protected symbol `fdriver_rw_protected'",
    },
    {
        .name = "nocopyreloc_direct",
        .options = { "-no-pie", "-z", "nocopyreloc" },
        .text = ".text\n.globl main\nmain:\nmovl fdriver_rw_data(%rip),%eax\nret\n",
        .refusal = "unsupported input: fdriver_rw_data in ",
    },
    {
        // A function's address is its PLT entry's, which is no copy.
        .name = "nocopyreloc_function",
        .options = { "-no-pie", "-z", "nocopyreloc" },
        .text = ".text\n.globl main\nmain:\nsubq $8,%rsp\nmovl $41,%edi\nleaq fdriver_rw_function(%rip),%rax\ncall *%rax\naddq $8,%rsp\nret\n",
    },
    {
        .name = "notext",
        .options = { "-no-pie", "-z", "notext" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .textrel = true,
    },
    {
        .name = "notext_protected",
        .options = { "-no-pie", "-z", "notext" },
        .text = BUSTER_DRIVER_WORDS_ONE("fdriver_rw_protected"),
        .textrel = true,
    },
    {
        .name = "notext_nocopyreloc",
        .options = { "-no-pie", "-z", "notext", "-z", "nocopyreloc" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .textrel = true,
    },
    {
        .name = "notext_pie",
        .options = { "-pie", "-z", "notext" },
        .text = BUSTER_DRIVER_WORDS_RODATA,
        .textrel = true,
    },
    {
        // A personality's address in a CIE, which the loader has to relocate where the pooling of CIEs left it.
        .name = "notext_frame",
        .options = { "-pie", "-z", "notext", "--dedup-unwind" },
        .text = ".section .eh_frame,\"a\",@unwind\n.long 4f-3f\n3: .long 0\n.byte 1\n.asciz \"zPR\"\n.byte 1,0x78,16,10,0\npersonality: .quad keeper\n.byte 0x1b,12,7,8,0x90,1\n.p2align 2,0\n4:\n"
                ".text\nkeeper: ret\n.globl main\nmain:\nxorl %eax,%eax\nleaq keeper(%rip),%rcx\ncmpq personality(%rip),%rcx\nmovl $42,%edx\ncmove %edx,%eax\nret\n",
        .textrel = true,
    },
    {
        // RELR packs the written word alone: the ones in .text and .rodata are .rela.dyn's.
        .name = "notext_relr",
        .options = { "-pie", "-z", "notext", "-z", "pack-relative-relocs" },
        .text = ".data\n.p2align 3\nwritten: .quad own\nown: .long 40\n.section .rodata,\"a\"\n.p2align 3\nword: .quad own\n"
                ".text\n.globl main\nmain:\nmovabsq $own,%rax\nmovl (%rax),%eax\nmovq word(%rip),%rcx\nincl (%rcx)\nmovq written(%rip),%rcx\nincl (%rcx)\nmovl own(%rip),%eax\nret\n",
        .textrel = true,
        .libc = true,
    },
};

void foreign_driver_test_words(ForeignTestTally* tally, const char* directory, Arena* arena, String8 interpreter, char* start_object, const ForeignTestSystem* system)
{
    static const char* const library_flags[] = { "-O2", "-fPIC" };
    ForeignTestPath library_source;
    ForeignTestPath library_object;
    ForeignTestPath library;
    ForeignTestPath versions;
    snprintf(library_source, sizeof(library_source), "%s/fdriver_rw_library.c", directory);
    snprintf(library_object, sizeof(library_object), "%s/fdriver_rw_library.o", directory);
    snprintf(library, sizeof(library), "%s/libfdriver_rw.so", directory);
    snprintf(versions, sizeof(versions), "%s/fdriver_rw_library.map", directory);
    char* library_inputs[] = { (char*)"-soname", (char*)"libfdriver_rw.so", (char*)"--version-script", versions, library_object };
    const bool scripted = foreign_test_write(versions, foreign_driver_words_versions, sizeof(foreign_driver_words_versions) - 1);
    foreign_test_expect(tally, scripted, "write the version script of the read-only words' library", 0);
    const bool shared = scripted &&
                        foreign_driver_test_compile_c(tally, "compile the read-only words' library", library_source, library_object, foreign_driver_words_library, library_flags,
                                                      BUSTER_ARRAY_LENGTH(library_flags)) &&
                        foreign_driver_test_link_shared(tally, directory, "rw_library", library, library_inputs, BUSTER_ARRAY_LENGTH(library_inputs));
    foreign_test_expect(tally, system->found, "find the C library of the read-only words", 0);
    for (uint32_t i = 0; shared && i < BUSTER_ARRAY_LENGTH(foreign_driver_words); i += 1)
    {
        const ForeignDriverWord* word = &foreign_driver_words[i];
        const uint64_t saved = arena->length;
        ForeignTestPath source;
        ForeignTestPath object;
        char name[64];
        char text[2048];
        snprintf(name, sizeof(name), "rw_%s", word->name);
        snprintf(source, sizeof(source), "%s/fdriver_%s.S", directory, name);
        snprintf(object, sizeof(object), "%s/fdriver_%s.o", directory, name);
        const int length = snprintf(text, sizeof(text), "%s.section .note.GNU-stack,\"\",@progbits\n", word->text);
        const bool made = length > 0 && (uint64_t)length < sizeof(text) && foreign_driver_test_compile_c(tally, "assemble a read-only word", source, object, text, 0, 0);
        static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
        String8 first = { 0 };
        for (uint32_t l = 0; made && (!word->libc || system->found) && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            char* arguments[20];
            uint32_t count = 0;
            arguments[count++] = (char*)lanes[l];
            for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(word->options) && word->options[o] != 0; o += 1)
            {
                arguments[count++] = (char*)word->options[o];
            }
            arguments[count++] = (char*)"-dynamic-linker";
            arguments[count++] = interpreter.pointer;
            arguments[count++] = (char*)"-rpath";
            arguments[count++] = (char*)"$ORIGIN";
            arguments[count++] = start_object;
            arguments[count++] = object;
            arguments[count++] = library;
            for (uint32_t d = 0; word->libc && d < BUSTER_ARRAY_LENGTH(system->directories); d += 1)
            {
                arguments[count++] = (char*)system->directories[d];
            }
            if (word->libc)
            {
                arguments[count++] = (char*)"-lc";
            }
            if (word->refusal != 0)
            {
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, name, arguments, count, arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, word->refusal), "a word that nothing relocates is refused by its cause and its symbol",
                                    diagnostic.pointer);
            }
            else
            {
                const String8 bytes = foreign_driver_test_invoke(tally, directory, name, "-o", arguments, count, true, 42, arena);
                const DynamicTestImage image = dynamic_test_image_of(bytes, strcmp(word->options[0], "-pie") == 0 ? ET_DYN : ET_EXEC);
                char copies[8192];
                uint64_t value = 0;
                foreign_test_expect(tally, image.valid && foreign_copy_test_copies(&image, copies, sizeof(copies)) == word->copies, "a read-only word asks for the copies that it needs", name);
                foreign_test_expect(tally, image.valid && dynamic_test_tag(&image, DT_TEXTREL, &value) == word->textrel, "only -z notext has the loader write to read-only words", name);
                foreign_test_expect(tally, image.valid && (!word->libc || dynamic_test_tag(&image, DT_RELR, &value)), "the written word is RELR's", name);
                first = l == 0 ? bytes : first;
                foreign_test_expect(tally, bytes.length != 0 && foreign_driver_test_same(first, bytes), "read-only words link to the same bytes on every count of lanes", name);
            }
        }
        arena_pop_to(arena, saved);
    }
}
