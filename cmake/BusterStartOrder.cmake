# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The start's code order (#1444, #2873, docs/commands/build.md): the functions that compiles run, from LIST
# (cmake/BusterStartOrder.txt, which `compiler start-order` writes), placed together before .text, where the kernel's
# fault-around maps them in fewer 64 KB windows than where their units' objects have them. They start on a 2 MB
# boundary (ALIGN), in memory as in the file (CMakeLists.txt's -z max-page-size), so that the kernel can map them by
# huge pages from their first byte: three of them hold what every compile measured runs. The first 128 KB there, two
# windows of the kernel's fault-around (lane.c's BUSTER_LANE_EXIT_WINDOW_BYTES), hold no code (buster_start_probe): no
# fault of a process's own maps them, so a page of them is mapped only where a huge page maps the range, which a
# process reads of the first as it exits and, where that read faulted, asks the kernel of the second (lane.c's
# lane_exit_probe); buster_start_end, the checker's section's end, is how far its exit helper then asks for huge pages
# whatever the process ran.
#
# Before that code, from a 2 MB boundary too, the data a compile only reads but that the C library's link puts with
# writable data (#2886): the baked tables (buster_baked, baked.h) and the compiler's own objects' relocated read-only
# data (.data.rel.ro.buster: their .data.rel.ro, which a static link at a fixed address relocates in the file, where the
# C library's own, in .data.rel.ro, is written by its start). The two make a writable segment of their own, between the
# read-only data and the code, which the bake makes read-only (baked.c's bake_seal), so that the exit helper can ask
# for its ranges in huge pages as for the code's. The tape path, frontend and checker lead the relocated data, so
# their small tables share ranges instead of the other units' tests and benchmarks separating them. Each starts on
# a 64 KB fault-around boundary, so preceding units do not shift its tables across the windows.
#
#   buster_start_order_files(LIST SCRIPT SYMBOLS SHIFT_SOURCE CHECKER_SHIFT)
#
# writes SCRIPT, a linker script for lld that places each `UNIT NAME` line's function by its unit's object and its
# section, which every unit compiled with -ffunction-sections has (.text.NAME, or .text.unlikely.NAME for a cold one,
# .text.hot.NAME for a hot one): one unit's copy of a static helper moves, the other units' copies don't, as a symbol
# ordering file, which names symbols, would move all of them. The object is the unit's own (*/UNIT.c.o) or its parallel
# parts' join (*/UNIT/native.o), whose sections may name a function by its alias (.text.NAME.buster_split). The checker's own code (.text.buster_checker, main.c: one section of each unit, which
# starts on a page) follows, every unit's together, and then .text. A shifted link's padding (build.sh shifts) goes right
# before SHIFT_SOURCE's first function here (.text.buster_shift_padding), so that its placements move that unit's code
# here too, and again first in .text (.text.buster_shift_padding_text, first in SYMBOLS), so that they move every unit's
# code there by exactly the shift (buster_start_order_shift_padded). In .text, each unit's page-aligned checker section, empty where the unit has none of
# the checker's code, started its functions on a page, and the page-aligned .text began after the padding: no shift
# moved .text's code (#2728). And SYMBOLS, the `- NAME` lines' names, a symbol ordering file for the global functions
# and the C library's (which the static link places after every object): lld puts their sections first in .text. The
# script can't reorder the functions inside a checker section: where a unit's native code is generated in parallel parts
# (BusterCodegen.cmake), in every static build, whatever its linker, buster_start_order_unit below writes the names the
# split (tools/codegen/presplit.c or split.c, --first) puts first in that section. Each file is written only when its text changes, so
# that an unchanged list relinks nothing.
#
# The small writable state of a compile (lane.c's BUSTER_START_DATA) shares one page after .bss, separate from the
# large arrays of the driver, tests and benchmarks. It stays NOBITS and between __bss_start and _end, so the compile's
# existing advice keeps it in base pages too. A new object that overfills that page fails the link.

function(buster_start_order_write path text)
    set(current "")
    if(EXISTS "${path}")
        file(READ "${path}" current)
    endif()
    if(NOT current STREQUAL text)
        file(WRITE "${path}" "${text}")
    endif()
endfunction()

function(buster_start_order_files list script symbols shift_source checker_shift)
    file(STRINGS "${list}" lines)
    set(sections "")
    set(names "")
    set(padded FALSE)
    set(functions 0)
    foreach(line IN LISTS lines)
        if(line MATCHES "^#" OR line STREQUAL "")
            continue()
        endif()
        if(line MATCHES "^(main|main_unit_[a-z0-9_]+|c_tape)\\.c ([A-Za-z_][A-Za-z0-9_.]*)$")
            set(stem "${CMAKE_MATCH_1}")
            set(name "${CMAKE_MATCH_2}")
            if(NOT padded AND "${stem}.c" STREQUAL "${shift_source}")
                string(APPEND sections "        *(.text.buster_shift_padding)\n")
                set(padded TRUE)
            endif()
            set(wanted ".text.${name} .text.unlikely.${name} .text.hot.${name}")
            # In a unit's parts, a local function another part calls has its alias's name alone where its own
            # part's optimizer folded the two (presplit.c's NAME.buster_split): 368 of the list's 511 were.
            set(joined "${wanted} .text.${name}.buster_split .text.unlikely.${name}.buster_split .text.hot.${name}.buster_split")
            string(APPEND sections "        */${stem}.c.o(${wanted})\n        */${stem}/native.o(${joined})\n")
            math(EXPR functions "${functions} + 1")
        elseif(line MATCHES "^- ([A-Za-z_.][A-Za-z0-9_.@]*)$")
            string(APPEND names "${CMAKE_MATCH_1}\n")
        else()
            message(FATAL_ERROR "buster: ${list} has a line that is neither `UNIT NAME` nor `- NAME`: ${line}")
        endif()
    endforeach()
    if(functions EQUAL 0)
        message(FATAL_ERROR "buster: ${list} names no function of main.c's units")
    endif()
    set(checker_alignment "")
    set(checker_sections "        *(.text.buster_checker)\n")
    if(NOT checker_shift STREQUAL "")
        # The source's p2align 12 makes every unity input page-aligned. Keep that layout for the other units,
        # and use the same 16-byte granularity as BUSTER_CHECKER_OFFSET for this unit's placement experiment.
        # The section still starts on a page and buster_start_end still covers the entire checker.
        set(checker_alignment " ALIGN(4096) SUBALIGN(16)")
        set(checker_sections "")
        foreach(stem IN LISTS linked_names)
            if(stem MATCHES "^main(_unit_[a-z0-9_]+)?$")
                string(APPEND checker_sections "        . = ALIGN(4096);\n")
                if("${stem}.c" STREQUAL "${shift_source}")
                    string(APPEND checker_sections "        . += ${checker_shift};\n")
                endif()
                string(APPEND checker_sections "        */${stem}.c.o(.text.buster_checker)\n        */${stem}/native.o(.text.buster_checker)\n")
            endif()
        endforeach()
        string(APPEND checker_sections "        *(.text.buster_checker)\n")
    endif()
    string(CONCAT text
        "/* The start's code order (cmake/BusterStartOrder.cmake), from ${list}. */\n"
        "SECTIONS\n{\n"
        "    buster_baked : ALIGN(0x200000)\n    {\n        *(buster_baked)\n    }\n"
        "    .data.rel.ro.buster :\n    {\n"
        "        . = ALIGN(0x10000);\n"
        "        */c_tape.c.o(.data.rel.ro .data.rel.ro.*)\n        */c_tape/native.o(.data.rel.ro .data.rel.ro.*)\n"
        "        . = ALIGN(0x10000);\n"
        "        */main_unit_frontend.c.o(.data.rel.ro .data.rel.ro.*)\n        */main_unit_frontend/native.o(.data.rel.ro .data.rel.ro.*)\n"
        "        . = ALIGN(0x10000);\n"
        "        */main_unit_checker.c.o(.data.rel.ro .data.rel.ro.*)\n        */main_unit_checker/native.o(.data.rel.ro .data.rel.ro.*)\n"
        "        *.c.o(.data.rel.ro .data.rel.ro.*)\n        */native.o(.data.rel.ro .data.rel.ro.*)\n    }\n"
        "    .text.buster_start : ALIGN(0x200000)\n    {\n        buster_start_probe = .;\n        . += 0x20000;\n${sections}    }\n"
        "    ASSERT(SIZEOF(.text.buster_start) > 0x20000, \"the start's code order placed no function: the units' objects or sections aren't the link's\")\n"
        "    .text.buster_checker :${checker_alignment}\n    {\n${checker_sections}        buster_start_end = .;\n    }\n"
        "}\nINSERT BEFORE .text;\n"
        "SECTIONS\n{\n"
        "    .bss.buster_start (NOLOAD) : ALIGN(4096)\n    {\n        buster_start_data_begin = .;\n        *(.bss.buster_start)\n        buster_start_data_end = .;\n    }\n"
        "    ASSERT(SIZEOF(.bss.buster_start) <= 4096, \"the compile's small writable state no longer fits in one page\")\n"
        "}\nINSERT AFTER .bss;\n")
    buster_start_order_write("${script}" "${text}")
    # A shifted link's padding before .text's code: the first section lld places there (absent elsewhere, which
    # --no-warn-symbol-ordering lets pass).
    buster_start_order_write("${symbols}" "buster_shift_padding_text\n${names}")
    # Whether SHIFT_SOURCE's padding goes before its functions here, so that a shifted link needs the second padding
    # to move .text (a source with no start-ordered function has its padding right before its objects in .text).
    set(buster_start_order_shift_padded ${padded} PARENT_SCOPE)
endfunction()

# The start's order inside unit UNIT's named sections (#1444): LIST's names of UNIT's own functions (`UNIT.c NAME`) and
# of the global ones (`- NAME`, which any unit may define), in LIST's order, one a line, written to PATH for the
# parallel split's --first, which puts those that the unit defines in .text.buster_checker first in that section.
# `count` is the number of UNIT's own lines; with none, PATH is removed and the split takes no list.
function(buster_start_order_unit list unit path count)
    file(STRINGS "${list}" lines)
    set(names "")
    set(own 0)
    foreach(line IN LISTS lines)
        if(line MATCHES "^${unit}\\.c ([A-Za-z_][A-Za-z0-9_.]*)$")
            string(APPEND names "${CMAKE_MATCH_1}\n")
            math(EXPR own "${own} + 1")
        elseif(line MATCHES "^- ([A-Za-z_.][A-Za-z0-9_.@]*)$")
            string(APPEND names "${CMAKE_MATCH_1}\n")
        endif()
    endforeach()
    if(own EQUAL 0)
        file(REMOVE "${path}")
    else()
        buster_start_order_write("${path}" "${names}")
    endif()
    set(${count} ${own} PARENT_SCOPE)
endfunction()
