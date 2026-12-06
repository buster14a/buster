# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The step after each link: cmake -DINPUT=LINKED -DOUTPUT=EXECUTABLE -DBAKE=0|1 -DNM=PATH
# [-DPADDING=1 [-DUNSHIFTED=EXECUTABLE [-DMOVED=1 -DSHIFT=BYTES]]]
# [-DCHECKER_SHIFT=BYTES -DUNSHIFTED=EXECUTABLE] -P BusterPostLink.cmake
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
# link with the start's code order, whose padding also goes first in .text), main_unit_backend, an entry in .text, must
# be SHIFT's multiple of 64 bytes later than in UNSHIFTED, give or take whole pages (the C library's string functions,
# first in .text, and some of the units' functions are aligned to 64, which takes up the rest, and the start's padding
# can push the page-aligned checker's sections before .text by a page): before #2728 each unit's page-aligned checker
# section and .text's page alignment absorbed every shift short of a page there.
# With CHECKER_SHIFT, verify the within-page movement of the checker's check_input_run itself.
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
if(PADDING OR DEFINED CHECKER_SHIFT OR NOT DEFINED OBJECTS OR OBJECTS STREQUAL "")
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
        set(moved "")
        if(status EQUAL 0 AND unshifted MATCHES "(^|\n)([0-9a-f]+) T main_unit_backend\n" )
            set(before "${CMAKE_MATCH_2}")
            if(symbols MATCHES "(^|\n)([0-9a-f]+) T main_unit_backend\n")
                math(EXPR moved "0x${CMAKE_MATCH_2} - 0x${before}")
            endif()
        endif()
        math(EXPR expected "(${SHIFT} - ${SHIFT} % 64) % 4096")
        set(offset "")
        if(NOT moved STREQUAL "")
            math(EXPR offset "${moved} % 4096")
        endif()
        if(NOT offset STREQUAL "${expected}")
            post_link_fail("build.sh shifts: ${OUTPUT}'s .text moved by '${moved}' bytes, not ${expected} bytes and whole pages")
        endif()
    endif()
endif()

if(DEFINED CHECKER_SHIFT)
    execute_process(COMMAND "${NM}" "${UNSHIFTED}" OUTPUT_VARIABLE unshifted RESULT_VARIABLE status)
    set(checker "([0-9a-f]+) [tT] check_input_run(\\.buster_split)?\n")
    set(offset "")
    if(status EQUAL 0 AND unshifted MATCHES "${checker}")
        set(before "${CMAKE_MATCH_1}")
        if(symbols MATCHES "${checker}")
            math(EXPR offset "(0x${CMAKE_MATCH_1} - 0x${before} + 4096) % 4096")
        endif()
    endif()
    if(NOT offset STREQUAL "${CHECKER_SHIFT}")
        post_link_fail("build.sh shifts: ${OUTPUT}'s check_input_run moved by '${offset}' within its page, not ${CHECKER_SHIFT}")
    endif()
endif()

file(RENAME "${partial}" "${OUTPUT}")
