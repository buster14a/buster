/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 * Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
 *
 * The script of build/compiler's link by buster-ld (CMakeLists.txt, own-linker). It has what a program's own script can ask: sections before .text and behind
 * .bss, some functions by their sections, a gap, assertions and names for places. exit_helper.c knows the two of the code. src/buster/tools/ci/correctness.tests
 * looks at what came of it. */
SECTIONS
{
    .text.buster_own : ALIGN(0x200000)
    {
        buster_start_probe = .;
        . += 0x20000;
        *(.text.main)
        *(.text.arena_reserve .text.arena_release)
    }
    ASSERT(SIZEOF(.text.buster_own) > 0x20000, "own-linker: the script placed no function")
    .text.buster_own_last :
    {
        *(.text.lane_run)
        buster_start_end = .;
    }
}
INSERT BEFORE .text;
SECTIONS
{
    .bss.buster_own (NOLOAD) : ALIGN(4096)
    {
        buster_own_data_begin = .;
        *(.bss.buster_own)
        buster_own_data_end = .;
    }
    ASSERT(SIZEOF(.bss.buster_own) <= 4096, "own-linker: the data no longer fits in one page")
}
INSERT AFTER .bss;
