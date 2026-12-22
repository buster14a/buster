# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The no-recursion rule on the compiler's call graph: cmake -DCOMPILER=EXECUTABLE -DIR=DIRECTORY
# -P BusterCallGraph.cmake
#
# DIRECTORY holds the call-graph-ir target's captures (CMakeLists.txt): each translation unit's LLVM IR, NAME.ll, and
# capture/inline.ll and capture/strong.ll. The IR is clang's before any LLVM pass, so a call in it is a call in the
# source, at the Release configuration's optimization level, so it holds every body the build may inline (at -O0, clang
# doesn't emit an extern inline body at all). First EXECUTABLE checks the captures of
# src/buster/compiler/call_graph_capture, whose cycle runs through such a body, and the step fails if the check doesn't
# report it; then it checks the units' IR, in the sources' order (BusterSettings.cmake), then buster-ld's unit alone
# (buster-ld/buster_ld.ll), and last each of the wavefront engine's drivers alone (wavefront/NAME.ll, --wavefront).

cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/BusterSettings.cmake")

foreach(name COMPILER IR)
    if(NOT DEFINED ${name})
        message(FATAL_ERROR "BusterCallGraph.cmake: ${name} is required")
    endif()
endforeach()
if(NOT EXISTS "${COMPILER}")
    message(FATAL_ERROR "build.sh check-call-graph: ${COMPILER} is missing; run ./build.sh first")
endif()

set(expected "cycle: inline.ll:recurse -> inline.ll:again -> inline.ll:recurse")
execute_process(COMMAND "${COMPILER}" check-call-graph inline.ll strong.ll
    WORKING_DIRECTORY "${IR}/capture" OUTPUT_VARIABLE report RESULT_VARIABLE status)
string(REGEX MATCH "(^|\n)${expected}(\n|$)" found "${report}")
if(status EQUAL 0 OR found STREQUAL "")
    message(FATAL_ERROR "build.sh check-call-graph: the capture lost the cycle through an inline body; expected \"${expected}\", got:\n${report}")
endif()

set(names "")
foreach(source IN LISTS BUSTER_SOURCES)
    get_filename_component(name "${source}" NAME_WE)
    list(APPEND names "${name}.ll")
endforeach()
execute_process(COMMAND "${COMPILER}" check-call-graph ${names} WORKING_DIRECTORY "${IR}" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "build.sh check-call-graph: the call graph breaks the no-recursion rule")
endif()

# buster-ld's unit, buster-ld/buster_ld.ll: the linker's sources again with buster_ld.c's main, so it is checked in a run
# of its own, against the compiler's allowlist, whose cycles are all the linker's (#5465).
execute_process(COMMAND "${COMPILER}" check-call-graph buster_ld.ll WORKING_DIRECTORY "${IR}/buster-ld" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "build.sh check-call-graph: buster-ld's call graph (buster_ld.c) breaks the no-recursion rule")
endif()

# The wavefront engine's drivers & M1a/M1b IR stack: each defines main, so each is checked in a run of its own, against the
# engine's allowlist (--wavefront / --wavefront-opt-b1, #5365, #5522, #5523, #5524) or --no-allowlist (0 cycles allowed).
foreach(driver wf_cc wf_opt_cc wf_opt_ir_test wf_opt_b1_test wf_opt_b2_test wf_opt_enc_wide_test wf_opt_corpus_test wf_opt_enc_test wf_objcheck wf_driver)
    set(wf_cg_flag "--wavefront")
    if(driver STREQUAL "wf_opt_b1_test")
        set(wf_cg_flag "--wavefront-opt-b1")
    elseif(driver STREQUAL "wf_opt_b2_test" OR driver STREQUAL "wf_opt_enc_wide_test" OR driver STREQUAL "wf_opt_corpus_test" OR driver STREQUAL "wf_opt_enc_test" OR driver STREQUAL "wf_objcheck")
        set(wf_cg_flag "--no-allowlist")
    endif()
    execute_process(COMMAND "${COMPILER}" check-call-graph "${wf_cg_flag}" "${driver}.ll" WORKING_DIRECTORY "${IR}/wavefront"
        RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "build.sh check-call-graph: the wavefront engine's call graph (${driver}.c) breaks the no-recursion rule")
    endif()
endforeach()
