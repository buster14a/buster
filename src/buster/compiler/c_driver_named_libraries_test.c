// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Source links whose selected named archives use the same foreign resolver as positional archives (#1470). Included
// after the mixed-driver helpers. Clang/ar make independent archive and DSO inputs; Buster links and runs them.
static void cc_mixed_library_needed(CCCompatibilityTest* test, const char* expected, const char* description)
{
    const char* const dynamic[] = { "-d", "program", NULL };
    CCCompatibilityRun needed = cc_compat_run(test, "readelf", NULL, dynamic);
    const bool correct = needed.status == 0 && needed.output != NULL && strstr(needed.output, expected) != NULL;
    cc_compat_expect(test, correct, description);
    if (!correct)
    {
        fprintf(stderr, "  readelf status %d, expected %s:\n%s\n%s\n", needed.status, expected,
                needed.output != NULL ? needed.output : "(missing output)", needed.errors != NULL ? needed.errors : "(missing errors)");
    }
    cc_compat_release(&needed);
}

// How many of the program's DT_NEEDED entries are `expected` ("[name]"), as readelf -d prints them.
static uint32_t cc_mixed_library_needed_count(CCCompatibilityTest* test, const char* expected)
{
    const char* const dynamic[] = { "-d", "program", NULL };
    CCCompatibilityRun needed = cc_compat_run(test, "readelf", NULL, dynamic);
    uint32_t count = 0;
    const uint64_t length = strlen(expected);
    for (const char* at = needed.status == 0 && needed.output != NULL ? strstr(needed.output, expected) : NULL; at != NULL; at = strstr(at + length, expected))
    {
        count += 1;
    }
    cc_compat_release(&needed);
    return count;
}

// Named libraries the direct route links as GNU ld and the foreign route (with an object beside the source) do: a
// script's sibling without a soname by its path (#4195), -l:<file> for an empty archive and in a script (#4197), and a
// library without a soname repeated past the direct route's 32 libraries, once (#4198). A repeated name takes its
// first's route (#4210).
static void cc_mixed_named_repeats(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "payload4195.c", "int payload(void) { return 37; }\n") &&
                       cc_compat_write(test, "main4195.c", "extern int payload(void); int main(void) { return payload() != 37; }\n") &&
                       cc_compat_write(test, "zero4197.c", "int main(void) { return 0; }\n") &&
                       cc_compat_write(test, "empty4195.s", ".section .note.GNU-stack,\"\",@progbits\n") &&
                       cc_compat_write(test, "libscript4195.so", "INPUT ( libpayload4195.so.1 )\n") &&
                       cc_compat_write(test, "libexact4197.so", "INPUT ( -l:libpayload4195.so.1 )\n");
    cc_compat_expect(test, files, "write repeated and exact named-library fixtures");
    const char* const objects[][8] = {
        { "-shared", "-fPIC", "-nostdlib", "payload4195.c", "-o", "libpayload4195.so.1", NULL },
        { "-c", "empty4195.s", "-o", "empty4195.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, objects[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library without a soname and an empty object");
        cc_compat_release(&oracle);
    }
    // An absolute -L, as the issue's: the sibling's path, kept, loads without a runpath. A -L directory that ends in
    // '/' finds the script at DIR//libscript4195.so, and its sibling at DIR/libpayload4195.so.1, as GNU ld and lld
    // spell it: the script's directory drops the '/'s that end it.
    char directory[PATH_MAX + 2];
    char slashed[PATH_MAX + 3];
    char sibling[PATH_MAX + 32];
    snprintf(directory, sizeof(directory), "-L%s", test->directory);
    snprintf(slashed, sizeof(slashed), "-L%s/", test->directory);
    snprintf(sibling, sizeof(sibling), "[%s/libpayload4195.so.1]", test->directory);
    const char* const script[][8] = {
        { "main4195.c", directory, "-lscript4195", "-o", "program", NULL },
        { "main4195.c", "empty4195.o", directory, "-lscript4195", "-o", "program", NULL },
        { "main4195.c", slashed, "-lscript4195", "-o", "program", NULL },
        { "main4195.c", "empty4195.o", slashed, "-lscript4195", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(script) / sizeof(script[0]); i += 1)
    {
        cc_mixed_command(test, i % 2 == 0 ? "a script's sibling without a soname links directly" : "a script's sibling without a soname links mixed",
                         script[i], NULL, true);
        cc_compat_expect(test, cc_mixed_library_needed_count(test, sibling) == 1, "a script's sibling without a soname is needed by its path");
    }
    const char* const exact[][10] = {
        { "zero4197.c", "-L.", "-l:libempty1470.a", "-o", "program", NULL },
        { "main4195.c", "-L.", "-lexact4197", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "main4195.c", "empty4195.o", "-L.", "-lexact4197", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i += 1)
    {
        cc_mixed_command(test, "-l:<file> names an empty archive or a script's library", exact[i], NULL, true);
        cc_compat_expect(test, i == 0 || cc_mixed_library_needed_count(test, "[libpayload4195.so.1]") == 1, "a script's -l:<file> is needed by its name");
    }
    // 2 and 33 places of one library without a soname, retained: one library, needed once.
    const char* repeated[48] = { "named-main.c", "-L.", "-Wl,--no-as-needed", NULL };
    for (uint32_t places = 2; places <= 33; places += 31)
    {
        uint32_t count = 3;
        for (uint32_t p = 0; p < places; p += 1)
        {
            repeated[count++] = "-lnoname1470";
        }
        repeated[count++] = "-Wl,-rpath,$ORIGIN";
        repeated[count++] = "-o";
        repeated[count++] = "program";
        repeated[count] = NULL;
        cc_mixed_command(test, "a library without a soname repeated links once", repeated, NULL, true);
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libnoname1470.so]") == 1, "a library without a soname repeated is needed once");
    }
    // A repeated archive's name takes its first's route.
    const char* const archives[][12] = {
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-lchoice1470", "-lchoice1470", "-o", "program", NULL },
        { "main.c", "-L.", "-lhead1470", "-ltail1470", "-lhead1470", "-ltail1470", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        cc_mixed_command(test, "a repeated archive's name links", archives[i], NULL, true);
    }
}

// Two libraries by one soname (#4194) in a mixed link, whose libraries' references find their providers
// (ForeignCommand.library_versions), as GNU ld links them and the programs run: a later one shadowed by an earlier one
// needed in the same round doesn't provide a library's reference, the next library that exports it does; and a provider
// before a needed library of its name doesn't take its place, nor one eclipsed in the round that follows its referrer;
// a version need is checked against the needed library of its name; and a library shadowed in the round that needs it
// isn't followed to providers. And a static link refuses a shared library -l:<file> or its path names (#4197), as GNU
// ld refuses it, but links a script or an object -l:<file> names, as -l:<file> does an object in any link, and a script
// its path names finds archives for its -lNAME.
static void cc_mixed_shadowed_names(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "first4194.c", "int first4194(void) { return 11; }\n") &&
                       cc_compat_write(test, "other4194.c", "int u4194(void) { return 99; }\n") &&
                       cc_compat_write(test, "u4194.c", "int u4194(void) { return 26; }\n") &&
                       cc_compat_write(test, "r4194.c", "extern int u4194(void); int viar4194(void) { return u4194(); }\n") &&
                       cc_compat_write(test, "early4194.c", "int u4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "late4194.c", "int t4194(void) { return 32; } int u4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "provided4194.c", "extern int first4194(void); extern int viar4194(void); int main(void) { return first4194() + viar4194() != 37; }\n") &&
                       cc_compat_write(test, "eclipsed4194.c", "extern int t4194(void); extern int viar4194(void); int main(void) { return t4194() + viar4194() != 37; }\n");
    cc_compat_expect(test, files, "write libraries of one soname");
    // Each library the loader gets for a soname is built under that soname's file name too.
    const char* const libraries[][10] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libclash4194.so.1", "first4194.c", "-o", "libclash4194a.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libclash4194.so.1", "first4194.c", "-o", "libclash4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libclash4194.so.1", "other4194.c", "-o", "libclash4194b.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libu4194.so", "u4194.c", "-o", "libu4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libr4194.so", "r4194.c", "-o", "libr4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libeclipse4194.so.1", "early4194.c", "-o", "libeclipse4194a.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libeclipse4194.so.1", "late4194.c", "-o", "libeclipse4194b.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libeclipse4194.so.1", "late4194.c", "-o", "libeclipse4194.so.1", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces libraries of one soname");
        cc_compat_release(&oracle);
    }
    const char* const provided[] = { "provided4194.c", "./libr4194.so", "-Wl,--as-needed", "./libclash4194a.so", "./libclash4194b.so", "./libu4194.so",
                                     "-Wl,--no-as-needed", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library shadowed in the round that needs it provides nothing", provided, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libu4194.so]") == 1 && cc_mixed_library_needed_count(test, "[libclash4194.so.1]") == 1,
                     "the next library that exports a shadowed one's name is needed");
    const char* const eclipsed[] = { "eclipsed4194.c", "-Wl,--as-needed", "./libeclipse4194a.so", "-Wl,--no-as-needed", "./libeclipse4194b.so", "./libr4194.so",
                                     "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider before a needed library of its name stays unneeded", eclipsed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libeclipse4194.so.1]") == 1, "one library by the eclipsed provider's name is needed");
    // A provider's namesake needed in the round that follows the provider's referrer: the earlier library is eclipsed
    // before it can provide, so it is never loaded to shadow the needed one, and a reference only it exports is refused,
    // as GNU ld refuses it (the loader would get the needed library's file).
    const char* const followed[] = { "eclipsed4194.c", "-Wl,--as-needed", "./libeclipse4194a.so", "./libeclipse4194b.so", "-Wl,--no-as-needed", "./libr4194.so",
                                     "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider eclipsed in the round its referrer is followed stays unneeded", followed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libeclipse4194.so.1]") == 1, "the eclipsed provider's needed namesake is needed once");
    const bool listed = cc_compat_write(test, "only4194.c", "int only4194(void) { return 32; }\n") &&
                        cc_compat_write(test, "listing4194.c", "extern int u4194(void); int listing4194(void) { return u4194(); }\n") &&
                        cc_compat_write(test, "listed4194.c", "extern int only4194(void); extern int listing4194(void); int main(void) { return only4194() + listing4194() != 37; }\n");
    cc_compat_expect(test, listed, "write a library that lists its provider's name");
    const char* const listing[][12] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libeclipse4194.so.1", "only4194.c", "-o", "libonly4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,liblisting4194.so", "listing4194.c", "./libeclipse4194.so.1", "-o", "liblisting4194.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(listing) / sizeof(listing[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, listing[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library that lists its provider's name");
        cc_compat_release(&oracle);
    }
    const char* const unprovided[] = { "listed4194.c", "-Wl,--as-needed", "./libeclipse4194a.so", "./libonly4194.so", "-Wl,--no-as-needed", "./liblisting4194.so",
                                       "-Wl,-rpath,$ORIGIN", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "an eclipsed library doesn't provide a reference its needed namesake lacks", unprovided, "undefined reference to 'u4194'");
    // The version a library needs from a name is checked against the needed library of the name, not an eclipsed one
    // before it.
    const bool versions = cc_compat_write(test, "vera4194.c", "int a_only4194(void) { return 1; }\n") && cc_compat_write(test, "vera4194.map", "V1 { global: a_only4194; local: *; };\n") &&
                          cc_compat_write(test, "verl4194.c", "int lfun4194(void) { return 30; }\n") && cc_compat_write(test, "verl4194.map", "V2 { global: lfun4194; local: *; };\n") &&
                          cc_compat_write(test, "verr4194.c", "extern int lfun4194(void); int rfun4194(void) { return lfun4194() + 7; }\n") &&
                          cc_compat_write(test, "vermain4194.c", "extern int lfun4194(void); extern int rfun4194(void); int main(void) { return lfun4194() + rfun4194() != 67; }\n");
    cc_compat_expect(test, versions, "write versioned libraries of one soname");
    const char* const versioned[][12] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libver4194.so.1", "-Wl,--version-script,vera4194.map", "vera4194.c", "-o", "libvera4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libver4194.so.1", "-Wl,--version-script,verl4194.map", "verl4194.c", "-o", "libverl4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libver4194.so.1", "-Wl,--version-script,verl4194.map", "verl4194.c", "-o", "libver4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libverr4194.so", "verr4194.c", "./libver4194.so.1", "-o", "libverr4194.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(versioned) / sizeof(versioned[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, versioned[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces versioned libraries of one soname");
        cc_compat_release(&oracle);
    }
    const char* const version[] = { "vermain4194.c", "-Wl,--as-needed", "./libvera4194.so", "./libverl4194.so", "-Wl,--no-as-needed", "./libverr4194.so",
                                    "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a version need is checked against the needed library of its name", version, NULL, true);
    // A library shadowed in the round that needs it isn't followed: the provider of its versioned reference is never
    // needed, and that provider's reference loads no archive member, as GNU ld never reaches them.
    const bool skipped = cc_compat_write(test, "sa4194.c", "int sa4194(void) { return 3; }\n") &&
                         cc_compat_write(test, "ss4194.c", "extern int sp4194(void); int ss4194(void) { return sp4194(); }\n") &&
                         cc_compat_write(test, "so4194.c", "int ss4194(void) { return 4; }\n") &&
                         cc_compat_write(test, "sp4194.c", "extern int sz4194(void); int sp4194(void) { return sz4194(); }\n") &&
                         cc_compat_write(test, "sp4194.map", "PV4194 { global: sp4194; local: *; };\n") &&
                         cc_compat_write(test, "sz4194.c", "extern int missing4194(void); int sz4194(void) { return missing4194(); }\n") &&
                         cc_compat_write(test, "smain4194.c", "extern int sa4194(void); extern int ss4194(void); int main(void) { return sa4194() + ss4194() != 7; }\n");
    cc_compat_expect(test, skipped, "write a shadowed library's versioned provider");
    const char* const skipping[][12] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsx4194.so.1", "sa4194.c", "-o", "libsa4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libspstub4194.so", "-Wl,--version-script,sp4194.map", "sp4194.c", "-o", "libspstub4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsx4194.so.1", "ss4194.c", "./libspstub4194.so", "-o", "libss4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libso4194.so", "so4194.c", "-o", "libso4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsp4194.so", "-Wl,--version-script,sp4194.map", "sp4194.c", "-o", "libsp4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsx4194.so.1", "sa4194.c", "-o", "libsx4194.so.1", NULL },
        { "-c", "sz4194.c", "-o", "sz4194.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(skipping) / sizeof(skipping[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, skipping[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a shadowed library's versioned provider");
        cc_compat_release(&oracle);
    }
    const char* const archive[] = { "rcs", "libsz4194.a", "sz4194.o", NULL };
    CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archive);
    cc_compat_expect(test, archived.status == 0, "create the provider's archive");
    cc_compat_release(&archived);
    const char* const shadowed[] = { "smain4194.c", "-Wl,--as-needed", "./libsa4194.so", "./libss4194.so", "./libso4194.so", "./libsp4194.so", "-Wl,--no-as-needed",
                                     "libsz4194.a", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library shadowed in the round that needs it retains no provider", shadowed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsp4194.so]") == 0, "the shadowed library's provider isn't needed");
    // A library's reference before an eclipsed library of a name: GNU ld has the reference when the eclipsed library
    // comes, needs it, and skips the later one of its name, whose other name goes to the next library that exports it.
    // Unversioned and versioned (a stub gives the reference its version); a reference after the eclipsed library is
    // refused, as GNU ld refuses it. lld needs neither library of the name, and its program fails at startup.
    const bool positioned = cc_compat_write(test, "pe4194.c", "int sp4194(void) { return 5; }\n") && cc_compat_write(test, "pe4194.map", "PE4194 { global: sp4194; local: *; };\n") &&
                            cc_compat_write(test, "pstub4194.c", "int sp4194(void) { return 99; }\n") && cc_compat_write(test, "pm4194.c", "int np4194(void) { return 7; }\n") &&
                            cc_compat_write(test, "px4194.c", "extern int sp4194(void); int viapx4194(void) { return sp4194(); }\n") &&
                            cc_compat_write(test, "pz4194.c", "int np4194(void) { return 32; }\n") &&
                            cc_compat_write(test, "pmain4194.c", "extern int np4194(void); extern int viapx4194(void); int main(void) { return np4194() + viapx4194() != 37; }\n");
    cc_compat_expect(test, positioned, "write a referrer before an eclipsed library");
    const char* const positions[][14] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpos4194.so.1", "pe4194.c", "-o", "libpe4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpos4194.so.1", "pe4194.c", "-o", "libpos4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpos4194.so.1", "pm4194.c", "-o", "libpm4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpx4194.so", "px4194.c", "-o", "libpx4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpz4194.so", "pz4194.c", "-o", "libpz4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libposv4194.so.1", "-Wl,--version-script,pe4194.map", "pe4194.c", "-o", "libpev4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libposv4194.so.1", "-Wl,--version-script,pe4194.map", "pe4194.c", "-o", "libposv4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libposv4194.so.1", "pm4194.c", "-o", "libpmv4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpstub4194.so", "-Wl,--version-script,pe4194.map", "pstub4194.c", "-o", "libpstub4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpxv4194.so", "px4194.c", "./libpstub4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libpxv4194.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(positions) / sizeof(positions[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, positions[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a referrer before an eclipsed library");
        cc_compat_release(&oracle);
    }
    const char* const before[] = { "pmain4194.c", "./libpx4194.so", "-Wl,--as-needed", "./libpe4194.so", "./libpm4194.so", "./libpz4194.so", "-Wl,--no-as-needed",
                                   "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library's reference before an eclipsed library needs it", before, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libpos4194.so.1]") == 1 && cc_mixed_library_needed_count(test, "[libpz4194.so]") == 1,
                     "the eclipsed library's name is needed once, and the later one's other name goes to the next exporter");
    const char* const versioned_before[] = { "pmain4194.c", "./libpxv4194.so", "-Wl,--as-needed", "./libpev4194.so", "./libpmv4194.so", "./libpz4194.so", "-Wl,--no-as-needed",
                                             "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library's versioned reference before an eclipsed library needs it", versioned_before, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libposv4194.so.1]") == 1 && cc_mixed_library_needed_count(test, "[libpz4194.so]") == 1,
                     "the eclipsed versioned library's name is needed once");
    const char* const after[] = { "pmain4194.c", "-Wl,--as-needed", "./libpe4194.so", "-Wl,--no-as-needed", "./libpx4194.so", "-Wl,--as-needed", "./libpm4194.so",
                                  "./libpz4194.so", "-Wl,--no-as-needed", "-Wl,-rpath,$ORIGIN", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "a library's reference after an eclipsed library doesn't need it", after, "undefined reference to 'sp4194'");
    const char* const shared[] = { "named-main.c", "-static", "-L.", "-l:libnoname1470.so", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    // As GNU ld words it: the link of a C unit alone is the foreign objects' too (#5001).
    cc_mixed_refusal(test, "a static link refuses a shared library -l:<file> names", shared, "attempted static link of dynamic object");
    // A script -l:<file> names in a static link: an archive is linked, and a shared library refused, needed or not, as
    // GNU ld and lld refuse a static link of a dynamic object.
    const bool scripts = cc_compat_write(test, "libstatic4197.so", "GROUP ( libchoice1470.a )\n") &&
                         cc_compat_write(test, "libunused4197.so", "GROUP ( libchoice1470.a libnoname1470.so )\n");
    cc_compat_expect(test, scripts, "write scripts named like shared libraries");
    const char* const unused[] = { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-l:libunused4197.so", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "a static link refuses a shared library a script names", unused, "attempted static link of dynamic object");
    // Under -static every input comes under -Bstatic, as GNU ld and lld take it: a script named by its path finds an
    // archive for its -lNAME, not the shared library beside it, and a shared library named by its path is refused,
    // needed or not.
    cc_compat_expect(test, cc_compat_write(test, "libpath4197.a", "INPUT ( -lchoice1470 )\n"), "write a script named by its path");
    const char* const pathed[][10] = {
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "./libpath4197.a", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static-pie", "-L.", "./libpath4197.a", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(pathed) / sizeof(pathed[0]); i += 1)
    {
        cc_mixed_command(test, "a static link's script named by its path finds an archive", pathed[i], NULL, true);
    }
    const char* const path_shared[] = { "named-main.c", "-DEXPECTED=17", "-static", "./named-static.o", "./libnoname1470.so", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "a static link refuses a shared library named by its path", path_shared, "attempted static link of dynamic object");
    const char* const exact[][10] = {
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-l:libstatic4197.so", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-l:named-static.o", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-L.", "-l:named-static.o", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i += 1)
    {
        cc_mixed_command(test, i == 0 ? "a static link takes a script -l:<file> names" : "-l:<file> takes a relocatable object", exact[i], NULL, true);
    }
}

// Libraries by one soname (#4194) whose name GNU ld's needed list holds (elflink.c's on_needed_list): a library before
// one of them on the line, which GNU ld needed when it came, lists the name among its DT_NEEDED entries. GNU ld needs no
// library under --as-needed for a library's reference to such a name, and the name goes to a later library of it: an
// eclipsed library after the referrer provides nothing then, whether the referrer lists the name or another library
// does; nor does an earlier namesake needed in an earlier round for a versioned reference. The reference binds to the
// library GNU ld's DT_NEEDED search loads for the name, and is refused if that one lacks it. A library needed only for a
// later library's reference lists nothing, as GNU ld had dropped it. A library of such a name is needed only by a
// regular reference before it, or by a library's earlier one where no library before it lists the name; a library's
// reference that came first is known when it comes, so a member that a later round would show was kept out never loads;
// and a library without --as-needed that an earlier namesake shadows keeps that one's name needed. Where GNU ld had
// dropped an eclipsed library before a name's reference, an archive member after both loads for it, a library's
// reference or a regular one, once the rounds have settled, as a later round may bring an earlier reference that needs
// the library; a member before the reference loads for neither GNU ld nor lld. Each as GNU ld links or refuses it; lld
// refuses most of these links, keeping the first library of a soname.
static void cc_mixed_listed_names(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "le4194.c", "int sl4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "lm4194.c", "int sl4194(void) { return 6; } int ml4194(void) { return 7; }\n") &&
                       cc_compat_write(test, "lmo4194.c", "int ml4194(void) { return 7; }\n") &&
                       cc_compat_write(test, "lstub4194.c", "int lstub4194(void) { return 0; }\n") &&
                       cc_compat_write(test, "lx4194.c", "extern int sl4194(void); int viaxl4194(void) { return sl4194(); }\n") &&
                       cc_compat_write(test, "ly4194.c", "int yl4194(void) { return 1; }\n") &&
                       cc_compat_write(test, "la4194.c", "extern int sl4194(void); int al4194(void) { return sl4194(); }\n") &&
                       cc_compat_write(test, "lha4194.c", "int sl4194(void) { return 50; } int mol4194(void) { return 60; }\n") &&
                       cc_compat_write(test, "lh4194.c", "extern int sl4194(void); int mol4194(void) { return sl4194() + 1; }\n") &&
                       cc_compat_write(test, "lw4194.c", "int sl4194(void) { return 8; }\n") &&
                       cc_compat_write(test, "lro4194.c", "extern int sl4194(void); int rol4194(void) { return sl4194(); }\n") &&
                       cc_compat_write(test, "lmq4194.c", "extern int ql4194(void); int sl4194(void) { return ql4194(); }\n") &&
                       cc_compat_write(test, "lq4194.c", "int ql4194(void) { return 7; } int tl4194(void) { return 70; }\n") &&
                       cc_compat_write(test, "lt4194.c", "int tl4194(void) { return 9; }\n") &&
                       cc_compat_write(test, "lc4194.c", "int s2l4194(void) { return 6; }\n") &&
                       cc_compat_write(test, "lca4194.c", "int sl4194(void) { return 50; } int s2l4194(void) { return 60; }\n") &&
                       cc_compat_write(test, "lv4194.map", "LV4194 { global: sl4194; ml4194; local: *; };\n") &&
                       cc_compat_write(test, "lvp4194.c", "int sl4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "lvm4194.c", "int sl4194(void) { return 6; } int ml4194(void) { return 7; }\n") &&
                       cc_compat_write(test, "lva4194.c", "extern int ml4194(void); int al4194(void) { return ml4194(); }\n") &&
                       cc_compat_write(test, "lamain4194.c", "extern int viaxl4194(void); extern int ml4194(void); int main(void) { return viaxl4194() + ml4194() != 12; }\n") &&
                       cc_compat_write(test, "lbmain4194.c",
                                       "extern int yl4194(void); extern int viaxl4194(void); extern int ml4194(void); int main(void) { return yl4194() + viaxl4194() + ml4194() != 14; }\n") &&
                       cc_compat_write(test, "limain4194.c",
                                       "extern int viaxl4194(void); extern int ml4194(void); extern int al4194(void); int main(void) { return viaxl4194() + ml4194() + al4194() != 19; }\n") &&
                       cc_compat_write(test, "lomain4194.c",
                                       "extern int viaxl4194(void); extern int ml4194(void); extern int rol4194(void); int main(void) { return viaxl4194() + ml4194() + rol4194() != 19; }\n") &&
                       cc_compat_write(test, "lsmain4194.c",
                                       "extern int yl4194(void); extern int viaxl4194(void); extern int ml4194(void); extern int rol4194(void); int main(void) { return yl4194() + viaxl4194() + ml4194() + rol4194() != 20; }\n") &&
                       cc_compat_write(test, "lymain4194.c", "extern int yl4194(void); extern int viaxl4194(void); int main(void) { return yl4194() + viaxl4194() != 6; }\n") &&
                       cc_compat_write(test, "lrmain4194.c", "extern int viaxl4194(void); extern int rol4194(void); int main(void) { return viaxl4194() + rol4194() != 12; }\n") &&
                       cc_compat_write(test, "lhmain4194.c", "extern int mol4194(void); int main(void) { return mol4194() != 60; }\n") &&
                       cc_compat_write(test, "lpmain4194.c", "extern int rol4194(void); extern int ml4194(void); int main(void) { return rol4194() + ml4194() != 57; }\n") &&
                       cc_compat_write(test, "lumain4194.c", "extern int viaxl4194(void); extern int ml4194(void); int main(void) { return viaxl4194() + ml4194() != 13; }\n") &&
                       cc_compat_write(test, "lqmain4194.c",
                                       "extern int viaxl4194(void); extern int rol4194(void); extern int tl4194(void); int main(void) { return viaxl4194() + rol4194() + tl4194() != 21; }\n") &&
                       cc_compat_write(test, "lcmain4194.c", "extern int viaxl4194(void); extern int s2l4194(void); int main(void) { return viaxl4194() + s2l4194() != 110; }\n") &&
                       cc_compat_write(test, "lvmain4194.c",
                                       "extern int yl4194(void); extern int viaxl4194(void); extern int al4194(void); int main(void) { return yl4194() + viaxl4194() + al4194() != 14; }\n") &&
                       cc_compat_write(test, "lne4194.c", "int sn4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "lnp4194.c", "int sn4194(void) { return 7; } int pn4194(void) { return 3; }\n") &&
                       cc_compat_write(test, "lnm4194.c", "int mn4194(void) { return 0; }\n") &&
                       cc_compat_write(test, "lna4194.c", "extern int sn4194(void); int an4194(void) { return sn4194(); }\n") &&
                       cc_compat_write(test, "lnb4194.c", "int sn4194(void) { return 50; }\n") &&
                       cc_compat_write(test, "lnmain4194.c", "extern int pn4194(void); extern int an4194(void); int main(void) { return an4194() + pn4194() != 10; }\n") &&
                       cc_compat_write(test, "ke4194.c", "int sk4194(void) { return 5; }\n") &&
                       cc_compat_write(test, "km4194.c", "int sk4194(void) { return 6; } int mk4194(void) { return 7; }\n") &&
                       cc_compat_write(test, "kk4194.c", "int mk4194(void) { return 8; }\n") &&
                       cc_compat_write(test, "ky4194.c", "int yk4194(void) { return 1; }\n") && cc_compat_write(test, "ky4194.map", "YK4194 { global: yk4194; local: *; };\n") &&
                       cc_compat_write(test, "kv4194.c", "int vk4194(void) { return 0; }\n") && cc_compat_write(test, "kv4194.map", "YK4194 { global: vk4194; local: *; };\n") &&
                       cc_compat_write(test, "kx4194.c", "extern int sk4194(void); int viaxk4194(void) { return sk4194(); }\n") &&
                       cc_compat_write(test, "kz4194.c", "extern int yk4194(void); int zk4194(void) { return yk4194(); }\n") &&
                       cc_compat_write(test, "kmain4194.c",
                                       "extern int viaxk4194(void); extern int mk4194(void); extern int zk4194(void); int main(void) { return viaxk4194() + mk4194() + zk4194() != 14; }\n");
    cc_compat_expect(test, files, "write libraries whose name GNU ld's needed list holds");
    // libsl4194.so.1, the name's file at run time, is the needed library's: lm4194.c's; and libsk4194.so.1 is
    // ke4194.c's. The stub a library's versioned reference was linked against lacks the name at run time, where the
    // name's library comes through another library's DT_NEEDED entry.
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "le4194.c", "-o", "libsle4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lm4194.c", "-o", "libslm4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lm4194.c", "-o", "libsl4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lmo4194.c", "-o", "libslmo4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lstub4194.c", "-o", "libslstub4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lmq4194.c", "-o", "libslmq4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lh4194.c", "-o", "libslh4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslw4194.so", "lw4194.c", "-o", "libslw4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslt4194.so", "lt4194.c", "-o", "libslt4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsl4194.so.1", "lc4194.c", "-o", "libslc4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslx4194.so", "lx4194.c", "-o", "libslx4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslxl4194.so", "lx4194.c", "-Wl,--no-as-needed", "./libslstub4194.so", "-o", "libslxl4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsly4194.so", "ly4194.c", "-Wl,--no-as-needed", "./libslstub4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libsly4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslv4194.so.1", "-Wl,--version-script,lv4194.map", "lvp4194.c", "-o", "libslvp4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslv4194.so.1", "-Wl,--version-script,lv4194.map", "lvm4194.c", "-o", "libslvm4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslv4194.so.1", "-Wl,--version-script,lv4194.map", "lvm4194.c", "-o", "libslv4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslvstub4194.so", "-Wl,--version-script,lv4194.map", "lvm4194.c", "-o", "libslvstub4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslvx4194.so", "lx4194.c", "-Wl,--no-as-needed", "./libslvstub4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libslvx4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libslvy4194.so", "ly4194.c", "-Wl,--no-as-needed", "./libslvp4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libslvy4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsn4194.so.1", "lne4194.c", "-o", "libsne4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsn4194.so.1", "lnm4194.c", "-o", "libsnm4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsn4194.so.1", "lnm4194.c", "-o", "libsn4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsnp4194.so", "lnp4194.c", "-o", "libsnp4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsk4194.so.1", "ke4194.c", "-o", "libske4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsk4194.so.1", "ke4194.c", "-o", "libsk4194.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsk4194.so.1", "km4194.c", "-o", "libskm4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libskk4194.so", "kk4194.c", "-o", "libskk4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsky4194.so", "-Wl,--version-script,ky4194.map", "ky4194.c", "-Wl,--no-as-needed", "./libsk4194.so.1", "-Wl,-rpath,$ORIGIN", "-o",
          "libsky4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libskystub4194.so", "-Wl,--version-script,ky4194.map", "ky4194.c", "-o", "libskystub4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libskx4194.so", "kx4194.c", "-Wl,--no-as-needed", "./libsky4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libskx4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libskz4194.so", "kz4194.c", "-Wl,--no-as-needed", "./libskystub4194.so", "-Wl,-rpath,$ORIGIN", "-o", "libskz4194.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libskystub4194.so", "-Wl,--version-script,kv4194.map", "kv4194.c", "-o", "libskystub4194.so", NULL },
        { "-c", "la4194.c", "-o", "la4194.o", NULL },
        { "-c", "lha4194.c", "-o", "lha4194.o", NULL },
        { "-c", "lro4194.c", "-o", "lro4194.o", NULL },
        { "-c", "lq4194.c", "-o", "lq4194.o", NULL },
        { "-c", "lca4194.c", "-o", "lca4194.o", NULL },
        { "-c", "lva4194.c", "-o", "lva4194.o", NULL },
        { "-c", "lna4194.c", "-o", "lna4194.o", NULL },
        { "-c", "lnb4194.c", "-o", "lnb4194.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library whose name GNU ld's needed list holds");
        cc_compat_release(&oracle);
    }
    const char* const archives[][6] = {
        { "rcs", "libsla4194.a", "la4194.o", NULL },
        { "rcs", "libslha4194.a", "lha4194.o", NULL },
        { "rcs", "libslca4194.a", "lca4194.o", NULL },
        { "rcs", "libslva4194.a", "lva4194.o", NULL },
        { "rcs", "libsna4194.a", "lna4194.o", "lnb4194.o", NULL },
        { "rcs", "libslq4194.a", "lq4194.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archived.status == 0, "create an archive for a library whose name GNU ld's needed list holds");
        cc_compat_release(&archived);
    }
    // The referrer lists the name: the eclipsed library provides nothing, and the needed one lacks the name.
    const char* const lists[] = { "lamain4194.c", "./libslxl4194.so", "./libsle4194.so", "./libslmo4194.so", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "a library's reference to a name its own DT_NEEDED lists doesn't need an eclipsed library", lists, "undefined reference to 'sl4194'");
    // Another needed library before the eclipsed one lists the name: the needed one provides it.
    const char* const other[] = { "lbmain4194.c", "./libsly4194.so", "./libslx4194.so", "./libsle4194.so", "./libslm4194.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a name another library's DT_NEEDED lists goes to the needed library of it", other, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1, "the listed name is needed once");
    // A regular reference after both libraries of the name, a library's reference before them: neither needs the first.
    const char* const regular[] = { "limain4194.c", "./libslxl4194.so", "./libsle4194.so", "./libslm4194.so", "libsla4194.a", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a regular reference after a library's needs no earlier library of the name", regular, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1, "the name of a regular reference after a library's is needed once");
    // A library's reference first, then a regular one after the first library of the name, which a library before it
    // lists, without --as-needed or needed in the same round: the first library of it is not needed, and the regular
    // reference needs the later one, which provides it.
    const char* const first_round[][14] = {
        { "lomain4194.c", "-Wl,--no-as-needed", "./libsly4194.so", "./libslx4194.so", "-Wl,--as-needed", "./libsle4194.so", "lro4194.o", "./libslm4194.so", "-Wl,-rpath,$ORIGIN", "-o",
          "program", NULL },
        { "lsmain4194.c", "./libsly4194.so", "-Wl,--no-as-needed", "./libslx4194.so", "-Wl,--as-needed", "./libsle4194.so", "lro4194.o", "./libslm4194.so", "-Wl,-rpath,$ORIGIN", "-o",
          "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(first_round) / sizeof(first_round[0]); i += 1)
    {
        cc_mixed_command(test, "a library's reference to a name another library lists needs no earlier library of it", first_round[i], NULL, true);
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1, "the name another library lists is needed once");
    }
    // Another needed library lists the name, both libraries of it are dropped, and the DT_NEEDED search loads the first,
    // which lacks the name.
    const char* const loaded[] = { "lymain4194.c", "./libsly4194.so", "./libslx4194.so", "./libslmo4194.so", "./libsle4194.so", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "a listed name's reference is checked against the library loaded for it", loaded, "undefined reference to 'sl4194'");
    // An eclipsed library before a regular reference, which a library's earlier reference, known only the round after,
    // needs: no archive member loads for the regular one.
    const char* const dropped[] = { "lrmain4194.c", "./libslx4194.so", "./libsle4194.so", "lro4194.o", "libslha4194.a", "-Wl,--no-as-needed", "./libslm4194.so",
                                    "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "an eclipsed library a later round needs keeps an archive member out", dropped, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1, "the eclipsed library's name is needed once");
    // An eclipsed library before a needed library's reference, which GNU ld had dropped: the archive member after them
    // loads for it, and its definition of the main program's name wins.
    const char* const member[] = { "lhmain4194.c", "./libsle4194.so", "./libslh4194.so", "libslha4194.a", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "an eclipsed library keeps no archive member from loading for a library's reference", member, NULL, true);
    // The same before a regular reference: the member's definition, not the needed library's, is the program's, and
    // the library after the archive that exports the name isn't needed while the member waits for the rounds to settle.
    const char* const member_regular[] = { "lpmain4194.c", "./libsle4194.so", "lro4194.o", "libslha4194.a", "./libslw4194.so", "-Wl,--no-as-needed", "./libslm4194.so",
                                           "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "an eclipsed library keeps no archive member from loading for a regular reference", member_regular, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1 && cc_mixed_library_needed_count(test, "[libslw4194.so]") == 0,
                     "the name beside the member's definition is needed once, and the later exporter not at all");
    // An archive before a library's reference, and an eclipsed library between them: no member loads for the reference,
    // which GNU ld has only after the archive, and the needed library provides it.
    const char* const member_before[] = { "lumain4194.c", "libslha4194.a", "./libsle4194.so", "./libslx4194.so", "-Wl,--no-as-needed", "./libslm4194.so", "-Wl,-rpath,$ORIGIN", "-o",
                                          "program", NULL };
    cc_mixed_command(test, "an archive member before a library's reference past an eclipsed library stays out", member_before, NULL, true);
    // A library's reference first, a regular one after the first library of its name: the first is needed for the
    // library's, and the later one's references load nothing.
    const char* const first[] = { "lqmain4194.c", "-Wl,--no-as-needed", "./libslx4194.so", "-Wl,--as-needed", "./libsle4194.so", "lro4194.o", "./libslmq4194.so", "./libslt4194.so",
                                  "libslq4194.a", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library's reference that keeps the first library of a name needs it", first, NULL, true);
    // A library needed only for a later library's versioned reference lists the name: GNU ld had dropped it, so its list
    // doesn't hold the name, the first library of it is needed, and the later one's other name goes to the next library.
    const char* const placed[] = { "kmain4194.c", "./libsky4194.so", "./libskz4194.so", "./libskx4194.so", "./libske4194.so", "./libskm4194.so", "./libskk4194.so",
                                   "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library needed for a later library's reference lists no name", placed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsk4194.so.1]") == 1 && cc_mixed_library_needed_count(test, "[libskk4194.so]") == 1,
                     "the first library of the name and the next exporter of the later one's are needed");
    // An eclipsed library before a library's reference, and a needed library that exports the name: the archive's first
    // member loads, and its second, whose definition would win, stays out.
    const char* const next[] = { "lnmain4194.c", "-Wl,--as-needed", "./libsne4194.so", "./libsnp4194.so", "libsna4194.a", "-Wl,--no-as-needed", "./libsnm4194.so",
                                 "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a later library that exports a name keeps an archive member from loading past an eclipsed one", next, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsn4194.so.1]") == 1, "the name past the archive is needed once");
    // The eclipsed library is needed for a reference before it and shadows a later one without --as-needed, and an
    // archive member then defines the name: the name stays needed.
    const char* const kept[] = { "lcmain4194.c", "./libslx4194.so", "-Wl,--as-needed", "./libsle4194.so", "-Wl,--no-as-needed", "./libslc4194.so", "libslca4194.a",
                                 "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a shadowed library without --as-needed keeps its name needed", kept, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsl4194.so.1]") == 1, "a name a library without --as-needed gives is needed once");
    // A versioned reference followed before a later library of the name is needed: the listed first one isn't needed.
    const char* const versioned[] = { "lvmain4194.c", "./libslvy4194.so", "./libslvx4194.so", "libslva4194.a", "./libslvp4194.so", "./libslvm4194.so",
                                      "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a versioned reference to a listed name needs no earlier library of it", versioned, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libslv4194.so.1]") == 1, "the versioned listed name is needed once");
}

// Libraries by one soname (#4194) whose GNU ld needed list a library needed or placed after its references were
// followed changes, and the check of a reference whose provider the program doesn't load, as GNU ld links them: a
// regular reference makes a library a later one's reference needed first list names; a library placed in a later round
// places the providers its versioned references retained; a placed provider stays for a reference an archive member
// after it defines, and one after the member's archive doesn't; one for a reference an object before it defines lists
// no names, nor one for a reference that an archive member before it, a needed library before it or a member a later
// round loads defines; a provider of a shared name is needed for a reference that a definition after it satisfies; and
// the check refuses nothing a library off the line may export, nor anything for -shared, nor a name only a shadowed
// library exports where the library loaded by its name lists one off the line, as before, but refuses one where only
// another library does (#4194).
static void cc_mixed_placed_names(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "pk4266.map", "PK4266 { global: pkr4266; pkm4266; local: *; };\n") &&
                       cc_compat_write(test, "pk4266.c", "extern int pmk4266(void); int pkr4266(void) { return 1; } int pkm4266(void) { return 2 + pmk4266(); }\n") &&
                       cc_compat_write(test, "pkstub4266.c", "int pkr4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "pm4266.c", "extern int ps4266(void); int pmk4266(void) { return 3 + ps4266(); }\n") &&
                       cc_compat_write(test, "ps14266.c", "int ps4266(void) { return 10; }\n") &&
                       cc_compat_write(test, "ps24266.c", "int ps4266(void) { return 20; } int px4266(void) { return 30; }\n") &&
                       cc_compat_write(test, "pr4266.c", "extern int pkr4266(void); int pr4266(void) { return pkr4266(); }\n") &&
                       cc_compat_write(test, "pa4266.c", "extern int pkm4266(void); int pfa4266(void) { return pkm4266(); }\n") &&
                       cc_compat_write(test, "px4266.c", "int pfx4266(void) { return 0; } int px4266(void) { return 70; }\n") &&
                       cc_compat_write(test, "pmain4266.c", "extern int pfa4266(void); extern int pr4266(void); extern int px4266(void); int main(void) { return pfa4266() + pr4266() + px4266() != 56; }\n") &&
                       cc_compat_write(test, "qk4266.map", "QK4266 { global: qkr4266; qkj4266; local: *; };\n") &&
                       cc_compat_write(test, "ql4266.map", "QL4266 { global: qlk4266; local: *; };\n") &&
                       cc_compat_write(test, "qm4266.map", "QM4266 { global: qmk4266; local: *; };\n") &&
                       cc_compat_write(test, "qs4266.map", "QS4266 { global: qs4266; local: *; };\n") &&
                       cc_compat_write(test, "qkstub4266.c", "int qkr4266(void) { return 0; } int qkj4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "qlstub4266.c", "int qlk4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "qmstub4266.c", "int qmk4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "qsstub4266.c", "int qs4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "qk4266.c", "extern int qlk4266(void); extern int qmk4266(void); int qkr4266(void) { return 1; } int qkj4266(void) { return qlk4266() + qmk4266(); }\n") &&
                       cc_compat_write(test, "qj4266.c", "extern int qkj4266(void); int qj4266(void) { return qkj4266(); }\n") &&
                       cc_compat_write(test, "ql4266.c", "int qlk4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "qm4266.c", "extern int qs4266(void); int qmk4266(void) { return 3 + qs4266(); }\n") &&
                       cc_compat_write(test, "qs14266.c", "int qs4266(void) { return 10; }\n") &&
                       cc_compat_write(test, "qs24266.c", "int qs4266(void) { return 20; }\n") &&
                       cc_compat_write(test, "qr4266.c", "extern int qkr4266(void); int qr4266(void) { return qkr4266(); }\n") &&
                       cc_compat_write(test, "qa14266.c", "extern int qfb4266(void); int qfa4266(void) { return qfb4266(); }\n") &&
                       cc_compat_write(test, "qa24266.c", "extern int qj4266(void); int qfb4266(void) { return qj4266(); }\n") &&
                       cc_compat_write(test, "qmain4266.c", "extern int qfa4266(void); extern int qr4266(void); int main(void) { return qfa4266() + qr4266() != 16; }\n") &&
                       cc_compat_write(test, "uk4266.c",
                                       "extern int ulk4266(void); extern int uxk4266(void); extern int umk4266(void); int uk4266(void) { return ulk4266() + uxk4266() + umk4266(); }\n") &&
                       cc_compat_write(test, "ul4266.c", "int ulk4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "ux4266.c", "extern int ubx4266(void); int uxk4266(void) { return ubx4266(); }\n") &&
                       cc_compat_write(test, "um4266.c", "extern int us4266(void); int umk4266(void) { return 3 + us4266(); }\n") &&
                       cc_compat_write(test, "us14266.c", "int us4266(void) { return 10; }\n") &&
                       cc_compat_write(test, "us24266.c", "int us4266(void) { return 20; }\n") &&
                       cc_compat_write(test, "ub4266.c", "int ufb4266(void) { return 0; } int ubx4266(void) { return 4; } int ulk4266(void) { return 5; }\n") &&
                       cc_compat_write(test, "umain4266.c", "extern int uk4266(void); int main(void) { return uk4266() != 22; }\n") &&
                       cc_compat_write(test, "ze4266.c", "int zs4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "zr4266.c", "extern int zs4266(void); int zr4266(void) { return zs4266(); }\n") &&
                       cc_compat_write(test, "zm4266.c", "int zs4266(void) { return 50; }\n") &&
                       cc_compat_write(test, "zb4266.c", "int zs4266(void) { return 90; }\n") &&
                       cc_compat_write(test, "zmain4266.c", "extern int zr4266(void); int main(void) { return zr4266() != 50; }\n") &&
                       cc_compat_write(test, "yv4266.map", "YV4266 { global: yv4266; local: *; };\n") &&
                       cc_compat_write(test, "yp4266.c", "int yv4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "ypstub4266.c", "int yv4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "yr4266.c", "extern int yv4266(void); int yr4266(void) { return yv4266(); }\n") &&
                       cc_compat_write(test, "yl4266.c", "extern int yf4266(void); int yl4266(void) { return yf4266(); }\n") &&
                       cc_compat_write(test, "yd14266.c", "int yf4266(void) { return 5; }\n") &&
                       cc_compat_write(test, "yd24266.c", "int yf4266(void) { return 6; }\n") &&
                       cc_compat_write(test, "nstub4266.c", "int nstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "np4266.c", "int np4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "nr4266.c", "extern int ns4266(void); int nr4266(void) { return ns4266(); }\n") &&
                       cc_compat_write(test, "nl4266.c", "int ns4266(void) { return 1; } int nt4266(void) { return 10; }\n") &&
                       cc_compat_write(test, "nm4266.c", "int ns4266(void) { return 50; } int nm4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "nq4266.c", "int nt4266(void) { return 20; } int nq4266(void) { return nt4266(); }\n") &&
                       cc_compat_write(test, "nx4266.c", "extern int ns4266(void); int nx4266(void) { return ns4266(); }\n") &&
                       cc_compat_write(test, "nmain4266.c",
                                       "extern int nr4266(void); extern int nm4266(void); extern int nq4266(void); extern int nx4266(void);\n"
                                       "int main(void) { return nr4266() + nm4266() + nq4266() + nx4266() != 110; }\n") &&
                       cc_compat_write(test, "ymain4266.c",
                                       "extern int yr4266(void); extern int yl4266(void); int yv4266(void) { return 3; } int main(void) { return yr4266() + yl4266() != 8; }\n") &&
                       cc_compat_write(test, "ym4266.c", "int yv4266(void) { return 3; } int ym4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "ymmain4266.c",
                                       "extern int ym4266(void); extern int yr4266(void); extern int yl4266(void); int main(void) { return ym4266() + yr4266() + yl4266() != 8; }\n") &&
                       cc_compat_write(test, "yo4266.c", "int yv4266(void) { return 3; } int yo4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "yomain4266.c",
                                       "extern int yo4266(void); extern int yr4266(void); extern int yl4266(void); int main(void) { return yo4266() + yr4266() + yl4266() != 8; }\n") &&
                       cc_compat_write(test, "yu4266.map", "YU4266 { global: yv4266; local: *; };\n") &&
                       cc_compat_write(test, "yu4266.c", "int yv4266(void) { return 40; }\n") &&
                       cc_compat_write(test, "yumain4266.c", "extern int yr4266(void); extern int yl4266(void); int main(void) { return yr4266() + yl4266() != 6; }\n") &&
                       cc_compat_write(test, "gv4266.map", "GV4266 { global: gv4266; };\n") &&
                       cc_compat_write(test, "gstub4266.c", "int gv4266(void) { return 0; } int gu4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "gp4266.c", "int gv4266(void) { return 1; } int gu4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "gr4266.c", "extern int gv4266(void); extern int gu4266(void); int gr4266(void) { return gv4266() + gu4266(); }\n") &&
                       cc_compat_write(test, "gl4266.c", "extern int gf4266(void); int gl4266(void) { return gf4266(); }\n") &&
                       cc_compat_write(test, "gs14266.c", "int gf4266(void) { return 5; }\n") &&
                       cc_compat_write(test, "gs24266.c", "int gf4266(void) { return 6; }\n") &&
                       cc_compat_write(test, "gmain4266.c",
                                       "extern int gr4266(void); extern int gl4266(void); int gv4266(void) { return 3; } int main(void) { return gr4266() + gl4266() != 10; }\n") &&
                       cc_compat_write(test, "qz14266.c", "extern int qz24266(void); int qz14266(void) { return qz24266(); }\n") &&
                       cc_compat_write(test, "qz24266.c", "int qz24266(void) { return 0; } int qlk4266(void) { return 9; }\n") &&
                       cc_compat_write(test, "qzmain4266.c",
                                       "extern int qr4266(void); extern int qz14266(void); extern int qmk4266(void); int main(void) { return qr4266() + qz14266() + qmk4266() != 14; }\n") &&
                       cc_compat_write(test, "tk4266.map", "TK4266 { global: tkr4266; local: *; };\n") &&
                       cc_compat_write(test, "tl4266.map", "TL4266 { global: tl4266; local: *; };\n") &&
                       cc_compat_write(test, "ts4266.map", "TS4266 { global: ts4266; local: *; };\n") &&
                       cc_compat_write(test, "tkstub4266.c", "int tkr4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "tlstub4266.c", "int tl4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "tsstub4266.c", "int ts4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "tr4266.c", "extern int tkr4266(void); int tr4266(void) { return tkr4266(); }\n") &&
                       cc_compat_write(test, "tk4266.c", "extern int tl4266(void); int tkr4266(void) { return 1; } int tkl4266(void) { return tl4266(); }\n") &&
                       cc_compat_write(test, "tl4266.c", "int tl4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "ts14266.c", "extern int ta4266(void); int ts4266(void) { return 10 + ta4266(); }\n") &&
                       cc_compat_write(test, "ts24266.c", "int ts4266(void) { return 20; }\n") &&
                       cc_compat_write(test, "tn4266.c", "extern int ts4266(void); int tn4266(void) { return 3 + ts4266(); }\n") &&
                       cc_compat_write(test, "ta4266.c", "int ta4266(void) { return 100; }\n") &&
                       cc_compat_write(test, "ty14266.c", "extern int ty24266(void); extern int tn4266(void); int ty14266(void) { return ty24266() + tn4266(); }\n") &&
                       cc_compat_write(test, "ty24266.c", "int ty24266(void) { return 0; } int tl4266(void) { return 9; }\n") &&
                       cc_compat_write(test, "tmain4266.c", "extern int tr4266(void); extern int ty14266(void); int main(void) { return tr4266() + ty14266() != 114; }\n") &&
                       cc_compat_write(test, "wx4266.c", "int wxf4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "wd14266.c", "int wd4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "wd24266.c", "int wxf4266(void) { return 9; }\n") &&
                       cc_compat_write(test, "wl4266.c", "extern int wxf4266(void); int wl4266(void) { return wxf4266(); }\n") &&
                       cc_compat_write(test, "wmain4266.c", "extern int wl4266(void); int main(void) { return wl4266() != 7; }\n") &&
                       cc_compat_write(test, "vs4266.c", "extern int wl4266(void); int vs4266(void) { return wl4266(); }\n") &&
                       cc_compat_write(test, "vmain4266.c", "extern int vs4266(void); int main(void) { return vs4266() != 9; }\n");
    cc_compat_expect(test, files, "write libraries whose needed list a later round changes");
    // libps4266.so.1, the name's file at run time, is ps24266.c's; libqs4266.so.1 is qs14266.c's; libus4266.so.1 is
    // us14266.c's; libzd4266.so.1 is zr4266.c's. libwd4266.so.1 is wd14266.c's, whose DT_NEEDED libwx4266.so, off the
    // line, exports wxf4266; libwdd4266.so.1 is wd24266.c's; libyd4266.so.1 is yd14266.c's; and libts4266.so.1 is
    // ts14266.c's; libgs4266.so.1 is gs14266.c's.
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libps4266.so.1", "ps14266.c", "-o", "libps14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libps4266.so.1", "ps24266.c", "-o", "libps24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libps4266.so.1", "ps24266.c", "-o", "libps4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpk4266.so", "-Wl,--version-script,pk4266.map", "pk4266.c", "-Wl,--no-as-needed", "./libps14266.so", "-o", "libpk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpkstub4266.so", "-Wl,--version-script,pk4266.map", "pkstub4266.c", "-o", "libpkstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpm4266.so", "pm4266.c", "-o", "libpm4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpr4266.so", "pr4266.c", "-Wl,--no-as-needed", "./libpkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libpr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqs4266.so.1", "-Wl,--version-script,qs4266.map", "qs14266.c", "-o", "libqs14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqs4266.so.1", "-Wl,--version-script,qs4266.map", "qs24266.c", "-o", "libqs24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqs4266.so.1", "-Wl,--version-script,qs4266.map", "qs14266.c", "-o", "libqs4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqkstub4266.so", "-Wl,--version-script,qk4266.map", "qkstub4266.c", "-o", "libqkstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqlstub4266.so", "-Wl,--version-script,ql4266.map", "qlstub4266.c", "-o", "libqlstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqmstub4266.so", "-Wl,--version-script,qm4266.map", "qmstub4266.c", "-o", "libqmstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqsstub4266.so", "-Wl,--version-script,qs4266.map", "qsstub4266.c", "-o", "libqsstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqk4266.so", "-Wl,--version-script,qk4266.map", "qk4266.c", "-Wl,--no-as-needed", "./libqlstub4266.so", "./libqmstub4266.so",
          "-Wl,-rpath,$ORIGIN", "-o", "libqk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqj4266.so", "qj4266.c", "-Wl,--no-as-needed", "./libqkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libqj4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libql4266.so", "-Wl,--version-script,ql4266.map", "ql4266.c", "-Wl,--no-as-needed", "./libqs14266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libql4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqm4266.so", "-Wl,--version-script,qm4266.map", "qm4266.c", "-Wl,--no-as-needed", "./libqsstub4266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libqm4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libqr4266.so", "qr4266.c", "-Wl,--no-as-needed", "./libqkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libqr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libus4266.so.1", "us14266.c", "-o", "libus14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libus4266.so.1", "us24266.c", "-o", "libus24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libus4266.so.1", "us14266.c", "-o", "libus4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libuk4266.so", "uk4266.c", "-o", "libuk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libul4266.so", "ul4266.c", "-Wl,--no-as-needed", "./libus14266.so", "-Wl,-rpath,$ORIGIN", "-o", "libul4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libux4266.so", "ux4266.c", "-o", "libux4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libum4266.so", "um4266.c", "-o", "libum4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libzd4266.so.1", "ze4266.c", "-o", "libze4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libzd4266.so.1", "zr4266.c", "-o", "libzr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libzd4266.so.1", "zr4266.c", "-o", "libzd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libzb4266.so", "zb4266.c", "-o", "libzb4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyd4266.so.1", "yd14266.c", "-o", "libyd14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyd4266.so.1", "yd24266.c", "-o", "libyd24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyd4266.so.1", "yd14266.c", "-o", "libyd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libypstub4266.so", "-Wl,--version-script,yv4266.map", "ypstub4266.c", "-o", "libypstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyp4266.so", "-Wl,--version-script,yv4266.map", "yp4266.c", "-Wl,--no-as-needed", "./libyd14266.so", "-o", "libyp4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyr4266.so", "yr4266.c", "-Wl,--no-as-needed", "./libypstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libyr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyl4266.so", "yl4266.c", "-o", "libyl4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyo4266.so", "yo4266.c", "-o", "libyo4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyu4266.so", "-Wl,--version-script,yu4266.map", "yu4266.c", "-o", "libyu4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libyq4266.so", "-Wl,--version-script,yv4266.map", "yp4266.c", "-Wl,--no-as-needed", "./libyd14266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libyq4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnd4266.so", "nstub4266.c", "-o", "libnstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnp4266.so", "np4266.c", "-Wl,--no-as-needed", "./libnstub4266.so", "-o", "libnp4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnr4266.so", "nr4266.c", "-o", "libnr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnd4266.so", "nl4266.c", "-o", "libnl14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnd4266.so", "nl4266.c", "-o", "libnl24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnd4266.so", "nl4266.c", "-o", "libnd4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnq4266.so", "nq4266.c", "-o", "libnq4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwx4266.so", "wx4266.c", "-o", "libwx4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwd4266.so.1", "wd14266.c", "-Wl,--no-as-needed", "./libwx4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libwd14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwd4266.so.1", "wd14266.c", "-Wl,--no-as-needed", "./libwx4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libwd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwd4266.so.1", "wd24266.c", "-o", "libwd24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwl4266.so", "wl4266.c", "-Wl,--no-as-needed", "./libwd14266.so", "-Wl,-rpath,$ORIGIN", "-o", "libwl4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwt4266.so", "wl4266.c", "-o", "libwt4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwdd4266.so.1", "wd14266.c", "-o", "libwdd14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwdd4266.so.1", "wd24266.c", "-o", "libwdd24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwdd4266.so.1", "wd24266.c", "-o", "libwdd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwv4266.so", "wl4266.c", "-Wl,--no-as-needed", "./libwdd14266.so", "-Wl,-rpath,$ORIGIN", "-o", "libwv4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgs4266.so.1", "gs14266.c", "-o", "libgs14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgs4266.so.1", "gs24266.c", "-o", "libgs24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgs4266.so.1", "gs14266.c", "-o", "libgs4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgstub4266.so", "-Wl,--version-script,gv4266.map", "gstub4266.c", "-o", "libgstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgp4266.so", "-Wl,--version-script,gv4266.map", "gp4266.c", "-Wl,--no-as-needed", "./libgs14266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libgp4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgr4266.so", "gr4266.c", "-Wl,--no-as-needed", "./libgstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libgr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libgl4266.so", "gl4266.c", "-o", "libgl4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libts4266.so.1", "-Wl,--version-script,ts4266.map", "ts14266.c", "-o", "libts14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libts4266.so.1", "-Wl,--version-script,ts4266.map", "ts24266.c", "-o", "libts24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libts4266.so.1", "-Wl,--version-script,ts4266.map", "ts14266.c", "-o", "libts4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtkstub4266.so", "-Wl,--version-script,tk4266.map", "tkstub4266.c", "-o", "libtkstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtlstub4266.so", "-Wl,--version-script,tl4266.map", "tlstub4266.c", "-o", "libtlstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtsstub4266.so", "-Wl,--version-script,ts4266.map", "tsstub4266.c", "-o", "libtsstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtr4266.so", "tr4266.c", "-Wl,--no-as-needed", "./libtkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libtr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtk4266.so", "-Wl,--version-script,tk4266.map", "tk4266.c", "-Wl,--no-as-needed", "./libtlstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libtk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtl4266.so", "-Wl,--version-script,tl4266.map", "tl4266.c", "-Wl,--no-as-needed", "./libts24266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libtl4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libtn4266.so", "tn4266.c", "-Wl,--no-as-needed", "./libtsstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libtn4266.so", NULL },
        { "-c", "pa4266.c", "-o", "pa4266.o", NULL },
        { "-c", "px4266.c", "-o", "px4266.o", NULL },
        { "-c", "qa14266.c", "-o", "qa14266.o", NULL },
        { "-c", "qa24266.c", "-o", "qa24266.o", NULL },
        { "-c", "ub4266.c", "-o", "ub4266.o", NULL },
        { "-c", "zm4266.c", "-o", "zm4266.o", NULL },
        { "-c", "nm4266.c", "-o", "nm4266.o", NULL },
        { "-c", "nx4266.c", "-o", "nx4266.o", NULL },
        { "-c", "ym4266.c", "-o", "ym4266.o", NULL },
        { "-c", "qz14266.c", "-o", "qz14266.o", NULL },
        { "-c", "qz24266.c", "-o", "qz24266.o", NULL },
        { "-c", "ta4266.c", "-o", "ta4266.o", NULL },
        { "-c", "ty14266.c", "-o", "ty14266.o", NULL },
        { "-c", "ty24266.c", "-o", "ty24266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library whose needed list a later round changes");
        cc_compat_release(&oracle);
    }
    const char* const archives[][6] = {
        { "rcs", "libpa4266.a", "pa4266.o", NULL },
        { "rcs", "libpx4266.a", "px4266.o", NULL },
        { "rcs", "libqa4266.a", "qa14266.o", "qa24266.o", NULL },
        { "rcs", "libub4266.a", "ub4266.o", NULL },
        { "rcs", "libzm4266.a", "zm4266.o", NULL },
        { "rcs", "libnm4266.a", "nm4266.o", NULL },
        { "rcs", "libym4266.a", "ym4266.o", NULL },
        { "rcs", "libqz4266.a", "qz14266.o", "qz24266.o", NULL },
        { "rcs", "libta4266.a", "ta4266.o", NULL },
        { "rcs", "libty4266.a", "ty14266.o", "ty24266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archived.status == 0, "create an archive for a library whose needed list a later round changes");
        cc_compat_release(&archived);
    }
    // A later library's versioned reference needs libpk4266.so first (lld's rule), then an archive member's regular
    // reference before it: it is a root, its list holds the name, and the later library of it gives the main program's.
    const char* const rooted[] = { "pmain4266.c", "libpa4266.a", "-Wl,--as-needed", "./libpk4266.so", "./libpm4266.so", "./libps14266.so", "./libps24266.so", "libpx4266.a",
                                   "-Wl,--no-as-needed", "./libpr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a regular reference makes a library needed for a later library's reference list its names", rooted, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libps4266.so.1]") == 1, "the name the regular reference's library lists is needed once");
    // libqk4266.so, needed for a later library's versioned reference, is placed two archive hops later: its versioned
    // references' providers are placed too, and libql4266.so's list holds the name libqm4266.so's reference wants.
    const char* const late[] = { "qmain4266.c", "libqa4266.a", "-Wl,--as-needed", "./libqj4266.so", "./libqk4266.so", "./libql4266.so", "./libqm4266.so", "./libqs14266.so",
                                 "./libqs24266.so", "-Wl,--no-as-needed", "./libqr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a library placed after its references were followed places their providers", late, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libqs4266.so.1]") == 0, "a name a placed provider lists isn't needed");
    // An archive member after libul4266.so, loaded for another name, defines its reference: GNU ld needed it when it
    // came and keeps it, and its list still holds the name libum4266.so's reference binds to.
    const char* const kept[] = { "umain4266.c", "-Wl,--as-needed", "./libuk4266.so", "./libul4266.so", "./libux4266.so", "./libum4266.so", "libub4266.a", "./libus14266.so",
                                 "./libus24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a placed library an archive member after it satisfies stays", kept, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libul4266.so]") == 1 && cc_mixed_library_needed_count(test, "[libus4266.so.1]") == 0,
                     "the placed library is needed, and the name it lists isn't");
    // The member that loads past an eclipsed library once the rounds settle comes before libzb4266.so, which the
    // library's reference retained meanwhile: GNU ld loads the member first, and never needs libzb4266.so.
    const char* const settled[] = { "./libze4266.so", "zmain4266.c", "-Wl,--no-as-needed", "./libzr4266.so", "-Wl,--as-needed", "libzm4266.a", "./libzb4266.so",
                                    "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider after a member that defines its reference is dropped", settled, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libzb4266.so]") == 0, "a provider after the member's archive isn't needed");
    // The main program defines libyr4266.so's versioned reference before libyp4266.so, which exports its version: GNU
    // ld binds the reference there and never has libyp4266.so, whose list then doesn't hold the name libyl4266.so's
    // reference needs. buster keeps libyp4266.so needed, as main does, but lists nothing for it.
    const char* const defined[] = { "ymain4266.c", "./libyr4266.so", "-Wl,--as-needed", "./libyp4266.so", "./libyl4266.so", "./libyd14266.so", "./libyd24266.so",
                                    "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider for a reference an object before it defines lists no names", defined, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libyd4266.so.1]") == 1, "the name that provider lists is needed");
    // The same, where the definition is an archive member's, which loads for another name and is read a round later:
    // libyp4266.so, placed meanwhile, is no longer.
    const char* const member[] = { "ymmain4266.c", "./libyr4266.so", "libym4266.a", "-Wl,--as-needed", "./libyp4266.so", "./libyl4266.so", "./libyd14266.so", "./libyd24266.so",
                                   "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider for a reference an archive member before it defines lists no names", member, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libyd4266.so.1]") == 1, "the name that provider lists is needed for the member's link");
    // And where a library GNU ld needs before the provider, for the main program's reference, exports the name.
    const char* const library[] = { "yomain4266.c", "./libyo4266.so", "./libyr4266.so", "-Wl,--as-needed", "./libyp4266.so", "./libyl4266.so", "./libyd14266.so",
                                     "./libyd24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider for a reference a needed library before it exports lists no names", library, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libyd4266.so.1]") == 1, "the name that provider lists is needed for the library's link");
    // But an --as-needed library before the provider that nothing needs, libyu4266.so, which exports the name at another
    // version, isn't one GNU ld has: libyq4266.so is placed, and its list holds the name libyl4266.so's reference wants.
    const char* const unneeded[] = { "yumain4266.c", "./libyr4266.so", "-Wl,--as-needed", "./libyu4266.so", "./libyq4266.so", "./libyl4266.so", "./libyd14266.so",
                                     "./libyd24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider after an unneeded library that exports the name lists its names", unneeded, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libyd4266.so.1]") == 0, "the name the placed provider lists isn't needed");
    // libgr4266.so's versioned reference retains libgp4266.so, which the main program's definition before it keeps
    // unplaced, and its unversioned reference places it for good: GNU ld needs libgp4266.so for that one when it comes,
    // and its list holds the name libgl4266.so's reference wants.
    const char* const pinned[] = { "gmain4266.c", "./libgr4266.so", "-Wl,--as-needed", "./libgp4266.so", "./libgl4266.so", "./libgs14266.so", "./libgs24266.so",
                                   "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider an unversioned reference places stays placed", pinned, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libgs4266.so.1]") == 0, "the name the provider an unversioned reference placed lists isn't needed");
    // A member that loads for another member's reference, read two rounds after libql4266.so was placed, defines
    // libqk4266.so's versioned reference before it: GNU ld never has libql4266.so, and libqm4266.so's reference needs
    // the name libql4266.so lists.
    const char* const later[] = { "qzmain4266.c", "-Wl,--no-as-needed", "./libqr4266.so", "-Wl,--as-needed", "libqz4266.a", "./libqk4266.so", "./libql4266.so", "./libqm4266.so",
                                  "./libqs14266.so", "./libqs24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider for a reference a later round's member before it defines lists no names", later, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libqs4266.so.1]") == 1, "the name the unplaced provider lists is needed");
    // libtn4266.so, needed for a member's reference, wants the name libtl4266.so lists, placed for libtk4266.so's
    // versioned reference until a member read a round later defines it before libtl4266.so: the next round decides
    // libtn4266.so's reference again, and needs libts14266.so, whose own reference loads libta4266.a's member.
    const char* const again[] = { "tmain4266.c", "-Wl,--no-as-needed", "./libtr4266.so", "-Wl,--as-needed", "libty4266.a", "./libtk4266.so", "./libtl4266.so", "./libtn4266.so",
                                  "./libts14266.so", "./libts24266.so", "libta4266.a", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a reference the unplaced provider's list kept out is decided again", again, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libts4266.so.1]") == 1, "the name the unplaced provider lists is needed for the later reference");
    // libnp4266.so, which lists the name libnd4266.so, is never needed, so GNU ld needs libnl14266.so for libnr4266.so's
    // reference when it comes, though an archive member after it defines the name: its nt4266 comes before
    // libnq4266.so's, and the later library of the name is skipped.
    const char* const dropped[] = { "nmain4266.c", "./libnp4266.so", "./libnr4266.so", "./libnl14266.so", "nx4266.o", "libnm4266.a", "./libnq4266.so", "-Wl,--no-as-needed",
                                    "./libnl24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider of a shared name is needed for a reference a definition after it satisfies", dropped, NULL, true);
    // libwl4266.so's reference goes to the needed list's library of the name, libwd4266.so.1's file, whose DT_NEEDED
    // libwx4266.so, off the line, exports it, and the later library of the name doesn't load: not refused.
    const char* const offline[] = { "wmain4266.c", "./libwl4266.so", "./libwd14266.so", "./libwd24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a reference a library off the line may export isn't refused", offline, NULL, true);
    // Only the shadowed later library of the name exports libwt4266.so's reference, and the needed one's DT_NEEDED,
    // off the line, does: not refused.
    const char* const shadowed[] = { "wmain4266.c", "./libwt4266.so", "-Wl,--no-as-needed", "./libwd14266.so", "-Wl,--as-needed", "./libwd24266.so", "-Wl,-rpath,$ORIGIN", "-o",
                                     "program", NULL };
    cc_mixed_command(test, "a name only a shadowed library exports isn't refused where a library off the line loads", shadowed, NULL, true);
    // But where only another library, libyp4266.so, lists one off the line, and the needed library of the name lists
    // none: refused, as GNU ld refuses it.
    const char* const unrelated[] = { "wmain4266.c", "-Wl,--no-as-needed", "./libyp4266.so", "./libwt4266.so", "./libwdd14266.so", "-Wl,--as-needed", "./libwdd24266.so",
                                      "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_refusal(test, "a name only a shadowed library exports is refused where another library lists one off the line", unrelated, "undefined reference to 'wxf4266'");
    // -shared: GNU ld leaves a library's reference whose provider the link doesn't load to the loader.
    const char* const shared[] = { "-shared", "-fPIC", "vs4266.c", "./libwv4266.so", "./libwdd14266.so", "./libwdd24266.so", "-Wl,-soname,libvs4266.so", "-Wl,-rpath,$ORIGIN", "-o",
                                   "libvs4266.so", NULL };
    cc_mixed_command(test, "a shared library's link leaves an unloaded provider's reference to the loader", shared, NULL, false);
    const char* const user[] = { "vmain4266.c", "./libvs4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    CCCompatibilityRun linked = cc_compat_run(test, test->clang, NULL, user);
    cc_compat_expect(test, linked.status == 0, "Clang links a program against the shared library");
    cc_compat_release(&linked);
    const char* const none[] = { NULL };
    CCCompatibilityRun program = cc_compat_run(test, "./program", NULL, none);
    cc_compat_expect(test, program.status == 0, "the shared library's reference binds at run time");
    cc_compat_release(&program);
}

// The needed list as GNU ld has it when it comes to each library (#4194): libhp4266.so, which lists libhd4266.so.1, is
// placed for a reference whatever else needs it, and the links decide libhd24266.so, the first library of that name,
// only once it is: the list keeps it out of a later library's reference, which goes to libhd34266.so, and
// libhd44266.so, the needed library of the name, gives the main program's hz4266. libhd4266.so.1, the name's file at
// run time, is hd44266.c's.
static void cc_mixed_placed_order(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "hv4266.map", "HV4266 { global: *; };\n") &&
                       cc_compat_write(test, "hstub4266.c", "int hf4266(void) { return 0; } int hg4266(void) { return 0; } int hk4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "hdstub4266.c", "int hdstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "hr14266.c", "extern int hf4266(void); int hr14266(void) { return hf4266(); }\n") &&
                       cc_compat_write(test, "hr24266.c", "extern int hg4266(void); int hr24266(void) { return hg4266(); }\n") &&
                       cc_compat_write(test, "hp4266.c", "int hf4266(void) { return 3; } int hg4266(void) { return 4; }\n") &&
                       cc_compat_write(test, "hph4266.c", "int hph4266(void) { return 2; } __asm__(\".symver hph4266, hf4266@HV4266\");\n") &&
                       cc_compat_write(test, "hw4266.c", "extern int hq4266(void); int hw4266(void) { return hq4266(); }\n") &&
                       cc_compat_write(test, "hwv4266.c", "extern int hk4266(void); int hwv4266(void) { return hk4266(); }\n") &&
                       cc_compat_write(test, "hd24266.c", "int hq4266(void) { return 11; } int hk4266(void) { return 11; }\n") &&
                       cc_compat_write(test, "hd34266.c", "int hq4266(void) { return 23; } int hk4266(void) { return 23; }\n") &&
                       cc_compat_write(test, "hd44266.c", "int hz4266(void) { return 31; }\n") &&
                       cc_compat_write(test, "hx4266.c", "extern int hwv4266(void); int hx4266(void) { return hwv4266(); }\n") &&
                       cc_compat_write(test, "hy4266.c", "extern int hr24266(void); extern int hwv4266(void); int hy4266(void) { return hr24266() + hwv4266(); }\n") &&
                       cc_compat_write(test, "hmain14266.c",
                                       "extern int hz4266(void); extern int hr14266(void); extern int hr24266(void); extern int hw4266(void);\n"
                                       "int hf4266(void) { return 13; } int main(void) { return hz4266() + hr14266() + hr24266() + hw4266() != 71; }\n") &&
                       cc_compat_write(test, "hmain24266.c",
                                       "extern int hz4266(void); extern int hr24266(void); extern int hw4266(void); int main(void) { return hz4266() + hr24266() + hw4266() != 58; }\n") &&
                       cc_compat_write(test, "hmain74266.c", "extern int hr24266(void); extern int hw4266(void); int main(void) { return hr24266() + hw4266() != 27; }\n") &&
                       cc_compat_write(test, "hmain34266.c",
                                       "extern int hz4266(void); extern int hr14266(void); extern int hr24266(void); extern int hx4266(void);\n"
                                       "int hf4266(void) { return 13; } int main(void) { return hz4266() + hr14266() + hr24266() + hx4266() != 71; }\n") &&
                       cc_compat_write(test, "hmain44266.c",
                                       "extern int hz4266(void); extern int hr24266(void); extern int hwv4266(void); int main(void) { return hz4266() + hr24266() + hwv4266() != 58; }\n") &&
                       cc_compat_write(test, "hmain64266.c", "extern int hz4266(void); extern int hy4266(void); int main(void) { return hz4266() + hy4266() != 58; }\n") &&
                       cc_compat_write(test, "hmain54266.c",
                                       "extern int hz4266(void); extern int hr14266(void); extern int hw4266(void);\n"
                                       "int hf4266(void) { return 13; } int main(void) { return hz4266() + hr14266() + hw4266() != 67; }\n") &&
                       cc_compat_write(test, "ho4266.c", "int ho4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "hox4266.c", "int hox4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "hu14266.c", "int hu4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "hu24266.c", "int ho4266(void) { return 9; }\n") &&
                       cc_compat_write(test, "hor4266.c", "extern int ho4266(void); int hor4266(void) { return ho4266(); }\n") &&
                       cc_compat_write(test, "homain4266.c", "extern int hor4266(void); extern int hu4266(void); int main(void) { return hor4266() + hu4266() != 9; }\n");
    cc_compat_expect(test, files, "write libraries whose needed list a library before them changes");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhstub4266.so", "-Wl,--version-script,hv4266.map", "hstub4266.c", "-o", "libhstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhd4266.so.1", "hdstub4266.c", "-o", "libhdstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhr14266.so", "hr14266.c", "-Wl,--no-as-needed", "./libhstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libhr14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhr24266.so", "hr24266.c", "-o", "libhr24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhrv4266.so", "hr24266.c", "-Wl,--no-as-needed", "./libhstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libhrv4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhp4266.so", "-Wl,--version-script,hv4266.map", "hp4266.c", "-Wl,--no-as-needed", "./libhdstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libhp4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhph4266.so", "-Wl,--version-script,hv4266.map", "hph4266.c", "-Wl,--no-as-needed", "./libhdstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libhph4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhw4266.so", "hw4266.c", "-o", "libhw4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhwv4266.so", "hwv4266.c", "-Wl,--no-as-needed", "./libhstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libhwv4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhd4266.so.1", "-Wl,--version-script,hv4266.map", "hd24266.c", "-o", "libhd24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhd34266.so", "-Wl,--version-script,hv4266.map", "hd34266.c", "-o", "libhd34266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhd4266.so.1", "-Wl,--version-script,hv4266.map", "hd44266.c", "-o", "libhd44266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhd4266.so.1", "-Wl,--version-script,hv4266.map", "hd44266.c", "-o", "libhd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libho4266.so", "ho4266.c", "-o", "libho4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhox4266.so", "hox4266.c", "-Wl,--no-as-needed", "./libho4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libhox4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhu4266.so", "hu14266.c", "-o", "libhu14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhu4266.so", "hu14266.c", "-o", "libhu4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhu4266.so", "hu24266.c", "-o", "libhu24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libhor4266.so", "hor4266.c", "-Wl,--no-as-needed", "./libhox4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libhor4266.so", NULL },
        { "-c", "hx4266.c", "-o", "hx4266.o", NULL },
        { "-c", "hy4266.c", "-o", "hy4266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library whose needed list a library before it changes");
        cc_compat_release(&oracle);
    }
    const char* const archives[][4] = {
        { "rcs", "libhx4266.a", "hx4266.o", NULL },
        { "rcs", "libhy4266.a", "hy4266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archived.status == 0, "create an archive for a library whose needed list a library before it changes");
        cc_compat_release(&archived);
    }
    // The main program defines libhr14266.so's versioned reference before libhp4266.so, which keeps it unplaced, and
    // libhr24266.so's unversioned reference places it in the rounds, where its versioned one made it needed:
    // libhw4266.so's reference, decided in the unversioned providers' pass, goes to libhd34266.so.
    const char* const unversioned[] = { "hmain14266.c", "-Wl,--no-as-needed", "./libhr14266.so", "./libhr24266.so", "-Wl,--as-needed", "./libhp4266.so", "-Wl,--no-as-needed",
                                        "./libhw4266.so", "-Wl,--as-needed", "./libhd24266.so", "./libhd44266.so", "./libhd34266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "an unversioned reference places a provider a versioned one made needed", unversioned, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the later reference goes past the name the placed provider lists");
    // Nothing needs libhp4266.so before the unversioned providers' pass, which decides it before libhd24266.so.
    const char* const pass[] = { "hmain24266.c", "-Wl,--no-as-needed", "./libhr24266.so", "-Wl,--as-needed", "./libhp4266.so", "-Wl,--no-as-needed", "./libhw4266.so",
                                 "-Wl,--as-needed", "./libhd24266.so", "./libhd44266.so", "./libhd34266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "the unversioned providers' pass decides providers in link order", pass, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the pass's later reference goes past the name the provider it placed lists");
    // Without hz4266, nothing needs libhd44266.so, so libhd24266.so isn't eclipsed: the list names it all the same once
    // the pass retains libhp4266.so, and libhw4266.so's reference goes past it to libhd34266.so (4 + 23).
    const char* const uneclipsed[] = { "hmain74266.c", "-Wl,--no-as-needed", "./libhr24266.so", "-Wl,--as-needed", "./libhp4266.so", "-Wl,--no-as-needed", "./libhw4266.so",
                                       "-Wl,--as-needed", "./libhd24266.so", "./libhd44266.so", "./libhd34266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "the unversioned providers' pass passes over a listed namesake that isn't eclipsed", uneclipsed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the pass's reference goes past the listed namesake that isn't eclipsed");
    // An archive member needs libhwv4266.so a round after libhr24266.so's unversioned reference placed libhp4266.so:
    // its versioned reference goes past the name, in the rounds.
    const char* const round[] = { "hmain34266.c", "-Wl,--no-as-needed", "./libhr14266.so", "./libhr24266.so", "-Wl,--as-needed", "libhx4266.a", "./libhp4266.so", "./libhwv4266.so",
                                  "./libhd24266.so", "./libhd34266.so", "./libhd44266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider an unversioned reference placed lists its names for a later round", round, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the later round's reference goes past the name the placed provider lists");
    // libhrv4266.so's versioned reference retains libhp4266.so in the round that libhwv4266.so's chose libhd24266.so,
    // which the list then names: libhwv4266.so is followed again.
    const char* const same[] = { "hmain44266.c", "./libhrv4266.so", "./libhp4266.so", "./libhwv4266.so", "./libhd24266.so", "./libhd34266.so", "./libhd44266.so", "-Wl,-rpath,$ORIGIN",
                                 "-o", "program", NULL };
    cc_mixed_command(test, "a provider retained in the round a later reference was followed lists its names", same, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the round's later reference goes past the name the new provider lists");
    // The same in a later round, an archive member's, after the main program's reference eclipsed libhd24266.so:
    // libhwv4266.so chose it before the list named it, and only following it again goes past it.
    const char* const stale[] = { "hmain64266.c", "libhy4266.a", "./libhrv4266.so", "./libhp4266.so", "./libhwv4266.so", "./libhd24266.so", "./libhd34266.so", "./libhd44266.so",
                                  "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a reference that chose a library the list names by then is followed again", stale, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the reference followed again goes past the name the new provider lists");
    // libhph4266.so exports hf4266 only at the version, not as its default: GNU ld binds libhr14266.so's reference to
    // it though the main program defines the name, and its list holds the name.
    const char* const hidden[] = { "hmain54266.c", "-Wl,--no-as-needed", "./libhr14266.so", "-Wl,--as-needed", "./libhph4266.so", "-Wl,--no-as-needed", "./libhw4266.so",
                                   "-Wl,--as-needed", "./libhd24266.so", "./libhd44266.so", "./libhd34266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a provider of a version that isn't its name's default lists its names", hidden, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libhd34266.so]") == 1, "the later reference goes past the name the hidden version's provider lists");
    // Only the shadowed later library of libhu4266.so's name exports libhor4266.so's reference, and libhox4266.so, which
    // libhor4266.so lists, lists libho4266.so off the line, which exports it: not refused, as GNU ld's DT_NEEDED search
    // finds it there.
    const char* const offline[] = { "homain4266.c", "./libhor4266.so", "./libhu14266.so", "./libhu24266.so", "./libhox4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a name a library off the line a hop away may export isn't refused", offline, NULL, true);
}

// GNU ld's on_needed_list passes over a library after a reference that the needed list names, eclipsed or not, for a
// later exporter of the name (#4194): libkp04266.so lists libkg04266.so.1, so neither library of that name is needed
// for libkr4266.so's references, and the one that only libka4266.so exports after them goes there. The loader's file of
// the name, libkf4266.so's, gives the other.
static void cc_mixed_passed_namesake(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "kv4266.map", "KV4266 { global: *; };\n") &&
                       cc_compat_write(test, "kstub4266.c", "int kp04266(void) { return 0; } int kp14266(void) { return 0; } int kx4266(void) { return 0; } int ky4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "kmark4266.c", "int kmark4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "kgstub4266.c", "int kgstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "kr4266.c", "extern int kp04266(void); extern int kx4266(void); extern int ky4266(void); int kr4266(void) { return kp04266() + kx4266() + ky4266(); }\n") &&
                       cc_compat_write(test, "kc4266.c", "extern int kp04266(void); extern int kp14266(void); extern int kx4266(void); int kc4266(void) { return kp04266() + kp14266() + kx4266(); }\n") &&
                       cc_compat_write(test, "kp04266.c", "int kp04266(void) { return 3; }\n") &&
                       cc_compat_write(test, "kp14266.c", "int kp14266(void) { return 5; }\n") &&
                       cc_compat_write(test, "kf4266.c", "int kx4266(void) { return 11; }\n") &&
                       cc_compat_write(test, "ke4266.c", "int ky4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "ke14266.c", "int kx4266(void) { return 13; }\n") &&
                       cc_compat_write(test, "ka4266.c", "int ky4266(void) { return 25; }\n") &&
                       cc_compat_write(test, "kca4266.c", "int kx4266(void) { return 17; }\n") &&
                       cc_compat_write(test, "kn04266.c", "int kn04266(void) { return 19; }\n") &&
                       cc_compat_write(test, "kn14266.c", "int kn14266(void) { return 23; }\n") &&
                       cc_compat_write(test, "km4266.c", "extern int kc4266(void); int km4266(void) { return 1 + kc4266(); }\n") &&
                       cc_compat_write(test, "kmain4266.c", "extern int kr4266(void); int main(void) { return kr4266() != 39; }\n") &&
                       cc_compat_write(test, "kchain4266.c", "extern int km4266(void); int main(void) { return km4266() != 26; }\n");
    cc_compat_expect(test, files, "write libraries whose namesake the needed list names");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkstub4266.so", "-Wl,--version-script,kv4266.map", "kstub4266.c", "-o", "libkstubr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkstub4266.so", "-Wl,--version-script,kv4266.map", "kmark4266.c", "-o", "libkstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg04266.so.1", "kgstub4266.c", "-o", "libkg0stub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg14266.so.1", "kgstub4266.c", "-o", "libkg1stub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkr4266.so", "kr4266.c", "-Wl,--no-as-needed", "./libkstubr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libkr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkc4266.so", "kc4266.c", "-Wl,--no-as-needed", "./libkstubr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libkc4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkp04266.so", "-Wl,--version-script,kv4266.map", "kp04266.c", "-Wl,--no-as-needed", "./libkg0stub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libkp04266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkp14266.so", "-Wl,--version-script,kv4266.map", "kp14266.c", "-Wl,--no-as-needed", "./libkg1stub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libkp14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg04266.so.1", "-Wl,--version-script,kv4266.map", "kf4266.c", "-o", "libkf4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg04266.so.1", "-Wl,--version-script,kv4266.map", "kf4266.c", "-o", "libkg04266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg04266.so.1", "-Wl,--version-script,kv4266.map", "ke4266.c", "-o", "libke4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg14266.so.1", "-Wl,--version-script,kv4266.map", "ke14266.c", "-o", "libke14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libka4266.so", "-Wl,--version-script,kv4266.map", "ka4266.c", "-o", "libka4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkca4266.so", "-Wl,--version-script,kv4266.map", "kca4266.c", "-o", "libkca4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg04266.so.1", "-Wl,--version-script,kv4266.map", "kn04266.c", "-o", "libkn04266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg14266.so.1", "-Wl,--version-script,kv4266.map", "kn14266.c", "-o", "libkn14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libkg14266.so.1", "-Wl,--version-script,kv4266.map", "kn14266.c", "-o", "libkg14266.so.1", NULL },
        { "-c", "km4266.c", "-o", "km4266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library whose namesake the needed list names");
        cc_compat_release(&oracle);
    }
    const char* const archive[] = { "rcs", "libkm4266.a", "km4266.o", NULL };
    CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archive);
    cc_compat_expect(test, archived.status == 0, "create an archive for a library whose namesake the needed list names");
    cc_compat_release(&archived);
    // libkp04266.so, which libkr4266.so's reference retains first, lists libkg04266.so.1: libke4266.so, the first
    // exporter of ky4266, isn't eclipsed, and is passed over for libka4266.so (3 + 11 + 25).
    const char* const passed[] = { "kmain4266.c", "./libkr4266.so", "./libkp04266.so", "./libkf4266.so", "./libke4266.so", "./libka4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program",
                                   NULL };
    cc_mixed_command(test, "a namesake the needed list names is passed over for a later exporter", passed, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libka4266.so]") == 1, "the reference goes past the listed namesake");
    // An archive member's reference needs libkc4266.so a round late: kx4266 goes to libkf4266.so, which libkp04266.so's
    // list names, then to libke14266.so, which libkp14266.so's names, and only then to libkca4266.so (1 + 3 + 5 + 17).
    const char* const chain[] = { "kchain4266.c", "libkm4266.a", "./libkc4266.so", "./libkp04266.so", "./libkf4266.so", "./libkp14266.so", "./libke14266.so", "./libkca4266.so",
                                  "-Wl,--no-as-needed", "./libkn04266.so", "./libkn14266.so", "-Wl,--as-needed", "./libkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a choice that the needed list makes stale twice is followed again each time", chain, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libkca4266.so]") == 1, "the reference followed twice goes to the later exporter");
}

// GNU ld's DT_NEEDED search takes, for a name, the first file on the line that has it as the command line gives a path,
// or as a -l search finds it, before a later library whose soname it is; the loader opens that file beside the program.
// libnfe4266.so, a libnfn4266.so that libnfn4266.so shadows, alone exports nff4266 on the line, and libnfr4266.so's
// reference to it is checked against the closures that may reach a library off the line (#4194).
static void cc_mixed_needed_files(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "nfoff4266.c", "int nff4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "nfy4266.c", "int nfy4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "nfx4266.c", "int nfx4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "nfstub4266.c", "int nfstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "nfn4266.c", "int nfn4266(void) { return 2; }\n") &&
                       cc_compat_write(test, "nfe4266.c", "int nff4266(void) { return 9; }\n") &&
                       cc_compat_write(test, "nfr4266.c", "extern int nff4266(void); int nfr4266(void) { return nff4266(); }\n") &&
                       cc_compat_write(test, "nfmain4266.c", "extern int nfr4266(void); extern int nfn4266(void); int main(void) { return nfr4266() + nfn4266() != 9; }\n") &&
                       cc_compat_write(test, "nfs14266.c", "int nfs14266(void) { return 1; }\n") &&
                       cc_compat_write(test, "nfs24266.c", "int nfs24266(void) { return 3; }\n") &&
                       cc_compat_write(test, "nfmain34266.c",
                                       "extern int nfr4266(void); extern int nfn4266(void); extern int nfs24266(void); int main(void) { return nfr4266() + nfn4266() + nfs24266() != 12; }\n");
    cc_compat_expect(test, files, "write libraries a DT_NEEDED name finds by their files' names");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfoff4266.so", "nfoff4266.c", "-o", "libnfoff4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfn4266.so", "nfn4266.c", "-o", "libnfn4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfn4266.so", "nfe4266.c", "-o", "libnfe4266.so", NULL },
        // The file libnfm4266.so is libnfy4266.so, and the library named libnfm4266.so lists the one off the line.
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfy4266.so", "nfy4266.c", "-o", "libnfm4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfm4266.so", "nfx4266.c", "-Wl,--no-as-needed", "./libnfoff4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libnfmx4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfm4266.so", "nfstub4266.c", "-o", "libnfmstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfr4266.so", "nfr4266.c", "-Wl,--no-as-needed", "./libnfn4266.so", "./libnfmstub4266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libnfr4266.so", NULL },
        // The converse: the file libnfk4266.so lists the one off the line, and the library named libnfk4266.so doesn't.
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfz4266.so", "nfy4266.c", "-Wl,--no-as-needed", "./libnfoff4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libnfk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfk4266.so", "nfx4266.c", "-o", "libnfkx4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfk4266.so", "nfstub4266.c", "-o", "libnfkstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfr14266.so", "nfr4266.c", "-Wl,--no-as-needed", "./libnfn4266.so", "./libnfkstub4266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libnfr14266.so", NULL },
        // A -l search finds the file libnfv4266.so, of soname libnfv4266.so.1, for a library that lists libnfv4266.so.
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfv4266.so.1", "nfy4266.c", "-o", "libnfv4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfv4266.so", "nfstub4266.c", "-o", "libnfvstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfc4266.so", "nfx4266.c", "-Wl,--no-as-needed", "./libnfvstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libnfc4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfr24266.so", "nfr4266.c", "-Wl,--no-as-needed", "./libnfn4266.so", "./libnfc4266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libnfr24266.so", NULL },
        // Two libraries named libnfs4266.so: the first isn't needed, and only the second lists the one off the line.
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfs4266.so", "nfstub4266.c", "-o", "libnfsstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfs4266.so", "nfs14266.c", "-o", "libnfs14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfs4266.so", "nfs24266.c", "-Wl,--no-as-needed", "./libnfoff4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libnfs24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfs4266.so", "nfs24266.c", "-Wl,--no-as-needed", "./libnfoff4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libnfs4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libnfr34266.so", "nfr4266.c", "-Wl,--no-as-needed", "./libnfn4266.so", "./libnfsstub4266.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libnfr34266.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library a DT_NEEDED name finds by its file's name");
        cc_compat_release(&oracle);
    }
    // libnfr4266.so's libnfm4266.so is the file of that name on the line, which reaches nothing off the line: refused,
    // as GNU ld refuses it, where the library named libnfm4266.so reaches libnfoff4266.so, which the loader never opens.
    const char* const file[] = { "nfmain4266.c", "./libnfr4266.so", "./libnfn4266.so", "./libnfe4266.so", "libnfm4266.so", "./libnfmx4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program",
                                 NULL };
    cc_mixed_refusal(test, "a DT_NEEDED name goes to the file on the line by that name", file, "undefined reference to 'nff4266'");
    // The file libnfk4266.so reaches libnfoff4266.so, which exports the name (7 + 2).
    const char* const converse[] = { "nfmain4266.c", "./libnfr14266.so", "./libnfn4266.so", "./libnfe4266.so", "libnfk4266.so", "./libnfkx4266.so", "-Wl,-rpath,$ORIGIN", "-o",
                                     "program", NULL };
    cc_mixed_command(test, "a DT_NEEDED name's file on the line may reach a library off the line", converse, NULL, true);
    // -lnfv4266 finds the file libnfv4266.so, which libnfc4266.so's entry names: refused, as GNU ld refuses it.
    const char* const searched[] = { "nfmain4266.c", "./libnfr24266.so", "./libnfn4266.so", "./libnfe4266.so", "./libnfc4266.so", "-L.", "-lnfv4266", "-Wl,-rpath,$ORIGIN", "-o",
                                     "program", NULL };
    cc_mixed_refusal(test, "a DT_NEEDED name goes to the file a -l search finds by that name", searched, "undefined reference to 'nff4266'");
    // GNU ld's search passes over libnfs14266.so, which isn't needed, for libnfs24266.so, which is and which reaches
    // libnfoff4266.so (7 + 2 + 3).
    const char* const loaded[] = { "nfmain34266.c", "./libnfr34266.so", "./libnfn4266.so", "./libnfe4266.so", "-Wl,--as-needed", "./libnfs14266.so", "./libnfs24266.so",
                                   "-Wl,--no-as-needed", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a DT_NEEDED name goes to the needed library by it before an earlier one", loaded, NULL, true);
}

// GNU ld needs a library for an object's reference whatever its needed list names, and a library's reference before
// it binds there (#4194): librdx14266.so, which librdp4266.so's list names and whose name librdx24266.so has too, is
// needed for the main program's rdfx4266, so librdr4266.so's rds4266 goes to it, not to librdy14266.so, which would
// shadow librdy24266.so, the provider of rdt4266 (3 + 5 + 11).
static void cc_mixed_round_needed(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "rdv4266.map", "RDV4266 { global: *; };\n") &&
                       cc_compat_write(test, "rdstub4266.c", "int rdstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "rdvs4266.c", "int rdp4266(void) { return 0; } int rds4266(void) { return 0; } int rdt4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "rdmark4266.c", "int rdmark4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "rdr4266.c", "extern int rdp4266(void); extern int rds4266(void); extern int rdt4266(void); int rdr4266(void) { return rdp4266() + rds4266() + rdt4266(); }\n") &&
                       cc_compat_write(test, "rdp4266.c", "int rdp4266(void) { return 3; } int rdfp4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "rdx14266.c", "int rds4266(void) { return 5; } int rdfx4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "rdy14266.c", "int rds4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "rdx24266.c", "extern int rdt4266(void); int rdfx24266(void) { return rdt4266(); }\n") &&
                       cc_compat_write(test, "rdy24266.c", "int rdt4266(void) { return 11; }\n") &&
                       cc_compat_write(test, "rda4266.c", "int rds4266(void) { return 13; } int rdt4266(void) { return 17; }\n") &&
                       cc_compat_write(test, "rdmain4266.c",
                                       "extern int rdr4266(void); extern int rdfp4266(void); extern int rdfx4266(void); int main(void) { return rdr4266() + rdfp4266() + rdfx4266() != 19; }\n");
    cc_compat_expect(test, files, "write libraries one of which the program needs and the needed list names");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdx4266.so.1", "rdstub4266.c", "-o", "librdxstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdvstub4266.so", "-Wl,--version-script,rdv4266.map", "rdvs4266.c", "-o", "librdvr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdvstub4266.so", "-Wl,--version-script,rdv4266.map", "rdmark4266.c", "-o", "librdvstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdr4266.so", "rdr4266.c", "-Wl,--no-as-needed", "./librdvr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "librdr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdp4266.so", "-Wl,--version-script,rdv4266.map", "rdp4266.c", "-Wl,--no-as-needed", "./librdxstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "librdp4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdx4266.so.1", "-Wl,--version-script,rdv4266.map", "rdx14266.c", "-o", "librdx14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdx4266.so.1", "-Wl,--version-script,rdv4266.map", "rdx14266.c", "-o", "librdx4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdy4266.so.1", "-Wl,--version-script,rdv4266.map", "rdy14266.c", "-o", "librdy14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdx4266.so.1", "rdx24266.c", "-o", "librdx24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdy4266.so.1", "-Wl,--version-script,rdv4266.map", "rdy24266.c", "-o", "librdy24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librdy4266.so.1", "-Wl,--version-script,rdv4266.map", "rdy24266.c", "-o", "librdy4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librda4266.so", "-Wl,--version-script,rdv4266.map", "rda4266.c", "-o", "librda4266.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library one of which the program needs and the needed list names");
        cc_compat_release(&oracle);
    }
    const char* const line[] = { "rdmain4266.c", "-Wl,--as-needed", "./librdr4266.so", "./librdp4266.so", "./librdx14266.so", "./librdy14266.so", "./librdx24266.so", "./librdy24266.so",
                                 "./librda4266.so", "./librdvstub4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a listed library the program needs in the round isn't passed over for a library's reference", line, NULL, true);
    const bool needed = cc_mixed_library_needed_count(test, "[librdy4266.so.1]") == 1 && cc_mixed_library_needed_count(test, "[librda4266.so]") == 0;
    cc_compat_expect(test, needed, "the reference goes to the library the program needs, and the later one of its other name is needed");
}

// GNU ld's needed list comes to name the first exporter of a library's reference again and again, and each time the
// reference goes to the next one (#4194): seven libraries' bfx4266 moves from libbfe04266.so to libbfe34266.so as
// each libbfp<i>4266.so, needed in turn, lists its name, then to libbfa4266.so; still, libbfd4266.so's bfy4266 moves
// past libbff4266.so, which libbfq4266.so's list names, to libbfb4266.so (1 + 7 * (50 + 14)).
static void cc_mixed_refollowed_choices(CCCompatibilityTest* test)
{
    bool files = cc_compat_write(test, "bfv4266.map", "BFV4266 { global: *; };\n") &&
                 cc_compat_write(test, "bfstub4266.c", "int bfstub4266(void) { return 0; }\n") &&
                 cc_compat_write(test, "bfmark4266.c", "int bfmark4266(void) { return 0; }\n") &&
                 cc_compat_write(test, "bfvs4266.c",
                                 "int bfx4266(void) { return 0; } int bfy4266(void) { return 0; } int bfd4266(void) { return 0; } int bfq4266(void) { return 0; }\n"
                                 "int bfp04266(void) { return 0; } int bfp14266(void) { return 0; } int bfp24266(void) { return 0; } int bfp34266(void) { return 0; }\n") &&
                 cc_compat_write(test, "bfd4266.c", "extern int bfy4266(void); extern int bfq4266(void); int bfd4266(void) { return bfy4266() + bfq4266(); }\n") &&
                 cc_compat_write(test, "bfq4266.c", "int bfq4266(void) { return 3; }\n") &&
                 cc_compat_write(test, "bff4266.c", "int bfy4266(void) { return 5; }\n") &&
                 cc_compat_write(test, "bfa4266.c", "int bfx4266(void) { return 50; } int bfa4266(void) { return 1; }\n") &&
                 cc_compat_write(test, "bfb4266.c", "int bfy4266(void) { return 7; }\n") &&
                 cc_compat_write(test, "bfn4266.c", "int bfn4266(void) { return 1; }\n");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfvstub4266.so", "-Wl,--version-script,bfv4266.map", "bfmark4266.c", "-o", "libbfvstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfvstub4266.so", "-Wl,--version-script,bfv4266.map", "bfvs4266.c", "-o", "libbfvr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfgf4266.so.1", "bfstub4266.c", "-o", "libbfgfstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfd4266.so", "-Wl,--version-script,bfv4266.map", "bfd4266.c", "-Wl,--no-as-needed", "./libbfvr4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libbfd4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfq4266.so", "-Wl,--version-script,bfv4266.map", "bfq4266.c", "-Wl,--no-as-needed", "./libbfgfstub4266.so",
          "-Wl,-rpath,$ORIGIN", "-o", "libbfq4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfgf4266.so.1", "-Wl,--version-script,bfv4266.map", "bff4266.c", "-o", "libbff4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfa4266.so", "-Wl,--version-script,bfv4266.map", "bfa4266.c", "-o", "libbfa4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfb4266.so", "-Wl,--version-script,bfv4266.map", "bfb4266.c", "-o", "libbfb4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfgf4266.so.1", "-Wl,--version-script,bfv4266.map", "bfn4266.c", "-o", "libbfn4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libbfgf4266.so.1", "-Wl,--version-script,bfv4266.map", "bfn4266.c", "-o", "libbfgf4266.so.1", NULL },
    };
    for (uint32_t i = 0; files && i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        files = oracle.status == 0;
        cc_compat_release(&oracle);
    }
    // The program and its referrers, libbfc<c>4266.so, and the chain: libbfp<i>4266.so, which lists the name of
    // libbfe<i>4266.so and libbfz<i>4266.so, libbfg<i>4266.so.1, and refers to the next one's name, the last to bfd4266.
    char paths[7][32];
    char outputs[7][32];
    char chain[4][2][32];
    const char* line[40] = { "bfmain4266.c", "-Wl,--as-needed" };
    uint32_t count = 2;
    for (uint32_t c = 0; files && c < 7; c += 1)
    {
        char source[128];
        char soname[48];
        snprintf(paths[c], sizeof(paths[c]), "bfc%u4266.c", c);
        snprintf(outputs[c], sizeof(outputs[c]), "libbfc%u4266.so", c);
        snprintf(soname, sizeof(soname), "-Wl,-soname,%s", outputs[c]);
        snprintf(source, sizeof(source), "extern int bfx4266(void); extern int bfp04266(void); int bfc%u4266(void) { return bfx4266() + bfp04266(); }\n", c);
        const char* const referrer[] = { "-shared", "-fPIC", "-nostdlib", soname, paths[c], "-Wl,--no-as-needed", "./libbfvr4266.so", "-Wl,-rpath,$ORIGIN", "-o", outputs[c], NULL };
        files = cc_compat_write(test, paths[c], source);
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, referrer);
        files = files && oracle.status == 0;
        cc_compat_release(&oracle);
        line[count] = outputs[c];
        count += 1;
    }
    for (uint32_t i = 0; files && i < 4; i += 1)
    {
        char name[32];
        char stub[32];
        char needed[48];
        char next[16];
        char lister[48];
        char lister_output[32];
        char exporter_output[32];
        char exporter[48];
        char twin[48];
        char lister_source[32];
        char exporter_source[32];
        char twin_source[32];
        char source[128];
        snprintf(name, sizeof(name), "-Wl,-soname,libbfg%u4266.so.1", i);
        snprintf(stub, sizeof(stub), "libbfg%ustub4266.so", i);
        snprintf(needed, sizeof(needed), "./%s", stub);
        if (i + 1 < 4)
        {
            snprintf(next, sizeof(next), "bfp%u4266", i + 1);
        }
        else
        {
            snprintf(next, sizeof(next), "bfd4266");
        }
        snprintf(lister, sizeof(lister), "-Wl,-soname,libbfp%u4266.so", i);
        snprintf(lister_output, sizeof(lister_output), "libbfp%u4266.so", i);
        snprintf(exporter_output, sizeof(exporter_output), "libbfe%u4266.so", i);
        snprintf(chain[i][0], sizeof(chain[i][0]), "./%s", lister_output);
        snprintf(chain[i][1], sizeof(chain[i][1]), "./%s", exporter_output);
        snprintf(exporter, sizeof(exporter), "libbfg%u4266.so.1", i);
        snprintf(twin, sizeof(twin), "libbfz%u4266.so", i);
        snprintf(lister_source, sizeof(lister_source), "bfp%u4266.c", i);
        snprintf(exporter_source, sizeof(exporter_source), "bfe%u4266.c", i);
        snprintf(twin_source, sizeof(twin_source), "bfz%u4266.c", i);
        snprintf(source, sizeof(source), "extern int %s(void); int bfp%u4266(void) { return 1 + %s(); }\n", next, i, next);
        files = cc_compat_write(test, lister_source, source);
        snprintf(source, sizeof(source), "int bfx4266(void) { return %u; }\n", 10 + i);
        files = files && cc_compat_write(test, exporter_source, source);
        snprintf(source, sizeof(source), "int bfz%u4266(void) { return 1; }\n", i);
        files = files && cc_compat_write(test, twin_source, source);
        const char* const builds[][16] = {
            { "-shared", "-fPIC", "-nostdlib", name, "bfstub4266.c", "-o", stub, NULL },
            { "-shared", "-fPIC", "-nostdlib", lister, "-Wl,--version-script,bfv4266.map", lister_source, "-Wl,--no-as-needed", needed, "./libbfvr4266.so", "-Wl,-rpath,$ORIGIN", "-o",
              lister_output, NULL },
            { "-shared", "-fPIC", "-nostdlib", name, "-Wl,--version-script,bfv4266.map", exporter_source, "-o", exporter_output, NULL },
            { "-shared", "-fPIC", "-nostdlib", name, "-Wl,--version-script,bfv4266.map", exporter_source, "-o", exporter, NULL },
            { "-shared", "-fPIC", "-nostdlib", name, "-Wl,--version-script,bfv4266.map", twin_source, "-o", twin, NULL },
        };
        for (uint32_t b = 0; files && b < sizeof(builds) / sizeof(builds[0]); b += 1)
        {
            CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, builds[b]);
            files = oracle.status == 0;
            cc_compat_release(&oracle);
        }
        line[count] = chain[i][0];
        line[count + 1] = chain[i][1];
        count += 2;
    }
    files = files && cc_compat_write(test, "bfmain4266.c",
                                     "extern int bfa4266(void); extern int bfc04266(void); extern int bfc14266(void); extern int bfc24266(void); extern int bfc34266(void);\n"
                                     "extern int bfc44266(void); extern int bfc54266(void); extern int bfc64266(void);\n"
                                     "int main(void) { return bfa4266() + bfc04266() + bfc14266() + bfc24266() + bfc34266() + bfc44266() + bfc54266() + bfc64266() != 449; }\n");
    cc_compat_expect(test, files, "write and build libraries whose choices the needed list moves again and again");
    const char* const rest[] = { "./libbfd4266.so", "./libbfq4266.so", "./libbff4266.so", "./libbfa4266.so", "./libbfb4266.so", "./libbfz04266.so", "./libbfz14266.so",
                                 "./libbfz24266.so", "./libbfz34266.so", "-Wl,--no-as-needed", "./libbfn4266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    for (uint32_t r = 0; rest[r] != NULL; r += 1)
    {
        line[count] = rest[r];
        count += 1;
    }
    cc_mixed_command(test, "a later choice still moves after many choices moved before it", line, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libbfb4266.so]") == 1, "the later reference goes past the name the list came to name");
}

// A library after the referrer that GNU ld's needed list names, and that no later library passes for, is the
// reference's provider while the list names it (#4194): libfbr4266.so's fbx4266 goes to libfbm4266.so, which
// libfbq4266.so's list names; once the round needs libfbx14266.so for the archive member's fbxf4266, libfbp04266.so's
// fby4266 goes there, libfbq4266.so is no longer placed, and libfbm4266.so is needed for fbx4266. GNU ld never needs
// libfbn14266.so, which libfbm4266.so lists, nor libfbt4266.so, and never loads libfbh4266.a's member, whose fbx4266
// would interpose (2 + 3 + 7 + 0).
static void cc_mixed_passed_fallback(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "fbv4266.map", "FBV4266 { global: *; };\n") &&
                       cc_compat_write(test, "fbstub4266.c", "int fbstub4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "fbmark4266.c",
                                       "int fbmark4266(void) { return 0; } int fbg4266(void) { return 0; } int fbw4266(void) { return 0; } int fbx4266(void) { return 0; }\n"
                                       "int fby4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "fbvs4266.c", "int fbg4266(void) { return 0; } int fbw4266(void) { return 0; } int fbx4266(void) { return 0; } int fby4266(void) { return 0; }\n") &&
                       cc_compat_write(test, "fbp04266.c", "extern int fby4266(void); int fbfp04266(void) { return fby4266(); }\n") &&
                       cc_compat_write(test, "fbr4266.c", "extern int fbx4266(void); int fbfr4266(void) { return fbx4266(); }\n") &&
                       cc_compat_write(test, "fbk4266.c", "int fbkk4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "fbx4266.c", "int fbxf4266(void) { return 1; } int fby4266(void) { return 3; }\n") &&
                       cc_compat_write(test, "fbq4266.c", "int fby4266(void) { return 5; }\n") &&
                       cc_compat_write(test, "fbq24266.c", "int fbqq4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "fbm4266.c", "int fbx4266(void) { return 7; }\n") &&
                       cc_compat_write(test, "fbd24266.c", "int fbdd4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "fbn4266.c", "extern int fbg4266(void); int fbw4266(void) { return 11; } int fbfn4266(void) { return fbg4266(); }\n") &&
                       cc_compat_write(test, "fbn24266.c", "int fbnn4266(void) { return 1; }\n") &&
                       cc_compat_write(test, "fbs4266.c", "extern int fbw4266(void); int fbfs4266(void) { return fbw4266(); }\n") &&
                       cc_compat_write(test, "fbt4266.c", "extern int fbh4266(void); int fbg4266(void) { return 13; } int fbft4266(void) { return fbh4266(); }\n") &&
                       cc_compat_write(test, "fbx24266.c", "int fbx24266(void) { return 1; }\n") &&
                       cc_compat_write(test, "fbc04266.c", "extern int fbxf4266(void); int fbc04266(void) { return 1 + fbxf4266(); }\n") &&
                       cc_compat_write(test, "fbh04266.c", "int fbh4266(void) { return 2; } int fbhh4266(void) { return 1; } int fbx4266(void) { return 40; }\n") &&
                       cc_compat_write(test, "fbmain4266.c",
                                       "extern int fbc04266(void); extern int fbfp04266(void); extern int fbfr4266(void); extern int fbfs4266(void);\n"
                                       "int main(void) { return fbc04266() + fbfp04266() + fbfr4266() + fbfs4266() != 12; }\n");
    cc_compat_expect(test, files, "write libraries whose listed namesake no later library passes for");
    const char* const libraries[][16] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbx4266.so.1", "fbstub4266.c", "-o", "libfbxstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbd4266.so.1", "fbstub4266.c", "-o", "libfbdstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbn4266.so.1", "fbstub4266.c", "-o", "libfbnstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbvstub4266.so", "-Wl,--version-script,fbv4266.map", "fbmark4266.c", "-o", "libfbvstub4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbvstub4266.so", "-Wl,--version-script,fbv4266.map", "fbvs4266.c", "-o", "libfbvr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbp04266.so", "fbp04266.c", "-Wl,--no-as-needed", "./libfbvr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libfbp04266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbr4266.so", "fbr4266.c", "-Wl,--no-as-needed", "./libfbvr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libfbr4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbk4266.so", "-Wl,--version-script,fbv4266.map", "fbk4266.c", "-Wl,--no-as-needed", "./libfbxstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbk4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbx4266.so.1", "-Wl,--version-script,fbv4266.map", "fbx4266.c", "-o", "libfbx14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbx4266.so.1", "-Wl,--version-script,fbv4266.map", "fbx4266.c", "-o", "libfbx4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbq4266.so", "-Wl,--version-script,fbv4266.map", "fbq4266.c", "-Wl,--no-as-needed", "./libfbdstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbq4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbq4266.so", "-Wl,--version-script,fbv4266.map", "fbq24266.c", "-o", "libfbq24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbd4266.so.1", "-Wl,--version-script,fbv4266.map", "fbm4266.c", "-Wl,--no-as-needed", "./libfbnstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbm4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbd4266.so.1", "-Wl,--version-script,fbv4266.map", "fbm4266.c", "-Wl,--no-as-needed", "./libfbnstub4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbd4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbd4266.so.1", "-Wl,--version-script,fbv4266.map", "fbd24266.c", "-o", "libfbd24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbn4266.so.1", "-Wl,--version-script,fbv4266.map", "fbn4266.c", "-Wl,--no-as-needed", "./libfbvr4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbn14266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbn4266.so.1", "-Wl,--version-script,fbv4266.map", "fbn4266.c", "-Wl,--no-as-needed", "./libfbvr4266.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libfbn4266.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbn4266.so.1", "-Wl,--version-script,fbv4266.map", "fbn24266.c", "-o", "libfbn24266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbs4266.so", "fbs4266.c", "-Wl,--no-as-needed", "./libfbvr4266.so", "-Wl,-rpath,$ORIGIN", "-o", "libfbs4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbt4266.so", "-Wl,--version-script,fbv4266.map", "fbt4266.c", "-o", "libfbt4266.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libfbx4266.so.1", "-Wl,--version-script,fbv4266.map", "fbx24266.c", "-o", "libfbx24266.so", NULL },
        { "-c", "-fPIC", "fbc04266.c", "-o", "fbc04266.o", NULL },
        { "-c", "-fPIC", "fbh04266.c", "-o", "fbh04266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, libraries[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces a library whose listed namesake no later library passes for");
        cc_compat_release(&oracle);
    }
    const char* const archives[][8] = {
        { "rcs", "libfbc4266.a", "fbc04266.o", NULL },
        { "rcs", "libfbh4266.a", "fbh04266.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archived.status == 0, "create an archive for a library whose listed namesake no later library passes for");
        cc_compat_release(&archived);
    }
    const char* const line[] = { "fbmain4266.c", "libfbc4266.a", "-Wl,--no-as-needed", "./libfbp04266.so", "./libfbr4266.so", "./libfbk4266.so", "-Wl,--as-needed", "./libfbx14266.so",
                                 "./libfbq4266.so", "./libfbq24266.so", "./libfbm4266.so", "./libfbd24266.so", "./libfbn14266.so", "./libfbn24266.so", "-Wl,--no-as-needed",
                                 "./libfbs4266.so", "-Wl,--as-needed", "./libfbt4266.so", "libfbh4266.a", "./libfbx24266.so", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL };
    cc_mixed_command(test, "a reference keeps a listed namesake no later library passes for", line, NULL, true);
    cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libfbd4266.so.1]") == 1, "the listed namesake is needed once the list no longer names it");
}

// The DT_NEEDED entries of `program`, as readelf -d prints them, one line each, into `out` (`capacity` bytes, cut short
// past it): false if readelf fails.
static bool cc_mixed_needed_lines(CCCompatibilityTest* test, const char* program, char* out, uint64_t capacity)
{
    const char* const dynamic[] = { "-d", program, NULL };
    CCCompatibilityRun read = cc_compat_run(test, "readelf", NULL, dynamic);
    uint64_t length = 0;
    out[0] = 0;
    for (const char* line = read.status == 0 ? read.output : NULL; line != NULL && *line != 0;)
    {
        const char* end = strchr(line, '\n');
        const uint64_t size = end != NULL ? (uint64_t)(end - line) + 1 : strlen(line);
        if (memmem(line, size, "(NEEDED)", 8) != NULL && length + size < capacity)
        {
            memcpy(out + length, line, size);
            length += size;
            out[length] = 0;
        }
        line = end != NULL ? end + 1 : NULL;
    }
    const bool result = read.status == 0;
    cc_compat_release(&read);
    return result;
}

// Runs ./program and ./gnu-program, which buster and GNU ld linked: both end with one status (a loader's failure, 127,
// included).
static void cc_mixed_runs_agree(CCCompatibilityTest* test, const char* name)
{
    const char* const none[] = { NULL };
    CCCompatibilityRun ours = cc_compat_run(test, "./program", NULL, none);
    CCCompatibilityRun theirs = cc_compat_run(test, "./gnu-program", NULL, none);
    cc_compat_expect(test, ours.status == theirs.status, name);
    if (ours.status != theirs.status)
    {
        fprintf(stderr, "  buster's program ended with %d, GNU ld's with %d: %s%s\n", ours.status, theirs.status, ours.errors != NULL ? ours.errors : "",
                theirs.errors != NULL ? theirs.errors : "");
    }
    cc_compat_release(&ours);
    cc_compat_release(&theirs);
}

// GNU ld 2.42, through clang -fuse-ld=bfd, as the oracle (#4325): links `arguments` (a NULL-terminated driver line, at
// most 40 entries) into ./program with buster and into ./gnu-program with GNU ld. Both must link or both refuse; where
// both link, both programs need the same libraries, in order, and both runs end alike. `refusal`, where not NULL, is
// what buster's refusal must say. Returns whether both linked.
static bool cc_mixed_against_gnu(CCCompatibilityTest* test, const char* name, const char* const* arguments, const char* refusal)
{
    const char* ours[48];
    const char* theirs[48];
    uint32_t count = 0;
    theirs[0] = "-fuse-ld=bfd";
    while (arguments[count] != NULL && count < 40)
    {
        ours[count] = arguments[count];
        theirs[count + 1] = arguments[count];
        count += 1;
    }
    ours[count] = "-o";
    ours[count + 1] = "program";
    ours[count + 2] = NULL;
    theirs[count + 1] = "-o";
    theirs[count + 2] = "gnu-program";
    theirs[count + 3] = NULL;
    CCCompatibilityRun mine = cc_compat_run(test, test->compiler, NULL, ours);
    CCCompatibilityRun gnu = cc_compat_run(test, test->clang, NULL, theirs);
    const bool agree = (mine.status == 0) == (gnu.status == 0);
    const bool said = refusal == NULL || mine.status == 0 || (mine.errors != NULL && strstr(mine.errors, refusal) != NULL);
    cc_compat_expect(test, agree && said, name);
    if (!agree || !said)
    {
        fprintf(stderr, "  buster: status %d: %s\n  GNU ld: status %d: %s\n", mine.status, mine.errors != NULL ? mine.errors : "", gnu.status,
                gnu.errors != NULL ? gnu.errors : "");
    }
    const bool linked = agree && mine.status == 0;
    if (linked)
    {
        char needed_ours[2048];
        char needed_theirs[2048];
        const bool read = cc_mixed_needed_lines(test, "program", needed_ours, sizeof(needed_ours)) &&
                          cc_mixed_needed_lines(test, "gnu-program", needed_theirs, sizeof(needed_theirs));
        const bool same = read && strcmp(needed_ours, needed_theirs) == 0;
        cc_compat_expect(test, same, "buster's program needs the libraries GNU ld's does, in its order");
        if (!same)
        {
            fprintf(stderr, "  %s: buster's DT_NEEDED:\n%s  GNU ld's:\n%s", name, needed_ours, needed_theirs);
        }
        cc_mixed_runs_agree(test, name);
    }
    cc_compat_release(&mine);
    cc_compat_release(&gnu);
    return linked;
}

// Builds each NULL-terminated clang command of `commands` (`count` of them, at most 20 entries each).
static void cc_mixed_build(CCCompatibilityTest* test, const char* const (*commands)[20], uint32_t count, const char* description)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        CCCompatibilityRun built = cc_compat_run(test, test->clang, NULL, commands[i]);
        cc_compat_expect(test, built.status == 0, description);
        if (built.status != 0)
        {
            fprintf(stderr, "  %s: %s\n", commands[i][commands[i][1] != NULL ? 1 : 0], built.errors != NULL ? built.errors : "");
        }
        cc_compat_release(&built);
    }
}

// #4325's first case: a provider that one pass of foreign_retain_providers retains, decided before the references of a
// library retained in the same pass are followed. libpa4325.so, which the first pass retains for libra4325.so's pa4325,
// lists libxa4325.so.1, so GNU ld passes over libxa14325.so for sa4325 and needs libma4325.so; that one's reference
// retains libpb4325.so, which lists libya4325.so.1, so GNU ld passes over libya14325.so too and needs libaa4325.so for
// ua4325 (8 + 16 + 3 + 1 = 28), with either file as libya4325.so.1. Every library's references are versioned.
static void cc_mixed_pass_followed(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "va4325.map", "VA4325 { global: *; };\n") &&
                       cc_compat_write(test, "stuba4325.c", "int sa4325(void) { return 0; } int ua4325(void) { return 0; } int pa4325(void) { return 0; } int pb4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "marka4325.c", "int marka4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "ra4325.c", "extern int sa4325(void), ua4325(void), pa4325(void); int ra4325(void) { return sa4325() + ua4325() + pa4325(); }\n") &&
                       cc_compat_write(test, "pa4325.c", "int pa4325(void) { return 1; }\n") &&
                       cc_compat_write(test, "xa14325.c", "int sa4325(void) { return 2; }\n") &&
                       cc_compat_write(test, "xa24325.c", "int xa24325(void) { return 4; }\n") &&
                       cc_compat_write(test, "ma4325.c", "extern int pb4325(void); int sa4325(void) { return 8 + pb4325(); }\n") &&
                       cc_compat_write(test, "pb4325.c", "int pb4325(void) { return 16; }\n") &&
                       cc_compat_write(test, "ya14325.c", "int ua4325(void) { return 32; }\n") &&
                       cc_compat_write(test, "ya24325.c", "int ya24325(void) { return 64; }\n") &&
                       cc_compat_write(test, "aa4325.c", "int ua4325(void) { return 3; }\n") &&
                       cc_compat_write(test, "maina4325.c", "extern int ra4325(void); int main(void) { return ra4325(); }\n");
    cc_compat_expect(test, files, "write the libraries of a provider decided before a later referrer");
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libsa4325.so", "stuba4325.c", "-o", "libsra4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libsa4325.so", "marka4325.c", "-o", "libsa4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libra4325.so", "ra4325.c", "-Wl,--no-as-needed", "./libsra4325.so", "-Wl,-rpath,$ORIGIN", "-o",
          "libra4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libxa4325.so.1", "xa14325.c", "-o", "libxa14325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libxa4325.so.1", "xa24325.c", "-o", "libxa24325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libxa4325.so.1", "xa14325.c", "-o", "libxa4325.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libya4325.so.1", "ya14325.c", "-o", "libya14325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libya4325.so.1", "ya24325.c", "-o", "libya24325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libpa4325.so", "pa4325.c", "-Wl,--no-as-needed", "./libxa14325.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libpa4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libpb4325.so", "pb4325.c", "-Wl,--no-as-needed", "./libya14325.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libpb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libma4325.so", "ma4325.c", "-Wl,--no-as-needed", "./libsra4325.so", "-Wl,-rpath,$ORIGIN",
          "-o", "libma4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libaa4325.so", "aa4325.c", "-o", "libaa4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libya4325.so.1", "ya14325.c", "-o", "libya4325.so.1", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library of a provider decided before a later referrer");
    const char* const line[] = { "maina4325.c", "-Wl,--as-needed", "./libra4325.so", "./libpa4325.so", "./libxa14325.so", "./libxa24325.so", "./libma4325.so", "./libpb4325.so",
                                 "./libya14325.so", "./libya24325.so", "./libaa4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    if (cc_mixed_against_gnu(test, "a provider is decided after a later referrer of its pass is followed, as GNU ld links it", line, NULL))
    {
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libaa4325.so]") == 1 && cc_mixed_library_needed_count(test, "[libya4325.so.1]") == 0,
                         "the reference goes past the namesake a later referrer's provider lists");
        static const char* const other[][20] = {
            { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,va4325.map", "-Wl,-soname,libya4325.so.1", "ya24325.c", "-o", "libya4325.so.1", NULL },
        };
        cc_mixed_build(test, other, 1, "Clang produces the other file of libya4325.so.1");
        cc_mixed_runs_agree(test, "with the other file of the name, both programs run alike");
    }
}

// #4325's second case: a provider only the unversioned providers' pass needs. librb4325.so's unversioned pb4325 needs
// libpc4325.so, which lists libxb4325.so.1, so GNU ld passes over libxb14325.so for its versioned sb4325 and needs
// libsb4325.so (8 + 1 = 9), with either file as libxb4325.so.1.
static void cc_mixed_unversioned_lister(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "vb4325.map", "VB4325 { global: *; };\n") &&
                       cc_compat_write(test, "vstubb4325.c", "int sb4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "ustubb4325.c", "int pb4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "markb4325.c", "int markb4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "rb4325.c", "extern int sb4325(void), pb4325(void); int rb4325(void) { return sb4325() + pb4325(); }\n") &&
                       cc_compat_write(test, "pc4325.c", "int pb4325(void) { return 1; }\n") &&
                       cc_compat_write(test, "xb14325.c", "int sb4325(void) { return 2; }\n") &&
                       cc_compat_write(test, "xb24325.c", "int xb24325(void) { return 4; }\n") &&
                       cc_compat_write(test, "sb4325.c", "int sb4325(void) { return 8; }\n") &&
                       cc_compat_write(test, "mainb4325.c", "extern int rb4325(void); int main(void) { return rb4325(); }\n");
    cc_compat_expect(test, files, "write the libraries of a provider only the unversioned pass needs");
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libvb4325.so", "vstubb4325.c", "-o", "libvrb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libvb4325.so", "markb4325.c", "-o", "libvb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libub4325.so", "ustubb4325.c", "-o", "liburb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libub4325.so", "markb4325.c", "-o", "libub4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librb4325.so", "rb4325.c", "-Wl,--no-as-needed", "./libvrb4325.so", "./liburb4325.so", "-Wl,-rpath,$ORIGIN", "-o",
          "librb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libxb4325.so.1", "xb14325.c", "-o", "libxb14325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libxb4325.so.1", "xb24325.c", "-o", "libxb24325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpc4325.so", "pc4325.c", "-Wl,--no-as-needed", "./libxb14325.so", "-Wl,-rpath,$ORIGIN", "-o", "libpc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libsb4325.so", "sb4325.c", "-o", "libsb4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libxb4325.so.1", "xb14325.c", "-o", "libxb4325.so.1", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library of a provider only the unversioned pass needs");
    const char* const line[] = { "mainb4325.c", "-Wl,--as-needed", "./librb4325.so", "./libpc4325.so", "./libxb14325.so", "./libxb24325.so", "./libsb4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    if (cc_mixed_against_gnu(test, "an unversioned reference's provider lists its names for the versioned ones, as GNU ld links it", line, NULL))
    {
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsb4325.so]") == 1 && cc_mixed_library_needed_count(test, "[libxb4325.so.1]") == 0,
                         "the versioned reference goes past the namesake the unversioned one's provider lists");
        static const char* const other[][20] = {
            { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vb4325.map", "-Wl,-soname,libxb4325.so.1", "xb24325.c", "-o", "libxb4325.so.1", NULL },
        };
        cc_mixed_build(test, other, 1, "Clang produces the other file of libxb4325.so.1");
        cc_mixed_runs_agree(test, "with the other file of the name, both programs run alike");
    }
}

// #4325's third case: a library needed in a later round for a regular reference lists a name whose library an earlier
// round retained for a library's versioned reference. librc4325.so's sc4325 chose libxc14325.so in the first round;
// libzc4325.so, which lists libxc4325.so.1, is needed only for the reference of libac4325.a's member, which loads for
// liblc4325.so's late references (an --as-needed library's), or for the program's own. GNU ld passes over libxc14325.so,
// whose own reference nothing defines, and needs libsc4325.so (16 + 2 + 1 = 19; 18 without liblc4325.so).
static void cc_mixed_late_lister(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "vc4325.map", "VC4325 { global: *; };\n") &&
                       cc_compat_write(test, "stubc4325.c", "int sc4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "markc4325.c", "int markc4325(void) { return 0; }\n") &&
                       cc_compat_write(test, "rc4325.c", "extern int sc4325(void); int rc4325(void) { return sc4325(); }\n") &&
                       cc_compat_write(test, "lc4325.c", "extern int mc4325(void); int lc4325(void) { return 1 + mc4325(); }\n") &&
                       cc_compat_write(test, "amc4325.c", "extern int zc4325(void); int mc4325(void) { return zc4325(); }\n") &&
                       cc_compat_write(test, "zc4325.c", "int zc4325(void) { return 2; }\n") &&
                       cc_compat_write(test, "xc14325.c", "extern int nowherec4325(void); int sc4325(void) { return 4 + nowherec4325(); }\n") &&
                       cc_compat_write(test, "xc24325.c", "int xc24325(void) { return 8; }\n") &&
                       cc_compat_write(test, "sc4325.c", "int sc4325(void) { return 16; }\n") &&
                       cc_compat_write(test, "mainc4325.c", "extern int rc4325(void), lc4325(void); int main(void) { return rc4325() + lc4325(); }\n") &&
                       cc_compat_write(test, "maind4325.c", "extern int rc4325(void), mc4325(void); int main(void) { return rc4325() + mc4325(); }\n");
    cc_compat_expect(test, files, "write the libraries of a lister a later round needs");
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libsrc4325.so", "stubc4325.c", "-o", "libsrrc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libsrc4325.so", "markc4325.c", "-o", "libsrc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librc4325.so", "rc4325.c", "-Wl,--no-as-needed", "./libsrrc4325.so", "-Wl,-rpath,$ORIGIN", "-o", "librc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,liblc4325.so", "lc4325.c", "-o", "liblc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libxc4325.so.1", "xc14325.c", "-o", "libxc14325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libxc4325.so.1", "xc24325.c", "-o", "libxc24325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libzc4325.so", "zc4325.c", "-Wl,--no-as-needed", "./libxc24325.so", "-Wl,-rpath,$ORIGIN", "-o", "libzc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libsc4325.so", "sc4325.c", "-o", "libsc4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,--version-script,vc4325.map", "-Wl,-soname,libxc4325.so.1", "xc24325.c", "-o", "libxc4325.so.1", NULL },
        { "-c", "-fPIC", "amc4325.c", "-o", "amc4325.o", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library of a lister a later round needs");
    const char* const archive[] = { "rcs", "libac4325.a", "amc4325.o", NULL };
    CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archive);
    cc_compat_expect(test, archived.status == 0, "create the archive whose member needs the lister");
    cc_compat_release(&archived);
    const char* const late[] = { "mainc4325.c", "-Wl,--as-needed", "./librc4325.so", "./liblc4325.so", "libac4325.a", "./libzc4325.so", "./libxc24325.so", "./libxc14325.so",
                                 "./libsc4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "an --as-needed library's late references need a lister, as GNU ld links it", late, NULL);
    const char* const member[] = { "maind4325.c", "-Wl,--as-needed", "./librc4325.so", "libac4325.a", "./libzc4325.so", "./libxc24325.so", "./libxc14325.so", "./libsc4325.so",
                                   "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "an archive member's regular reference needs a lister a round late, as GNU ld links it", member, NULL);
}

// #4325's fourth case: GNU ld's DT_NEEDED search. A library's reference that no library on the line exports is refused
// where its DT_NEEDED names a file the line hasn't, as GNU ld searches for and loads that file: one built with -lm that
// lists libm.so.6, which lacks the name; one that lists a file no search finds, of which GNU ld only warns; and one off
// the line that -rpath or the naming library's DT_RUNPATH, with $ORIGIN, finds: it provides the name, its own references
// are checked too, and the system's libm.so.6, found in GNU ld's directories, provides cos.
static void cc_mixed_needed_search(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "rd4325.c", "extern int qd4325(void); int rd4325(void) { return qd4325(); }\n") &&
                       cc_compat_write(test, "cd4325.c", "extern double cos(double); int cd4325(void) { return (int)cos(0.0) + 4; }\n") &&
                       cc_compat_write(test, "offd4325.c", "int qd4325(void) { return 5; }\n") &&
                       cc_compat_write(test, "offed4325.c", "extern int zzd4325(void); int qd4325(void) { return zzd4325(); }\n") &&
                       cc_compat_write(test, "maind4325r.c", "extern int rd4325(void); int main(void) { return rd4325(); }\n") &&
                       cc_compat_write(test, "maind4325c.c", "extern int cd4325(void); int main(void) { return cd4325(); }\n");
    cc_compat_expect(test, files, "write the libraries GNU ld's DT_NEEDED search loads");
    const char* const directories[][4] = {
        { "-p", "hiddend4325", NULL },
        { "-p", "hiddened4325", NULL },
    };
    for (uint32_t i = 0; i < 2; i += 1)
    {
        CCCompatibilityRun made = cc_compat_run(test, "mkdir", NULL, directories[i]);
        cc_compat_expect(test, made.status == 0, "make a directory off the line");
        cc_compat_release(&made);
    }
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-Wl,-soname,librmd4325.so", "rd4325.c", "-Wl,--no-as-needed", "-lm", "-o", "librmd4325.so", NULL },
        { "-shared", "-fPIC", "-Wl,-soname,libcd4325.so", "cd4325.c", "-Wl,--no-as-needed", "-lm", "-o", "libcd4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,liboffd4325.so", "offd4325.c", "-o", "hiddend4325/liboffd4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,liboffd4325.so", "offed4325.c", "-o", "hiddened4325/liboffd4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librnd4325.so", "rd4325.c", "-Wl,--no-as-needed", "./hiddend4325/liboffd4325.so", "-o", "librnd4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librod4325.so", "rd4325.c", "-Wl,--no-as-needed", "./hiddend4325/liboffd4325.so", "-Wl,-rpath,$ORIGIN/hiddend4325", "-o",
          "librod4325.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libred4325.so", "rd4325.c", "-Wl,--no-as-needed", "./hiddened4325/liboffd4325.so", "-Wl,-rpath,$ORIGIN/hiddened4325", "-o",
          "libred4325.so", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library GNU ld's DT_NEEDED search loads");
    const char* const libm[] = { "maind4325r.c", "./librmd4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a library built with -lm lists libm.so.6, which lacks its reference: refused, as GNU ld refuses it", libm, "undefined reference to 'qd4325'");
    const char* const cosine[] = { "maind4325c.c", "./libcd4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "libm.so.6, found off the line, provides a library's cos, as GNU ld links it", cosine, NULL);
    const char* const unfound[] = { "maind4325r.c", "./librnd4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a dependency no search finds provides nothing: refused, as GNU ld refuses it", unfound, "undefined reference to 'qd4325'");
    const char* const rpath[] = { "maind4325r.c", "./librnd4325.so", "-Wl,-rpath,$ORIGIN/hiddend4325", NULL };
    cc_mixed_against_gnu(test, "-rpath, with $ORIGIN, finds a dependency that provides the reference, as GNU ld links it", rpath, NULL);
    const char* const runpath[] = { "maind4325r.c", "./librod4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "the naming library's DT_RUNPATH finds a dependency that provides the reference, as GNU ld links it", runpath, NULL);
    const char* const own[] = { "maind4325r.c", "./libred4325.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a library the search loads has its own references checked: refused, as GNU ld refuses it", own, "undefined reference to 'zzd4325'");
}

// #4630: an archive member between a namesake GNU ld passes over and the next library that exports the name.
// librp4630.so's s4630 is unversioned and its DT_NEEDED lists libxp4630.so.1, so GNU ld passes over libxp14630.so (2)
// and loads libap4630.a's member, the name still undefined there (5), not libsp4630.so (9); a member that refers to a
// name nothing defines loads and is refused; with no later exporter the member loads too; and a regular reference
// needs the namesake, which defines the name before the archive (2 + 2).
static void cc_mixed_passed_member(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "rp4630.c", "extern int s4630(void); int gr4630(void) { return s4630(); }\n") &&
                       cc_compat_write(test, "xp14630.c", "int s4630(void) { return 2; }\n") &&
                       cc_compat_write(test, "xp24630.c", "int xp24630(void) { return 0; }\n") &&
                       cc_compat_write(test, "amp4630.c", "int s4630(void) { return 5; } int am4630(void) { return 0; }\n") &&
                       cc_compat_write(test, "aup4630.c", "extern int nowhere4630(void); int s4630(void) { return nowhere4630(); }\n") &&
                       cc_compat_write(test, "sp4630.c", "int s4630(void) { return 9; }\n") &&
                       cc_compat_write(test, "mainp4630.c", "extern int gr4630(void); int main(void) { return gr4630(); }\n") &&
                       cc_compat_write(test, "mainq4630.c", "extern int gr4630(void), s4630(void); int main(void) { return gr4630() + s4630(); }\n");
    cc_compat_expect(test, files, "write the libraries of a member past a passed namesake");
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libxp4630.so.1", "xp14630.c", "-o", "libxp14630.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libxp4630.so.1", "xp24630.c", "-o", "libxp24630.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libxp4630.so.1", "xp14630.c", "-o", "libxp4630.so.1", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,librp4630.so", "rp4630.c", "-Wl,--no-as-needed", "./libxp14630.so", "-Wl,-rpath,$ORIGIN", "-o", "librp4630.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libsp4630.so", "sp4630.c", "-o", "libsp4630.so", NULL },
        { "-c", "-fPIC", "amp4630.c", "-o", "amp4630.o", NULL },
        { "-c", "-fPIC", "aup4630.c", "-o", "aup4630.o", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library of a member past a passed namesake");
    static const char* const archives[][5] = {
        { "rcs", "libap4630.a", "amp4630.o", NULL },
        { "rcs", "libaup4630.a", "aup4630.o", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archived.status == 0, "create the archive past a passed namesake");
        cc_compat_release(&archived);
    }
    const char* const line[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libxp24630.so", "libap4630.a", "./libsp4630.so", "-Wl,-rpath,$ORIGIN",
                                 NULL };
    if (cc_mixed_against_gnu(test, "a member past a passed namesake loads for a library's reference, as GNU ld links it", line, NULL))
    {
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libsp4630.so]") == 0, "the later exporter isn't needed once the member defines the name");
    }
    const char* const refused[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libxp24630.so", "libaup4630.a", "./libsp4630.so", "-Wl,-rpath,$ORIGIN",
                                    NULL };
    cc_mixed_against_gnu(test, "a member past a passed namesake loads and its undefined reference is refused, as GNU ld refuses it", refused, "nowhere4630");
    const char* const last[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libxp24630.so", "libap4630.a", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a member past a passed namesake with no later exporter loads, as GNU ld links it", last, NULL);
    const char* const between[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "libap4630.a", "./libxp24630.so", "./libsp4630.so", "-Wl,-rpath,$ORIGIN",
                                    NULL };
    cc_mixed_against_gnu(test, "a member between two namesakes loads past the passed one, as GNU ld links it", between, NULL);
    const char* const regular[] = { "mainq4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libxp24630.so", "libap4630.a", "./libsp4630.so", "-Wl,-rpath,$ORIGIN",
                                    NULL };
    cc_mixed_against_gnu(test, "a regular reference needs the namesake before the member, as GNU ld links it", regular, NULL);
}

// #4652: GNU ld's needed list passes over a library whose soname no other library on the line has, too: librp4630.so
// lists libxp4630.so.1, so for its s4630 GNU ld passes over libxp14630.so, the only library of that name, and needs
// libsp4630.so (9), or loads libap4630.a's member (5); with neither after it, it takes libxp14630.so's file through
// librp4630.so's DT_NEEDED entry (2), needing no more. cc_mixed_passed_member's fixtures.
static void cc_mixed_unique_listed(CCCompatibilityTest* test)
{
    const char* const later[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libsp4630.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a listed library of a soname of its own is passed over for a later exporter, as GNU ld links it", later, NULL);
    const char* const member[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "libap4630.a", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a listed library of a soname of its own is passed over for a member, as GNU ld links it", member, NULL);
    const char* const both[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libsp4630.so", "libap4630.a", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a listed library of a soname of its own is passed over for the exporter before a member, as GNU ld links it", both, NULL);
    const char* const alone[] = { "mainp4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a listed library of a soname of its own with no later exporter is left to the listing library, as GNU ld links it", alone, NULL);
    const char* const regular[] = { "mainq4630.c", "-Wl,--as-needed", "./librp4630.so", "./libxp14630.so", "./libsp4630.so", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a regular reference needs a listed library of a soname of its own, as GNU ld links it", regular, NULL);
}

// #4631: a provider whose soname no other library has, needed for a library's unversioned reference that an archive
// member after it defines, as GNU ld needs it when it comes with the name still undefined (lld doesn't). libpu4631.so
// is needed; the program's own definition, from the member libau4631.a loads for am4631, interposes (5). The same with
// an object after the provider that defines the name, and libcu4631.so, a provider such a provider's reference needs
// in turn, which a later object also defines.
static void cc_mixed_unique_provider(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "ru4631.c", "extern int s4631(void); int gr4631(void) { return s4631(); }\n") &&
                       cc_compat_write(test, "pu4631.c", "int s4631(void) { return 3; }\n") &&
                       cc_compat_write(test, "pcu4631.c", "extern int t4631(void); int s4631(void) { return 3 + t4631(); }\n") &&
                       cc_compat_write(test, "cu4631.c", "int t4631(void) { return 7; }\n") &&
                       cc_compat_write(test, "amu4631.c", "int s4631(void) { return 5; } int am4631(void) { return 0; }\n") &&
                       cc_compat_write(test, "du4631.c", "int s4631(void) { return 5; } int t4631(void) { return 0; }\n") &&
                       cc_compat_write(test, "mainu4631.c", "extern int gr4631(void), am4631(void); int main(void) { return gr4631() + am4631(); }\n") &&
                       cc_compat_write(test, "mainv4631.c", "extern int gr4631(void); int main(void) { return gr4631(); }\n");
    cc_compat_expect(test, files, "write the libraries of a provider with a name of its own");
    static const char* const libraries[][20] = {
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libru4631.so", "ru4631.c", "-o", "libru4631.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpu4631.so", "pu4631.c", "-o", "libpu4631.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libpcu4631.so", "pcu4631.c", "-o", "libpcu4631.so", NULL },
        { "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libcu4631.so", "cu4631.c", "-o", "libcu4631.so", NULL },
        { "-c", "-fPIC", "amu4631.c", "-o", "amu4631.o", NULL },
        { "-c", "-fPIC", "du4631.c", "-o", "du4631.o", NULL },
    };
    cc_mixed_build(test, libraries, sizeof(libraries) / sizeof(libraries[0]), "Clang produces a library of a provider with a name of its own");
    const char* const archive[] = { "rcs", "libau4631.a", "amu4631.o", NULL };
    CCCompatibilityRun archived = cc_compat_run(test, "ar", NULL, archive);
    cc_compat_expect(test, archived.status == 0, "create the archive after a provider with a name of its own");
    cc_compat_release(&archived);
    const char* const line[] = { "mainu4631.c", "-Wl,--as-needed", "./libru4631.so", "./libpu4631.so", "libau4631.a", "-Wl,-rpath,$ORIGIN", NULL };
    if (cc_mixed_against_gnu(test, "a provider with a name of its own is needed for a reference a later member defines, as GNU ld links it", line, NULL))
    {
        cc_compat_expect(test, cc_mixed_library_needed_count(test, "[libpu4631.so]") == 1, "the provider with a name of its own is needed");
    }
    const char* const object[] = { "mainv4631.c", "-Wl,--as-needed", "./libru4631.so", "./libpu4631.so", "du4631.o", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a provider with a name of its own is needed for a reference a later object defines, as GNU ld links it", object, NULL);
    const char* const chain[] = { "mainv4631.c", "-Wl,--as-needed", "./libru4631.so", "./libpcu4631.so", "./libcu4631.so", "du4631.o", "-Wl,-rpath,$ORIGIN", NULL };
    cc_mixed_against_gnu(test, "a needed provider's own provider is needed for a reference a later object defines, as GNU ld links it", chain, NULL);
}

static void cc_mixed_named_libraries(CCCompatibilityTest* test)
{
    bool files = cc_compat_write(test, "named-main.c", "#ifndef EXPECTED\n#define EXPECTED 42\n#endif\nextern int answer(void); int main(void) { return answer() != EXPECTED; }\n") &&
                 cc_compat_write(test, "named-static.c", "int answer(void) { return 17; }\n") &&
                 cc_compat_write(test, "named-head.c", "extern int tail(void); int answer(void) { return tail() + 2; }\n") &&
                 cc_compat_write(test, "named-tail.c", "int tail(void) { return 40; }\n") &&
                 cc_compat_write(test, "named-extra.c", "int extra(void) { return 3; }\n") &&
                 cc_compat_write(test, "libscript2548.a", "/* A static library can be a linker script, as glibc's libm.a is. */\nGROUP ( libchoice1470.a )\n") &&
                 cc_compat_write(test, "libshort2548.a", "INPUT(a)") &&
                 cc_compat_write(test, "named-optional.c", "extern int puts(const char *); __attribute__((constructor)) static void loaded(void) { puts(\"optional loaded\"); } int optional(void) { return 0; }\n");
    cc_compat_expect(test, files, "write named-library source fixtures");
    const char* const objects[][12] = {
        { "-c", "named-static.c", "-o", "named-static.o", NULL },
        { "-c", "named-static.c", "-o", "a", NULL },
        { "-c", "named-head.c", "-o", "named-head.o", NULL },
        { "-c", "named-tail.c", "-o", "named-tail.o", NULL },
        { "-shared", "-fPIC", "helper.c", "-Wl,-soname,libchoice1470.so", "-o", "libchoice1470.so", NULL },
        { "-shared", "-fPIC", "helper.c", "-Wl,-soname,libscript2548.so", "-o", "libscript2548.so", NULL },
        { "-shared", "-fPIC", "helper.c", "-o", "libnoname1470.so", NULL },
        { "-shared", "-fPIC", "helper.c", "-Wl,-soname,libcontract1470.so", "-o", "libsoname1470.so", NULL },
        { "-shared", "-fPIC", "named-optional.c", "-Wl,-soname,liboptional1470.so", "-o", "liboptional1470.so", NULL },
    };
    for (uint32_t i = 0; i < sizeof(objects) / sizeof(objects[0]); i += 1)
    {
        CCCompatibilityRun oracle = cc_compat_run(test, test->clang, NULL, objects[i]);
        cc_compat_expect(test, oracle.status == 0, "Clang produces named-library object or DSO");
        cc_compat_release(&oracle);
    }
    const char* const archives[][8] = {
        // The unused member's unresolved reference must not be pulled into any of these links.
        { "rcs", "libarchiveonly1470.a", "clang.o", "unused.o", NULL },
        { "rcs", "libchoice1470.a", "named-static.o", "unused.o", NULL },
        { "rcs", "libhead1470.a", "named-head.o", "unused.o", NULL },
        { "rcs", "libtail1470.a", "named-tail.o", NULL },
        { "rcs", "libfirst1470.a", "clang.o", NULL },
        { "rcs", "libsecond1470.a", "named-static.o", NULL },
        { "rcs", "named-renamed.data", "clang.o", "unused.o", NULL },
        { "rcs", "libempty1470.a", NULL },
    };
    for (uint32_t i = 0; i < sizeof(archives) / sizeof(archives[0]); i += 1)
    {
        CCCompatibilityRun archive = cc_compat_run(test, "ar", NULL, archives[i]);
        cc_compat_expect(test, archive.status == 0, "create independent named-library archive");
        cc_compat_release(&archive);
    }
    const char* const cases[][24] = {
        { "main.c", "-L.", "-larchiveonly1470", "-o", "program", NULL },
        { "main.c", "-L", ".", "-l", "archiveonly1470", "-o", "program", NULL },
        { "main.c", "-L.", "-l:libanswer.a", "-o", "program", NULL },
        { "main.c", "-L.", "-larchiveonly1470", "--lanes", "1", "-o", "program", NULL },
        { "main.c", "-lhead1470", "named-extra.c", "-ltail1470", "-L.", "--lanes", "4", "--worker-budget", "2", "-o", "program", NULL },
        { "main.c", "-L.", "-lhead1470", "-ltail1470", "-g", "-o", "program", NULL },
        { "named-main.c", "-L.", "-lfirst1470", "-lsecond1470", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-L.", "-lsecond1470", "-lfirst1470", "-o", "program", NULL },
        // One name has a DSO returning 42 and an archive returning 17: runtime mode must decide which is selected.
        { "named-main.c", "-L.", "-lchoice1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-lchoice1470", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static-pie", "-L.", "-lchoice1470", "-o", "program", NULL },
        // The static spelling selects a script even with a DSO of the same name, and wherever -static appears.
        { "named-main.c", "-L.", "-lscript2548", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-lscript2548", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-L.", "-lscript2548", "-static", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static-pie", "-L.", "-lscript2548", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-L.", "-l:libscript2548.a", "--lanes", "1", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-static", "-L.", "-lshort2548", "-o", "program", NULL },
        { "named-main.c", "-DEXPECTED=17", "-L.", "-l:libchoice1470.a", "-o", "program", NULL },
        { "main.c", "-L.", "-l:named-renamed.data", "-o", "program", NULL },
        { "named-main.c", "-L.", "-lchoice1470", "-lempty1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "named-main.c", "-L.", "-l:libnoname1470.so", "-larchiveonly1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "named-main.c", "-L.", "-lnoname1470", "-larchiveonly1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char name[96];
        snprintf(name, sizeof(name), "source named-library link %u (%s)", i + 1, cases[i][0]);
        cc_mixed_command(test, name, cases[i], NULL, true);
    }
    cc_mixed_library_needed(test, "[libnoname1470.so]", "a named DSO beside an archive retains basename DT_NEEDED without a SONAME");
    const char* const positional[] = { "named-main.c", "./libnoname1470.so", "-L.", "-larchiveonly1470", "-o", "program", NULL };
    cc_mixed_command(test, "a positional DSO beside an archive retains its input path", positional, NULL, true);
    cc_mixed_library_needed(test, "[./libnoname1470.so]", "a positional DSO without a SONAME retains path DT_NEEDED");
    const char* const soname[] = { "named-main.c", "-L.", "-lsoname1470", "-larchiveonly1470", "-o", "program", NULL };
    cc_mixed_command(test, "a named DSO with a distinct SONAME links beside an archive", soname, NULL, false);
    cc_mixed_library_needed(test, "[libcontract1470.so]", "SONAME overrides a named DSO's search filename");
    const char* const standard_input[] = { "-x", "c", "-", "-x", "none", "-DEXPECTED=17", "-L.", "-l:libchoice1470.a", "--id-order", "7", "-o", "program", NULL };
    cc_mixed_command(test, "named archive with buffered C stdin and changed identifier order", standard_input, "named-main.c", true);
    const char* const state[][16] = {
        { "named-main.c", "-L.", "-Wl,--as-needed", "-loptional1470", "-lchoice1470", "-larchiveonly1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
        { "named-main.c", "-L.", "-Wl,--no-as-needed", "-loptional1470", "-Wl,--as-needed", "-lchoice1470", "-larchiveonly1470", "-Wl,-rpath,$ORIGIN", "-o", "program", NULL },
    };
    for (uint32_t i = 0; i < sizeof(state) / sizeof(state[0]); i += 1)
    {
        CCCompatibilityRun linked = cc_compat_run(test, test->compiler, NULL, state[i]);
        cc_compat_expect(test, linked.status == 0, "named libraries retain argv-local as-needed state and runpath");
        if (linked.status == 0)
        {
            const char* const none[] = { NULL };
            CCCompatibilityRun executed = cc_compat_run(test, "./program", NULL, none);
            const char* expected = i == 0 ? "" : "optional loaded\n";
            cc_compat_expect(test, executed.status == 0 && executed.output != NULL && strcmp(executed.output, expected) == 0,
                             "only the retained optional DSO runs its constructor");
            cc_compat_release(&executed);
        }
        cc_compat_release(&linked);
    }
    const char* const missing[] = { "named-main.c", "-L.", "-lmissing1470", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "missing named library preserves executable and dependency output", missing, "missing1470");
    const char* const missing_archive[] = { "named-main.c", "-L.", "-larchiveonly1470", "-lmissing1470", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
    cc_mixed_refusal(test, "missing named library beside an archive preserves outputs", missing_archive, "missing1470");
    const char* const object[] = { "-c", "named-main.c", "-L.", "-lmissing1470", "-o", "named-only.o", NULL };
    const char* const syntax[] = { "-fsyntax-only", "named-main.c", "-L.", "-lmissing1470", "-o", "program", NULL };
    cc_mixed_command(test, "compile-only consumes named libraries without resolving them", object, NULL, false);
    cc_mixed_command(test, "syntax-only consumes named libraries without resolving them", syntax, NULL, false);
    char* kept = cc_compat_read(test, "program");
    cc_compat_expect(test, kept != NULL && strcmp(kept, "previous executable\n") == 0, "non-linking named-library commands preserve the existing executable");
    free(kept);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/named-only.o", test->directory);
    FILE* file = fopen(path, "rb");
    Elf64_Ehdr header = { 0 };
    const bool emitted = file != NULL && fread(&header, 1, sizeof(header), file) == sizeof(header) && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_type == ET_REL;
    if (file != NULL)
    {
        fclose(file);
    }
    cc_compat_expect(test, emitted, "compile-only with an unresolved library still emits an ELF object");
    cc_mixed_named_repeats(test);
    cc_mixed_shadowed_names(test);
    cc_mixed_listed_names(test);
    cc_mixed_placed_names(test);
    cc_mixed_placed_order(test);
    cc_mixed_passed_namesake(test);
    cc_mixed_needed_files(test);
    cc_mixed_round_needed(test);
    cc_mixed_refollowed_choices(test);
    cc_mixed_passed_fallback(test);
    cc_mixed_pass_followed(test);
    cc_mixed_unversioned_lister(test);
    cc_mixed_late_lister(test);
    cc_mixed_needed_search(test);
    cc_mixed_passed_member(test);
    cc_mixed_unique_listed(test);
    cc_mixed_unique_provider(test);
}
