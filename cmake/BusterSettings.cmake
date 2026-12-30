# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The build's description, which CMakeLists.txt builds and cmake/BusterPrint.cmake prints (build.sh's print-sources,
# print-compile-flags and print-sanitizer-flags): the sources, in the order they are linked, and the flags that the
# BUSTER_* settings select. Nothing else lists them. A setting unset or empty takes its default, but for
# BUSTER_DEBUG_INFO and BUSTER_LINKER, for which an empty value is an error, as build.sh's environment interface has
# always had them (docs/commands/build.md).

include_guard(GLOBAL)

get_filename_component(BUSTER_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Fails with `text`, one line: CMake's errors wrap theirs, which a reader matching the message, or a person, would
# find split.
function(buster_settings_fail text)
    message(NOTICE "buster: ${text}")
    message(FATAL_ERROR "buster: the settings above are invalid")
endfunction()

# Whether `text` can be one argument of the units' compiles: no quote, backslash or newline, which a string literal
# or the shell would read apart, no semicolon, which separates CMake's list elements, and no $<, which starts a
# generator expression. Into `output`, TRUE or FALSE.
function(buster_settings_plain text output)
    set(plain TRUE)
    foreach(character "\"" "\\" "\n" ";" "$<")
        string(FIND "${text}" "${character}" found)
        if(NOT found EQUAL -1)
            set(plain FALSE)
        endif()
    endforeach()
    set(${output} ${plain} PARENT_SCOPE)
endfunction()

# An opt-in Linux/x86-64 build root (#2035), separate from the machine that runs the build tools. Both headers and
# startfiles/libraries must come from it: --sysroot alone still lets Clang discover the preparation host's GCC.
# The root is a content-verified bundle input; callers keep it immutable for the build's lifetime. Host-side LLVM
# splitters deliberately do not take these flags. Runs no compiler, so this also applies before project()'s probes.
function(buster_settings_sysroot)
    set(sysroot "${BUSTER_SYSROOT}")
    set(gcc_toolchain "${BUSTER_GCC_TOOLCHAIN}")
    set(target "")
    set(flags "")
    if(NOT sysroot STREQUAL "")
        buster_settings_plain("${sysroot}" plain)
        if(NOT IS_ABSOLUTE "${sysroot}" OR NOT plain OR NOT IS_DIRECTORY "${sysroot}/usr/include")
            buster_settings_fail("BUSTER_SYSROOT must be an absolute directory with usr/include and no quotes, backslashes, newlines or semicolons")
        endif()
        file(REAL_PATH "${sysroot}" sysroot)
        if(sysroot STREQUAL "/")
            buster_settings_fail("BUSTER_SYSROOT must name a private build root, not /")
        endif()
        if(gcc_toolchain STREQUAL "")
            set(gcc_toolchain "${sysroot}/usr")
        endif()
        buster_settings_plain("${gcc_toolchain}" plain)
        if(NOT IS_ABSOLUTE "${gcc_toolchain}" OR NOT plain OR NOT IS_DIRECTORY "${gcc_toolchain}/lib/gcc")
            buster_settings_fail("BUSTER_GCC_TOOLCHAIN must be an absolute directory with lib/gcc inside BUSTER_SYSROOT")
        endif()
        file(REAL_PATH "${gcc_toolchain}" gcc_toolchain)
        string(FIND "${gcc_toolchain}/" "${sysroot}/" inside)
        if(NOT inside EQUAL 0)
            buster_settings_fail("BUSTER_GCC_TOOLCHAIN must stay inside BUSTER_SYSROOT")
        endif()
        # A supplied root is a Linux/x86-64 product even when the preparation Clang was built with another default.
        set(target x86_64-unknown-linux-gnu)
        set(flags "--target=${target}" "--sysroot=${sysroot}" "--gcc-toolchain=${gcc_toolchain}")
    elseif(NOT gcc_toolchain STREQUAL "")
        buster_settings_fail("BUSTER_GCC_TOOLCHAIN requires BUSTER_SYSROOT")
    endif()
    set(buster_sysroot "${sysroot}" PARENT_SCOPE)
    set(buster_gcc_toolchain "${gcc_toolchain}" PARENT_SCOPE)
    set(buster_sysroot_target "${target}" PARENT_SCOPE)
    set(buster_sysroot_flags ${flags} PARENT_SCOPE)
endfunction()

# The programs' files (docs/structure.md, "Build"): each includes all the code that its program is made of. buster-ld ships. The benchmarks are part of build/compiler,
# in one file each with the modules that they measure in every configuration that has them.
set(BUSTER_LINKER_PROGRAM src/buster/unity/buster-ld.c)
set(BUSTER_BENCHMARK_PROGRAMS
    src/buster/unity/benchmark-executable.c
    src/buster/unity/benchmark-foreign.c
    src/buster/unity/benchmark-link.c
    src/buster/unity/benchmark-import.c
    src/buster/unity/benchmark-lanes.c
    src/buster/unity/benchmark-floors.c)

# What build/compiler has besides buster-ld's modules and the benchmarks: its entry file and its tools, and the tests, the longest first by their compile times.
# src/buster/tools/ci/build_regression.c checks that each file of tests is in one program.
set(BUSTER_COMPILER_SOURCES
    src/buster/app/main.c
    src/buster/tools/dev/profile.c
    src/buster/tools/dev/parallel.c
    src/buster/tools/dev/call_graph.c
    src/buster/tools/dev/floors_input.c)
set(BUSTER_COMPILER_TESTS
    src/tests/linker/driver.c
    src/tests/linker/write.c
    src/tests/linker/debug.c
    src/tests/linker/driver_dedup.c
    src/tests/linker/import.c
    src/tests/linker/resolve.c
    src/tests/linker/link_program.c
    src/tests/tools/dev/parallel.c
    src/tests/linker/corpus_compare.c
    src/tests/linker/dynamic.c
    src/tests/linker/corpus_contents.c
    src/tests/linker/corpus.c
    src/tests/linker/link.c
    src/tests/linker/bounds.c
    src/tests/linker/write_symbols.c
    src/tests/linker/convert.c
    src/tests/linker/unwind_runtime.c
    src/tests/linker/order.c
    src/tests/linker/gc_link.c
    src/tests/linker/copy.c
    src/tests/linker/unwind.c
    src/tests/linker/literals.c
    src/tests/linker/driver_symbols.c
    src/tests/linker/stack.c
    src/tests/linker/relink_frames.c
    src/tests/linker/gc.c
    src/tests/linker/zstd.c
    src/tests/linker/corpus_debug.c
    src/tests/linker/driver_versions.c
    src/tests/linker/versions.c
    src/tests/linker/section_flags.c
    src/tests/linker/driver_pipeline.c
    src/tests/linker/corpus_reach.c
    src/tests/linker/section_order.c
    src/tests/linker/place.c
    src/tests/linker/run.c
    src/tests/linker/icf.c
    src/tests/linker/driver_words.c
    src/tests/linker/corpus_names.c
    src/tests/linker/link_order.c
    src/tests/arena.c
    src/tests/lane.c
    src/tests/tools/dev/profile.c
    src/tests/process.c
    src/tests/exit_helper.c
    src/tests/linker/inflate.c
    src/tests/app/main.c
    src/tests/linker/dynamic_image.c
    src/tests/tools/dev/floors_input.c
    src/tests/test.c
    src/tests/tools/dev/call_graph.c)

# The modules whose compiles a clean build has to start first, the longest first by their times: one that started late would make the link wait for it (#270). With
# times in its log Ninja starts the longest path first itself (1.12 and later).
set(BUSTER_LONGEST_SOURCES
    src/buster/linker/write_impl.c
    src/buster/linker/resolve.c
    src/buster/linker/convert.c
    src/buster/linker/daemon.c
    src/buster/linker/import.c
    src/buster/linker/relink.c
    src/buster/linker/driver.c)

# Each file that an object of build/compiler or buster-ld is made of, once, into `output`: the programs that are one file, and those that a modules build compiles.
function(buster_settings_sources output)
    file(STRINGS "${BUSTER_SOURCE_DIR}/${BUSTER_LINKER_PROGRAM}" linker REGEX "^#include <[^>]*\\.c>$")
    list(TRANSFORM linker REPLACE "^#include <(.*)>$" "src/\\1")
    set(${output} ${BUSTER_COMPILER_SOURCES} ${linker} ${BUSTER_COMPILER_TESTS} ${BUSTER_LINKER_PROGRAM} ${BUSTER_BENCHMARK_PROGRAMS} PARENT_SCOPE)
endfunction()

# The settings, normalized, into buster_<setting> in the caller's scope, and the name of the build tree that keeps
# them apart from the others (buster_variant): the host ISA, the baseline runtime, the sanitizer and its optimization,
# fuzzing and debug information, each of which changes every file's flags, the programs' form where it isn't the
# configuration's own, and Release in parts. Runs nothing. Fails for a value no build takes, with the message the settings' checks have always
# given.
function(buster_settings_normalize)
    buster_settings_sysroot()
    set(fuzz "${BUSTER_FUZZ_AVAILABLE}")
    if(fuzz STREQUAL "")
        set(fuzz 0)
    endif()
    if(fuzz STREQUAL "0")
        if(NOT "${BUSTER_FUZZ_ENTRY}" STREQUAL "")
            buster_settings_fail("BUSTER_FUZZ_ENTRY requires BUSTER_FUZZ_AVAILABLE=1")
        endif()
    elseif(NOT fuzz STREQUAL "1")
        buster_settings_fail("BUSTER_FUZZ_AVAILABLE must be 0 or 1")
    endif()

    # Fuzzing is instrumented with AddressSanitizer unless the sanitizer is given.
    set(sanitizer "${BUSTER_SANITIZER}")
    if(sanitizer STREQUAL "")
        if(fuzz)
            set(sanitizer address)
        else()
            set(sanitizer none)
        endif()
    endif()
    if(NOT sanitizer MATCHES "^(none|address|undefined|thread|memory)$")
        buster_settings_fail("BUSTER_SANITIZER must be none, address, undefined, thread or memory")
    endif()

    set(arch "${BUSTER_HOST_ARCH}")
    if(arch STREQUAL "")
        set(arch native)
    endif()
    # The name is clang's -march value, or `vector`, `znver5` or `v3`, and part of the build tree's directory name.
    if(NOT arch MATCHES "^[A-Za-z0-9_.][A-Za-z0-9_.-]*$")
        buster_settings_fail("BUSTER_HOST_ARCH must be a -march name, such as native, or znver5, vector or v3")
    endif()
    # The host target's flags: clang's -march=ARCH, or for `vector` and `znver5`, the Zen 5 version's (#5672): exactly
    # isa.h's predicate (#2033), x86-64-v4 and the predicate's features beyond it, tuned for Zen 5. Any CPU that
    # cpu.h admits runs the executable, whatever its model, and hosted CI runs what ships. -march=znver5 is not
    # used: it adds SSE4A, AVX-VNNI and MWAITX, which the start check doesn't ask for (#5827).
    # src/buster/tools/ci/changes.c's self-test keeps this line, isa.h's predicate, the hosted vector row's probe and
    # the tools that name these flags in step; keep it on one line, the tuning last. `v3` is the x86-64-v3 with AES-NI
    # version (#6270).
    if(arch STREQUAL "vector" OR arch STREQUAL "znver5")
        set(host_flags -march=x86-64-v4 -maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni -mtune=znver5)
    elseif(arch STREQUAL "v3")
        set(host_flags -march=x86-64-v3 -maes)
    else()
        set(host_flags -march=${arch})
    endif()

    set(optimization "")
    if(NOT sanitizer STREQUAL "none")
        set(optimization "${BUSTER_SANITIZER_OPTIMIZATION}")
        if(optimization STREQUAL "")
            set(optimization 3)
        endif()
        if(NOT optimization MATCHES "^[123]$")
            buster_settings_fail("BUSTER_SANITIZER_OPTIMIZATION must be 1, 2 or 3")
        endif()
    endif()

    if(NOT DEFINED BUSTER_DEBUG_INFO)
        set(debug_info 1)
    else()
        set(debug_info "${BUSTER_DEBUG_INFO}")
    endif()
    if(NOT debug_info MATCHES "^[01]$")
        buster_settings_fail("BUSTER_DEBUG_INFO must be 0 or 1")
    endif()

    set(entry "")
    if(fuzz)
        if(sanitizer STREQUAL "thread")
            buster_settings_fail("libFuzzer cannot be combined with ThreadSanitizer")
        endif()
        set(entry "${BUSTER_FUZZ_ENTRY}")
        if(entry STREQUAL "")
            set(entry "${BUSTER_SOURCE_DIR}/src/tests/fuzz.c")
        endif()
        get_filename_component(entry "${entry}" REALPATH BASE_DIR "${BUSTER_SOURCE_DIR}")
        # The path is a string literal in every unit, and a list element here.
        buster_settings_plain("${entry}" plain)
        if(NOT EXISTS "${entry}" OR IS_DIRECTORY "${entry}" OR NOT plain)
            buster_settings_fail("BUSTER_FUZZ_ENTRY must name a C file without quotes, backslashes, newlines or semicolons")
        endif()
    endif()

    # Split on whitespace, as the shell split it; each is one argument of every unit's compile.
    string(REGEX MATCHALL "[^ \t\r\n]+" defines "${BUSTER_BUILD_DEFINES}")
    string(FIND "${BUSTER_BUILD_DEFINES}" ";" semicolon)
    string(FIND "${BUSTER_BUILD_DEFINES}" "$<" expression)
    if(NOT semicolon EQUAL -1 OR NOT expression EQUAL -1)
        buster_settings_fail("BUSTER_BUILD_DEFINES can't hold a semicolon or \$<")
    endif()

    # The form of the programs that ship: one file in Release, and an object for each file in Develop, in Debug and with a
    # sanitizer (auto), or one of the two in every configuration. A tree of its own, so that switching it rebuilds neither.
    set(unity "${BUSTER_UNITY}")
    if(unity STREQUAL "")
        set(unity auto)
    endif()
    if(NOT unity MATCHES "^(auto|on|off)$")
        buster_settings_fail("BUSTER_UNITY must be auto, on or off")
    endif()

    # The splitters of a program that is one file (BusterCodegen.cmake): 0, the default, never; 1 requires them; auto takes
    # them where the build's flags allow it and the tools are there (CMakeLists.txt checks them). Release generates the
    # program's native code in parts after the ordinary O3 IR pipeline (a sanitizer build's too: its module is
    # instrumented by that pipeline, so the parts generate the single compile's code, #2639), and Develop splits it before
    # the optimizer. Fuzzing and BUSTER_BUILD_DEFINES keep the single compile. A program made of modules has no use for
    # them. Mod 9 of docs/structure.md times them, and decides whether they stay.
    set(parallel_codegen "${BUSTER_PARALLEL_CODEGEN}")
    if(parallel_codegen STREQUAL "")
        set(parallel_codegen 0)
    endif()
    if(NOT parallel_codegen MATCHES "^(0|1|auto)$")
        buster_settings_fail("BUSTER_PARALLEL_CODEGEN must be auto, 0 or 1")
    endif()
    set(parallel_codegen_required FALSE)
    if(parallel_codegen STREQUAL "1")
        set(parallel_codegen_required TRUE)
    endif()
    if(NOT parallel_codegen STREQUAL "0")
        if(fuzz OR defines)
            if(parallel_codegen_required)
                buster_settings_fail("BUSTER_PARALLEL_CODEGEN=1 requires no fuzzing or BUSTER_BUILD_DEFINES")
            endif()
            set(parallel_codegen 0)
        else()
            set(parallel_codegen 1)
        endif()
    endif()

    # Release in parts (#2559, docs/commands/build.md, "Release in parts"): 1 builds Release's one-file programs in parts
    # before the optimizer, as Develop's; 0, the default, keeps them whole through the optimizer, as the 9700X's gate
    # measured the parts outside its floor. A tree of its own (-parts), so that switching it rebuilds neither. It needs
    # the splitters, which a sanitizer build's Release doesn't take.
    set(release_parts "${BUSTER_RELEASE_PARTS}")
    if(release_parts STREQUAL "")
        set(release_parts 0)
    endif()
    if(NOT release_parts MATCHES "^(0|1)$")
        buster_settings_fail("BUSTER_RELEASE_PARTS must be 0 or 1")
    endif()
    if(release_parts AND (parallel_codegen STREQUAL "0" OR NOT sanitizer STREQUAL "none"))
        buster_settings_fail("BUSTER_RELEASE_PARTS=1 requires BUSTER_PARALLEL_CODEGEN not 0, and no sanitizer, fuzzing or BUSTER_BUILD_DEFINES")
    endif()

    # BUSTER_OMIT_BENCHMARKS=1 (#4617): an uninstrumented tree that leaves BUSTER_BENCHMARK_PROGRAMS
    # out of every configuration's executable, as a sanitizer tree does, for builds whose runs call none of their
    # commands (the hosted rows'). A tree of its own (-nobench), so that switching it rebuilds neither. A sanitizer tree
    # leaves them out already, and is the same tree either way.
    set(omit_benchmarks "${BUSTER_OMIT_BENCHMARKS}")
    if(omit_benchmarks STREQUAL "")
        set(omit_benchmarks 0)
    endif()
    if(NOT omit_benchmarks MATCHES "^(0|1)$")
        buster_settings_fail("BUSTER_OMIT_BENCHMARKS must be 0 or 1")
    endif()
    if(NOT sanitizer STREQUAL "none")
        set(omit_benchmarks 0)
    endif()

    set(variant "${arch}")
    if(NOT sanitizer STREQUAL "none")
        string(APPEND variant "-${sanitizer}-O${optimization}")
    endif()
    if(fuzz)
        string(APPEND variant "-fuzz")
    endif()
    # BUSTER_DEBUG_INFO decides the Release units' debug information but in a sanitizer build, which has line tables.
    if(debug_info STREQUAL "0" AND sanitizer STREQUAL "none")
        string(APPEND variant "-g0")
    endif()
    if(unity STREQUAL "on")
        string(APPEND variant "-unity")
    elseif(unity STREQUAL "off")
        string(APPEND variant "-modules")
    endif()
    if(release_parts)
        string(APPEND variant "-parts")
    endif()
    if(omit_benchmarks)
        string(APPEND variant "-nobench")
    endif()
    if(NOT buster_sysroot STREQUAL "")
        string(SHA256 root_id "${buster_sysroot}\n${buster_gcc_toolchain}")
        string(SUBSTRING "${root_id}" 0 12 root_id)
        string(APPEND variant "-sysroot-${root_id}")
    endif()

    set(buster_fuzz ${fuzz} PARENT_SCOPE)
    set(buster_fuzz_entry "${entry}" PARENT_SCOPE)
    set(buster_sanitizer ${sanitizer} PARENT_SCOPE)
    set(buster_sanitizer_optimization "${optimization}" PARENT_SCOPE)
    set(buster_arch "${arch}" PARENT_SCOPE)
    set(buster_host_flags ${host_flags} PARENT_SCOPE)
    set(buster_sysroot "${buster_sysroot}" PARENT_SCOPE)
    set(buster_gcc_toolchain "${buster_gcc_toolchain}" PARENT_SCOPE)
    set(buster_sysroot_target "${buster_sysroot_target}" PARENT_SCOPE)
    set(buster_sysroot_flags ${buster_sysroot_flags} PARENT_SCOPE)
    set(buster_debug_info ${debug_info} PARENT_SCOPE)
    set(buster_defines ${defines} PARENT_SCOPE)
    set(buster_unity ${unity} PARENT_SCOPE)
    set(buster_omit_benchmarks ${omit_benchmarks} PARENT_SCOPE)
    set(buster_parallel_codegen ${parallel_codegen} PARENT_SCOPE)
    set(buster_parallel_codegen_required ${parallel_codegen_required} PARENT_SCOPE)
    set(buster_release_parts_required ${release_parts} PARENT_SCOPE)
    set(buster_variant "${variant}" PARENT_SCOPE)
endfunction()

# Runs clang (`clang`, a path) for what the flags record of it, into the caller's scope:
#   buster_flags            every unit's flags, but debug information, optimization and BUSTER_BUILD_DEFINES, with
#                           the include directory as -Isrc, relative to the source directory
#   buster_debug            the Release configuration's debug information (-g, none, or -gline-tables-only)
#   buster_optimization     the Release configuration's optimization (-O3, or the sanitizers' level)
#   buster_sanitizer_flags  what a sanitizer build adds to every unit and to the link
#   buster_link_mode        -no-pie (with -static from buster_settings_linker), or -pie for TSan and MSan
#   buster_fuzz_libraries   what a fuzzing build links after the objects
# buster_settings_normalize must have run.
function(buster_settings_tools clang)
    # The stack-protector policy is pinned (#916): a distribution's Clang may default to -fstack-protector-strong
    # while the official release CI stages does not, so the host's configured default would otherwise decide the
    # compiler's code and its measurement. The owner chose no stack protection for now, which matches the official
    # release's default and keeps host and CI builds identical. The post-link step fails a build whose link still
    # references the canary. The compiler's predefined macros still follow the host driver's configured default
    # (c_predefines.c), which -fno-stack-protector would hide, so record that default before adding the flag.
    execute_process(COMMAND "${clang}" ${buster_sysroot_flags} -dM -E -x c /dev/null
        OUTPUT_VARIABLE defaults RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        buster_settings_fail("${clang} -dM -E failed")
    endif()
    if(defaults MATCHES "#define __SSP_ALL__ ")
        set(ssp BUSTER_PREDEFINES_SSP_ALL)
    elseif(defaults MATCHES "#define __SSP_STRONG__ ")
        set(ssp BUSTER_PREDEFINES_SSP_STRONG)
    elseif(defaults MATCHES "#define __SSP__ ")
        set(ssp BUSTER_PREDEFINES_SSP_ON)
    else()
        set(ssp BUSTER_PREDEFINES_SSP_OFF)
    endif()
    set(flags ${buster_sysroot_flags} ${buster_host_flags} -Isrc -fwrapv -funsigned-char -fno-strict-aliasing -Wall -Werror -Wmissing-prototypes -fno-stack-protector
        -DBUSTER_HOST_SSP_DEFAULT=${ssp})

    # The target-query defaults follow the Clang driver used to build this compiler. Keep the triple as a single
    # argument and reject text that cannot be a triple.
    execute_process(COMMAND "${clang}" ${buster_sysroot_flags} -dumpmachine
        OUTPUT_VARIABLE triple OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT triple MATCHES "^[A-Za-z0-9_.-]+$")
        buster_settings_fail("invalid clang default target")
    endif()
    list(APPEND flags "-DBUSTER_CLANG_DEFAULT_TARGET=\"${triple}\"")

    # Refuse a missing or incomplete GCC/runtime closure instead of accepting Clang's fallback to host files.
    if(NOT buster_sysroot STREQUAL "")
        foreach(input crt1.o crti.o crtn.o crtbegin.o crtbeginT.o crtend.o libgcc.a libgcc_eh.a libc.a libm.a libdl.a)
            execute_process(COMMAND "${clang}" ${buster_sysroot_flags} "-print-file-name=${input}"
                OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
            if(NOT status EQUAL 0 OR NOT IS_ABSOLUTE "${path}" OR NOT EXISTS "${path}")
                buster_settings_fail("BUSTER_SYSROOT has no ${input} in Clang's selected runtime closure")
            endif()
            file(REAL_PATH "${path}" resolved)
            string(FIND "${resolved}" "${buster_sysroot}/" inside)
            if(NOT inside EQUAL 0)
                buster_settings_fail("BUSTER_SYSROOT resolves ${input} outside its tree: ${resolved}")
            endif()
        endforeach()
    endif()

    # isa.h stops a build whose target lacks its feature set (#2924): Zen 5 or x86-64-v3 with AES-NI (#6270).
    execute_process(COMMAND "${clang}" ${flags} -E -include src/buster/isa.h -x c /dev/null
        WORKING_DIRECTORY "${BUSTER_SOURCE_DIR}"
        OUTPUT_QUIET ERROR_VARIABLE error RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        buster_settings_fail("BUSTER_HOST_ARCH=${buster_arch} (${buster_host_flags}) isn't a host buster runs on: isa.h needs AVX-512 with its extensions (native on such a CPU, znver5 or vector) or x86-64-v3 with AES-NI (v3):\n${error}")
    endif()

    set(optimization -O3)
    # The executable's debug information: -g, unless BUSTER_DEBUG_INFO is 0, which leaves it out of the sources'
    # objects and takes a fifth of the build's time (the 9700X job builds so, since nothing there reads it). Clang's
    # code with -g is its code without it but for a few functions' stack slots.
    if(buster_debug_info)
        set(debug -g)
    else()
        set(debug "")
    endif()

    # Sanitizer builds keep the production semantics (-fwrapv, unsigned char and aliasing) and instrument every unit
    # and the final link with the same flags. TSan and MSan require a PIE, and a fuzzing build keeps one. ASan and
    # UBSan link at a fixed address, as the ordinary executable does: as a PIE, the address row's executable took
    # 1,688,462 relative relocations at every start (ASan's descriptors of the globals and string literals among them),
    # with 13,000 page faults, which made a small compile's process about 30% slower (#2030).
    set(sanitizer_flags "")
    set(link_mode -no-pie)
    if(buster_sanitizer STREQUAL "address")
        set(sanitizer_flags -fsanitize=address,undefined,bounds -fsanitize-address-use-after-scope
            -fsanitize-address-use-after-return=always)
    elseif(buster_sanitizer STREQUAL "undefined")
        set(sanitizer_flags -fsanitize=undefined,bounds)
    elseif(buster_sanitizer STREQUAL "thread")
        set(sanitizer_flags -fsanitize=thread)
    elseif(buster_sanitizer STREQUAL "memory")
        set(sanitizer_flags -fsanitize=memory -fsanitize-memory-track-origins=2)
    endif()
    if(NOT buster_sanitizer STREQUAL "none")
        list(APPEND sanitizer_flags -fno-sanitize-recover=all -fno-sanitize-trap=all -fno-omit-frame-pointer
            -fno-optimize-sibling-calls)
        if(buster_sanitizer STREQUAL "thread" OR buster_sanitizer STREQUAL "memory" OR buster_fuzz)
            list(APPEND sanitizer_flags -fPIE)
            set(link_mode -pie)
        endif()
        list(APPEND flags ${sanitizer_flags})
        set(optimization -O${buster_sanitizer_optimization})
        set(debug -gline-tables-only)
    endif()

    # Fuzzing is opt-in. Its entry's file defines buster_fuzz_test_input (src/tests/fuzz.h) and is an object of its own, so
    # that switching the entry in a tree compiles that file and relinks (#4616).
    set(fuzz_libraries "")
    if(buster_fuzz)
        # Clang's per-target runtime directory holds it (the official releases' only layout); older layouts name the
        # architecture in the file.
        execute_process(COMMAND "${clang}" -print-runtime-dir OUTPUT_VARIABLE runtime_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
        set(runtime "${runtime_dir}/libclang_rt.fuzzer_no_main.a")
        if(NOT EXISTS "${runtime}")
            execute_process(COMMAND "${clang}" -print-file-name=libclang_rt.fuzzer_no_main-x86_64.a
                OUTPUT_VARIABLE runtime OUTPUT_STRIP_TRAILING_WHITESPACE)
        endif()
        if(NOT IS_ABSOLUTE "${runtime}" OR NOT EXISTS "${runtime}")
            buster_settings_fail("Clang libFuzzer no-main runtime is missing")
        endif()
        list(APPEND flags -fsanitize=fuzzer-no-link -DBUSTER_FUZZ_AVAILABLE=1)
        set(fuzz_libraries "${runtime}" -lstdc++ -pthread)
    endif()

    # A static link (#652) where nothing needs the loader: the sanitizers' runtimes need it, libFuzzer's runtime
    # C++'s shared libraries. The dynamic loader took 8% to 12% of a small compile's task-clock on the 9700X
    # (an empty file's -fsyntax-only, -E -P and a one-line -c, buster-performance's small-unit-start-652-2026-11-05).
    # buster_settings_linker decides it with the linker, which must not be wild.
    set(static_candidate FALSE)
    if(buster_sanitizer STREQUAL "none" AND NOT buster_fuzz)
        set(static_candidate TRUE)
    endif()

    set(buster_static_candidate ${static_candidate} PARENT_SCOPE)
    set(buster_flags ${flags} PARENT_SCOPE)
    set(buster_debug ${debug} PARENT_SCOPE)
    set(buster_optimization ${optimization} PARENT_SCOPE)
    set(buster_sanitizer_flags ${sanitizer_flags} PARENT_SCOPE)
    set(buster_link_mode ${link_mode} PARENT_SCOPE)
    set(buster_fuzz_libraries ${fuzz_libraries} PARENT_SCOPE)
endfunction()

# What a file of build/compiler and buster-ld that isn't a whole program has besides the flags. The benchmarks are whole programs' files without it, since they never
# had it and it gives them other functions of the C library.
set(BUSTER_FILE_FLAGS -D_GNU_SOURCE)

# The Debug configuration's debug information and optimization, in place of the Release configuration's. Debug keeps
# every other flag, so it has the same language and aliasing contracts (-fwrapv, -funsigned-char,
# -fno-strict-aliasing), host ISA, sanitizers and definitions; the code is clang's -O0, whose variables a debugger reads
# everywhere, with full debug information whatever BUSTER_DEBUG_INFO says.
set(BUSTER_DEBUG_CONFIGURATION_DEBUG -g)
set(BUSTER_DEBUG_CONFIGURATION_OPTIMIZATION -O0)

# The Develop configuration's debug information, in place of the Release configuration's: DWARF 4 line tables, whatever
# BUSTER_DEBUG_INFO says. DWARF 5 would record every file's MD5, so that an edit of a header changed the text of each file
# that includes it, and the build optimized them all (BusterModules.cmake; docs/stage1-build-design.md for the parts).
set(BUSTER_DEVELOP_CONFIGURATION_DEBUG -gdwarf-4 -gline-tables-only)
# Its optimization: half the compile time of -O3's, and the tests take no longer (docs/commands/build.md, "Develop").
set(BUSTER_DEVELOP_CONFIGURATION_OPTIMIZATION -O1)

# The code generator's option for a compile whose debug information is line tables alone: Develop's, and a sanitizer
# build's Release (#2739). Such a compile has no variable locations, yet LLVM's instruction-referencing LiveDebugValues
# ran its analysis of the machine values on every function regardless: 188 s of the 1,815 s an x86-64 MSan build's
# compiles took (-ftime-trace's "Live DEBUG_VALUE analysis"), 17% of a part of the checker's unit. The older pass,
# with nothing to track either, takes none of it, and the objects are the same, byte for byte. With -g there are
# variables, which the two passes locate differently, so a -g compile keeps LLVM's default. A build option rather than
# one of the code's flags, as -fmacro-prefix-map is: print-compile-flags leaves it out.
set(BUSTER_LINE_TABLES_CODEGEN -mllvm -experimental-debug-variable-locations=false)

# The linker for the executable's link alone (compilation and IR capture keep their flags), from BUSTER_LINKER, into
# buster_linker_flags (--ld-path=PATH, or none for clang's default) and buster_linker (its description).
function(buster_settings_linker)
    if(NOT DEFINED BUSTER_LINKER)
        set(linker auto)
    else()
        set(linker "${BUSTER_LINKER}")
    endif()
    set(names "")
    if(linker STREQUAL "auto" AND buster_static_candidate)
        # wild 0.10.0 links a static executable whose startup faults in glibc's __ctype_init, at its first TLS access,
        # against Ubuntu's glibc 2.39 and the hosted runners' (#652); mold, lld and GNU ld link it correctly. lld first,
        # for its -O0 (below).
        set(names ld.lld mold)
    elseif(linker STREQUAL "auto")
        set(names wild mold)
    elseif(linker STREQUAL "system")
    elseif(linker STREQUAL "lld" OR linker STREQUAL "bfd")
        set(names ld.${linker})
    elseif(linker STREQUAL "wild" OR linker STREQUAL "mold")
        set(names ${linker})
    elseif(NOT linker MATCHES "^/")
        buster_settings_fail("BUSTER_LINKER must be auto, system, wild, mold, lld, bfd or an absolute path")
    endif()
    set(path "")
    if(linker MATCHES "^/")
        set(path "${linker}")
    else()
        foreach(name IN LISTS names)
            # PATH's programs alone, as the shell finds them.
            find_program(found NAMES ${name} NO_CACHE NO_DEFAULT_PATH PATHS ENV PATH)
            if(found)
                set(path "${found}")
                break()
            endif()
        endforeach()
        if(names AND path STREQUAL "" AND NOT linker STREQUAL "auto")
            buster_settings_fail("requested linker is not an executable file on PATH or at the specified path")
        endif()
    endif()
    set(flags "")
    if(NOT path STREQUAL "")
        execute_process(COMMAND test -f "${path}" -a -x "${path}" RESULT_VARIABLE status)
        if(NOT status EQUAL 0)
            buster_settings_fail("requested linker is not an executable file on PATH or at the specified path")
        endif()
        set(flags "--ld-path=${path}")
    else()
        set(path "system default")
    endif()
    set(buster_linker "${path}" PARENT_SCOPE)
    # The static link, with any linker but wild (above): an explicit wild links dynamically, whatever its file is
    # called (ld.wild, a symlink, a path), as its --version names it ("Wild 0.10.0 ..."). BUSTER_HOST_STATIC tells the
    # code (test_libm.c): a static executable's dlsym(RTLD_DEFAULT, ...) finds nothing.
    set(wild FALSE)
    set(lld FALSE)
    set(own FALSE)
    if(NOT path STREQUAL "system default")
        execute_process(COMMAND "${path}" --version OUTPUT_VARIABLE version ERROR_VARIABLE version_errors
            RESULT_VARIABLE status TIMEOUT 30)
        get_filename_component(linker_name "${path}" NAME)
        if(linker_name STREQUAL "wild" OR "${version}\n${version_errors}" MATCHES "(^|\n)Wild ")
            set(wild TRUE)
        endif()
        # lld's own banner, first in what a --version that succeeds prints: LLD and its version, after at most a vendor's
        # word and its parenthesis ("Ubuntu LLD 23.1.8 ...", #6030). Another linker's may name LLD later, which isn't it.
        if(status EQUAL 0 AND "${version}" MATCHES "^([A-Za-z]+ (\\([^()\n]*\\) )?)?LLD [0-9]")
            set(lld TRUE)
        endif()
        if("${version}\n${version_errors}" MATCHES "(^|\n)buster link-foreign ")
            set(own TRUE)
        endif()
    endif()
    # lld at -O0 keeps each object's strings where the object has them, rather than merging every object's identical
    # strings and laying the pool out in their hashes' order (#652). A compile's comparisons of its options and
    # commands against their names then read a few pages of the pool rather than pages all over it: on the 9700X, an
    # empty file's -fsyntax-only faulted 28 pages of read-only data rather than mold's 67, and took 14% less time from
    # a cold start than mold's link of the same objects (7% for a one-line -c; sqlite3.c's the same). The strings that
    # several objects repeat take 1.8 MB more of the executable. mold takes -O but ignores it.
    if(lld)
        list(APPEND flags -Wl,-O0)
    endif()
    set(buster_linker_flags ${flags} PARENT_SCOPE)
    # Whether the linker is lld, which buster-ld's order of the start needs, or buster's own below (CMakeLists.txt).
    set(buster_lld ${lld} PARENT_SCOPE)
    # Whether the linker is buster's own (buster-ld), which needs its word that buster_ld_entry reaches glibc's startup
    # (CMakeLists.txt, #5848).
    set(buster_own_linker ${own} PARENT_SCOPE)
    # Whether the link merges identical constants and strings across objects (SHF_MERGE): every linker but lld at
    # -O0 and buster-ld without --merge-strings. The parallel parts' join keeps the flags for one that does
    # (build_step merge).
    if(lld OR own)
        set(buster_linker_merges FALSE PARENT_SCOPE)
    else()
        set(buster_linker_merges TRUE PARENT_SCOPE)
    endif()
    if(buster_static_candidate AND NOT wild)
        set(buster_link_mode ${buster_link_mode} -static -Wl,--wrap=__register_frame_info,--wrap=__deregister_frame_info PARENT_SCOPE)
        set(buster_flags ${buster_flags} -DBUSTER_HOST_STATIC=1 PARENT_SCOPE)
        set(buster_static TRUE PARENT_SCOPE)
    else()
        set(buster_static FALSE PARENT_SCOPE)
    endif()
endfunction()
