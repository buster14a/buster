# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The step after each link: cmake -DINPUT=LINKED -DOUTPUT=EXECUTABLE -DBAKE=0|1 -DNM=PATH
# [-DPADDING=1 [-DUNSHIFTED=EXECUTABLE [-DMOVED=1 -DSHIFT=BYTES -DREADELF=PATH]]]
# -P BusterPostLink.cmake
#
# Writes OUTPUT from the linked INPUT, which it leaves as it is, so that an unchanged build links nothing. With BAKE,
# INPUT writes itself with the backend's tables built (bake-tables, src/buster/compiler/baked.c, #590), so that a
# compile starts with them rather than building them: about 2 ms of a small file's compile on a Xeon VM whose kernel
# only madvises huge pages. TSan and MSan PIEs verify their tables in a second process at a different load address.
# Status 77 keeps a cold executable, including fuzzing builds and hosts with a fixed PIE address. A verification
# failure stops the build before publication.
#
# The executable must not reference the stack canary's runtime (#916): -fno-stack-protector pins the policy, and this
# checks that the toolchain's configured default didn't add it back, in the compiler's objects (-DOBJECTS=LIST), or
# without them in the executable. With PADDING, it is a shifted link (build.sh
# shifts): its padding must be in it, and with UNSHIFTED, it must not be that executable byte for byte. With MOVED (a
# link with the start's code order, whose padding also goes first in .text), main_unit_link's offset within .text must
# grow by SHIFT, give or take a 64-byte line's rounding and whole pages: the start's own padding grows
# .text.buster_start before .text, so .text's start moves by the shift too and only the offset within .text measures
# this one (the C library's string functions, first in .text, and some of the units' functions are aligned to 64,
# which takes up the rest): before #2728 each unit's page-aligned checker section and .text's page alignment absorbed
# every shift short of a page there (#5196).
#
# OUTPUT is removed first and written last, by a rename of the finished file, so that a failed step leaves no
# executable there, rather than one that the inputs no longer make.

cmake_minimum_required(VERSION 3.25)

foreach(name INPUT OUTPUT BAKE NM)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "BusterPostLink.cmake: ${name} is required")
    endif()
endforeach()

set(partial "${OUTPUT}.partial")
file(REMOVE "${OUTPUT}" "${partial}")

function(post_link_fail message)
    file(REMOVE "${partial}")
    message(FATAL_ERROR "${message}")
endfunction()

set(baked FALSE)
if(BAKE)
    execute_process(COMMAND "${INPUT}" bake-tables "${partial}" --stage-pie RESULT_VARIABLE status
        OUTPUT_VARIABLE bake_output OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(status STREQUAL "78")
        if(NOT bake_output MATCHES "^0x[0-9a-f]+$")
            post_link_fail("the PIE baker did not report its table address")
        endif()
        # Sanitizers can relaunch with a fixed mapping. Independent starts from the build driver avoid inheriting
        # that choice from the baker. Only an equal mapping is retryable. Every accepted image rebuilds its tables.
        # Eight starts still left 8 of 18 hosted TSan products cold. A later independent mapping can verify
        # the same image for every shard, while a host with a fixed mapping must eventually use its cold link.
        set(max_starts 32)
        foreach(attempt RANGE 1 ${max_starts})
            execute_process(COMMAND "${partial}" test-baked-tables --verify-pie "${bake_output}" RESULT_VARIABLE status)
            if(status STREQUAL "0")
                message(STATUS "verified PIE tables on independent start ${attempt}")
            endif()
            if(NOT status STREQUAL "77")
                break()
            endif()
        endforeach()
        if(status STREQUAL "77")
            message(STATUS "PIE verifier used the baker's mapping on all ${max_starts} starts; using cold tables")
        endif()
    elseif(NOT bake_output STREQUAL "")
        message("${bake_output}")
    endif()
    if(status STREQUAL "0")
        set(baked TRUE)
    elseif(NOT status STREQUAL "77")
        post_link_fail("${INPUT} couldn't bake its tables")
    endif()
endif()
if(NOT baked)
    file(REMOVE "${partial}")
    # The copy keeps the linked file's permissions.
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${INPUT}" "${partial}" RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        post_link_fail("couldn't copy ${INPUT}")
    endif()
endif()

# Only shifted links and the no-objects fallback need the executable's full symbol table. Ordinary links check
# the compiler's objects below, so reading the linked runtime's symbols as well would produce unused work.
if(PADDING OR NOT DEFINED OBJECTS OR OBJECTS STREQUAL "")
    execute_process(COMMAND "${NM}" "${partial}" OUTPUT_VARIABLE symbols RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        post_link_fail("${NM} couldn't read ${partial}")
    endif()
endif()
# The canary in the compiler's own objects (OBJECTS) where they are given: a static link's libc.a defines and calls
# __stack_chk_fail itself, as libc.so.6 does where the executable doesn't see it. Without OBJECTS, in the executable.
if(DEFINED OBJECTS AND NOT OBJECTS STREQUAL "")
    execute_process(COMMAND "${NM}" -u ${OBJECTS} OUTPUT_VARIABLE checked RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        post_link_fail("${NM} couldn't read the objects ${OUTPUT} links")
    endif()
else()
    set(checked "${symbols}")
endif()
string(FIND "${checked}" "__stack_chk_fail" canary)
if(NOT canary EQUAL -1)
    post_link_fail("${OUTPUT} references __stack_chk_fail; -fno-stack-protector didn't take effect")
endif()

if(PADDING)
    string(FIND "${symbols}" " buster_shift_padding\n" padding)
    set(same 1)
    if(DEFINED UNSHIFTED)
        execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${UNSHIFTED}" "${partial}" RESULT_VARIABLE same)
    endif()
    if(padding EQUAL -1 OR same EQUAL 0)
        post_link_fail("build.sh shifts: the linker dropped ${OUTPUT}'s padding")
    endif()
    if(MOVED)
        execute_process(COMMAND "${NM}" "${UNSHIFTED}" OUTPUT_VARIABLE unshifted RESULT_VARIABLE status)
        set(before "")
        set(after "")
        if(status EQUAL 0 AND unshifted MATCHES "(^|\n)([0-9a-f]+) T main_unit_link\n")
            set(before "${CMAKE_MATCH_2}")
        endif()
        if(symbols MATCHES "(^|\n)([0-9a-f]+) T main_unit_link\n")
            set(after "${CMAKE_MATCH_2}")
        endif()
        # The move within .text: .text's own start (readelf's .text address), so that the start section's growth by
        # SHIFT before .text, which the absolute move counted twice (#5196), is not part of it.
        set(moved "")
        if(NOT before STREQUAL "" AND NOT after STREQUAL "")
            set(texts "")
            foreach(executable "${UNSHIFTED}" "${partial}")
                execute_process(COMMAND "${READELF}" -SW "${executable}" OUTPUT_VARIABLE elfsections RESULT_VARIABLE status)
                set(text "")
                if(status EQUAL 0 AND elfsections MATCHES "\\] \\.text +[A-Z]+ +([0-9a-f]+) ")
                    set(text "${CMAKE_MATCH_1}")
                endif()
                list(APPEND texts "${text}")
            endforeach()
            list(GET texts 0 text_before)
            list(GET texts 1 text_after)
            if(NOT text_before STREQUAL "" AND NOT text_after STREQUAL "")
                math(EXPR moved "(0x${after} - 0x${text_after}) - (0x${before} - 0x${text_before})")
            endif()
        endif()
        # SHIFT, give or take a 64-byte line's rounding and whole pages, and moved at all.
        set(ok FALSE)
        if(NOT moved STREQUAL "" AND moved GREATER 0)
            math(EXPR delta "(${moved} - ${SHIFT}) % 4096")
            if(delta LESS 0)
                math(EXPR delta "${delta} + 4096")
            endif()
            if(delta LESS_EQUAL 63 OR delta GREATER_EQUAL 4033)
                set(ok TRUE)
            endif()
        endif()
        if(NOT ok)
            post_link_fail("build.sh shifts: ${OUTPUT}'s .text code moved within .text by '${moved}' bytes, not ${SHIFT} bytes (give or take a 64-byte line's rounding and whole pages)")
        endif()
    endif()
endif()

file(RENAME "${partial}" "${OUTPUT}")
