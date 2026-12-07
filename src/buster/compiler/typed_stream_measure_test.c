// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// measure-typed-streams' checks (#4400), on two original fixtures whose counts the source fixes whatever the lowering's
// entries are: the first's loop, its locals and their definitions, its one indexed access through a pointer in a local,
// its calls and the one callee the file defines; the second's loop that a goto enters past its header. And the command
// refuses a run without a file. Include after typed_stream_measure.c; test-checker calls this through its forward
// declaration.
#ifndef BUSTER_TYPED_STREAM_MEASURE_TEST_INCLUDED
#define BUSTER_TYPED_STREAM_MEASURE_TEST_INCLUDED

static __attribute__((noinline)) void check_test_typed_stream_census(CheckTest* test)
{
    static const char regular[] =
        "int g(int);\n"
        "static int twice(int a) { return g(a) + g(a); }\n"
        "int f(int* p, int n)\n"
        "{\n"
        "    int s = 0;\n"
        "    for (int i = 0; i < n; i++)\n"
        "    {\n"
        "        s += p[i];\n"
        "    }\n"
        "    if (s > 3)\n"
        "    {\n"
        "        s = twice(s);\n"
        "    }\n"
        "    return s;\n"
        "}\n";
    static const char entered[] =
        "int h(int x, int n)\n"
        "{\n"
        "    int s = 0;\n"
        "    if (x) goto inside;\n"
        "    while (n > 0)\n"
        "    {\n"
        "        s += n;\n"
        "inside:\n"
        "        n -= 1;\n"
        "    }\n"
        "    return s;\n"
        "}\n";
    char directory[] = "/tmp/buster-typed-streams-XXXXXX";
    char path[256];
    char other[256];
    bool ready = mkdtemp(directory) != 0;
    if (ready)
    {
        snprintf(path, sizeof(path), "%s/regular.c", directory);
        snprintf(other, sizeof(other), "%s/entered.c", directory);
        ready = parse_test_write(path, regular, strlen(regular)) && parse_test_write(other, entered, strlen(entered));
    }
    check_test_expect(test, ready, "typed-streams fixtures are written");
    char* options[] = { "-nostdinc" };
    StreamCensus census = { 0 };
    StreamCensusScratch scratch = { 0 };
    // The irregular function's line goes to stdout: the test's own, which the runner keeps for a failure.
    const bool ran = ready && stream_census_file(&census, &scratch, path, options, BUSTER_ARRAY_LENGTH(options));
    uint64_t kinds = 0;
    uint64_t starts = 0;
    uint64_t families = 0;
    for (uint32_t k = 0; k < BUSTER_TYPED_KINDS; k += 1)
    {
        kinds += census.kinds[k];
    }
    for (uint32_t d = 0; d < BUSTER_STREAM_CENSUS_DEPTHS; d += 1)
    {
        starts += census.depths[d];
    }
    for (uint32_t k = 0; k < STREAM_CENSUS_FAMILIES; k += 1)
    {
        families += census.families[k];
    }
    check_test_expect(test, ran && census.files == 1 && census.failures == 0 && census.functions == 2 && kinds == census.entries && census.underflows == 0,
                      "typed-streams reads the fixture's two functions, every entry under its kind");
    check_test_expect(test, ran && starts == census.blocks && census.depths[0] == census.blocks && census.joins != 0 && census.edges >= census.blocks,
                      "typed-streams finds every block of the fixture starting with an empty stack");
    check_test_expect(test, ran && census.headers == 1 && census.loop_functions == 1 && census.irregular == 0 && census.crossing == 0 && census.stored_locals == 2,
                      "typed-streams finds the fixture's one loop, entered at its header, which stores two locals");
    check_test_expect(test, ran && census.locals == 5 && census.parameters == 3 && census.promotable == 5 && census.address_taken == 0 && census.single_definition == 3,
                      "typed-streams finds the fixture's locals: five, three of them defined once");
    check_test_expect(test, ran && census.pointer_adds == 1 && census.pointer_add_constants == 0 && census.accesses == 1 && census.roots[STREAM_CENSUS_ROOT_LOCAL] == 1 &&
                                census.roots_indexed[STREAM_CENSUS_ROOT_LOCAL] == 1 && census.readers[STREAM_CENSUS_READER_ACCESS] == 1,
                      "typed-streams finds the fixture's one access: through a pointer in a local, with a variable index");
    uint64_t tests = 0;
    for (uint32_t k = 0; k < STREAM_CENSUS_TESTS; k += 1)
    {
        tests += census.tests[k];
    }
    check_test_expect(test, ran && census.branches == 2 && tests == 2 && census.tests[STREAM_CENSUS_TEST_OTHER] == 0, "typed-streams finds the fixture's two branches, each on a comparison");
    check_test_expect(test, ran && census.calls == 3 && census.calls_indirect == 0 && census.calls_defined == 1 && census.single_site == 1 && census.no_site == 1 &&
                                census.callee_sites[0] == 1 && census.callee_entries[0] != 0 && census.callee_entries[0] < 16,
                      "typed-streams finds the fixture's calls: three, one of a function the file defines, which is called once");
    check_test_expect(test, ran && families == 0 && census.scalar_functions == 2 && census.slice_functions == 2 && census.scalar_entries == census.entries,
                      "typed-streams finds both functions of the fixture in the slice");
    StreamCensus second = { 0 };
    const bool again = ready && stream_census_file(&second, &scratch, other, options, BUSTER_ARRAY_LENGTH(options));
    check_test_expect(test, again && second.functions == 1 && second.headers == 1 && second.irregular == 1 && second.irregular_functions == 1,
                      "typed-streams finds the loop a goto enters past its header");
    stream_census_scratch_release(&scratch);
    free(census.sizes);
    free(census.local_counts);
    free(second.sizes);
    free(second.local_counts);
    char* missing[] = { "--functions" };
    fflush(stdout);
    const int saved = dup(STDERR_FILENO);
    const int null = open("/dev/null", O_WRONLY);
    const bool quiet = saved >= 0 && null >= 0 && dup2(null, STDERR_FILENO) >= 0;
    const int empty = quiet ? run_typed_stream_census(BUSTER_ARRAY_LENGTH(missing), missing) : 0;
    if (saved >= 0)
    {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
    if (null >= 0)
    {
        close(null);
    }
    check_test_expect(test, quiet && empty == 1, "measure-typed-streams refuses a run without a file");
    if (ready)
    {
        unlink(path);
        unlink(other);
        rmdir(directory);
    }
}

#endif
