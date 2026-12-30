// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Included by tests/linker/resolve.c. Exercise the collective directly (the driver caps lanes at the CPU count),
// then check the ELF output, report and exit status through the driver.

#include <tests/linker/icf.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/converted.h>
#include <buster/linker/gc.h>
#include <buster/linker/icf.h>
#include <buster/linker/icf_internal.h>
#include <tests/linker/driver.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <elf.h>
#include <stdio.h>
#include <string.h>

static void foreign_icf_test_rings(ForeignTestTally* tally, Arena* arena)
{
    // Three 23-node rings. Only the last byte of the last node of the third ring differs. Each pair
    // of matching nodes in the first two rings must survive all the splits that travel around the third.
    enum
    {
        width = 23,
        count = width * 3,
    };
    ForeignLink input = { 0 };
    Link* link = &input.link;
    const LinkCapacity capacity = {
        .atoms = count,
        .symbols = count,
        .fixups = count,
    };
    bool ready = link_initialize(link, arena, arena, capacity);
    uint8_t bytes[count][6] = { 0 };
    for (uint32_t i = 0; ready && i < count; i += 1)
    {
        bytes[i][0] = 0xe8;
        bytes[i][5] = i == count - 1 ? 0xff : (uint8_t)(i % width);
        const AtomId atom = link_add_atom(link, BUSTER_LINK_CLASS_TEXT, 0, sizeof(bytes[i]), bytes[i], 1);
        ready = atom == i + 1 && link_add_symbol(link, 0, atom, 0, 0, BUSTER_LINK_SYMBOL_SECTION, BUSTER_LINK_SOURCE_FOREIGN_OBJECT) == atom;
        link->atoms.type[atom] = SHT_PROGBITS;
        link->atoms.flags[atom] = SHF_ALLOC | SHF_EXECINSTR;
    }
    for (AtomId atom = 1; ready && atom <= count; atom += 1)
    {
        const SymbolId target = atom % width == 0 ? atom - width + 1 : atom + 1;
        ready = link_add_fixup(link, atom, 1, BUSTER_LINK_FIXUP_CALL, target, -4) != 0;
    }
    foreign_test_expect(tally, ready, "build three rings", 0);
    AtomId live[count + 1];
    memset(live, 0xff, sizeof(live));
    ForeignGcLinkState gc = { .marked = { .atoms = live } };
    ForeignIcfLane lanes[8];
    AtomId group[count + 1];
    AtomId next[count + 1];
    AtomId targets[count + 1];
    String8* versions[1] = { 0 };
    uint64_t hashes[count + 1];
    AtomId order[count + 1];
    AtomId slots[2 * count];
    uint8_t multiple[count + 1];
    ForeignIcf icf = {
        .gc = &gc,
        .input = &input,
        .lanes = lanes,
        .group = group,
        .next = next,
        .targets = targets,
        .versions = versions,
        .hashes = hashes,
        .order = order,
        .slots = slots,
        .multiple = multiple,
    };
    for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
    {
        memset(next, 0, sizeof(next));
        bool correct = lane_run(foreign_test_lanes[l], foreign_icf_lane, &icf, 0);
        for (AtomId a = 1; correct && a <= count; a += 1)
        {
            correct = group[a] == (a > width && a <= 2 * width ? a - width : a);
        }
        foreign_test_expect(tally, correct, "a late split travels the whole cycle and the first input wins", 0);
    }
    if (ready)
    {
        // Plant a full hash collision. The different bytes must split, and the equal pair following
        // the collision must still find its own leader.
        memset(hashes, 0, sizeof(hashes));
        for (AtomId a = 1; a <= count; a += 1)
        {
            order[a - 1] = a;
            group[a] = 1;
        }
        foreign_icf_split(&icf, (ForeignIcfBucket){ .count = count }, true);
        foreign_test_expect(tally, next[1] == 1 && next[2] == 2 && next[width + 2] == 2 && next[count] == count, "collisions compare exactly", 0);
    }
}

static bool foreign_icf_test_pair(String8 image, const char* left, const char* right, bool folded)
{
    // Both linkers can turn hidden definitions into locals in the output.
    const Elf64_Sym a = foreign_driver_test_symbol(image, left);
    const Elf64_Sym b = foreign_driver_test_symbol(image, right);
    return a.st_shndx != SHN_UNDEF && b.st_shndx != SHN_UNDEF && (a.st_value == b.st_value) == folded;
}

static void foreign_icf_test_image(ForeignTestTally* tally, String8 bytes, bool on, bool gc, bool ours)
{
    const char* detail = ours ? "link-foreign" : "ld.lld";
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "even0", "even1", on) && foreign_icf_test_pair(bytes, "odd0", "odd1", on) &&
                        foreign_icf_test_pair(bytes, "even0", "odd0", false), "mutual recursion across objects", detail);
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "self0", "self1", on), "self recursion", detail);
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "head0", "head1", false) && foreign_icf_test_pair(bytes, "middle0", "middle1", false) &&
                        foreign_icf_test_pair(bytes, "tail0", "tail1", false), "different targets split their callers", detail);
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "addend0", "addend1", false), "different addends", detail);
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "value0", "value1", false) && foreign_icf_test_pair(bytes, "record0", "record1", false),
                        "writable and identifier sections stay separate", detail);
    foreign_test_expect(tally, foreign_icf_test_pair(bytes, "literal0", "literal1", on) && foreign_icf_test_pair(bytes, "observed0", "observed1", false),
                        "address significance protects constants", detail);
    uint64_t value = 0;
    foreign_test_expect(tally, foreign_test_symbol_value(bytes, "unused", &value) == !gc, "mark before folding", detail);
    const ExecutableTestImage image = executable_test_image(bytes);
    const Elf64_Shdr* debug = executable_test_section(&image, ".debug_info");
    uint64_t addresses[2] = { 0 };
    if (debug != 0 && debug->sh_size == sizeof(addresses) && import_within(bytes.length, debug->sh_offset, sizeof(addresses)))
    {
        memcpy(addresses, bytes.pointer + debug->sh_offset, sizeof(addresses));
    }
    foreign_test_expect(tally, foreign_test_symbol_value(bytes, "even0", &value) && addresses[0] == value && value != 0 &&
                        foreign_test_symbol_value(bytes, "even1", &value) && addresses[1] == (on ? 0 : value), "debug tombstone for the losing body", detail);
    if (ours)
    {
        // lld versions differ on whether they inspect the personality. Buster must preserve both.
        foreign_test_expect(tally, foreign_icf_test_pair(bytes, "handler0", "handler1", false), "different personalities", detail);
        const Elf64_Shdr* header = executable_test_section(&image, ".eh_frame_hdr");
        uint32_t fdes = 0;
        if (header != 0 && header->sh_size >= 12 && import_within(bytes.length, header->sh_offset, 12))
        {
            memcpy(&fdes, bytes.pointer + header->sh_offset + 8, sizeof(fdes));
        }
        foreign_test_expect(tally, fdes == (on ? 4 : 6), "one unwind record per surviving body", detail);
    }
}

// A consumer compiled separately from the library sees both exports. Use PIC so it reads the library's
// addresses through the GOT instead of comparing two copies reserved by the executable.
static void foreign_icf_test_exports(ForeignTestTally* tally, const char* directory, Arena* arena, bool cross_check)
{
    ForeignTestPath source;
    ForeignTestPath consumer;
    ForeignTestPath object;
    ForeignTestPath library;
    ForeignTestPath program;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(object, sizeof(object), "%s/icf-exports.o", directory);
    snprintf(library, sizeof(library), "%s/libicf-exports.so", directory);
    snprintf(program, sizeof(program), "%s/icf-consumer", directory);
    snprintf(output, sizeof(output), "%s/icf-exports.out", directory);
    snprintf(errors, sizeof(errors), "%s/icf-exports.err", directory);
    char* assemble[] = { (char*)BUSTER_TEST_CC, "-c", source, "-o", object, 0 };
    const bool ready = test_fixture_path(source, sizeof(source), "src/samples/linker/icf", "exports.s") &&
                       test_fixture_path(consumer, sizeof(consumer), "src/samples/linker/icf", "consumer.c") && test_run(assemble, output, errors) == 0;
    foreign_test_expect(tally, ready, "assemble the exported constants", errors);
    bool compiled = false;
    for (uint32_t mode = 0; ready && mode < (cross_check ? 4u : 2u); mode += 1)
    {
        char* gc = (mode & 1) != 0 ? "--gc-sections" : "--no-gc-sections";
        const bool ours = mode < 2;
        char* args[] = { "/proc/self/exe", ours ? "link-foreign" : "ld.lld", "-shared", "--icf=all", gc, "-soname", "libicf-exports.so", object, "-o", library, 0 };
        const bool linked = test_run(args + (ours ? 0 : 1), output, errors) == 0;
        foreign_test_expect(tally, linked, "link the exported constants", errors);
        if (linked)
        {
            const String8 image = foreign_test_read(arena, library);
            foreign_test_expect(tally, foreign_icf_test_pair(image, "icf_public0", "icf_public1", false), "dynamic exports have distinct addresses", gc);
            foreign_test_expect(tally, foreign_icf_test_pair(image, "icf_hidden0", "icf_hidden1", true), "hidden constants still fold", gc);
            if (!compiled)
            {
                char* build[] = { (char*)BUSTER_TEST_CC, "-fPIC", "-pie", "-Wl,-z,nocopyreloc", consumer, library, "-o", program, 0 };
                compiled = test_run(build, output, errors) == 0;
                foreign_test_expect(tally, compiled, "build a consumer of the exported constants", errors);
            }
            foreign_test_expect(tally, compiled && foreign_driver_test_run(directory, program, output, errors, arena) == 0,
                                "the consumer sees distinct exported addresses", gc);
        }
    }
}

bool foreign_icf_test(const char* directory, Arena* arena, bool cross_check)
{
    ForeignTestTally tally = { .check = "foreign identical code folding" };
    const uint64_t mark = arena->length;
    foreign_icf_test_rings(&tally, arena);
    foreign_icf_test_exports(&tally, directory, arena, cross_check);
    static const char* const files[] = {
        "cycles.s",
        "peer.s",
        "shared.s",
    };
    ForeignTestPath objects[BUSTER_ARRAY_LENGTH(files)];
    ForeignTestPath output;
    ForeignTestPath errors;
    ForeignTestPath program;
    snprintf(output, sizeof(output), "%s/icf.out", directory);
    snprintf(errors, sizeof(errors), "%s/icf.err", directory);
    snprintf(program, sizeof(program), "%s/icf.elf", directory);
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(files); i += 1)
    {
        ForeignTestPath source;
        snprintf(objects[i], sizeof(objects[i]), "%s/icf%u.o", directory, i);
        char* args[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", objects[i], 0 };
        const bool ok = test_fixture_path(source, sizeof(source), "src/samples/linker/icf", files[i]) && test_run(args, output, errors) == 0;
        foreign_test_expect(&tally, ok, "assemble ICF fixture", files[i]);
        ready &= ok;
    }
    // shared.s imports two versions of one name, which a library has to define.
    ForeignTestPath versions;
    ForeignTestPath versions_source;
    ForeignTestPath versions_script;
    char version_option[sizeof(ForeignTestPath) + 32];
    snprintf(versions, sizeof(versions), "%s/libicf-versions.so", directory);
    bool versioned = test_fixture_path(versions_source, sizeof(versions_source), "src/samples/linker/icf", "versions.s") &&
                     test_fixture_path(versions_script, sizeof(versions_script), "src/samples/linker/icf", "versions.map");
    snprintf(version_option, sizeof(version_option), "-Wl,--version-script=%s", versioned ? versions_script : "");
    char* build_versions[] = { (char*)BUSTER_TEST_CC, (char*)"-shared", (char*)"-nostdlib", version_option, versions_source, (char*)"-o", versions, 0 };
    versioned = versioned && test_run(build_versions, output, errors) == 0;
    foreign_test_expect(&tally, versioned, "build the library of two versions", errors);
    ready &= versioned;
    for (uint32_t mode = 0; ready && mode < 4; mode += 1)
    {
        const bool shared = mode == 2 || mode == 3;
        const bool gc = mode == 1;
        const bool symbolic = mode == 3;
        String8 reference = { 0 };
        String8 report = { 0 };
        const uint32_t variants = BUSTER_ARRAY_LENGTH(foreign_test_lanes);
        for (uint32_t l = 0; l < variants + (cross_check && !shared); l += 1)
        {
            const bool ours = l < variants;
            char lanes[20];
            char* args[16];
            uint32_t n = 0;
            args[n++] = (char*)(ours ? "/proc/self/exe" : "ld.lld");
            if (ours)
            {
                snprintf(lanes, sizeof(lanes), "--lanes=%u", foreign_test_lanes[l]);
                args[n++] = (char*)"link-foreign";
                args[n++] = lanes;
            }
            args[n++] = (char*)"--icf=all";
            args[n++] = (char*)"--print-icf-sections";
            args[n++] = (char*)"-o";
            args[n++] = program;
            if (shared)
            {
                args[n++] = (char*)"-shared";
                if (symbolic)
                {
                    args[n++] = (char*)"-Bsymbolic";
                }
                args[n++] = objects[2];
                args[n++] = versions;
            }
            else
            {
                args[n++] = (char*)"-static";
                args[n++] = (char*)(gc ? "--gc-sections" : "--no-gc-sections");
                args[n++] = objects[0];
                args[n++] = objects[1];
            }
            args[n] = 0;
            const bool linked = test_run(args, output, errors) == 0;
            foreign_test_expect(&tally, linked, "link ICF fixture", errors);
            if (!linked)
            {
                continue;
            }
            const String8 bytes = foreign_test_read(arena, program);
            const String8 printed = foreign_test_read(arena, output);
            if (ours && l == 0)
            {
                reference = bytes;
                report = printed;
            }
            if (ours)
            {
                foreign_test_expect(&tally, foreign_driver_test_same(reference, bytes) && foreign_driver_test_same(report, printed) && printed.length != 0,
                                    "same image and first-in-link-order report on every lane count", lanes);
            }
            if (shared)
            {
                foreign_test_expect(&tally, foreign_icf_test_pair(bytes, "entry0", "entry1", symbolic), "preemptible calls keep symbol identity", lanes);
                foreign_test_expect(&tally, foreign_icf_test_pair(bytes, "ver0", "ver1", false) && foreign_icf_test_pair(bytes, "ver0", "ver2", true),
                                    "versioned references keep their versions", lanes);
                foreign_test_expect(&tally, foreign_icf_test_pair(bytes, "align0", "align1", false), "different section alignments", lanes);
                foreign_test_expect(&tally, foreign_icf_test_pair(bytes, "constant0", "constant1", false), "constants without an address-significance table", lanes);
            }
            else
            {
                foreign_icf_test_image(&tally, bytes, true, gc, ours);
                foreign_test_expect(&tally, foreign_driver_test_run(directory, program, output, errors, arena) == 42, "call both recursive functions", program);
            }
        }
    }
    if (ready)
    {
        char* controls[] = { (char*)"--icf=all", (char*)"--icf=none", (char*)"-static", objects[0], objects[1] };
        const String8 off = foreign_driver_test_invoke(&tally, directory, "icf_off", "-o", controls, 5, true, 42, arena);
        const String8 plain = foreign_driver_test_invoke(&tally, directory, "icf_plain", "-o", controls + 2, 3, true, 42, arena);
        foreign_test_expect(&tally, foreign_driver_test_same(plain, off), "last option disables folding, identical to the default", 0);
        foreign_icf_test_image(&tally, off, false, false, true);
        char* partial[] = { (char*)"-r", (char*)"--icf=all", objects[0] };
        foreign_driver_test_invoke(&tally, directory, "icf_partial", "-o", partial, 3, false, 0, arena);
    }
    arena_pop_to(arena, mark);
    return foreign_test_report(&tally);
}
