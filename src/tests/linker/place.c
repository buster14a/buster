// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Black-box checks of an INSERT script and --symbol-ordering-file (#5848, linker/place.c): the driver links a small
// program under several options, whose _start compares the labels the script defines with the places of what they
// bracket, and the symbols' order by address is the one written down here. With --cross-check lld links the same lines
// and must give the same orders. Include after tests/linker/driver.c, whose helpers it uses.

#include <tests/linker/place.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <tests/linker/driver.h>
#include <tests/linker/driver_symbols.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/process.h>
#include <elf.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// The program: functions and data in sections of their own, most of which no code refers to. _start exits with 42 if
// the labels bracket what the script put between them.
static const char foreign_place_test_text[] =
    ".section .text.start,\"ax\",@progbits\n.globl _start\n.type _start,@function\n_start:\n"
    "mov $1,%edi\n"
    // place_gap_end - place_begin is the gap, and hot_b starts there.
    "lea place_gap_end(%rip),%rax\nlea place_begin(%rip),%rcx\nsub %rcx,%rax\ncmp $0x1000,%rax\njne 1f\n"
    "lea place_gap_end(%rip),%rax\nlea hot_b(%rip),%rcx\ncmp %rax,%rcx\njne 1f\n"
    // place_begin is aligned as its section asks, and the empty section's label is the end of the one before it.
    "lea place_begin(%rip),%rax\ntest $0x1fff,%eax\njne 1f\n"
    "lea place_end(%rip),%rax\nlea place_empty(%rip),%rcx\ncmp %rax,%rcx\njne 1f\n"
    // The data and the zero-filled sections' labels bracket 4 and 8 bytes.
    "lea place_data_end(%rip),%rax\nlea place_data(%rip),%rcx\nsub %rcx,%rax\ncmp $4,%rax\njne 1f\ncmpl $77,(%rcx)\njne 1f\n"
    "lea place_zero_end(%rip),%rax\nlea place_zero(%rip),%rcx\nsub %rcx,%rax\ncmp $8,%rax\njne 1f\ncmpq $0,(%rcx)\njne 1f\n"
    "call hot_a\ncmp $5,%eax\njne 1f\nmov $42,%edi\n1: mov $60,%eax\nsyscall\n.size _start,.-_start\n"
    ".section .text.hot_a,\"ax\",@progbits\n.globl hot_a\n.type hot_a,@function\nhot_a: mov $5,%eax\nret\n.size hot_a,.-hot_a\n"
    ".section .text.hot_b,\"ax\",@progbits\n.globl hot_b\n.type hot_b,@function\nhot_b: ret\n.size hot_b,.-hot_b\n"
    ".section .text.first,\"ax\",@progbits\n.globl first\n.type first,@function\nfirst: ret\n.size first,.-first\n"
    ".section .text.second,\"ax\",@progbits\n.type second,@function\nsecond: ret\n.size second,.-second\n"
    ".section .text.third,\"ax\",@progbits\n.globl third\n.type third,@function\nthird: ret\n.size third,.-third\n"
    ".section .data.one,\"aw\",@progbits\n.globl data_one\n.type data_one,@object\ndata_one: .long 1\n.size data_one,4\n"
    ".section .data.two,\"aw\",@progbits\n.globl data_two\n.type data_two,@object\ndata_two: .long 2\n.size data_two,4\n"
    ".section .placed_data,\"aw\",@progbits\n.globl placed_data\n.type placed_data,@object\nplaced_data: .long 77\n.size placed_data,4\n"
    ".section .bss.big,\"aw\",@nobits\n.globl big\n.type big,@object\nbig: .zero 4096\n.size big,4096\n"
    ".section .placed_bss,\"aw\",@nobits\n.globl placed_bss\n.type placed_bss,@object\nplaced_bss: .zero 8\n.size placed_bss,8\n"
    ".section .note.GNU-stack,\"\",@progbits\n";

// What the refused scripts are given: a section to place, and an entry that needs no label.
static const char foreign_place_test_plain[] = ".globl _start\n_start: ret\n.section .placed_data,\"aw\",@progbits\n.long 77\n.section .note.GNU-stack,\"\",@progbits\n";

static const char foreign_place_test_script[] =
    "SECTIONS\n{\n"
    "    .text.placed : ALIGN(0x2000)\n    {\n        place_begin = .;\n        . += 0x1000;\n        place_gap_end = .;\n"
    "        */fplace_nothing.o(.text.hot_a)\n        */fplace.o(.text.absent .text.hot_b)\n        */fplace.o(.text.hot_[a-c])\n        place_end = .;\n    }\n"
    "    ASSERT(SIZEOF(.text.placed) > 0x1000, \"nothing was placed\")\n"
    "    .text.nothing : { *(.text.nothing) place_empty = .; }\n"
    "}\nINSERT BEFORE .text;\n"
    "SECTIONS { .placed_data : { place_data = .; *(.placed_data) place_data_end = .; } } INSERT AFTER .data;\n"
    "SECTIONS { .placed_bss (NOLOAD) : ALIGN(4096) { place_zero = .; *(.placed_bss) place_zero_end = .; } } INSERT AFTER .bss;\n";

static const char foreign_place_test_order[] = "# comment\n\n  third \nsecond\nabsent_symbol\nthird\ndata_two\r\n_start";

// The names of `wanted` (separated by spaces) as the symbols of `bytes` have them by address, into `text`; a missing one
// is left out.
static void foreign_place_test_addresses(String8 bytes, const char* wanted, char* text, uint64_t capacity)
{
    const ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
    char names[16][32] = { 0 };
    uint64_t values[16] = { 0 };
    uint32_t count = 0;
    int taken = 0;
    char name[32];
    for (const char* at = wanted; count < 16 && sscanf(at, " %31s%n", name, &taken) == 1; at += taken)
    {
        Elf64_Sym symbol = { 0 };
        if (foreign_driver_symbols_find(&symbols, name, &symbol) == 1)
        {
            uint32_t place = count;
            for (; place != 0 && values[place - 1] > symbol.st_value; place -= 1)
            {
                values[place] = values[place - 1];
                memcpy(names[place], names[place - 1], sizeof(names[place]));
            }
            values[place] = symbol.st_value;
            memcpy(names[place], name, sizeof(names[place]));
            count += 1;
        }
    }
    uint64_t length = 0;
    text[0] = 0;
    for (uint32_t i = 0; i < count && length < capacity; i += 1)
    {
        length += (uint64_t)snprintf(text + length, capacity - length, "%s%s", i != 0 ? " " : "", names[i]);
    }
}

// Whether `name` is in the section `section` of `bytes`, by its symbol's index.
static bool foreign_place_test_in(String8 bytes, const char* name, const char* section)
{
    const ForeignDriverSymbolsTable symbols = foreign_driver_symbols_table(bytes);
    Elf64_Sym symbol = { 0 };
    Elf64_Shdr header;
    const uint32_t found = foreign_driver_symbols_find(&symbols, name, &symbol);
    return found == 1 && symbol.st_shndx == foreign_driver_symbols_section(&symbols.image, section, &header) && symbol.st_value >= header.sh_addr &&
           symbol.st_value - header.sh_addr <= header.sh_size;
}

// An input description's file patterns (#5848): each one, `@` the directory, and the functions of the inserted section that
// takes `.text.pick` of the files it matches: pick_a's and pick_b's of an object each, pick_c's of an archive's member.
// With --cross-check lld must take the same ones.
static void foreign_place_test_files(const char* directory, Arena* arena, ForeignTestTally* tally, bool cross_check)
{
    static const char start[] = ".globl _start\n_start: mov $42,%edi\nmov $60,%eax\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n";
    static const struct
    {
        const char* input;
        const char* taken;
    } cases[] = {
        { "*(.text.pick)", "pick_a pick_b pick_c" },
        { "@/fpick_a.o(.text.pick)", "pick_a" },
        { "\"@/fpick_a.o\" (.text.pick)", "pick_a" },
        { "fpick_a.o(.text.pick)", "" },
        { "*fpick_a.o(.text.pick)", "pick_a" },
        { "@/fpick_?.o(.text.pick)", "pick_a pick_b" },
        { "@/fpick_[b-z].o(.text.pick)", "pick_b" },
        { "@/fpick_[!b].o(.text.pick)", "pick_a" },
        { "@/fpick_[^b].o(.text.pick)", "pick_a" },
        { "@/*.o(.text.pick)", "pick_a pick_b pick_c" },
        { "KEEP(@/fpick_b.o(.text.pick))", "pick_b" },
        { "@/libfpick.a:fpick_c.o(.text.pick)", "pick_c" },
        { "@/libfpick.a:(.text.pick)", "pick_c" },
        { ":@/*(.text.pick)", "pick_a pick_b" },
        { "@/fpick_b.o(.text.other) @/fpick_a.o(.text.other .text.p*)", "pick_a" },
    };
    ForeignTestPath objects[4];
    ForeignTestPath archive;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(archive, sizeof(archive), "%s/libfpick.a", directory);
    snprintf(output, sizeof(output), "%s/fpick.out", directory);
    snprintf(errors, sizeof(errors), "%s/fpick.err", directory);
    unlink(archive);
    bool ready = true;
    for (uint32_t i = 0; ready && i < 4; i += 1)
    {
        ForeignTestPath source;
        char text[256];
        const char letter = (char)('a' + i);
        snprintf(source, sizeof(source), "%s/fpick_%c.S", directory, letter);
        snprintf(objects[i], sizeof(objects[i]), "%s/fpick_%c%s", directory, letter, i == 3 ? ".start" : ".o");
        snprintf(text, sizeof(text), ".section .text.pick,\"ax\",@progbits\n.globl pick_%c\npick_%c: ret\n.section .note.GNU-stack,\"\",@progbits\n", letter, letter);
        ready = foreign_driver_test_compile_c(tally, "compile the file patterns' inputs", source, objects[i], i == 3 ? start : text, 0, 0);
    }
    char* make[] = { (char*)"ar", (char*)"rcs", archive, objects[2], 0 };
    ready = ready && test_run(make, output, errors) == 0;
    foreign_test_expect(tally, ready, "write the file patterns' inputs", archive);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        ForeignTestPath script;
        char text[4 * BUSTER_FOREIGN_TEST_PATH_BYTES];
        uint64_t length = (uint64_t)snprintf(text, sizeof(text), "SECTIONS { .text.picked : { ");
        for (const char* at = cases[c].input; *at != 0 && length < sizeof(text); at += 1)
        {
            length += *at == '@' ? (uint64_t)snprintf(text + length, sizeof(text) - length, "%s", directory) : (uint64_t)snprintf(text + length, sizeof(text) - length, "%c", *at);
        }
        length += length < sizeof(text) ? (uint64_t)snprintf(text + length, sizeof(text) - length, " } } INSERT BEFORE .text;\n") : 0;
        snprintf(script, sizeof(script), "%s/fpick.ld", directory);
        foreign_test_expect(tally, length < sizeof(text) && foreign_test_write(script, text, length), "write a file pattern's script", cases[c].input);
        char* arguments[] = { (char*)"-T", script, objects[3], objects[0], objects[1], (char*)"--whole-archive", archive };
        for (uint32_t reference = 0; reference < (cross_check ? 2u : 1u); reference += 1)
        {
            String8 linked = { 0 };
            if (reference == 0)
            {
                linked = foreign_driver_test_invoke(tally, directory, "place_files", "-o", arguments, BUSTER_ARRAY_LENGTH(arguments), true, 42, arena);
            }
            else
            {
                ForeignTestPath executable;
                snprintf(executable, sizeof(executable), "%s/fpick.lld", directory);
                char* command[BUSTER_ARRAY_LENGTH(arguments) + 4] = { (char*)"ld.lld", (char*)"-o", executable };
                memcpy(command + 3, arguments, sizeof(arguments));
                linked = test_run(command, output, errors) == 0 ? foreign_test_read(arena, executable) : (String8){ 0 };
            }
            char taken[64] = { 0 };
            uint64_t used = 0;
            static const char* const names[] = { "pick_a", "pick_b", "pick_c" };
            for (uint32_t i = 0; linked.length != 0 && i < BUSTER_ARRAY_LENGTH(names); i += 1)
            {
                used += foreign_place_test_in(linked, names[i], ".text.picked") ? (uint64_t)snprintf(taken + used, sizeof(taken) - used, "%s%s", used != 0 ? " " : "", names[i]) : 0;
            }
            foreign_test_expect(tally, linked.length != 0 && strcmp(taken, cases[c].taken) == 0,
                                reference == 0 ? "a file pattern takes its files' sections" : "lld takes the same files' sections", cases[c].input);
        }
    }
}

#define BUSTER_FOREIGN_PLACE_TEST_FUNCTIONS "place_begin hot_a hot_b _start first second third"
#define BUSTER_FOREIGN_PLACE_TEST_DATA "data_one data_two placed_data big placed_bss"

bool foreign_place_test(const char* directory, Arena* arena, bool cross_check)
{
    const uint64_t saved = arena->length;
    ForeignTestTally tally = { .check = "foreign placements" };
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath plain_source;
    ForeignTestPath plain;
    ForeignTestPath script;
    ForeignTestPath order;
    char script_option[BUSTER_FOREIGN_TEST_PATH_BYTES + 8];
    char order_option[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    snprintf(source, sizeof(source), "%s/fplace.S", directory);
    snprintf(object, sizeof(object), "%s/fplace.o", directory);
    snprintf(plain_source, sizeof(plain_source), "%s/fplace_plain.S", directory);
    snprintf(plain, sizeof(plain), "%s/fplace_plain.o", directory);
    snprintf(script, sizeof(script), "%s/fplace.ld", directory);
    snprintf(order, sizeof(order), "%s/fplace.order", directory);
    snprintf(script_option, sizeof(script_option), "-T%s", script);
    snprintf(order_option, sizeof(order_option), "--symbol-ordering-file=%s", order);
    Runtime runtime;
    const bool found = runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
    const bool ready = found && foreign_driver_test_compile_c(&tally, "compile the placements' program", source, object, foreign_place_test_text, 0, 0) &&
                       foreign_driver_test_compile_c(&tally, "compile the refused scripts' input", plain_source, plain, foreign_place_test_plain, 0, 0) &&
                       foreign_test_write(script, foreign_place_test_script, sizeof(foreign_place_test_script) - 1) && foreign_test_write(order, foreign_place_test_order, sizeof(foreign_place_test_order) - 1);
    foreign_test_expect(&tally, ready, "write the placements' script and order", script);
    static const struct
    {
        const char* name;
        bool ordered;
        bool pie;
        const char* lanes;
        const char* functions;
        const char* data;
    } cases[] = {
        { "script", false, false, "--lanes=1", "place_begin hot_b hot_a _start first second third", "data_one data_two placed_data big placed_bss" },
        { "script_lanes", false, false, "--lanes=3", "place_begin hot_b hot_a _start first second third", "data_one data_two placed_data big placed_bss" },
        { "script_pie", false, true, "--lanes=1", "place_begin hot_b hot_a _start first second third", "data_one data_two placed_data big placed_bss" },
        { "order", true, false, "--lanes=1", "place_begin hot_b hot_a third second _start first", "data_two data_one placed_data big placed_bss" },
        { "order_lanes", true, false, "--lanes=3", "place_begin hot_b hot_a third second _start first", "data_two data_one placed_data big placed_bss" },
        { "order_pie", true, true, "--lanes=1", "place_begin hot_b hot_a third second _start first", "data_two data_one placed_data big placed_bss" },
    };
    String8 one_lane = { 0 };
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        for (uint32_t reference = 0; reference < (cross_check ? 2u : 1u); reference += 1)
        {
            char* arguments[12];
            uint32_t count = 0;
            arguments[count++] = script_option;
            arguments[count++] = object;
            if (cases[c].ordered)
            {
                arguments[count++] = order_option;
                arguments[count++] = (char*)"--no-warn-symbol-ordering";
            }
            if (cases[c].pie)
            {
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--dynamic-linker";
                arguments[count++] = runtime.loader_path.pointer;
            }
            char name[64];
            snprintf(name, sizeof(name), "place_%s%s", cases[c].name, reference != 0 ? "_lld" : "");
            String8 linked = { 0 };
            if (reference == 0)
            {
                arguments[count++] = (char*)cases[c].lanes;
                linked = foreign_driver_test_invoke(&tally, directory, name, "-o", arguments, count, true, 42, arena);
            }
            else
            {
                ForeignTestPath executable;
                ForeignTestPath output;
                ForeignTestPath errors;
                snprintf(executable, sizeof(executable), "%s/fdriver_%s", directory, name);
                snprintf(output, sizeof(output), "%s/fdriver_%s.out", directory, name);
                snprintf(errors, sizeof(errors), "%s/fdriver_%s.err", directory, name);
                char* command[16] = { (char*)"ld.lld", (char*)"-o", executable };
                memcpy(command + 3, arguments, count * sizeof(char*));
                command[count + 3] = 0;
                const bool made = test_run(command, output, errors) == 0;
                linked = made ? foreign_test_read(arena, executable) : (String8){ 0 };
                foreign_test_expect(&tally, made, "lld links the placements' program", name);
                // lld gives .text.nothing a segment of its own, so that its label isn't the end of .text.placed as GNU
                // ld's and buster's is, and _start says so.
            }
            char functions[256];
            char data[256];
            foreign_place_test_addresses(linked, BUSTER_FOREIGN_PLACE_TEST_FUNCTIONS, functions, sizeof(functions));
            foreign_place_test_addresses(linked, BUSTER_FOREIGN_PLACE_TEST_DATA, data, sizeof(data));
            foreign_test_expect(&tally, strcmp(functions, cases[c].functions) == 0, "the functions are in the script's and the file's order", functions);
            foreign_test_expect(&tally, strcmp(data, cases[c].data) == 0, "the data is in the script's and the file's order", data);
            foreign_test_expect(&tally, foreign_place_test_in(linked, "hot_a", ".text.placed") && foreign_place_test_in(linked, "place_begin", ".text.placed") &&
                                            foreign_place_test_in(linked, "third", ".text") && foreign_place_test_in(linked, "placed_data", ".placed_data") &&
                                            foreign_place_test_in(linked, "data_one", ".data") && foreign_place_test_in(linked, "place_zero_end", ".placed_bss") &&
                                            foreign_place_test_in(linked, "big", ".bss"),
                                "each symbol is in its own output section", name);
            {
                const ExecutableTestImage placed_image = executable_test_image_of(linked, cases[c].pie ? ET_DYN : ET_EXEC);
                bool alloc_ordered = placed_image.valid;
                uint64_t prev_end = 0;
                bool seen_nonalloc = false;
                for (uint32_t s = 1; alloc_ordered && s < placed_image.header->e_shnum; s += 1)
                {
                    const Elf64_Shdr* hdr = &placed_image.section_headers[s];
                    if ((hdr->sh_flags & SHF_ALLOC) != 0)
                    {
                        alloc_ordered = !seen_nonalloc && (((hdr->sh_flags & SHF_TLS) != 0 && hdr->sh_type == SHT_NOBITS) || hdr->sh_addr >= prev_end);
                        prev_end = ((hdr->sh_flags & SHF_TLS) != 0 && hdr->sh_type == SHT_NOBITS) ? prev_end : hdr->sh_addr + hdr->sh_size;
                    }
                    else
                    {
                        seen_nonalloc = true;
                    }
                }
                foreign_test_expect(&tally, alloc_ordered, "inserted sections are disjoint and in address order", name);
            }
            if (reference == 0 && strstr(cases[c].name, "_lanes") != 0)
            {
                foreign_test_expect(&tally, foreign_driver_test_same(one_lane, linked), "the placements are the same bytes on three lanes", name);
            }
            one_lane = reference == 0 ? linked : one_lane;
        }
    }
    if (ready)
    {
        foreign_place_test_files(directory, arena, &tally, cross_check);
        // A name no symbol has is warned of, unless that is turned off.
        for (uint32_t quiet = 0; quiet < 2; quiet += 1)
        {
            ForeignTestPath executable;
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(executable, sizeof(executable), "%s/fdriver_place_warned", directory);
            snprintf(output, sizeof(output), "%s/fdriver_place_warned.out", directory);
            snprintf(errors, sizeof(errors), "%s/fdriver_place_warned.err", directory);
            char* arguments[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                script_option,
                object,
                order_option,
                (char*)(quiet != 0 ? "--no-warn-symbol-ordering" : "--warn-symbol-ordering"),
                (char*)"-o",
                executable,
                0,
            };
            const bool linked = test_run(arguments, output, errors) == 0;
            const String8 printed = foreign_test_read(arena, errors);
            const char* const expected = quiet != 0 ? "" : "link-foreign: warning: symbol ordering file: no such symbol: absent_symbol\n";
            foreign_test_expect(&tally, linked && printed.pointer != 0 && printed.length == strlen(expected) && memcmp(printed.pointer, expected, printed.length) == 0,
                                "a listed name that no symbol has is warned of once", printed.pointer);
        }
        // What an INSERT script can't say.
        static const char* const refused[][2] = {
            { "SECTIONS { .q : { *(.placed_data) } ASSERT(SIZEOF(.q) == 5, \"q is not 5\") } INSERT AFTER .data;", "assertion failed: q is not 5" },
            { "SECTIONS { .q : { *(.placed_data) } } INSERT AFTER .text;", "section .placed_data of" },
            { "SECTIONS { .q : { *(.q) } } INSERT AFTER .rodata;", "unsupported INSERT AFTER .rodata" },
            { "SECTIONS { .q : { *(SORT(.q)) } } INSERT AFTER .data;", "unsupported contents in the INSERT script's section .q" },
            { "SECTIONS { .q : { q = . + 4; } } INSERT AFTER .data;", "unsupported contents in the INSERT script's section .q" },
            { "SECTIONS { .q 0x1000 : { *(.q) } } INSERT AFTER .data;", "unsupported address, type or fill of the INSERT script's section .q" },
            { "SECTIONS { q = 4; } INSERT AFTER .data;", "unsupported assignment of q" },
            { "SECTIONS { ASSERT(ADDR(.text) > 1, \"q\") } INSERT AFTER .data;", "unsupported ASSERT in an INSERT script" },
            { "SECTIONS { .q : { *(.q) } } INSERT AFTER .data; q = 1;", "an INSERT script can hold nothing but" },
            { "SECTIONS { .q : { */a.o(.q) } }", "files other than * is taken only in an INSERT script" },
            { "SECTIONS { .q : { dir/a.o(.q) } }", "files other than * is taken only in an INSERT script" },
            { "SECTIONS { .q : { EXCLUDE_FILE(a.o) *(.q) } } INSERT AFTER .data;", "syntax error in linker script" },
            { "SECTIONS { .q : { \"a.o(.q) } } INSERT AFTER .data;", "syntax error in linker script" },
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
        {
            ForeignTestPath bad;
            snprintf(bad, sizeof(bad), "%s/fplace_bad.ld", directory);
            foreign_test_expect(&tally, foreign_test_write(bad, refused[i][0], strlen(refused[i][0])), "write a refused script", bad);
            char* arguments[] = { (char*)"-T", bad, plain };
            const String8 diagnostic = foreign_driver_test_diagnostic(&tally, directory, "place_refused", arguments, BUSTER_ARRAY_LENGTH(arguments), arena);
            foreign_test_expect(&tally, foreign_driver_test_contains(diagnostic, refused[i][1]), "an INSERT script's unsupported form is refused by name", diagnostic.pointer);
        }
        char* missing[] = { (char*)"--symbol-ordering-file", (char*)"/nonexistent/order", plain };
        const String8 unread = foreign_driver_test_diagnostic(&tally, directory, "place_unread", missing, BUSTER_ARRAY_LENGTH(missing), arena);
        foreign_test_expect(&tally, foreign_driver_test_contains(unread, "cannot read symbol ordering file"), "an unreadable ordering file is refused", unread.pointer);
    }
    if (found)
    {
        runtime_release(&runtime);
    }
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
