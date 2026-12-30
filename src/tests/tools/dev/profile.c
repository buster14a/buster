// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The profiling tools' tests, for the test-profile command:
//
//   build/compiler test-profile
//
// main.c includes this file after profile.c and calls run_profile_tests for the command. Each tool runs on texts in
// objdump's, clang's and perf script's formats, and its report must be exactly the expected one, with the expected
// success:
//   - hot-loops: a function with a loop nested in another, an indirect jump and samples of another function, of a
//     symbol whose name only starts with the function's, and of none; the loops' ranking, the smallest loop with half
//     the samples and its instructions; tied ranks at the cutoff, zero samples and counts from zero past the number of
//     loops; a function that isn't there; and a disassembly out of order;
//   - label-spills: spills and reloads inside the function (whose label has clang's comment), folded ones among them,
//     labeled in order, and none of another function's, one whose name starts with the function's among them; source
//     paths and another comment that hold the words, which aren't spills; the static function renamed everywhere, and
//     a global one not; a function that isn't there;
//   - spill-report: label-spills' output with samples at labels, after them, at a label it doesn't have, in another
//     function and in other copies of the static function, before its labels too (#236's review): the slots, their widths and the source locations of their hottest spills and reloads; labels that aren't
//     numbered in order;
//   - start-order: local functions of main.c's units by their FILE symbols (two parts of one), a unit's global and the C
//     library's functions by name, a split's alias, a benchmark's function whose name a unit's static shares (left out),
//     two sample files that repeat functions, the second's new one after the first's, and symbols without functions; a
//     file of three traces, its functions by how many of them ran each (one that a trace ran twice counted once), alone
//     and after a file that ran one of them first;
//   - start-trace: this executable's own test-zstd traced twice into one file, each trace the same addresses, every
//     one once, main's among them, with the command's status; a path that isn't there; symbols read from bytes that
//     are no executable, one with a function outside its instructions, and one with an alias; and the mismatch report
//     that names functions reached by only one trace and the first differing index (a build without a sanitizer:
//     LeakSanitizer stops its own process with ptrace, which a traced one refuses);
//   - branch-misses: records with M, P and neither, a field that isn't one and one of a branch at 0, with the load bias
//     and the disassembly's instructions, and an address the disassembly doesn't have; then 10,000 branches, which grow
//     the table, without a disassembly;
//   - a program: clang's assembly of a program that prints __func__ of a static function with spills, labeled,
//     assembled and run, must print what the original prints (clang on PATH);
//   - ab: the order of a Williams design for 1 to 17 trees (#1311), then runs of programs that succeed, fail and don't
//     exist, with two argument lists, and through a lock (env) pinned to an allowed CPU, with every heading and
//     failure in the output;
//   - time-runs: shell commands that log their order, statuses kept and changed, and an executable that can't start;
//     copies of scripts (two builds of two placements) that log their tags and paths, in the slots' order, removed
//     afterwards, and a copy that fails; the builds' comparison on values made by hand, with placements and
//     copies, without either, and with more placements than the reference's; and two builds compared with
//     --uncounted, which open no counters, print and keep 0 cycles and instructions, and note none left uncounted.
//
// The exit status is 1 if a case fails.

#include <tests/paths.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>


// objdump -p's lines for a file /t/bin whose LOAD segment maps the file at its own addresses, as GNU ld's do.
#define BUSTER_PROFILE_TEST_IMAGE                                                                          \
    "/t/bin:     file format elf64-x86-64\n"                                                            \
    "\n"                                                                                                \
    "Program Header:\n"                                                                                 \
    "    LOAD off    0x0000000000000000 vaddr 0x0000000000000000 paddr 0x0000000000000000 align 2**12\n" \
    "         filesz 0x0000000000100000 memsz 0x0000000000100000 flags r-x\n"                           \
    "\n"

// The branches of branch-misses' growth check: more than the table's first capacity holds.
#define BUSTER_PROFILE_TEST_BRANCHES 10000

static const char profile_test_disassembly[] = "\n" BUSTER_PROFILE_TEST_IMAGE
                                               "\n"
                                               "Disassembly of section .text:\n"
                                               "\n"
                                               "0000000000001000 <other>:\n"
                                               "    1000:\tret\n"
                                               "\n"
                                               "0000000000001010 <f>:\n"
                                               "    1010:\tpush   %rbp\n"
                                               "    1011:\tmov    %rsp,%rbp\n"
                                               "    1014:\txor    %eax,%eax\n"
                                               "    1016:\tadd    $0x1,%eax\n"
                                               "    1019:\tvpaddd %zmm1,%zmm0,%zmm0\n"
                                               "    101f:\tcmp    %ecx,0x8(%rsp)\n"
                                               "    1023:\tjne    1016 <f+0x6>\n"
                                               "    1025:\tdec    %edx\n"
                                               "    1027:\tjne    1014 <f+0x4>\n"
                                               "    1029:\tjmp    *%rax\n"
                                               "    102b:\tlea    0x10(%rip),%rax        # 1040 <g>\n"
                                               "    1032:\tret\n"
                                               "\n"
                                               "0000000000002000 <f>:\n"
                                               "    2000:\tpush   %rbp\n"
                                               "    2001:\tret\n";

static const char profile_test_samples[] = "    401016 f+0x6 (/t/bin+0x1016)\n"
                                           "    401016 f+0x6 (/t/bin+0x1016)\n"
                                           "    401016 f+0x6 (/t/bin+0x1016)\n"
                                           "    401019 f+0x9 (/t/bin+0x1019)\n"
                                           "    40101a f+0xa (/t/bin+0x101a)\n"
                                           "    401019 f+0x9 (/t/bin+0x1019)\n"
                                           "    401019 f+0x9 (/t/bin+0x1019)\n"
                                           "    401023 f+0x13 (/t/bin+0x1023)\n"
                                           "    401023 f+0x13 (/t/bin+0x1023)\n"
                                           "    401023 f+0x13 (/t/bin+0x1023)\n"
                                           "    401025 f+0x15 (/t/bin+0x1025)\n"
                                           "    401025 f+0x15 (/t/bin+0x1025)\n"
                                           "    401010 f+0x0 (/t/bin+0x1010)\n"
                                           "    401032 f+0x22 (/t/bin+0x1032)\n"
                                           "    401000 other+0x0 (/t/bin+0x1000)\n"
                                           "    402000 f+0x0 (/t/bin+0x2000)\n"
                                           "    402001 f+0x1 (/t/bin+0x2001)\n"
                                           "    400050 f+0x0 (/t/bin+0x50)\n"
                                           "    402000 ff+0x6\n"
                                           "    7f0000 [unknown]\n";

static const char profile_test_hot_loops[] = "hot-loops: 14 samples in f (12 instructions, 2 loops), the copy at 1010, the busiest of 2 (2 samples in the others), 1 samples named f outside its copies\n"
                                             "loops by samples:\n"
                                             "  1014-1027: 7 instructions, 1 stack references, 85.7% of the samples\n"
                                             "  1016-1023: 4 instructions, 1 stack references, 71.4% of the samples\n"
                                             "the smallest loop with half the samples:\n"
                                             "  1016-1023: 4 instructions, 1 stack references, 71.4% of the samples\n"
                                             "         3  1016  add    $0x1,%eax\n"
                                             "         4  1019  vpaddd %zmm1,%zmm0,%zmm0\n"
                                             "         0  101f  cmp    %ecx,0x8(%rsp)\n"
                                             "         3  1023  jne    1016 <f+0x6>\n";

static const char profile_test_assembly[] = "\t.file\t0 \"/src\" \"ReduceSpills.c\"\n"
                                            "\t.text\n"
                                            "\t.type\tf,@function\n"
                                            "f:                                      # @f\n"
                                            "\t.loc\t0 10 3 prologue_end            # ReduceSpills.c:10:3\n"
                                            "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                            "\tvmovups\t%zmm0, -128(%rsp)               # 64-byte Spill\n"
                                            "\t.loc\t0 12 5                          # ReduceSpills.c:12:5\n"
                                            "\tvaddps\t-128(%rsp), %zmm1, %zmm1         # 64-byte Folded Reload\n"
                                            "\tmovq\t%rax, %rbx                      # Reload the count from Spill.c\n"
                                            "\tleaq\tf.counter(%rip), %rdi           # f's static local\n"
                                            "\tmovq\t64(%rsp), %rax                  # 8-byte Reload\n"
                                            "\tret\n"
                                            ".Lfunc_end0:\n"
                                            "\t.size\tf, .Lfunc_end0-f\n"
                                            "f2:                                     # @f2\n"
                                            "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                            "\tcall\tf\n"
                                            ".Lfunc_end1:\n"
                                            "g:\n"
                                            "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                            "\tret\n"
                                            "f.counter:\n"
                                            "\t.long\t1\n"
                                            "\t.asciz\t\"f\"\n";

static const char profile_test_labeled[] = "\t.file\t0 \"/src\" \"ReduceSpills.c\"\n"
                                           "\t.text\n"
                                           "\t.type\tf,@function\n"
                                           "f:                                      # @f\n"
                                           "\t.loc\t0 10 3 prologue_end            # ReduceSpills.c:10:3\n"
                                           "buster_spill.a.0:\n"
                                           "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                           "buster_spill.a.1:\n"
                                           "\tvmovups\t%zmm0, -128(%rsp)               # 64-byte Spill\n"
                                           "\t.loc\t0 12 5                          # ReduceSpills.c:12:5\n"
                                           "buster_spill.a.2:\n"
                                           "\tvaddps\t-128(%rsp), %zmm1, %zmm1         # 64-byte Folded Reload\n"
                                           "\tmovq\t%rax, %rbx                      # Reload the count from Spill.c\n"
                                           "\tleaq\tf.counter(%rip), %rdi           # f's static local\n"
                                           "buster_spill.a.3:\n"
                                           "\tmovq\t64(%rsp), %rax                  # 8-byte Reload\n"
                                           "\tret\n"
                                           ".Lfunc_end0:\n"
                                           "\t.size\tf, .Lfunc_end0-f\n"
                                           "f2:                                     # @f2\n"
                                           "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                           "\tcall\tf\n"
                                           ".Lfunc_end1:\n"
                                           "g:\n"
                                           "\tmovq\t%rsi, 64(%rsp)                  # 8-byte Spill\n"
                                           "\tret\n"
                                           "f.counter:\n"
                                           "\t.long\t1\n"
                                           "\t.asciz\t\"f\"\n";

static const char profile_test_spill_disassembly[] = "\n"
                                                     "/p/program:     file format elf64-x86-64\n"
                                                    "\n"
                                                    "Program Header:\n"
                                                    "    LOAD off    0x0000000000000000 vaddr 0x0000000000000000 paddr 0x0000000000000000 align 2**12\n"
                                                    "         filesz 0x0000000000100000 memsz 0x0000000000100000 flags r-x\n"
                                                     "\n"
                                                     "Disassembly of section .text:\n"
                                                     "\n"
                                                     "0000000000001000 <f>:\n"
                                                     "    1000:\tpush   %rbp\n"
                                                     "\n"
                                                     "0000000000001010 <buster_spill.a.0>:\n"
                                                     "    1010:\tmov    %rsi,0x40(%rsp)\n"
                                                     "\n"
                                                     "0000000000001020 <buster_spill.a.1>:\n"
                                                     "    1020:\tvmovups %zmm0,-0x80(%rsp)\n"
                                                     "    1024:\tnop\n"
                                                     "\n"
                                                     "0000000000001030 <buster_spill.a.2>:\n"
                                                     "    1030:\tvaddps -0x80(%rsp),%zmm1,%zmm1\n"
                                                     "    1036:\tmov    %rax,%rbx\n"
                                                     "\n"
                                                     "0000000000001040 <buster_spill.a.3>:\n"
                                                     "    1040:\tmov    0x40(%rsp),%rax\n"
                                                     "    1045:\tret\n"
                                                     "\n"
                                                     "0000000000001060 <f2>:\n"
                                                     "    1060:\tret\n"
                                                     "\n"
                                                     "0000000000003000 <f>:\n"
                                                     "    3000:\tret\n"
                                                     "\n"
                                                     "0000000000005000 <f>:\n"
                                                     "    5000:\tpush   %rbp\n"
                                                     "\n"
                                                     "0000000000005010 <buster_spill.b.0>:\n"
                                                     "    5010:\tmov    %rsi,0x40(%rsp)\n"
                                                     "    5015:\tret\n";

static const char profile_test_spill_samples[] = " 401000 f+0x0 (/p/program+0x1000)\n"
                                                 " 401010 buster_spill.a.0+0x0 (/p/program+0x1010)\n"
                                                 " 401010 buster_spill.a.0+0x0 (/p/program+0x1010)\n"
                                                 " 401020 buster_spill.a.1+0x0 (/p/program+0x1020)\n"
                                                 " 401020 buster_spill.a.1+0x0 (/p/program+0x1020)\n"
                                                 " 401020 buster_spill.a.1+0x0 (/p/program+0x1020)\n"
                                                 " 401020 buster_spill.a.1+0x0 (/p/program+0x1020)\n"
                                                 " 401020 buster_spill.a.1+0x0 (/p/program+0x1020)\n"
                                                 " 401024 buster_spill.a.1+0x4 (/p/program+0x1024)\n"
                                                 " 401024 buster_spill.a.1+0x4 (/p/program+0x1024)\n"
                                                 " 401024 buster_spill.a.1+0x4 (/p/program+0x1024)\n"
                                                 " 401030 buster_spill.a.2+0x0 (/p/program+0x1030)\n"
                                                 " 401030 buster_spill.a.2+0x0 (/p/program+0x1030)\n"
                                                 " 401030 buster_spill.a.2+0x0 (/p/program+0x1030)\n"
                                                 " 401030 buster_spill.a.2+0x0 (/p/program+0x1030)\n"
                                                 " 401040 buster_spill.a.3+0x0 (/p/program+0x1040)\n"
                                                 " 401060 f2+0x0 (/p/program+0x1060)\n"
                                                 " 403000 f+0x0 (/p/program+0x3000)\n"
                                                 " 403000 f+0x0 (/p/program+0x3000)\n"
                                                 " 405000 f+0x0 (/p/program+0x5000)\n"
                                                 " 405010 buster_spill.b.0+0x0 (/p/program+0x5010)\n"
                                                 " 7f001010 library_work+0x0 (/l/libnoise.so+0x1010)\n"
                                                 " 7f001010 library_work+0x0 (/l/libnoise.so+0x1010)\n"
                                                 " 7f001020 library_work+0x10 (/l/libnoise.so+0x1020)\n"
                                                 " 7f0000 [unknown]\n";

static const char profile_test_spill_report[] = "spill-report: 16 samples in f at 1000, 12 (75.00%) at its 4 spills and reloads: 7 spills, 5 reloads, in 2 slots\n"
                                                "zmm  -128(%rsp)   spills      5 reloads      4  | hottest spill 5 at ReduceSpills.c:10:3  | hottest reload 4 at ReduceSpills.c:12:5\n"
                                                "gpr  64(%rsp)     spills      2 reloads      1  | hottest spill 2 at ReduceSpills.c:10:3  | hottest reload 1 at ReduceSpills.c:12:5\n";

static const char profile_test_brstack[] = " 0x401005/0x401000/M/-/-/3/  0x401005/0x401000/P/-/-/1/ 0x40100a/0x401020/M/-/-/2/\n"
                                           " 0x401005/0x401000/M/-/-/1/ junk 0x0/0x1/M/-/-/1/ 0x401011/0x401000/-/-/-/1/\n";

static const char profile_test_branch_disassembly[] = "0000000000001000 <f>:\n"
                                                      "    1000:\tdec    %ecx\n"
                                                      "    1005:\tjne    1000 <f>\n"
                                                      "    100a:\tjmp    1020 <g>\n"
                                                      "\n"
                                                      "0000000000001020 <g>:\n"
                                                      "    1020:\tret\n";

static const char profile_test_branch_misses[] = "branch-misses: 5 records of 3 branches, 3 mispredicted (60.00%), 2 fields that aren't records\n"
                                                 "     address  mispredicted   records  share\n"
                                                 "        1005             2         3  66.67%  f+0x5: jne    1000 <f>\n"
                                                 "        100a             1         1  33.33%  f+0xa: jmp    1020 <g>\n"
                                                 "        1011             0         1   0.00%  (not an instruction of the disassembly)\n";

// readelf -sW of an executable of main.c's unit, main_unit_checker.c in two parts (with a split's alias), a benchmark's
// object and the C library after it, whose locals have no FILE symbol of their own: two copies of the static `helper`
// in units and one in the benchmark, a global of the checker's unit, a large size in hexadecimal, and an undefined
// function.
static const char profile_test_start_symbols[] = "\n"
                                                 "Symbol table '.symtab' contains 17 entries:\n"
                                                 "   Num:    Value          Size Type    Bind   Vis      Ndx Name\n"
                                                 "     0: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT  UND \n"
                                                 "     1: 0000000000000000     0 FILE    LOCAL  DEFAULT  ABS main.c\n"
                                                 "     2: 0000000000401020    16 FUNC    LOCAL  DEFAULT   11 main_driver\n"
                                                 "     3: 0000000000401000    32 FUNC    LOCAL  DEFAULT   11 helper\n"
                                                 "     4: 0000000000000000     0 FILE    LOCAL  DEFAULT  ABS main_unit_checker.c\n"
                                                 "     5: 0000000000402000    64 FUNC    LOCAL  DEFAULT   11 helper\n"
                                                 "     6: 0000000000402040    32 FUNC    LOCAL  DEFAULT   11 check_one\n"
                                                 "     7: 0000000000000000     0 FILE    LOCAL  DEFAULT  ABS main_unit_checker.c\n"
                                                 "     8: 0000000000402060    16 FUNC    LOCAL  DEFAULT   11 check_two\n"
                                                 "     9: 0000000000402060    16 FUNC    LOCAL  DEFAULT   11 check_two.buster_split\n"
                                                 "    10: 0000000000000000     0 FILE    LOCAL  DEFAULT  ABS c_lexer_benchmark.c\n"
                                                 "    11: 0000000000403000    16 FUNC    LOCAL  DEFAULT   11 helper\n"
                                                 "    12: 0000000000404000    48 FUNC    LOCAL  DEFAULT   11 _int_malloc\n"
                                                 "    13: 0000000000402080 0x100 FUNC    GLOBAL DEFAULT   11 check_entry\n"
                                                 "    14: 0000000000405000    32 FUNC    GLOBAL DEFAULT   11 memset\n"
                                                 "    15: 0000000000400100    16 FUNC    GLOBAL DEFAULT   11 _start\n"
                                                 "    16: 0000000000000000     0 FUNC    GLOBAL DEFAULT  UND absent\n";

// perf script -F ip,brstack of them: ips and records, a record whose source is in no function, and repeats.
static const char profile_test_start_samples[] = "          401004 0x402044/0x401000/P/-/-/0//NON_SPEC_CORRECT_PATH  0x403004/0x404010/M/-/-/1//NON_SPEC_CORRECT_PATH\n"
                                                 "          405010\n"
                                                 "          402170 0x500000/0x402064/P/-/-/0//NON_SPEC_CORRECT_PATH\n";

static const char profile_test_start_order[] = "# start-order: 9 addresses, 1 of them in no function; 3 local functions of main.c's units (0 KB) and 3 by name (0 KB), "
                                               "1 left out that share a unit's function's name\n"
                                               "main.c helper\n"
                                               "main_unit_checker.c check_one\n"
                                               "main_unit_checker.c check_two\n"
                                               "- check_entry\n"
                                               "- _int_malloc\n"
                                               "- memset\n";

// start-trace's file of three commands: each trace's addresses in the order they first ran.
static const char profile_test_start_traces[] = "trace\n"
                                                "0x401020\n"
                                                "0x402040\n"
                                                "0x405000\n"
                                                "trace\n"
                                                "0x402040\n"
                                                "0x405000\n"
                                                "0x402060\n"
                                                "0x402040\n"
                                                "trace\n"
                                                "0x405000\n"
                                                "0x400100\n";

typedef struct ProfileTest ProfileTest;
struct ProfileTest
{
    Arena arena;
    ProfileReport report;
    uint64_t cases;
    uint64_t failures;
};

static String8 profile_test_string(const char* text)
{
    return (String8){ .pointer = (char*)text, .length = strlen(text) };
}

// Checks a tool's success and report, then empties the report and the arena for the next case.
static void profile_test_check(ProfileTest* test, const char* name, bool succeeded, bool expected_success, String8 report, const char* expected)
{
    const String8 wanted = profile_test_string(expected);
    test->cases += 1;
    if (succeeded != expected_success || !profile_equal(report, wanted))
    {
        test->failures += 1;
        printf("  %s: FAILED (%s, expected %s)\n--- got:\n%.*s--- expected:\n%s---\n", name, succeeded ? "succeeded" : "failed", expected_success ? "success" : "failure",
               (int)report.length, report.pointer, expected);
    }
    test->report.arena.length = 0;
    test->report.full = false;
    test->arena.length = 0;
}

static void profile_test_loop_ranks(ProfileTest* test)
{
    const String8 disassembly = profile_test_string(BUSTER_PROFILE_TEST_IMAGE
        "0000000000001000 <f>:\n"
        "    1000:\tnop\n"
        "    1001:\tjne    1000 <f>\n"
        "    1003:\tjne    1003 <f+0x3>\n"
        "    1005:\tjne    1005 <f+0x5>\n"
        "    1007:\tjne    1007 <f+0x7>\n"
        "    1009:\tjne    1000 <f>\n"
        "0000000000002000 <f>:\n"
        "    2000:\tret\n");
    const String8 samples = profile_test_string("401005 f+0x5 (/t/bin+0x1005)\n"
                                                "401007 f+0x7 (/t/bin+0x1007)\n"
                                                "402000 f+0x0 (/t/bin+0x2000)\n");
    static const char header[] = "hot-loops: 2 samples in f (6 instructions, 5 loops), the copy at 1000, the busiest of 2 (1 samples in the others)\n"
                                 "loops by samples:\n";
    static const char rows[] = "  1000-1009: 6 instructions, 0 stack references, 100.0% of the samples\n"
                               "  1005-1005: 1 instructions, 0 stack references, 50.0% of the samples\n"
                               "  1007-1007: 1 instructions, 0 stack references, 50.0% of the samples\n"
                               "  1003-1003: 1 instructions, 0 stack references, 0.0% of the samples\n"
                               "  1000-1001: 2 instructions, 0 stack references, 0.0% of the samples\n";
    static const char half[] = "the smallest loop with half the samples:\n"
                               "  1005-1005: 1 instructions, 0 stack references, 50.0% of the samples\n"
                               "         1  1005  jne    1005 <f+0x5>\n";
    const uint64_t limits[] = { 0, 1, 2, 5, UINT64_MAX };
    for (uint64_t i = 0; i < BUSTER_ARRAY_LENGTH(limits); i += 1)
    {
        const char* end = rows;
        for (uint64_t row = 0; row < limits[i] && *end != '\0'; row += 1)
        {
            end = strchr(end, '\n') + 1;
        }
        char expected[sizeof(header) + sizeof(rows) + sizeof(half)];
        snprintf(expected, sizeof(expected), "%s%.*s%s", header, (int)(end - rows), rows, half);
        char name[80];
        snprintf(name, sizeof(name), "hot-loops tied ranks, limit %llu", (unsigned long long)limits[i]);
        const bool ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), disassembly, samples, limits[i]);
        profile_test_check(test, name, ok, true, profile_report_text(&test->report), expected);
    }
    const bool ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), disassembly, profile_test_string(""), 5);
    profile_test_check(test, "hot-loops tied ranks with zero samples", ok, true, profile_report_text(&test->report),
                       "hot-loops: 0 samples in f (6 instructions, 5 loops), the copy at 1000, the busiest of 2 (0 samples in the others)\n"
                       "loops by samples:\n"
                       "  1003-1003: 1 instructions, 0 stack references, 0.0% of the samples\n"
                       "  1005-1005: 1 instructions, 0 stack references, 0.0% of the samples\n"
                       "  1007-1007: 1 instructions, 0 stack references, 0.0% of the samples\n"
                       "  1000-1001: 2 instructions, 0 stack references, 0.0% of the samples\n"
                       "  1000-1009: 6 instructions, 0 stack references, 0.0% of the samples\n"
                       "no loop has half the samples\n");
}

static void profile_test_text_tools(ProfileTest* test)
{
    const String8 disassembly = profile_test_string(profile_test_disassembly);
    const String8 samples = profile_test_string(profile_test_samples);
    bool ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), disassembly, samples, 6);
    profile_test_check(test, "hot-loops", ok, true, profile_report_text(&test->report), profile_test_hot_loops);

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), disassembly, samples, 1);
    profile_test_check(test, "hot-loops --loops 1", ok, true, profile_report_text(&test->report),
                       "hot-loops: 14 samples in f (12 instructions, 2 loops), the copy at 1010, the busiest of 2 (2 samples in the others), 1 samples named f outside its copies\n"
                       "loops by samples:\n"
                       "  1014-1027: 7 instructions, 1 stack references, 85.7% of the samples\n"
                       "the smallest loop with half the samples:\n"
                       "  1016-1023: 4 instructions, 1 stack references, 71.4% of the samples\n"
                       "         3  1016  add    $0x1,%eax\n"
                       "         4  1019  vpaddd %zmm1,%zmm0,%zmm0\n"
                       "         0  101f  cmp    %ecx,0x8(%rsp)\n"
                       "         3  1023  jne    1016 <f+0x6>\n");

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("h"), disassembly, samples, 6);
    profile_test_check(test, "hot-loops of a missing function", ok, false, profile_report_text(&test->report), "hot-loops: h isn't in the disassembly\n");

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), disassembly, profile_test_string("401016 f+0x6\n401000 other+0x0\n401016 f+0x6\n"), 6);
    profile_test_check(test, "hot-loops without file offsets", ok, false, profile_report_text(&test->report),
                       "hot-loops: 2 samples of f have no offset in the file (perf script's dsoff field)\n");

    // Past the last symbol's last instruction, which is at most 15 bytes long.
    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), profile_test_string(BUSTER_PROFILE_TEST_IMAGE "0000000000001000 <f>:\n    1000:\tjmp    1000 <f>\n"),
                           profile_test_string("401000 f+0x0 (/t/bin+0x1000)\n40100e f+0xe (/t/bin+0x100e)\n40100f f+0xf (/t/bin+0x100f)\n"), 6);
    profile_test_check(test, "hot-loops past the last instruction", ok, true, profile_report_text(&test->report),
                       "hot-loops: 2 samples in f (1 instructions, 1 loops), 1 samples named f outside its copies\n"
                       "loops by samples:\n"
                       "  1000-1000: 1 instructions, 0 stack references, 100.0% of the samples\n"
                       "the smallest loop with half the samples:\n"
                       "  1000-1000: 1 instructions, 0 stack references, 100.0% of the samples\n"
                       "         2  1000  jmp    1000 <f>\n");

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("other"), disassembly, profile_test_string("1 other+0x0 (/t/bin+0x1000)\n1 other+0x0 (/t/libother.so+0x1000)\n"), 6);
    profile_test_check(test, "hot-loops without loops", ok, true, profile_report_text(&test->report),
                       "hot-loops: 1 samples in other (1 instructions, 0 loops)\nloops by samples:\nno loop has half the samples\n");

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), profile_test_string("0000000000001000 <f>:\n    1004:\tret\n    1000:\tret\n"), samples, 6);
    profile_test_check(test, "hot-loops out of order", ok, false, profile_report_text(&test->report),
                       "hot-loops: the disassembly has an instruction before its first symbol, or out of address order\n");

    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), profile_test_string("    1000:\tret\n0000000000001000 <f>:\n"), samples, 6);
    profile_test_check(test, "hot-loops before a symbol", ok, false, profile_report_text(&test->report),
                       "hot-loops: the disassembly has an instruction before its first symbol, or out of address order\n");

    ProfileReport labeled = { .arena = arena_reserve(BUSTER_PROFILE_REPORT_CAPACITY) };
    ok = profile_label_spills(&labeled, &test->report, profile_test_string("f"), profile_test_string("a"), profile_test_string(profile_test_assembly));
    profile_test_check(test, "label-spills", ok, true, profile_report_text(&test->report), "label-spills: 4 spills and reloads labeled in f\n");
    profile_test_check(test, "label-spills' output", ok, true, profile_report_text(&labeled), profile_test_labeled);
    labeled.arena.length = 0;
    ok = profile_label_spills(&labeled, &test->report, profile_test_string("h"), profile_test_string("a"), profile_test_string(profile_test_assembly));
    profile_test_check(test, "label-spills of a missing function", ok, false, profile_report_text(&test->report), "label-spills: h isn't in the assembly\n");
    profile_test_check(test, "label-spills' output of a missing function", ok, false, profile_report_text(&labeled), "");
    ok = profile_label_spills(&labeled, &test->report, profile_test_string("f"), profile_test_string("a.b"), profile_test_string(profile_test_assembly));
    profile_test_check(test, "label-spills with an invalid tag", ok, false, profile_report_text(&test->report), "label-spills: the tag a.b isn't letters, digits and '_'\n");
    arena_release(&labeled.arena);

    // The labeled copy at 1000, beside a static f of another unit (3000) and variant b's labeled copy (5000), whose
    // samples don't count; f.counter, a static local's label, isn't the function.
    const String8 spill_labeled = profile_test_string(profile_test_labeled);
    const String8 spill_disassembly = profile_test_string(profile_test_spill_disassembly);
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), spill_labeled, spill_disassembly, profile_test_string(profile_test_spill_samples), 24);
    profile_test_check(test, "spill-report", ok, true, profile_report_text(&test->report), profile_test_spill_report);

    // #236's reviews: no sample before the first label, and another copy's before it in address order.
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), spill_labeled, spill_disassembly,
                              profile_test_string("403004 f+0x4 (/p/program+0x3004)\n403008 f+0x8 (/p/program+0x3008)\n401010 buster_spill.a.0+0x0 (/p/program+0x1010)\n"), 1);
    profile_test_check(test, "spill-report beside another copy", ok, true, profile_report_text(&test->report),
                       "spill-report: 1 samples in f at 1000, 1 (100.00%) at its 4 spills and reloads: 1 spills, 0 reloads, in 2 slots\n"
                       "gpr  64(%rsp)     spills      1 reloads      0  | hottest spill 1 at ReduceSpills.c:10:3\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), spill_labeled, spill_disassembly,
                              profile_test_string("405000 f+0x0 (/p/program+0x5000)\n405010 buster_spill.b.0+0x0 (/p/program+0x5010)\n405010 buster_spill.b.0+0x0 (/p/program+0x5010)\n"), 1);
    profile_test_check(test, "spill-report with another variant's samples", ok, true, profile_report_text(&test->report),
                       "spill-report: 0 samples in f at 1000, 0 (0.00%) at its 4 spills and reloads: 0 spills, 0 reloads, in 2 slots\n"
                       "gpr  64(%rsp)     spills      0 reloads      0\n");

    // #236's fourth review: a later function of the same name (another unit's static f) ends the copy.
    const String8 adjacent_labeled = profile_test_string("f:\nbuster_spill.a.0:\n\tmovq\t%rsi, 64(%rsp)  # 8-byte Spill\n\tret\n.Lfunc_end0:\n");
    const String8 adjacent = profile_test_string(BUSTER_PROFILE_TEST_IMAGE "0000000000001140 <f>:\n    1140:\tpush   %rbp\n"
                                                 "0000000000001141 <buster_spill.a.0>:\n    1141:\tmov    %rsi,0x40(%rsp)\n    1146:\tret\n"
                                                 "0000000000001160 <f>:\n    1160:\tret\n0000000000001170 <external>:\n    1170:\tret\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), adjacent_labeled, adjacent,
                              profile_test_string("401141 buster_spill.a.0+0x0 (/t/bin+0x1141)\n401160 f+0x0 (/t/bin+0x1160)\n401160 f+0x0 (/t/bin+0x1160)\n401160 f+0x0 (/t/bin+0x1160)\n"), 24);
    profile_test_check(test, "spill-report beside an adjacent copy", ok, true, profile_report_text(&test->report),
                       "spill-report: 1 samples in f at 1140, 1 (100.00%) at its 1 spills and reloads: 1 spills, 0 reloads, in 1 slots\n"
                       "gpr  64(%rsp)     spills      1 reloads      0  | hottest spill 1 at -\n");

    // An lld executable: its executable segment at file offset 0x6c0 and address 0x16c0.
    const String8 lld = profile_test_string("/b/lld_prog:     file format elf64-x86-64\n\nProgram Header:\n"
                                            "    LOAD off    0x0000000000000000 vaddr 0x0000000000000000 paddr 0x0000000000000000 align 2**12\n"
                                            "         filesz 0x0000000000000658 memsz 0x0000000000000658 flags r--\n"
                                            "    LOAD off    0x00000000000006c0 vaddr 0x00000000000016c0 paddr 0x00000000000016c0 align 2**12\n"
                                            "         filesz 0x0000000000001000 memsz 0x0000000000001000 flags r-x\n\n"
                                            "00000000000017e0 <f>:\n    17e0:\tdec    %ecx\n"
                                            "00000000000017f0 <buster_spill.a.0>:\n    17f0:\tmov    %rsi,0x40(%rsp)\n    17f5:\tjne    17e0 <f>\n    17f7:\tret\n");
    const String8 lld_samples = profile_test_string("5557e0 f+0x0 (/b/lld_prog+0x7e0)\n5557f0 buster_spill.a.0+0x0 (/b/lld_prog+0x7f0)\n5557f5 buster_spill.a.0+0x5 (/b/lld_prog+0x7f5)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), adjacent_labeled, lld, lld_samples, 24);
    profile_test_check(test, "spill-report of an lld executable", ok, true, profile_report_text(&test->report),
                       "spill-report: 3 samples in f at 17e0, 1 (33.33%) at its 1 spills and reloads: 1 spills, 0 reloads, in 1 slots\n"
                       "gpr  64(%rsp)     spills      1 reloads      0  | hottest spill 1 at -\n");
    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), lld, lld_samples, 6);
    profile_test_check(test, "hot-loops of an lld executable", ok, true, profile_report_text(&test->report),
                       "hot-loops: 3 samples in f (4 instructions, 1 loops)\n"
                       "loops by samples:\n"
                       "  17e0-17f5: 3 instructions, 1 stack references, 100.0% of the samples\n"
                       "the smallest loop with half the samples:\n"
                       "  17e0-17f5: 3 instructions, 1 stack references, 100.0% of the samples\n"
                       "         1  17e0  dec    %ecx\n"
                       "         1  17f0  mov    %rsi,0x40(%rsp)\n"
                       "         1  17f5  jne    17e0 <f>\n");

    // Without objdump -p's lines, offsets in the file can't be addresses.
    const String8 bare = profile_test_string("0000000000001140 <f>:\n    1140:\tpush   %rbp\n0000000000001141 <buster_spill.a.0>:\n    1141:\tret\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), adjacent_labeled, bare, profile_test_string(""), 24);
    profile_test_check(test, "spill-report without program headers", ok, false, profile_report_text(&test->report),
                       "spill-report: the disassembly needs its file's LOAD segments (objdump -d -p) and path (absolute, or found from here)\n");
    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), bare, profile_test_string(""), 6);
    profile_test_check(test, "hot-loops without program headers", ok, false, profile_report_text(&test->report),
                       "hot-loops: the disassembly needs its file's LOAD segments (objdump -d -p) and path (absolute, or found from here)\n");

    // #236's fifth review: another tree's build/compiler shares the name, not the path; a relative path that doesn't
    // resolve is no identity; and a spill that is the first instruction has its label at the function's address, which
    // only the symbol table (-t) shows.
    const String8 tree_a = profile_test_string("/w/tree-a/build/compiler:     file format elf64-x86-64\n\nProgram Header:\n"
                                               "    LOAD off    0x0000000000000000 vaddr 0x0000000000000000 paddr 0x0000000000000000 align 2**12\n"
                                               "         filesz 0x0000000000100000 memsz 0x0000000000100000 flags r-x\n\n"
                                               "0000000000001140 <f>:\n    1140:\tpush   %rbp\n"
                                               "0000000000001141 <buster_spill.a.0>:\n    1141:\tmov    %rsi,0x40(%rsp)\n    1146:\tret\n"
                                               "0000000000001170 <external>:\n    1170:\tret\n");
    const String8 two_trees = profile_test_string("401141 buster_spill.a.0+0x0 (/w/tree-a/build/compiler+0x1141)\n"
                                                  "401141 buster_spill.a.0+0x0 (/w/tree-b/build/compiler+0x1141)\n"
                                                  "401140 f+0x0 (/w/tree-b/build/compiler+0x1140)\n401140 f+0x0 (/w/tree-b/build/compiler+0x1140)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), adjacent_labeled, tree_a, two_trees, 24);
    profile_test_check(test, "spill-report with another tree's samples", ok, true, profile_report_text(&test->report),
                       "spill-report: 1 samples in f at 1140, 1 (100.00%) at its 1 spills and reloads: 1 spills, 0 reloads, in 1 slots\n"
                       "gpr  64(%rsp)     spills      1 reloads      0  | hottest spill 1 at -\n");
    ok = profile_hot_loops(&test->arena, &test->report, profile_test_string("f"), tree_a, two_trees, 6);
    profile_test_check(test, "hot-loops with another tree's samples", ok, true, profile_report_text(&test->report),
                       "hot-loops: 1 samples in f (3 instructions, 0 loops)\nloops by samples:\nno loop has half the samples\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), adjacent_labeled,
                              profile_test_string("buster-test-profile-no-such-file:     file format elf64-x86-64\n\nProgram Header:\n"
                                                  "    LOAD off    0x0000000000000000 vaddr 0x0000000000000000 paddr 0x0000000000000000 align 2**12\n"
                                                  "         filesz 0x0000000000100000 memsz 0x0000000000100000 flags r-x\n\n"
                                                  "0000000000001140 <f>:\n    1140:\tpush   %rbp\n0000000000001141 <buster_spill.a.0>:\n    1141:\tret\n"),
                              profile_test_string(""), 24);
    profile_test_check(test, "spill-report of a relative path that doesn't resolve", ok, false, profile_report_text(&test->report),
                       "spill-report: the disassembly needs its file's LOAD segments (objdump -d -p) and path (absolute, or found from here)\n");
    const String8 entry_labeled = profile_test_string("f:\nbuster_spill.a.0:\n\tmovss\t%xmm0, -4(%rsp)  # 4-byte Spill\n\tret\n.Lfunc_end0:\n");
    const String8 entry_headers = profile_test_string(BUSTER_PROFILE_TEST_IMAGE "0000000000001140 <f>:\n    1140:\tvmovss %xmm0,-0x4(%rsp)\n    1146:\tret\n"
                                                      "0000000000001150 <main>:\n    1150:\tret\n");
    const String8 entry_table = profile_test_string(BUSTER_PROFILE_TEST_IMAGE "SYMBOL TABLE:\n"
                                                    "0000000000001140 l       .text\t0000000000000000              buster_spill.a.0\n"
                                                    "0000000000001140 g     F .text\t0000000000000010              f\n\n"
                                                    "0000000000001140 <f>:\n    1140:\tvmovss %xmm0,-0x4(%rsp)\n    1146:\tret\n"
                                                    "0000000000001150 <main>:\n    1150:\tret\n");
    const String8 entry_samples = profile_test_string("401140 f+0x0 (/t/bin+0x1140)\n401146 f+0x6 (/t/bin+0x1146)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), entry_labeled, entry_table, entry_samples, 24);
    profile_test_check(test, "spill-report of a spill at the function's address", ok, true, profile_report_text(&test->report),
                       "spill-report: 2 samples in f at 1140, 1 (50.00%) at its 1 spills and reloads: 1 spills, 0 reloads, in 1 slots\n"
                       "xmm  -4(%rsp)     spills      1 reloads      0  | hottest spill 1 at -\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), entry_labeled, entry_headers, entry_samples, 24);
    profile_test_check(test, "spill-report of a spill at the function's address without the symbol table", ok, false, profile_report_text(&test->report),
                       "spill-report: the disassembly (objdump -d -p -t) has 0 of the 1 labels buster_spill.a.0 to buster_spill.a.0, 0 at two addresses\n");

    // Errors: samples without file offsets, labels the disassembly lacks or has twice, no copy before them, labels out
    // of order or of another tag, and a label last.
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), spill_labeled, spill_disassembly, profile_test_string("401010 buster_spill.a.0+0x0\n"), 24);
    profile_test_check(test, "spill-report without file offsets", ok, false, profile_report_text(&test->report),
                       "spill-report: 1 samples have no offset in the file (perf script's dsoff field)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), spill_labeled,
                              profile_test_string("0000000000001000 <f>:\n    1000:\tret\n0000000000001010 <buster_spill.a.0>:\n    1010:\tret\n"), profile_test_string(""), 24);
    profile_test_check(test, "spill-report with labels missing", ok, false, profile_report_text(&test->report),
                       "spill-report: the disassembly (objdump -d -p -t) has 1 of the 4 labels buster_spill.a.0 to buster_spill.a.3, 0 at two addresses\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("e"), profile_test_string("e:\nbuster_spill.a.0:\n\tret\n"),
                              profile_test_string("0000000000001000 <e>:\n    1000:\tret\n0000000000001010 <buster_spill.a.0>:\n    1010:\tret\n"
                                                  "0000000000002010 <buster_spill.a.0>:\n    2010:\tret\n"), profile_test_string(""), 24);
    profile_test_check(test, "spill-report with a label twice", ok, false, profile_report_text(&test->report),
                       "spill-report: the disassembly (objdump -d -p -t) has 1 of the 1 labels buster_spill.a.0 to buster_spill.a.0, 1 at two addresses\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("e"), profile_test_string("e:\nbuster_spill.a.0:\n\tret\nbuster_spill.a.1:\n\tret\n"),
                              profile_test_string("0000000000001000 <e>:\n    1000:\tret\n0000000000001010 <buster_spill.a.1>:\n    1010:\tret\n"
                                                  "0000000000001020 <buster_spill.a.0>:\n    1020:\tret\n"), profile_test_string(""), 24);
    profile_test_check(test, "spill-report with labels out of address order", ok, false, profile_report_text(&test->report),
                       "spill-report: the labels are out of address order in the disassembly\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("e"), profile_test_string("e:\nbuster_spill.a.0:\n\tret\n"),
                              profile_test_string("0000000000001000 <buster_spill.a.0>:\n    1000:\tret\n0000000000002000 <e>:\n    2000:\tret\n"), profile_test_string(""), 24);
    profile_test_check(test, "spill-report without a copy before its labels", ok, false, profile_report_text(&test->report),
                       "spill-report: no e in the disassembly before buster_spill.a.0\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), profile_test_string("f:\nbuster_spill.a.1:\n\tret\n"), spill_disassembly, profile_test_string(""), 24);
    profile_test_check(test, "spill-report out of order", ok, false, profile_report_text(&test->report),
                       "spill-report: the labels aren't label-spills' (numbered from 0 in order, each before an instruction)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), profile_test_string("f:\nbuster_spill.a.0:\n\tret\nbuster_spill.b.1:\n\tret\n"),
                              spill_disassembly, profile_test_string(""), 24);
    profile_test_check(test, "spill-report with another tag's label", ok, false, profile_report_text(&test->report),
                       "spill-report: the labels aren't label-spills' (numbered from 0 in order, each before an instruction)\n");
    ok = profile_spill_report(&test->arena, &test->report, profile_test_string("f"), profile_test_string("f:\nbuster_spill.a.0:\n"), spill_disassembly, profile_test_string(""), 24);
    profile_test_check(test, "spill-report with a label last", ok, false, profile_report_text(&test->report),
                       "spill-report: the labels aren't label-spills' (numbered from 0 in order, each before an instruction)\n");

    ok = profile_branch_misses(&test->arena, &test->report, profile_test_string(profile_test_brstack), 0x400000, profile_test_string(profile_test_branch_disassembly), 30);
    profile_test_check(test, "branch-misses", ok, true, profile_report_text(&test->report), profile_test_branch_misses);

    // Two sample files, the second one adding _start, at the lowest address, and repeating the first's memset: each
    // function once, the first file's in address order, then the second's _start.
    const String8 start_samples[] = { profile_test_string(profile_test_start_samples), profile_test_string("400104 0x405008/0x400100/P/-/-/0//\n") };
    ok = profile_start_order(&test->arena, &test->report, profile_test_string(profile_test_start_symbols), start_samples, 2);
    profile_test_check(test, "start-order", ok, true, profile_report_text(&test->report),
                       "# start-order: 12 addresses, 1 of them in no function; 3 local functions of main.c's units (0 KB) and 4 by name (0 KB), "
                       "1 left out that share a unit's function's name\n"
                       "main.c helper\n"
                       "main_unit_checker.c check_one\n"
                       "main_unit_checker.c check_two\n"
                       "- check_entry\n"
                       "- _int_malloc\n"
                       "- memset\n"
                       "- _start\n");
    ok = profile_start_order(&test->arena, &test->report, profile_test_string(profile_test_start_symbols), start_samples, 1);
    profile_test_check(test, "start-order of one file", ok, true, profile_report_text(&test->report), profile_test_start_order);
    ok = profile_start_order(&test->arena, &test->report, profile_test_string("Symbol table '.symtab' contains 0 entries:\n"), start_samples, 1);
    profile_test_check(test, "start-order without functions", ok, false, profile_report_text(&test->report), "start-order: no functions in the symbols\n");

    // A file of three traces (start-trace's): memset in all three, check_one in two (and twice in one of them), and
    // main_driver, check_two and _start in one each, which stay in address order.
    const String8 start_traces = profile_test_string(profile_test_start_traces);
    ok = profile_start_order(&test->arena, &test->report, profile_test_string(profile_test_start_symbols), &start_traces, 1);
    profile_test_check(test, "start-order of a file of traces", ok, true, profile_report_text(&test->report),
                       "# start-order: 9 addresses, 0 of them in no function; 3 local functions of main.c's units (0 KB) and 2 by name (0 KB)\n"
                       "- memset\n"
                       "main_unit_checker.c check_one\n"
                       "- _start\n"
                       "main.c main_driver\n"
                       "main_unit_checker.c check_two\n");
    // After a file that ran check_two first, the traces' file places the others, check_two's traces there uncounted.
    const String8 start_traces_after[] = { profile_test_string("402064\n"), start_traces };
    ok = profile_start_order(&test->arena, &test->report, profile_test_string(profile_test_start_symbols), start_traces_after, 2);
    profile_test_check(test, "start-order of a file of traces after another", ok, true, profile_report_text(&test->report),
                       "# start-order: 10 addresses, 0 of them in no function; 3 local functions of main.c's units (0 KB) and 2 by name (0 KB)\n"
                       "main_unit_checker.c check_two\n"
                       "- memset\n"
                       "main_unit_checker.c check_one\n"
                       "- _start\n"
                       "main.c main_driver\n");
}

// 10,000 branches, branch b recorded b % 3 + 1 times and mispredicted b % 3 times: the table grows past its first
// capacity and must keep every count.
static void profile_test_branch_growth(ProfileTest* test)
{
    Arena text = arena_reserve(BUSTER_PROFILE_REPORT_CAPACITY);
    ProfileReport brstack = { .arena = text };
    for (uint64_t b = 0; b < BUSTER_PROFILE_TEST_BRANCHES; b += 1)
    {
        for (uint64_t r = 0; r <= b % 3; r += 1)
        {
            profile_print(&brstack, " 0x%llx/0x10/%c/-/-/1/", (unsigned long long)(0x10000 + 16 * b), r < b % 3 ? 'M' : 'P');
        }
        profile_print(&brstack, "\n");
    }
    // Branches with 2 mispredictions are b % 3 == 2: the first are b = 2, 5 and 8.
    const uint64_t records = BUSTER_PROFILE_TEST_BRANCHES * 2 - 1;
    const uint64_t mispredicted = BUSTER_PROFILE_TEST_BRANCHES - 1;
    char expected[1024];
    snprintf(expected, sizeof(expected),
             "branch-misses: %llu records of %u branches, %llu mispredicted (%.2f%%)\n"
             "     address  mispredicted   records  share\n"
             "       10020             2         3   0.02%%\n"
             "       10050             2         3   0.02%%\n"
             "       10080             2         3   0.02%%\n",
             (unsigned long long)records, BUSTER_PROFILE_TEST_BRANCHES, (unsigned long long)mispredicted, 100.0 * (double)mispredicted / (double)records);
    const bool ok = profile_branch_misses(&test->arena, &test->report, profile_report_text(&brstack), 0, profile_test_string(""), 3);
    profile_test_check(test, "branch-misses' table growth", ok, true, profile_report_text(&test->report), expected);
    arena_release(&brstack.arena);
}

// Runs ab into a temporary file, whose text must be `expected`, with `failures` failed runs.
static void profile_test_ab_case(ProfileTest* test, const char* name, const ProfileAb* ab, uint64_t failures, const char* expected)
{
    FILE* file = tmpfile();
    ProfileAb into = *ab;
    into.output = file != 0 ? fileno(file) : -1;
    const uint64_t failed = file != 0 ? profile_ab_run(&test->arena, &into) : 0;
    char output[4096];
    uint64_t length = 0;
    if (file != 0)
    {
        rewind(file);
        length = fread(output, 1, sizeof(output), file);
        fclose(file);
    }
    profile_test_check(test, name, file != 0 && failed == failures, true, (String8){ .pointer = output, .length = length }, expected);
}

static void profile_test_ab(ProfileTest* test)
{
    test->cases += 1;
    // #1311: for every count of trees to 17, over its period (n rounds for an even n, 2n for an odd one) each round
    // runs every tree once, every tree runs at every place, and directly after every other tree, n's period / n times;
    // a round past the period repeats the round a period before it. Then rows worked out by hand.
    bool order = true;
    for (uint64_t n = 1; n <= 17; n += 1)
    {
        const uint64_t period = n % 2 == 0 ? n : 2 * n;
        uint64_t places[17][17] = { 0 };
        uint64_t follows[17][17] = { 0 };
        for (uint64_t round = 0; round < period; round += 1)
        {
            uint64_t seen = 0;
            for (uint64_t position = 0; position < n; position += 1)
            {
                const uint64_t tree = profile_ab_tree(round, position, n);
                order = order && tree < n && profile_ab_tree(round + period, position, n) == tree;
                seen |= tree < n ? (uint64_t)1 << tree : 0;
                places[tree % n][position] += 1;
                if (position != 0)
                {
                    follows[profile_ab_tree(round, position - 1, n) % n][tree % n] += 1;
                }
            }
            order = order && seen == ((uint64_t)1 << n) - 1;
        }
        for (uint64_t a = 0; a < n; a += 1)
        {
            for (uint64_t b = 0; b < n; b += 1)
            {
                order = order && places[a][b] == period / n && follows[a][b] == (a == b ? 0 : period / n);
            }
        }
    }
    const uint64_t rows[][4] = {
        { 0, 1, 3, 2 },
        { 1, 2, 0, 3 },
        { 2, 3, 1, 0 },
        { 3, 0, 2, 1 },
    };
    for (uint64_t round = 0; round < 4; round += 1)
    {
        for (uint64_t position = 0; position < 4; position += 1)
        {
            order = order && profile_ab_tree(round, position, 4) == rows[round][position];
        }
    }
    for (uint64_t round = 0; round < 3; round += 1)
    {
        for (uint64_t position = 0; position < 3; position += 1)
        {
            order = order && profile_ab_tree(round, position, 3) == (round + position) % 3;
            order = order && profile_ab_tree(round + 3, position, 3) == (round + 2 - position) % 3;
        }
    }
    order = order && profile_ab_tree(1, 0, 2) == 1 && profile_ab_tree(1, 1, 2) == 0 && profile_ab_tree(2, 0, 2) == 0;
    if (!order)
    {
        test->failures += 1;
        printf("  ab's order: FAILED\n");
    }

    // The first CPU this process may run on, for --cpu.
    uint64_t mask[BUSTER_PROFILE_CPUS / 64] = { 0 };
    int64_t cpu = -1;
    if (syscall(SYS_sched_getaffinity, 0, sizeof(mask), mask) > 0)
    {
        for (int64_t c = BUSTER_PROFILE_CPUS - 1; c >= 0; c -= 1)
        {
            cpu = (mask[c / 64] >> (c % 64)) & 1 ? c : cpu;
        }
    }

    const char* const executables[] = { "/usr/bin/true", "/usr/bin/false", "/nonexistent/compiler" };
    const char* const names[] = { "a", "b", "c" };
    char* arguments[] = { "x", "y" };
    const uint64_t starts[] = { 0, 0 };
    const uint64_t counts[] = { 0, 2 };
    const ProfileAb ab = {
        .executables = executables,
        .names = names,
        .tree_count = 3,
        .arguments = arguments,
        .starts = starts,
        .counts = counts,
        .configuration_count = 2,
        .rounds = 2,
        .cpu = -1,
    };
    profile_test_ab_case(test, "ab", &ab, 8,
                         "== round 1 tree a config []\n"
                         "== round 1 tree b config []\n"
                         "ab: round 1 tree b failed\n"
                         "== round 1 tree c config []\n"
                         "ab: can't run /nonexistent/compiler\n"
                         "ab: round 1 tree c failed\n"
                         "== round 1 tree a config [x y]\n"
                         "== round 1 tree b config [x y]\n"
                         "ab: round 1 tree b failed\n"
                         "== round 1 tree c config [x y]\n"
                         "ab: can't run /nonexistent/compiler\n"
                         "ab: round 1 tree c failed\n"
                         "== round 2 tree b config []\n"
                         "ab: round 2 tree b failed\n"
                         "== round 2 tree c config []\n"
                         "ab: can't run /nonexistent/compiler\n"
                         "ab: round 2 tree c failed\n"
                         "== round 2 tree a config []\n"
                         "== round 2 tree b config [x y]\n"
                         "ab: round 2 tree b failed\n"
                         "== round 2 tree c config [x y]\n"
                         "ab: can't run /nonexistent/compiler\n"
                         "ab: round 2 tree c failed\n"
                         "== round 2 tree a config [x y]\n"
                         "ab: done, 8 failed runs\n");

    // Through a lock (env, which runs the rest of its arguments) and pinned.
    ProfileAb locked = ab;
    locked.tree_count = 2;
    locked.configuration_count = 1;
    locked.rounds = 1;
    locked.cpu = cpu;
    locked.lock = "/usr/bin/env";
    profile_test_ab_case(test, "ab through a lock", &locked, 1,
                         "== round 1 tree a config []\n"
                         "== round 1 tree b config []\n"
                         "ab: round 1 tree b failed\n"
                         "ab: done, 1 failed runs\n");
}

// time-runs on shell commands that log their order into a file: the warm-ups in list order, then each run's lists from
// a Williams design's order; statuses kept as the first warm-up's (0 and 3) pass, and one that changes after it
// fails each run, as does a list that can't start.
static void profile_test_time_runs(ProfileTest* test)
{
    test->cases += 1;
    char directory[] = "/tmp/buster-time-runs-XXXXXX";
    bool ok = mkdtemp(directory) != 0;
    char log[64];
    char flag[64];
    char output[64];
    char first[160];
    char second[160];
    char changing[160];
    snprintf(log, sizeof(log), "%s/log", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(flag, sizeof(flag), "%s/flag", directory);
    snprintf(first, sizeof(first), "echo a >> %s", log);
    snprintf(second, sizeof(second), "echo b >> %s; exit 3", log);
    snprintf(changing, sizeof(changing), "test -e %s && exit 1; touch %s", flag, flag);
    char* arguments[] = { "-c", first, "-c", second, "-c", changing };
    const uint64_t starts[] = { 0, 2, 4 };
    const uint64_t counts[] = { 2, 2, 2 };
    const int fd = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    const char* executables[] = { "/bin/sh" };
    const char* const names[] = { "sh" };
    const uint64_t builds[] = { 0 };
    const uint64_t placements[] = { 0 };
    ProfileTimeRuns t = {
        .executables = executables,
        .builds = builds,
        .placements = placements,
        .executable_count = 1,
        .build_names = names,
        .build_count = 1,
        .arguments = arguments,
        .starts = starts,
        .counts = counts,
        .list_count = 2,
        .runs = 3,
        .warmups = 1,
        .after_scalar_ms = 1,
        .output = fd,
    };
    ok = ok && fd != -1 && profile_time_runs(&test->arena, &t) == 0;
    String8 text = ok ? profile_read_file(&test->arena, log) : (String8){ 0 };
    ok = ok && text.length == 16 && memcmp(text.pointer, "a\nb\na\nb\nb\na\na\nb\n", 16) == 0;
    const String8 report = ok ? profile_read_file(&test->arena, output) : (String8){ 0 };
    ok = ok && profile_find(report, profile_string("time-runs: completed warmups: rounds=1 slots=2\nrun 1 list ")) < report.length;
    t.starts = starts + 2;
    t.list_count = 1;
    ok = ok && profile_time_runs(&test->arena, &t) == 3;
    executables[0] = "/nonexistent/compiler";
    ok = ok && profile_time_runs(&test->arena, &t) == 4;
    if (fd != -1)
    {
        close(fd);
    }
    unlink(output);
    unlink(log);
    unlink(flag);
    rmdir(directory);
    if (!ok)
    {
        test->failures += 1;
        printf("  time-runs: FAILED\n");
    }
}

// time-runs --uncounted (#1432): two builds of `sh -c "exit 0"`, compared, open no counters. Each process keeps its wall
// time and status, and its cycles and instructions print, and are kept in the medians, as 0; the builds are compared
// by wall time, and the report says nothing of cycles left uncounted, since none were asked for.
static void profile_test_time_uncounted(ProfileTest* test)
{
    test->cases += 1;
    char directory[] = "/tmp/buster-time-runs-XXXXXX";
    bool ok = mkdtemp(directory) != 0;
    char output[64];
    snprintf(output, sizeof(output), "%s/output", directory);
    char* arguments[] = { "-c", "exit 0" };
    const uint64_t starts[] = { 0 };
    const uint64_t counts[] = { 2 };
    const int fd = ok ? open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
    const char* executables[] = { "/bin/sh", "/bin/sh" };
    const char* const names[] = { "a", "b" };
    const uint64_t builds[] = { 0, 1 };
    const uint64_t placements[] = { 0, 0 };
    uint64_t medians[2 * BUSTER_PROFILE_TIME_FIELDS] = { 0 };
    int statuses[2] = { -1, -1 };
    ProfileTimeRuns t = {
        .executables = executables,
        .builds = builds,
        .placements = placements,
        .executable_count = 2,
        .build_names = names,
        .build_count = 2,
        .arguments = arguments,
        .starts = starts,
        .counts = counts,
        .list_count = 1,
        .runs = 3,
        .warmups = 1,
        .uncounted = true,
        .output = fd,
        .medians = medians,
        .statuses = statuses,
    };
    ok = ok && fd != -1 && profile_time_runs(&test->arena, &t) == 0;
    const String8 report = ok ? profile_read_file(&test->arena, output) : (String8){ 0 };
    ok = ok && profile_find(report, profile_string(" 0 user cycles, 0 instructions, status 0\nrun 3 list 1 ")) < report.length;
    ok = ok && profile_find(report, profile_string("]: 3 runs, median ")) < report.length;
    ok = ok && profile_find(report, profile_string(" 0 user cycles, 0 instructions\n")) < report.length;
    ok = ok && profile_find(report, profile_string("wall time (ms)")) < report.length;
    ok = ok && profile_find(report, profile_string("weren't counted")) == report.length;
    ok = ok && profile_find(report, profile_string("time-runs: done, 0 failed processes\n")) < report.length;
    for (uint64_t s = 0; s < 2; s += 1)
    {
        const uint64_t* slot = medians + s * BUSTER_PROFILE_TIME_FIELDS;
        ok = ok && slot[0] != 0 && slot[6] == 0 && slot[7] == 0 && statuses[s] == 0;
    }
    if (fd != -1)
    {
        close(fd);
    }
    unlink(output);
    rmdir(directory);
    if (!ok)
    {
        test->failures += 1;
        printf("  time-runs --uncounted: FAILED\n%.*s", (int)report.length, (const char*)report.pointer);
    }
}

// time-runs' copies (#509): two builds of two placements each, given out of the slots' order, run from two copies each
// for two runs after a warm-up. Each executable is a script that logs its tag, its path after the copies' directory
// (in the test's directory, where any other path stays whole) and its argument, so the log must be the slots' order:
// placement by placement, each build's in turn, then each copy, in the order of a Williams design by run. The copies
// must be gone afterwards, and so must they after a copy that fails, which fails the command once without running
// anything.
static void profile_test_time_copies(ProfileTest* test)
{
    test->cases += 1;
    char directory[] = "/tmp/buster-time-copies-XXXXXX";
    bool ok = mkdtemp(directory) != 0;
    const char* const tags[] = { "a0", "a1", "b0", "b1" };
    char scripts[4][96];
    for (uint64_t i = 0; ok && i < 4; i += 1)
    {
        snprintf(scripts[i], sizeof(scripts[i]), "%s/%s", directory, tags[i]);
        char text[512];
        const int length = snprintf(text, sizeof(text), "#!/bin/sh\necho \"%s ${0#%s/buster-time-runs-*/} $1\" >> %s/log\n", tags[i], directory, directory);
        const int fd = open(scripts[i], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
        ok = fd != -1 && write(fd, text, (size_t)length) == length;
        ok = fd != -1 && close(fd) == 0 && ok;
    }
    // In the slots' order: a0, b0, a1, b1.
    const char* const executables[] = { scripts[0], scripts[2], scripts[1], scripts[3] };
    const char* const names[] = { "a", "b" };
    const uint64_t builds[] = { 0, 1, 0, 1 };
    const uint64_t placements[] = { 0, 0, 1, 1 };
    char* arguments[] = { "x" };
    const uint64_t starts[] = { 0 };
    const uint64_t counts[] = { 1 };
    const int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
    ProfileTimeRuns t = {
        .executables = executables,
        .builds = builds,
        .placements = placements,
        .executable_count = 4,
        .build_names = names,
        .build_count = 2,
        .copies = 2,
        .directory = directory,
        .arguments = arguments,
        .starts = starts,
        .counts = counts,
        .list_count = 1,
        .runs = 2,
        .warmups = 1,
        .output = null,
    };
    ok = ok && null != -1 && profile_time_runs(&test->arena, &t) == 0;
    char log[96];
    snprintf(log, sizeof(log), "%s/log", directory);
    const String8 text = ok ? profile_read_file(&test->arena, log) : (String8){ 0 };
    // The warm-up in slot order, then the runs in the first two rows of the 8 slots' Williams design (#1311): slots
    // 0, 1, 7, 2, 6, 3, 5, 4, then each one more.
    const char* expected = "a0 000-000 x\nb0 001-000 x\na1 002-000 x\nb1 003-000 x\na0 000-001 x\nb0 001-001 x\na1 002-001 x\nb1 003-001 x\n"
                           "a0 000-000 x\nb0 001-000 x\nb1 003-001 x\na1 002-000 x\na1 002-001 x\nb1 003-000 x\nb0 001-001 x\na0 000-001 x\n"
                           "b0 001-000 x\na1 002-000 x\na0 000-000 x\nb1 003-000 x\nb1 003-001 x\na0 000-001 x\na1 002-001 x\nb0 001-001 x\n";
    ok = ok && profile_equal(text, profile_test_string(expected));
    unlink(log);
    // A copy of an executable that doesn't exist.
    const char* const missing[] = { scripts[0], "/nonexistent/compiler" };
    t.executables = missing;
    t.executable_count = 2;
    t.placements = placements;
    ok = ok && profile_time_runs(&test->arena, &t) == 1 && access(log, F_OK) != 0;
    for (uint64_t i = 0; i < 4; i += 1)
    {
        unlink(scripts[i]);
    }
    // Only the copies' directories could be left: rmdir fails on a directory that isn't empty.
    ok = ok && rmdir(directory) == 0;
    if (null != -1)
    {
        close(null);
    }
    if (!ok)
    {
        test->failures += 1;
        printf("  time-runs' copies: FAILED (%s)\n", directory);
    }
    test->arena.length = 0;
}

// profile_time_compare on values made by hand, against reports worked out by hand: two builds of two placements, run
// from two copies three times each, whose medians, spreads and ranges each come from other values; the second list
// of two builds without copies or placements; and a build of two placements against a reference of one, with copies,
// of one run each.
static void profile_test_time_compare(ProfileTest* test)
{
    const char* const names[] = { "main", "mine", "odd" };
    const char* const executables[] = { "e0", "e1", "e2", "e3" };
    const uint64_t builds[] = { 0, 1, 0, 1 };
    const uint64_t placements[] = { 0, 0, 1, 1 };
    ProfileTimeRuns t = {
        .executables = executables,
        .builds = builds,
        .placements = placements,
        .executable_count = 4,
        .build_names = names,
        .build_count = 2,
        .copies = 2,
        .list_count = 1,
        .runs = 3,
    };
    // values[r * 8 + c * 4 + e]: each unit's runs are its median less 1, its median, and its median plus 2.
    const uint64_t unit_medians[2][4] = {
        { 1000, 1010, 1020, 1030 },
        { 1004, 1012, 1018, 1026 },
    };
    uint64_t values[24];
    for (uint64_t c = 0; c < 2; c += 1)
    {
        for (uint64_t e = 0; e < 4; e += 1)
        {
            values[0 * 8 + c * 4 + e] = unit_medians[c][e] + 2;
            values[1 * 8 + c * 4 + e] = unit_medians[c][e] - 1;
            values[2 * 8 + c * 4 + e] = unit_medians[c][e];
        }
    }
    bool ok = profile_time_compare(&test->arena, &test->report, &t, values, 0, "cycles", 1);
    profile_test_check(test, "time-runs' comparison over placements and copies", ok, true, profile_report_text(&test->report),
                       "list 1, cycles:\n"
                       "  main: 12 runs, median 1017.000; placements 1003.000, 1020.000 (spread 1.69%); copies within 0.40%\n"
                       "  mine: 12 runs, median 1025.000; placements 1012.000, 1029.000 (spread 1.68%); copies within 0.39%; against main +0.79% "
                       "(over placements -0.78% to +2.59%; over placements and copies -0.98% to +3.00%)\n");

    // Two lists of one placement each and no copies: values[r * 4 + l * 2 + e], list 1's never read.
    const uint64_t one_placements[] = { 0, 0 };
    const uint64_t list_values[12] = { 9, 9, 200, 210, 9, 9, 201, 209, 9, 9, 199, 212 };
    t.placements = one_placements;
    t.executable_count = 2;
    t.copies = 0;
    t.list_count = 2;
    ok = profile_time_compare(&test->arena, &test->report, &t, list_values, 1, "wall", 1);
    profile_test_check(test, "time-runs' comparison of one placement", ok, true, profile_report_text(&test->report),
                       "list 2, wall:\n"
                       "  main: 3 runs, median 200.000\n"
                       "  mine: 3 runs, median 210.000; against main +5.00%\n");

    // main and mine with copies alone, and odd at two placements against main's one: values[c * 4 + e].
    const uint64_t odd_builds[] = { 0, 1, 2, 2 };
    const uint64_t odd_placements[] = { 0, 0, 0, 1 };
    const uint64_t odd_values[8] = { 100, 104, 110, 120, 102, 101, 110, 121 };
    t.builds = odd_builds;
    t.placements = odd_placements;
    t.executable_count = 4;
    t.build_count = 3;
    t.copies = 2;
    t.list_count = 1;
    t.runs = 1;
    ok = profile_time_compare(&test->arena, &test->report, &t, odd_values, 0, "user cycles (thousands)", 1000);
    profile_test_check(test, "time-runs' comparison of unequal placements", ok, true, profile_report_text(&test->report),
                       "list 1, user cycles (thousands):\n"
                       "  main: 2 runs, median 0.102; copies within 2.00%\n"
                       "  mine: 2 runs, median 0.104; copies within 2.97%; against main +1.96% (over copies -0.98% to +4.00%)\n"
                       "  odd: 4 runs, median 0.120; placements 0.110, 0.121 (spread 10.00%); copies within 0.83%; against main +17.65% "
                       "(over placements +7.84% to +18.63%; over placements and copies +7.84% to +21.00%)\n");
}

// Runs argv with its output into `output` (a path), and returns whether it exited with status 0.
static bool profile_test_command(char* const* argv, const char* output)
{
    int status = 1;
    const pid_t child = fork();
    if (child == 0)
    {
        const int fd = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd != -1 && dup2(fd, STDOUT_FILENO) != -1)
        {
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    const bool waited = child != -1 && waitpid(child, &status, 0) == child;
    return waited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// #236's reviews: clang's assembly of a program whose static function `function` (an assembler keyword too) has spills
// and prints __func__, labeled, must be the assembly with the labels' lines alone added, and assembled and run must
// print what the program did. Needs clang on PATH.
static void profile_test_program(ProfileTest* test)
{
    static const char source[] = "#include <stdio.h>\n"
                                 "static __attribute__((noinline)) float function(float a)\n"
                                 "{\n"
                                 "    puts(__func__);\n"
                                 "    return a;\n"
                                 "}\n"
                                 "float (*volatile selected)(float) = function;\n"
                                 "int main(int argc, char **argv)\n"
                                 "{\n"
                                 "    (void)argv;\n"
                                 "    return selected((float)argc) != (float)argc;\n"
                                 "}\n";
    const char* temporary = oracle_temporary_directory();
    char directory[512];
    snprintf(directory, sizeof(directory), "%s/buster-test-profile-XXXXXX", temporary);
    char paths[7][600];
    static const char* const names[7] = { "func.c", "func.s", "labeled.s", "original", "instrumented", "original.txt", "instrumented.txt" };
    const bool made = mkdtemp(directory) != 0;
    for (uint64_t i = 0; i < 7; i += 1)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/%s", directory, names[i]);
    }
    bool ok = made && profile_write_file(paths[0], profile_test_string(source));
    char* compile[] = { "clang", "-O3", "-g", "-S", paths[0], "-o", paths[1], 0 };
    ok = ok && profile_test_command(compile, "/dev/null");
    const String8 assembly = ok ? profile_read_file(&test->arena, paths[1]) : (String8){ 0 };
    ProfileReport labeled = { .arena = arena_reserve(BUSTER_PROFILE_REPORT_CAPACITY) };
    ok = ok && assembly.pointer != 0 && profile_label_spills(&labeled, &test->report, profile_test_string("function"), profile_test_string("a"), assembly);
    // The function must have spills to label, and the output must be the input with the labels' lines alone added.
    const String8 text = profile_report_text(&labeled);
    ok = ok && profile_find(text, profile_string("buster_spill.a.0:")) != text.length;
    uint64_t at = 0;
    uint64_t input_at = 0;
    while (ok && at < text.length)
    {
        const String8 line = profile_line(text, &at);
        if (!profile_starts_with(line, profile_string("buster_spill.a.")))
        {
            const String8 input_line = profile_line(assembly, &input_at);
            ok = profile_equal(line, input_line);
        }
    }
    ok = ok && input_at == assembly.length;
    ok = ok && profile_write_file(paths[2], text);
    char* link_original[] = { "clang", paths[1], "-o", paths[3], 0 };
    char* link_labeled[] = { "clang", paths[2], "-o", paths[4], 0 };
    ok = ok && profile_test_command(link_original, "/dev/null") && profile_test_command(link_labeled, "/dev/null");
    char* run_original[] = { paths[3], 0 };
    char* run_labeled[] = { paths[4], 0 };
    ok = ok && profile_test_command(run_original, paths[5]) && profile_test_command(run_labeled, paths[6]);
    const String8 printed = ok ? profile_read_file(&test->arena, paths[5]) : (String8){ 0 };
    const String8 printed_labeled = ok ? profile_read_file(&test->arena, paths[6]) : (String8){ 0 };
    ok = ok && printed.pointer != 0 && printed_labeled.pointer != 0 && profile_equal(printed, profile_test_string("function\n")) && profile_equal(printed_labeled, printed);
    test->cases += 1;
    if (!ok)
    {
        test->failures += 1;
        printf("  a labeled program: FAILED (clang's assembly of a program printing __func__, labeled, didn't build and print \"function\"; files in %s)\n", directory);
    }
    else
    {
        for (uint64_t i = 0; i < 7; i += 1)
        {
            unlink(paths[i]);
        }
        rmdir(directory);
    }
    arena_release(&labeled.arena);
    test->report.arena.length = 0;
    test->arena.length = 0;
}

// #236's fifth review: a function whose first instruction is a spill (its argument, around an asm that clobbers every
// vector register), labeled, linked and disassembled with objdump -d -p -t, whose headers show only the function at the
// label's address: spill-report must find the label in the symbol table. Needs clang and objdump on PATH.
static void profile_test_entry_program(ProfileTest* test)
{
    static const char source[] = "__attribute__((noinline)) float f(float a)\n"
                                 "{\n"
                                 "    __asm__ volatile(\"\"\n"
                                 "                     :\n"
                                 "                     :\n"
                                 "                     : \"xmm0\", \"xmm1\", \"xmm2\", \"xmm3\", \"xmm4\", \"xmm5\", \"xmm6\", \"xmm7\",\n"
                                 "                       \"xmm8\", \"xmm9\", \"xmm10\", \"xmm11\", \"xmm12\", \"xmm13\", \"xmm14\", \"xmm15\",\n"
                                 "                       \"xmm16\", \"xmm17\", \"xmm18\", \"xmm19\", \"xmm20\", \"xmm21\", \"xmm22\", \"xmm23\",\n"
                                 "                       \"xmm24\", \"xmm25\", \"xmm26\", \"xmm27\", \"xmm28\", \"xmm29\", \"xmm30\", \"xmm31\");\n"
                                 "    return a;\n"
                                 "}\n"
                                 "int main(int argc, char** argv)\n"
                                 "{\n"
                                 "    (void)argv;\n"
                                 "    return f((float)argc) != (float)argc;\n"
                                 "}\n";
    const char* temporary = oracle_temporary_directory();
    char directory[512];
    snprintf(directory, sizeof(directory), "%s/buster-test-profile-XXXXXX", temporary);
    char paths[6][600];
    static const char* const names[6] = { "entry.c", "entry.s", "labeled.s", "entry", "entry.dis", "samples.txt" };
    const bool made = mkdtemp(directory) != 0;
    for (uint64_t i = 0; i < 6; i += 1)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/%s", directory, names[i]);
    }
    bool ok = made && profile_write_file(paths[0], profile_test_string(source)) && profile_write_file(paths[5], profile_test_string(""));
    char* compile[] = { "clang", "-O3", "-g", "-march=native", "-S", paths[0], "-o", paths[1], 0 };
    ok = ok && profile_test_command(compile, "/dev/null");
    const String8 assembly = ok ? profile_read_file(&test->arena, paths[1]) : (String8){ 0 };
    ProfileReport labeled = { .arena = arena_reserve(BUSTER_PROFILE_REPORT_CAPACITY) };
    ok = ok && assembly.pointer != 0 && profile_label_spills(&labeled, &test->report, profile_test_string("f"), profile_test_string("entry"), assembly);
    // The first spill must be the function's first instruction: its label right after the function's prologue lines.
    const String8 text = profile_report_text(&labeled);
    ok = ok && profile_find(text, profile_string("buster_spill.entry.0:")) != text.length && profile_write_file(paths[2], text);
    char* link[] = { "clang", paths[2], "-o", paths[3], 0 };
    char* run[] = { paths[3], 0 };
    char* disassemble[] = { "objdump", "-d", "-p", "-t", "--no-show-raw-insn", paths[3], 0 };
    ok = ok && profile_test_command(link, "/dev/null") && profile_test_command(run, "/dev/null") && profile_test_command(disassemble, paths[4]);
    const String8 disassembly = ok ? profile_read_file(&test->arena, paths[4]) : (String8){ 0 };
    test->report.arena.length = 0;
    ok = ok && disassembly.pointer != 0 && profile_spill_report(&test->arena, &test->report, profile_test_string("f"), text, disassembly, profile_test_string(""), 24);
    const String8 report = profile_report_text(&test->report);
    ok = ok && profile_starts_with(report, profile_string("spill-report: 0 samples in f at "));
    test->cases += 1;
    if (!ok)
    {
        test->failures += 1;
        printf("  a spill at a function's address: FAILED (%.*s; files in %s)\n", (int)report.length, report.pointer, directory);
    }
    else
    {
        for (uint64_t i = 0; i < 6; i += 1)
        {
            unlink(paths[i]);
        }
        rmdir(directory);
    }
    arena_release(&labeled.arena);
    test->report.arena.length = 0;
    test->arena.length = 0;
}

// start-trace's reader of an executable's functions, on bytes made here: a file's header, four section headers (none,
// instructions, data, the symbol table) and seven symbols: two functions, an alias of the first, a function in the data
// section, one without a size, an undefined one and an object.
typedef struct ProfileTestImage ProfileTestImage;
struct ProfileTestImage
{
    Elf64_Ehdr header;
    Elf64_Shdr sections[4];
    Elf64_Sym symbols[7];
};

static void profile_test_trace_symbols(ProfileTest* test)
{
    const ProfileTestImage image = {
        .header = {
            .e_ident = { ELFMAG0, ELFMAG1, ELFMAG2, ELFMAG3, ELFCLASS64, ELFDATA2LSB, EV_CURRENT },
            .e_type = ET_DYN,
            .e_machine = EM_X86_64,
            .e_entry = 0x1010,
            .e_shoff = offsetof(ProfileTestImage, sections),
            .e_shentsize = sizeof(Elf64_Shdr),
            .e_shnum = 4,
        },
        .sections = {
            { 0 },
            {
                .sh_type = SHT_PROGBITS,
                .sh_flags = SHF_ALLOC | SHF_EXECINSTR,
            },
            {
                .sh_type = SHT_PROGBITS,
                .sh_flags = SHF_ALLOC | SHF_WRITE,
            },
            {
                .sh_type = SHT_SYMTAB,
                .sh_offset = offsetof(ProfileTestImage, symbols),
                .sh_size = sizeof(image.symbols),
                .sh_entsize = sizeof(Elf64_Sym),
            },
        },
        .symbols = {
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1010,
                .st_size = 4,
            },
            {
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1000,
                .st_size = 8,
            },
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1000,
                .st_size = 8,
            },
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 2,
                .st_value = 0x2000,
                .st_size = 4,
            },
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1020,
            },
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = SHN_UNDEF,
                .st_value = 0x1030,
                .st_size = 4,
            },
            {
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT),
                .st_shndx = 1,
                .st_value = 0x1040,
                .st_size = 4,
            },
        },
    };
    uint64_t count = 0;
    uint64_t entry = 0;
    bool relocatable = false;
    const ProfileBreakpoint* breakpoints = profile_trace_breakpoints(&test->arena, (String8){ .pointer = (char*)&image, .length = sizeof(image) }, &count, &entry, &relocatable);
    bool ok = breakpoints != 0 && count == 2 && breakpoints[0].address == 0x1000 && breakpoints[1].address == 0x1010 && entry == 0x1010 && relocatable;
    ok = ok && profile_trace_find(breakpoints, count, 0x1010) == 1 && profile_trace_find(breakpoints, count, 0x1008) == count && profile_trace_find(breakpoints, count, 0x2000) == count;
    // A file cut short of its symbols, and bytes that are no executable, have none.
    ok = ok && profile_trace_breakpoints(&test->arena, (String8){ .pointer = (char*)&image, .length = sizeof(image) - 1 }, &count, &entry, &relocatable) == 0 && count == 0;
    ok = ok && profile_trace_breakpoints(&test->arena, profile_test_string("#!/bin/sh\n"), &count, &entry, &relocatable) == 0 && count == 0;
    test->cases += 1;
    if (!ok)
    {
        test->failures += 1;
        printf("  start-trace's functions of an executable: FAILED\n");
    }
    test->arena.length = 0;
}

// The most functions the traced test-zstd may run.
#define BUSTER_PROFILE_TEST_TRACE_ADDRESSES 65536
// The most traces profile_test_trace_read records start offsets for.
#define BUSTER_PROFILE_TEST_TRACE_STARTS 8
// The most exclusive functions printed per trace in a start-trace mismatch report.
#define BUSTER_PROFILE_TEST_DIFF_LIMIT 32

// The addresses of start-trace's `text`, its traces' lines but `trace`, into `addresses` (at most `capacity`), each
// trace's first index into `starts` (at most `max_traces`), and how many addresses and traces it has. False if a line
// is neither or an address is there twice in one trace.
static bool profile_test_trace_read(
    String8 text, uint64_t* addresses, uint64_t capacity, uint64_t* starts, uint64_t max_traces, uint64_t* count, uint64_t* traces)
{
    bool result = true;
    uint64_t position = 0;
    uint64_t first = 0;
    *count = 0;
    *traces = 0;
    while (result && position < text.length)
    {
        const String8 line = profile_line(text, &position);
        uint64_t at = 0;
        uint64_t address = 0;
        if (profile_equal(line, profile_string(BUSTER_PROFILE_START_TRACE)))
        {
            if (*traces < max_traces)
            {
                starts[*traces] = *count;
            }
            *traces += 1;
            first = *count;
        }
        else
        {
            result = *traces != 0 && *count < capacity && profile_starts_with(line, profile_string("0x")) && profile_hex(line, &at, &address) && at == line.length;
            for (uint64_t i = first; result && i < *count; i += 1)
            {
                result = addresses[i] != address;
            }
            if (result)
            {
                addresses[*count] = address;
                *count += 1;
            }
        }
    }
    return result;
}

// The address in `image`, an ELF64 file's bytes, of its function named `name`, by its symbol table and that table's
// strings; 0 if it has none. The test looks main up so, by name: taking its address would make the test's command one
// that reaches every command's code, which the call graph's check of split variables then follows.
static uint64_t profile_test_function_address(String8 image, const char* name)
{
    uint64_t result = 0;
    Elf64_Ehdr header = { 0 };
    bool valid = image.length >= sizeof(header);
    if (valid)
    {
        memcpy(&header, image.pointer, sizeof(header));
    }
    valid = valid && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= image.length && (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= image.length - header.e_shoff;
    for (uint32_t i = 0; valid && result == 0 && i < header.e_shnum; i += 1)
    {
        Elf64_Shdr table;
        Elf64_Shdr strings = { 0 };
        memcpy(&table, image.pointer + header.e_shoff + (uint64_t)i * sizeof(table), sizeof(table));
        const bool symbols = table.sh_type == SHT_SYMTAB && table.sh_entsize == sizeof(Elf64_Sym) && table.sh_link < header.e_shnum && table.sh_offset <= image.length &&
                             table.sh_size <= image.length - table.sh_offset;
        if (symbols)
        {
            memcpy(&strings, image.pointer + header.e_shoff + (uint64_t)table.sh_link * sizeof(strings), sizeof(strings));
        }
        const bool named = symbols && strings.sh_offset <= image.length && strings.sh_size <= image.length - strings.sh_offset;
        for (uint64_t s = 0; named && result == 0 && s < table.sh_size / sizeof(Elf64_Sym); s += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, image.pointer + table.sh_offset + s * sizeof(symbol), sizeof(symbol));
            const uint64_t room = symbol.st_name < strings.sh_size ? strings.sh_size - symbol.st_name : 0;
            const char* text = image.pointer + strings.sh_offset + symbol.st_name;
            const bool same = ELF64_ST_TYPE(symbol.st_info) == STT_FUNC && room > strlen(name) && memcmp(text, name, strlen(name) + 1) == 0;
            result = same ? symbol.st_value : 0;
        }
    }
    return result;
}

// The name in `image`, an ELF64 file's bytes, of a defined function symbol at `address`, preferring a sized global
// symbol over a weak one and a weak one over a local alias when more than one shares the address; `(unknown)` if none
// does.
static String8 profile_test_function_name(String8 image, uint64_t address)
{
    String8 result = profile_test_string("(unknown)");
    uint32_t best_rank = 0;
    Elf64_Ehdr header = { 0 };
    bool valid = image.length >= sizeof(header);
    if (valid)
    {
        memcpy(&header, image.pointer, sizeof(header));
    }
    valid = valid && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_ident[EI_DATA] == ELFDATA2LSB &&
            header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= image.length && (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= image.length - header.e_shoff;
    for (uint32_t i = 0; valid && i < header.e_shnum; i += 1)
    {
        Elf64_Shdr table;
        Elf64_Shdr strings = { 0 };
        memcpy(&table, image.pointer + header.e_shoff + (uint64_t)i * sizeof(table), sizeof(table));
        const bool symbols = table.sh_type == SHT_SYMTAB && table.sh_entsize == sizeof(Elf64_Sym) && table.sh_link < header.e_shnum && table.sh_offset <= image.length &&
                             table.sh_size <= image.length - table.sh_offset;
        if (symbols)
        {
            memcpy(&strings, image.pointer + header.e_shoff + (uint64_t)table.sh_link * sizeof(strings), sizeof(strings));
        }
        const bool named = symbols && strings.sh_offset <= image.length && strings.sh_size <= image.length - strings.sh_offset;
        for (uint64_t s = 0; named && s < table.sh_size / sizeof(Elf64_Sym); s += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, image.pointer + table.sh_offset + s * sizeof(symbol), sizeof(symbol));
            const uint64_t room = symbol.st_name < strings.sh_size ? strings.sh_size - symbol.st_name : 0;
            char* text = room != 0 ? image.pointer + strings.sh_offset + symbol.st_name : 0;
            const char* end = text != 0 ? memchr(text, '\0', room) : 0;
            const bool match = ELF64_ST_TYPE(symbol.st_info) == STT_FUNC && symbol.st_shndx != SHN_UNDEF && symbol.st_value == address && end != 0 && end > text;
            const uint32_t bind = ELF64_ST_BIND(symbol.st_info);
            const uint32_t rank = (symbol.st_size != 0 ? 4u : 0u) + (bind == STB_GLOBAL ? 3u : bind == STB_WEAK ? 2u : 1u);
            if (match && rank > best_rank)
            {
                result = (String8){ .pointer = text, .length = (uint64_t)(end - text) };
                best_rank = rank;
            }
        }
    }
    return result;
}

static bool profile_test_trace_contains(const uint64_t* addresses, uint64_t count, uint64_t address)
{
    bool found = false;
    for (uint64_t i = 0; !found && i < count; i += 1)
    {
        found = addresses[i] == address;
    }
    return found;
}

// Writes where two start-traces differ into `report`, naming each function reached by only one trace (from `image`'s
// symbol table) and the first index at which the two traces disagree.
static void profile_test_trace_diff(
    ProfileReport* report, String8 image, const uint64_t* first, uint64_t first_count, const uint64_t* second, uint64_t second_count)
{
    profile_print(report, "    trace 1 has %llu functions, trace 2 has %llu functions\n", (unsigned long long)first_count, (unsigned long long)second_count);
    uint64_t extra_first = 0;
    for (uint64_t i = 0; i < first_count; i += 1)
    {
        if (!profile_test_trace_contains(second, second_count, first[i]))
        {
            if (extra_first < BUSTER_PROFILE_TEST_DIFF_LIMIT)
            {
                const String8 name = profile_test_function_name(image, first[i]);
                profile_print(report, "    only in trace 1 [%llu]: 0x%llx %.*s\n", (unsigned long long)i, (unsigned long long)first[i], (int)name.length, name.pointer);
            }
            extra_first += 1;
        }
    }
    if (extra_first > BUSTER_PROFILE_TEST_DIFF_LIMIT)
    {
        profile_print(report, "    ... and %llu more only in trace 1\n", (unsigned long long)(extra_first - BUSTER_PROFILE_TEST_DIFF_LIMIT));
    }
    uint64_t extra_second = 0;
    for (uint64_t i = 0; i < second_count; i += 1)
    {
        if (!profile_test_trace_contains(first, first_count, second[i]))
        {
            if (extra_second < BUSTER_PROFILE_TEST_DIFF_LIMIT)
            {
                const String8 name = profile_test_function_name(image, second[i]);
                profile_print(report, "    only in trace 2 [%llu]: 0x%llx %.*s\n", (unsigned long long)i, (unsigned long long)second[i], (int)name.length, name.pointer);
            }
            extra_second += 1;
        }
    }
    if (extra_second > BUSTER_PROFILE_TEST_DIFF_LIMIT)
    {
        profile_print(report, "    ... and %llu more only in trace 2\n", (unsigned long long)(extra_second - BUSTER_PROFILE_TEST_DIFF_LIMIT));
    }
    const uint64_t shared = first_count < second_count ? first_count : second_count;
    uint64_t at = 0;
    while (at < shared && first[at] == second[at])
    {
        at += 1;
    }
    if (at < shared)
    {
        const String8 a = profile_test_function_name(image, first[at]);
        const String8 b = profile_test_function_name(image, second[at]);
        profile_print(report, "    first difference at [%llu]: trace 1 has 0x%llx %.*s, trace 2 has 0x%llx %.*s\n",
                      (unsigned long long)at, (unsigned long long)first[at], (int)a.length, a.pointer,
                      (unsigned long long)second[at], (int)b.length, b.pointer);
    }
}

// An in-memory ELF64 executable with a symbol table and string table, for testing start-trace mismatch reports (#6680).
typedef struct ProfileTestNamedImage ProfileTestNamedImage;
struct ProfileTestNamedImage
{
    Elf64_Ehdr header;
    Elf64_Shdr sections[4];
    Elf64_Sym symbols[5];
    char strings[40];
};

static void profile_test_trace_diff_cases(ProfileTest* test)
{
    const ProfileTestNamedImage elf = {
        .header = {
            .e_ident = { ELFMAG0, ELFMAG1, ELFMAG2, ELFMAG3, ELFCLASS64, ELFDATA2LSB, EV_CURRENT },
            .e_type = ET_EXEC,
            .e_machine = EM_X86_64,
            .e_entry = 0x1000,
            .e_shoff = offsetof(ProfileTestNamedImage, sections),
            .e_shentsize = sizeof(Elf64_Shdr),
            .e_shnum = 4,
        },
        .sections = {
            { 0 },
            {
                .sh_type = SHT_PROGBITS,
                .sh_flags = SHF_ALLOC | SHF_EXECINSTR,
            },
            {
                .sh_type = SHT_SYMTAB,
                .sh_link = 3,
                .sh_offset = offsetof(ProfileTestNamedImage, symbols),
                .sh_size = sizeof(elf.symbols),
                .sh_entsize = sizeof(Elf64_Sym),
            },
            {
                .sh_type = SHT_STRTAB,
                .sh_offset = offsetof(ProfileTestNamedImage, strings),
                .sh_size = sizeof(elf.strings),
            },
        },
        .symbols = {
            {
                .st_name = 1,
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1000,
                .st_size = 8,
            },
            {
                .st_name = 13,
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1000,
                .st_size = 8,
            },
            {
                .st_name = 19,
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1010,
                .st_size = 8,
            },
            {
                .st_name = 24,
                .st_info = ELF64_ST_INFO(STB_WEAK, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1020,
                .st_size = 8,
            },
            {
                .st_name = 30,
                .st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC),
                .st_shndx = 1,
                .st_value = 0x1030,
                .st_size = 8,
            },
        },
        .strings = "\0alpha_local\0alpha\0beta\0gamma\0delta\0",
    };
    const String8 image = { .pointer = (char*)&elf, .length = sizeof(elf) };
    uint64_t addresses[16];
    uint64_t starts[BUSTER_PROFILE_TEST_TRACE_STARTS] = { 0 };
    uint64_t count = 0;
    uint64_t traces = 0;

    // Unequal lengths with functions exclusive to each trace, global preferred over local alias, and an unknown address.
    const String8 diff_text = profile_test_string("trace\n0x1000\n0x1020\n0x1030\ntrace\n0x1000\n0x1010\n0x1030\n0x1040\n");
    const bool diff_ok = profile_test_trace_read(diff_text, addresses, 16, starts, BUSTER_PROFILE_TEST_TRACE_STARTS, &count, &traces) &&
                         traces == 2 && starts[0] == 0 && starts[1] == 3 && count == 7;
    if (diff_ok)
    {
        profile_test_trace_diff(&test->report, image, addresses + starts[0], starts[1] - starts[0], addresses + starts[1], count - starts[1]);
    }
    profile_test_check(test, "start-trace mismatch names exclusive functions", diff_ok, true, profile_report_text(&test->report),
                       "    trace 1 has 3 functions, trace 2 has 4 functions\n"
                       "    only in trace 1 [1]: 0x1020 gamma\n"
                       "    only in trace 2 [1]: 0x1010 beta\n"
                       "    only in trace 2 [3]: 0x1040 (unknown)\n"
                       "    first difference at [1]: trace 1 has 0x1020 gamma, trace 2 has 0x1010 beta\n");

    // Same set of functions in a different order.
    const String8 order_text = profile_test_string("trace\n0x1000\n0x1010\n0x1020\ntrace\n0x1000\n0x1020\n0x1010\n");
    const bool order_ok = profile_test_trace_read(order_text, addresses, 16, starts, BUSTER_PROFILE_TEST_TRACE_STARTS, &count, &traces) &&
                          traces == 2 && starts[0] == 0 && starts[1] == 3 && count == 6;
    if (order_ok)
    {
        profile_test_trace_diff(&test->report, image, addresses + starts[0], starts[1] - starts[0], addresses + starts[1], count - starts[1]);
    }
    profile_test_check(test, "start-trace mismatch names first order difference", order_ok, true, profile_report_text(&test->report),
                       "    trace 1 has 3 functions, trace 2 has 3 functions\n"
                       "    first difference at [1]: trace 1 has 0x1010 beta, trace 2 has 0x1020 gamma\n");

    // Strict prefix with an extra function at the end, and a truncated ELF image falling back to (unknown).
    const String8 tail_text = profile_test_string("trace\n0x1000\n0x1010\ntrace\n0x1000\n0x1010\n0x1020\n");
    const bool tail_ok = profile_test_trace_read(tail_text, addresses, 16, starts, BUSTER_PROFILE_TEST_TRACE_STARTS, &count, &traces) &&
                         traces == 2 && starts[0] == 0 && starts[1] == 2 && count == 5;
    if (tail_ok)
    {
        const String8 truncated = { .pointer = image.pointer, .length = sizeof(Elf64_Ehdr) };
        profile_test_trace_diff(&test->report, truncated, addresses + starts[0], starts[1] - starts[0], addresses + starts[1], count - starts[1]);
    }
    profile_test_check(test, "start-trace mismatch on prefix and truncated image", tail_ok, true, profile_report_text(&test->report),
                       "    trace 1 has 2 functions, trace 2 has 3 functions\n"
                       "    only in trace 2 [2]: 0x1020 (unknown)\n");
}

// start-trace of this executable's own test-zstd, a short command that succeeds, twice into one file: each trace must
// hold the same addresses in the same order, each once, main's among them, and the command's status is the trace's. The
// command is deterministic: it makes no file (mkdtemp's random name calls getrandom in some runs only), runs without
// its exit helper (a second task whose first function would land anywhere among the first's last ones, or nowhere), and
// fixes BUSTER_HUGE_PAGES=0 (on bare metal, arena_page_policy otherwise reads /proc/loadavg and conditionally calls
// sysconf and arena_medium_offered as host load changes between runs, #6680). Then a path that isn't there. A
// sanitizer's build leaves the live trace out: LeakSanitizer stops its own process with ptrace as it exits, which a
// process that is already traced refuses.
static void profile_test_start_trace(ProfileTest* test)
{
    const char* temporary = oracle_temporary_directory();
    char directory[512];
    char path[600];
    snprintf(directory, sizeof(directory), "%s/buster-test-profile-XXXXXX", temporary);
    const bool made = mkdtemp(directory) != 0;
    snprintf(path, sizeof(path), "%s/trace.txt", directory);
    bool ok = made;
    if (!BUSTER_SANITIZER_RESOURCES)
    {
        char* trace[] = { "/proc/self/exe", "start-trace", path, "/proc/self/exe", "test-zstd", 0 };
        const char* helper = getenv("BUSTER_EXIT_HELPER");
        const char* huge = getenv("BUSTER_HUGE_PAGES");
        const bool had_helper = helper != 0;
        const bool had_huge = huge != 0;
        char inherited[64];
        char huge_inherited[64];
        snprintf(inherited, sizeof(inherited), "%s", had_helper ? helper : "");
        snprintf(huge_inherited, sizeof(huge_inherited), "%s", had_huge ? huge : "");
        setenv("BUSTER_EXIT_HELPER", "0", 1);
        setenv("BUSTER_HUGE_PAGES", "0", 1);
        ok = ok && profile_test_command(trace, "/dev/null") && profile_test_command(trace, "/dev/null");
        if (had_helper)
        {
            setenv("BUSTER_EXIT_HELPER", inherited, 1);
        }
        else
        {
            unsetenv("BUSTER_EXIT_HELPER");
        }
        if (had_huge)
        {
            setenv("BUSTER_HUGE_PAGES", huge_inherited, 1);
        }
        else
        {
            unsetenv("BUSTER_HUGE_PAGES");
        }
        const String8 text = ok ? profile_read_file(&test->arena, path) : (String8){ 0 };
        uint64_t* addresses = BUSTER_ARENA_PUSH_ARRAY(&test->arena, uint64_t, BUSTER_PROFILE_TEST_TRACE_ADDRESSES);
        uint64_t starts[BUSTER_PROFILE_TEST_TRACE_STARTS] = { 0 };
        uint64_t count = 0;
        uint64_t traces = 0;
        const bool read_ok = ok && text.pointer != 0 && addresses != 0 &&
                             profile_test_trace_read(text, addresses, BUSTER_PROFILE_TEST_TRACE_ADDRESSES, starts, BUSTER_PROFILE_TEST_TRACE_STARTS, &count, &traces);
        const uint64_t first_count = read_ok && traces >= 2 ? starts[1] - starts[0] : 0;
        const uint64_t second_count = read_ok && traces >= 2 ? (traces > 2 ? starts[2] : count) - starts[1] : 0;
        const bool same_traces = read_ok && traces == 2 && first_count >= 2 && first_count == second_count &&
                                 memcmp(addresses + starts[0], addresses + starts[1], first_count * sizeof(uint64_t)) == 0;
        // main's address in the file, and symbol names if the two traces disagree.
        const int file = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
        struct stat stats;
        const bool sized = file != -1 && fstat(file, &stats) == 0 && stats.st_size > 0;
        void* mapping = sized ? mmap(0, (size_t)stats.st_size, PROT_READ, MAP_PRIVATE, file, 0) : MAP_FAILED;
        if (file != -1)
        {
            close(file);
        }
        const String8 image = mapping != MAP_FAILED ? (String8){ .pointer = mapping, .length = (uint64_t)stats.st_size } : (String8){ 0 };
        const uint64_t main_address = image.pointer != 0 ? profile_test_function_address(image, "main") : 0;
        const bool named_main = main_address != 0 && profile_equal(profile_test_function_name(image, main_address), profile_test_string("main"));
        bool ran_main = false;
        for (uint64_t i = 0; same_traces && i < first_count; i += 1)
        {
            ran_main = ran_main || addresses[starts[0] + i] == main_address;
        }
        ok = same_traces && named_main && ran_main;
        test->cases += 1;
        if (!ok)
        {
            test->failures += 1;
            printf("  start-trace of this executable's test-zstd: FAILED (%llu addresses in %llu traces; %s)\n", (unsigned long long)count, (unsigned long long)traces, path);
            if (read_ok && traces == 2 && !same_traces)
            {
                test->report.arena.length = 0;
                profile_test_trace_diff(&test->report, image, addresses + starts[0], first_count, addresses + starts[1], second_count);
                const String8 diff = profile_report_text(&test->report);
                fwrite(diff.pointer, 1, diff.length, stdout);
                test->report.arena.length = 0;
            }
            else if (!read_ok)
            {
                printf("    could not run or read traces\n");
            }
            else if (traces != 2)
            {
                printf("    expected 2 traces, read %llu\n", (unsigned long long)traces);
            }
            else if (!named_main || !ran_main)
            {
                printf("    main (0x%llx) missing or unnamed in trace\n", (unsigned long long)main_address);
            }
        }
        if (mapping != MAP_FAILED)
        {
            munmap(mapping, (size_t)stats.st_size);
        }
        test->arena.length = 0;
    }
    if (ok)
    {
        unlink(path);
        rmdir(directory);
    }
    int status = 0;
    char* missing[] = { "/proc/self/buster-test-profile-not-there", 0 };
    ok = profile_start_trace(&test->arena, &test->report, missing, &status);
    profile_test_check(test, "start-trace of a path that isn't there", ok, false, profile_report_text(&test->report),
                       "start-trace: /proc/self/buster-test-profile-not-there isn't an ELF64 executable with a symbol table of functions\n");
}

static int run_profile_tests(int argc, char** argv)
{
    BUSTER_UNUSED(argv);
    int result = 1;
    if (argc != 0)
    {
        fprintf(stderr, "usage: test-profile\n");
    }
    else
    {
        ProfileTest test = {
            .arena = arena_reserve(BUSTER_PROFILE_ARENA_CAPACITY),
            .report = { .arena = arena_reserve(BUSTER_PROFILE_REPORT_CAPACITY) },
        };
        printf("test-profile:\n");
        profile_test_text_tools(&test);
        profile_test_loop_ranks(&test);
        profile_test_trace_symbols(&test);
        profile_test_trace_diff_cases(&test);
        profile_test_start_trace(&test);
        profile_test_branch_growth(&test);
        profile_test_program(&test);
        profile_test_entry_program(&test);
        profile_test_ab(&test);
        profile_test_time_runs(&test);
        profile_test_time_uncounted(&test);
        profile_test_time_copies(&test);
        profile_test_time_compare(&test);
        printf("test-profile: %llu checks, %llu failed\n", (unsigned long long)test.cases, (unsigned long long)test.failures);
        result = test.failures == 0 ? 0 : 1;
        arena_release(&test.report.arena);
        arena_release(&test.arena);
    }
    return result;
}
