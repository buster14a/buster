# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The build of build/cmake/VARIANT/CONFIG/compiler: Ninja Multi-Config, Debug, Release and Develop in one tree per
# toolchain and variant (CMakePresets.json, build.sh). docs/commands/build.md has the configurations, the settings, the
# targets and the outputs. cmake/BusterSettings.cmake holds the sources and the flags; this file applies them.

cmake_minimum_required(VERSION 3.25)

# Debug, Release and Develop, and Develop when a build names no configuration, as ./build.sh builds (Release where a
# tree has no Develop, as BUSTER_PGO's has Release alone). Release is the configuration every timing measures.
if(NOT DEFINED CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES "Debug;Release;Develop" CACHE STRING "The configurations: any of Debug, Release and Develop")
endif()
if(NOT DEFINED CMAKE_DEFAULT_BUILD_TYPE)
    if("Develop" IN_LIST CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_DEFAULT_BUILD_TYPE Develop CACHE STRING "The configuration a build that names none builds")
    else()
        set(CMAKE_DEFAULT_BUILD_TYPE Release CACHE STRING "The configuration a build that names none builds")
    endif()
endif()

# The flags are the build description's alone. Clear the cache before project() enables C and compiles/links its
# probes: clearing normal variables afterwards is too late for CFLAGS, LDFLAGS or flags from -D/the existing cache.
# Defining every entry also prevents CMake's defaults (Release's -DNDEBUG among them) from being initialized.
# Compiler identification reads CFLAGS itself when CMAKE_C_FLAGS is empty, even with that cache entry defined.
set(ENV{CFLAGS} "")
set(ENV{LDFLAGS} "")
foreach(suffix "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
    set(CMAKE_C_FLAGS${suffix} "" CACHE STRING "Unused: the build description supplies the C flags" FORCE)
    set(CMAKE_EXE_LINKER_FLAGS${suffix} "" CACHE STRING "Unused: the build description supplies the linker flags" FORCE)
endforeach()

# The measurement product's optional root applies to CMake's compiler probes too. Host-side codegen helpers use
# explicit Clang commands without these target flags; they must run on the preparation CPU.
include(cmake/BusterSettings.cmake)
set(BUSTER_SYSROOT "" CACHE PATH "An immutable Linux/x86-64 build root; empty uses the build host")
set(BUSTER_GCC_TOOLCHAIN "" CACHE PATH "The GCC prefix within BUSTER_SYSROOT; empty selects its usr directory")
buster_settings_sysroot()
set(CMAKE_SYSROOT "${buster_sysroot}")
set(CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN "${buster_gcc_toolchain}")
set(CMAKE_C_COMPILER_TARGET "${buster_sysroot_target}")
if(NOT buster_sysroot STREQUAL "")
    # This root carries the compiler's static runtime. A default dynamic CMake probe would require a second runtime
    # closure before Buster's link policy is selected. Compile/archive probes suffice; settings_tools below verifies
    # every required static link input resolves inside this root, and the product's actual link must still succeed.
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
endif()

project(buster LANGUAGES C)

if(NOT CMAKE_GENERATOR STREQUAL "Ninja Multi-Config")
    message(FATAL_ERROR "buster: configure with -G \"Ninja Multi-Config\" (CMakePresets.json and build.sh do)")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "buster: the compiler builds with Clang, not ${CMAKE_C_COMPILER_ID} (${CMAKE_C_COMPILER})")
endif()
foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
    if(NOT config MATCHES "^(Debug|Release|Develop)$")
        message(FATAL_ERROR "buster: CMAKE_CONFIGURATION_TYPES may hold Debug, Release and Develop, not ${config}")
    endif()
endforeach()

# The settings, which build.sh takes from its environment variables of the same names (docs/commands/build.md). An
# empty value is the default, but for BUSTER_DEBUG_INFO and BUSTER_LINKER.
set(BUSTER_HOST_ARCH native CACHE STRING "The host ISA: clang's -march with AVX-512 and host_isa.h's extensions (native, znver5, ...), or vector")
set(BUSTER_DEBUG_INFO 1 CACHE STRING "1: Release has -g; 0: Release has no debug information")
set(BUSTER_LINKER auto CACHE STRING "auto, system, wild, mold, lld, bfd or an absolute path")
set(BUSTER_BUILD_DEFINES "" CACHE STRING "Arguments every unit's compile adds, split on whitespace")
set(BUSTER_SANITIZER "" CACHE STRING "none, address, undefined, thread or memory; empty: address when fuzzing, else none")
set(BUSTER_SANITIZER_OPTIMIZATION 3 CACHE STRING "A sanitizer build's Release optimization level: 1, 2 or 3")
set(BUSTER_FUZZ_AVAILABLE 0 CACHE STRING "1 builds in libFuzzer and the --fuzz driver")
set(BUSTER_FUZZ_ENTRY "" CACHE FILEPATH "The fuzzing entry's C file (src/buster/compiler/fuzz.c when empty)")
set(BUSTER_BAKE 1 CACHE STRING "0 leaves the backend's tables to be built when the executable runs")
set(BUSTER_PGO 0 CACHE STRING "1 builds Release with a profile of the compiler's own compiles (Release alone)")
set(BUSTER_PGO_TRAIN "" CACHE FILEPATH "A bash script that trains BUSTER_PGO's profile in place of the default compiles")
set(BUSTER_PGO_CORPUS "" CACHE PATH "With BUSTER_PGO=1, the frozen corpus (tools/ci/fetch-corpus.sh) whose sqlite3.c trains the tape path's profile")
set(BUSTER_OMIT_BENCHMARKS 0 CACHE STRING "1 leaves the benchmark units a sanitizer tree leaves out of every configuration's executable (a -nobench tree)")
set(BUSTER_PARALLEL_CODEGEN auto CACHE STRING "auto, 1 or 0: the two longest Release units' native code, and Develop's units, in parallel parts")
set(BUSTER_DEVELOP_SOURCE_PIECES 1 CACHE BOOL "Compile the checker and backend in separate source pieces in Develop")
set(BUSTER_CI_OBJECT_LAUNCHER "" CACHE FILEPATH "Verified first-parent object launcher for hosted sanitizer products")
if(BUSTER_CI_OBJECT_LAUNCHER)
    set(CMAKE_C_COMPILER_LAUNCHER "${BUSTER_CI_OBJECT_LAUNCHER}")
endif()
set(BUSTER_CI_SANITIZER_CHECKER "" CACHE PATH "Verified same-run sanitizer checker package for the hosted product owner")
set(BUSTER_RELEASE_PARTS 0 CACHE STRING "1 builds Release's main.c units in parts before the optimizer, as Develop's (a -parts tree)")
set(BUSTER_SELF_BUILT "" CACHE STRING "The units Develop compiles with the previous stage: none, tests, or units' file names")
set(BUSTER_SELF_COMPILER "" CACHE FILEPATH "The previous stage, an absolute path (the tree's Release executable when empty)")
set(BUSTER_LEXER_VARIANTS "" CACHE STRING "NAME=SOURCE;... lexers compiled in for benchmark-lexer (build.sh lexer-variant)")
set(BUSTER_SHIFT_SOURCE "" CACHE STRING "The source whose code the shifted links move (build.sh shifts)")
set(BUSTER_SHIFTS "" CACHE STRING "The shifted links' padding sizes in bytes (build.sh shifts)")
set(BUSTER_CHECKER_PLACEMENTS 0 CACHE BOOL "Shift the checker unit's page position instead of .text (build.sh shifts)")

include(cmake/BusterSettings.cmake)
buster_settings_normalize()
buster_settings_tools("${CMAKE_C_COMPILER}")
buster_settings_linker()
# The start's code order (#1444, cmake/BusterStartOrder.cmake): in a static link, whatever the linker, so that switching
# it relinks alone, every unit's functions in sections of their own, and the units in parts' and the parallel split's
# with the functions compiles run (cmake/BusterStartOrder.txt) first in .text.buster_checker, which is the
# object's own order; and with lld, those functions placed together before .text.
#
# The executable's pages in huge pages (#2873, docs/commands/build.md): a static link places each segment as far from
# its bytes in the file as a multiple of 2 MB (-z max-page-size), which is what lets the kernel map a 2 MB range of the
# file that the page cache holds as one huge page by one fault, where main's text was a page off. The segments' sizes
# and contents are the same; the addresses between them skip to the next 2 MB.
set(buster_start_order FALSE)
set(buster_split_order FALSE)
if(buster_static)
    list(APPEND buster_host_flags -ffunction-sections)
    list(APPEND buster_flags -ffunction-sections)
    list(APPEND buster_linker_flags -Wl,-z,max-page-size=0x200000)
    set(buster_split_order TRUE)
    include(cmake/BusterStartOrder.cmake)
    set(start_order_list "${CMAKE_SOURCE_DIR}/cmake/BusterStartOrder.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${start_order_list}" "${CMAKE_SOURCE_DIR}/cmake/BusterStartOrder.cmake")
endif()
if(buster_static AND buster_lld)
    set(buster_start_order TRUE)
    set(start_order_script "${CMAKE_BINARY_DIR}/start-order.ld")
    set(start_order_symbols "${CMAKE_BINARY_DIR}/start-order.symbols")
    buster_start_order_files("${start_order_list}" "${start_order_script}" "${start_order_symbols}" "${BUSTER_SHIFT_SOURCE}" "")
endif()
message(STATUS "buster: variant ${buster_variant}, stage 1 linker: ${buster_linker}, static: ${buster_static}, start order: ${buster_start_order}")
if(buster_pgo AND "Debug" IN_LIST CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "buster: BUSTER_PGO builds the Release configuration alone; configure with CMAKE_CONFIGURATION_TYPES=Release")
endif()
if(buster_pgo AND NOT BUSTER_LEXER_VARIANTS STREQUAL "")
    message(FATAL_ERROR "buster: lexer-variant: BUSTER_PGO builds build/compiler and the shifts' executables alone")
endif()
if(buster_parallel_codegen AND NOT BUSTER_LEXER_VARIANTS STREQUAL "")
    if(buster_parallel_codegen_required)
        message(FATAL_ERROR "buster: BUSTER_PARALLEL_CODEGEN does not yet support lexer variants")
    endif()
    set(buster_parallel_codegen 0)
endif()

find_program(BUSTER_NM NAMES nm llvm-nm NO_CACHE REQUIRED)

# The toolchain's identity, as build.sh records it, for build.sh to see when a tree a preset configured has another
# clang now: CMake itself notices a compiler at another path, but not another file or version at the same one (after
# which `cmake --fresh --preset NAME` configures the tree afresh).
get_filename_component(compiler_file "${CMAKE_C_COMPILER}" REALPATH)
execute_process(COMMAND "${CMAKE_C_COMPILER}" --version OUTPUT_VARIABLE compiler_version)
string(REGEX MATCH "^[^\n]*" compiler_version "${compiler_version}")
file(WRITE "${CMAKE_BINARY_DIR}/buster-toolchain.txt" "clang ${CMAKE_C_COMPILER} (${compiler_file}): ${compiler_version}\n")

# The flags' only differences from a direct clang command are the build's mechanics: CMake's depfile options and
# CMAKE_INTDIR, a definition no source reads, the include directory's absolute path, and -fmacro-prefix-map, which
# keeps __FILE__ relative to the source directory, as it is when clang runs from there (assert's messages).
# Nor does the link take CMake's additions: no RPATH for the baseline runtime's libraries, which the executable has
# never had, and no linker depfile (--dependency-file), which CMake probes on the default linker rather than the one
# BUSTER_LINKER selects. The link's inputs are the objects and the files given by path, which CMake tracks itself.
set(CMAKE_SKIP_RPATH ON)
set(CMAKE_LINK_DEPENDS_USE_LINKER OFF)

# Arguments in one SHELL: group, which keeps them in their order and as many times as they come; CMake would otherwise
# merge repeated options.
function(buster_shell_group output)
    set(group "")
    foreach(argument IN LISTS ARGN)
        string(REPLACE "\\" "\\\\" argument "${argument}")
        string(REPLACE "\"" "\\\"" argument "${argument}")
        string(APPEND group " \"${argument}\"")
    endforeach()
    if(group STREQUAL "")
        set(${output} "" PARENT_SCOPE)
    else()
        set(${output} "SHELL:${group}" PARENT_SCOPE)
    endif()
endfunction()

set(flags ${buster_flags})
list(TRANSFORM flags REPLACE "^-Isrc$" "-I${CMAKE_SOURCE_DIR}/src")
set(cmake_flags ${flags})
# Ordinary CMake targets receive these once through CMAKE_* above; custom compiler commands use flags in full.
if(buster_sysroot_flags)
    list(REMOVE_ITEM cmake_flags ${buster_sysroot_flags})
endif()
buster_shell_group(flags_group ${cmake_flags})

# A lexer-variant build replaces BUSTER_BUILD_DEFINES with the list of the variants it compiles in.
set(lexer_variants "")
set(lexer_names "")
foreach(variant IN LISTS BUSTER_LEXER_VARIANTS)
    if(NOT variant MATCHES "^([A-Za-z_][A-Za-z0-9_]*)=(.+)$")
        message(FATAL_ERROR "buster: BUSTER_LEXER_VARIANTS' ${variant} isn't NAME=SOURCE")
    endif()
    set(name "${CMAKE_MATCH_1}")
    get_filename_component(path "${CMAKE_MATCH_2}" REALPATH)
    buster_settings_plain("${path}" plain)
    if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}" OR NOT plain OR name IN_LIST lexer_names)
        message(FATAL_ERROR "buster: BUSTER_LEXER_VARIANTS' ${variant} isn't NAME=SOURCE of a file, each NAME once")
    endif()
    list(APPEND lexer_names "${name}")
    list(APPEND lexer_variants "${name}=${path}")
endforeach()
if(lexer_variants)
    set(variant_list "")
    foreach(name IN LISTS lexer_names)
        string(APPEND variant_list " BUSTER_LEXER_VARIANT(${name})")
    endforeach()
    buster_shell_group(defines_group "-DBUSTER_LEXER_VARIANTS=${variant_list}")
    set(self_definitions "-DBUSTER_LEXER_VARIANTS=${variant_list}")
else()
    buster_shell_group(defines_group ${buster_defines})
    set(self_definitions ${buster_defines})
endif()

# The compile options of a unit of the executable: the Release configuration's debug information and optimization
# (BusterSettings.cmake), the Debug configuration's or the Develop configuration's (Release's optimization with line
# tables), around the flags, then the definitions, as print-compile-flags prints them.
# With BUSTER_PGO, the profile follows the flags, as -fprofile-instr-use; the trained profile is built before the
# units and recompiles them when it changes. The tape path's unit (c_tape.c, a plain -c's compiler since #3820), whose
# code the compiler's own compiles never run, takes the path's own profile, trained on the corpus (BUSTER_PGO_CORPUS),
# or none, as the direct path's unit it replaced did (#3582): the compiler's profile, where every count of that code was
# zero, made sqlite3.c's -c by the direct path take 4.8% more user cycles on the 9700X.
set(pgo "${CMAKE_BINARY_DIR}/pgo")
set(profile_use "")
set(tape_profile_use "")
set(buster_tape_unit c_tape)
if(buster_pgo)
    set(profile_use "-fprofile-instr-use=${pgo}/compiler.profdata")
    if(NOT buster_pgo_corpus STREQUAL "")
        set(tape_profile_use "-fprofile-instr-use=${pgo}/tape.profdata")
    endif()
endif()
buster_shell_group(develop_debug_group ${BUSTER_DEVELOP_CONFIGURATION_DEBUG} ${BUSTER_LINE_TABLES_CODEGEN})
# The configurations whose debug information is line tables alone take BUSTER_LINE_TABLES_CODEGEN
# (BusterSettings.cmake): Develop always, and Release in a sanitizer build; buster_release_line_tables is Release's,
# for its parts' jobs too.
set(buster_release_line_tables "")
if(buster_debug STREQUAL "-gline-tables-only")
    set(buster_release_line_tables ${BUSTER_LINE_TABLES_CODEGEN})
endif()
buster_shell_group(release_debug_group ${buster_debug} ${buster_release_line_tables})
# Optional Clang diagnostics for the edit loop. Apply them to the custom IR
# compiles as well as CMake's normal C compiles, including Develop's parts.
set(BUSTER_CLANG_TIMING off CACHE STRING "Clang timing diagnostics: off, trace, report or both")
set(clang_timing_flags "")
if(BUSTER_CLANG_TIMING MATCHES "^(trace|both)$")
    list(APPEND clang_timing_flags -ftime-trace -ftime-trace-verbose)
endif()
if(BUSTER_CLANG_TIMING MATCHES "^(report|both)$")
    list(APPEND clang_timing_flags -ftime-report)
endif()
function(buster_unit_options target definitions profile)
    target_compile_options(${target} PRIVATE ${clang_timing_flags}
        "$<$<CONFIG:Release>:${release_debug_group}>"
        "$<$<CONFIG:Debug>:${BUSTER_DEBUG_CONFIGURATION_DEBUG}>"
        "$<$<CONFIG:Develop>:${develop_debug_group}>"
        "${flags_group}"
        ${profile}
        "$<IF:$<CONFIG:Debug>,${BUSTER_DEBUG_CONFIGURATION_OPTIMIZATION},${buster_optimization}>"
        ${definitions}
        "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
endfunction()

include(cmake/BusterCodegen.cmake)
include(cmake/BusterSourcePieces.cmake)
if(buster_parallel_codegen)
    buster_codegen_tools(codegen_available codegen_missing)
    if(NOT codegen_available AND buster_parallel_codegen_required)
        message(FATAL_ERROR "buster: BUSTER_PARALLEL_CODEGEN=1 needs ${codegen_missing}")
    elseif(NOT codegen_available)
        message(STATUS "buster: parallel native generation is off: no ${codegen_missing}")
        set(buster_parallel_codegen 0)
    else()
        buster_codegen_splitter()
    endif()
endif()
message(STATUS "buster: parallel native generation: ${buster_parallel_codegen}")
# The Develop configuration (docs/commands/build.md, "Develop"): its main.c units in parts before the optimizer where
# the parts' tools are (BusterCodegen.cmake), else whole, and the benchmark units BUSTER_DEVELOP_ON_DEMAND names left
# out of its executable, whose commands then name the configurations that have them.
set(buster_develop FALSE)
if("Develop" IN_LIST CMAKE_CONFIGURATION_TYPES)
    set(buster_develop TRUE)
endif()
# The units in parts (BusterCodegen.cmake, #2559): Develop's main.c units split before the optimizer, and Release's
# too with BUSTER_RELEASE_PARTS=1 (buster_release_parts). Otherwise Release's units pass the optimizer whole and the
# two longest generate their native code in parts after it (split.c, buster_split_parts): the 9700X's gate measured
# Release in parts outside its floor (docs/commands/build.md, "Release in parts"). A sanitizer tree's parts would be
# instrumented apart, after inlining across parts was lost: its Develop compiles every unit whole.
set(buster_unit_parts FALSE)
set(buster_release_parts FALSE)
set(buster_split_parts FALSE)
if(buster_parallel_codegen AND buster_sanitizer STREQUAL "none")
    set(buster_unit_parts TRUE)
    if(buster_release_parts_required)
        set(buster_release_parts TRUE)
    endif()
endif()
if(buster_release_parts_required AND NOT buster_release_parts)
    message(FATAL_ERROR "buster: BUSTER_RELEASE_PARTS=1 needs the units in parts, which this tree hasn't: no ${codegen_missing}")
endif()
if(buster_parallel_codegen AND NOT buster_release_parts)
    set(buster_split_parts TRUE)
endif()
message(STATUS "buster: Develop configuration: ${buster_develop}, units in parts: ${buster_unit_parts}, Release in parts: ${buster_release_parts}")

# The benchmark units a tree leaves out, which stand-ins replace (cmake/BusterDevelopAbsent.cmake): a sanitizer tree's
# BUSTER_SANITIZER_ON_DEMAND in every configuration (#2639), and a BUSTER_OMIT_BENCHMARKS=1 tree's the same (#4617),
# else Develop's BUSTER_DEVELOP_ON_DEMAND in Develop alone. absent_tree: the tree leaves them out of every configuration.
set(absent_reason "")
set(absent_units "")
set(absent_tree FALSE)
if(NOT buster_sanitizer STREQUAL "none")
    set(absent_reason sanitizer)
    set(absent_units ${BUSTER_SANITIZER_ON_DEMAND})
    set(absent_tree TRUE)
elseif(buster_omit_benchmarks)
    set(absent_reason omitted)
    set(absent_units ${BUSTER_SANITIZER_ON_DEMAND})
    set(absent_tree TRUE)
elseif(buster_develop)
    set(absent_reason develop)
    set(absent_units ${BUSTER_DEVELOP_ON_DEMAND})
endif()

# The units Develop compiles with the previous stage (BUSTER_SELF_BUILT, #2630; docs/commands/build.md, "Self-built
# units"): a clang-built executable, the tree's Release one unless BUSTER_SELF_COMPILER names another, compiles each
# at Tier 1 into CONFIG/self/NAME.c.o, which Develop's link takes in place of the unit's clang object or parts (and
# Release and Debug never). Develop's graph has no rule for the Release executable, a file it reads, which build.sh
# builds first where it is missing: an edit's units are compiled by the stage built before it, not by the executable
# the build makes, and a new previous stage compiles them again. Their flags are the units' less clang's warnings
# (-Wall -Werror, clang's check, which Release and CI keep), the start order's -ffunction-sections and the debug
# information, with absolute paths, which its dependency file then names (so __FILE__, assert's, is the absolute path
# where clang's -fmacro-prefix-map makes it relative, an option the compiler doesn't follow). They read the headers
# of the clang that builds the tree (BUSTER_CLANG_RESOURCE_DIR, its resource directory, where the compiler would take
# the highest version /usr/lib/clang has), and its predefined macros for the units' flags and optimization
# (CONFIG/self/predefines.h), which differ from the compiler's own in clang's patch release and in __BUSTER__
# (#2630's step 1).
set(self_compiler "")
set(self_predefines "${CMAKE_BINARY_DIR}/$<CONFIG>/self/predefines.h")
set(self_flags ${flags})
list(REMOVE_ITEM self_flags -Wall -Werror -ffunction-sections)
# As the parts' commands (BusterCodegen.cmake): each names every input it reads, so that it waits for those alone
# rather than for every unit the link takes.
set(self_explicit "")
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
    set(self_explicit DEPENDS_EXPLICIT_ONLY)
endif()
if(buster_self_built)
    if(NOT "Develop" IN_LIST CMAKE_CONFIGURATION_TYPES)
        message(FATAL_ERROR "buster: BUSTER_SELF_BUILT builds Develop's units, and this tree has no Develop")
    endif()
    set(self_compiler "${buster_self_compiler}")
    if(self_compiler STREQUAL "")
        if(NOT "Release" IN_LIST CMAKE_CONFIGURATION_TYPES)
            message(FATAL_ERROR "buster: BUSTER_SELF_BUILT's previous stage is the tree's Release executable, and this tree has no Release; name one with BUSTER_SELF_COMPILER")
        endif()
        set(self_compiler "${CMAKE_BINARY_DIR}/Release/compiler")
    endif()
    execute_process(COMMAND "${CMAKE_C_COMPILER}" -print-resource-dir
        OUTPUT_VARIABLE self_resources OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT IS_DIRECTORY "${self_resources}/include")
        message(FATAL_ERROR "buster: BUSTER_SELF_BUILT: ${CMAKE_C_COMPILER} -print-resource-dir names no headers")
    endif()
    string(REPLACE ";" " " self_list "${buster_self_built}")
    message(STATUS "buster: Develop's units by the previous stage (${self_compiler}): ${self_list}")
    # The flags that decide clang's predefined macros: the units' but their definitions and include directories.
    set(macro_flags ${self_flags})
    list(FILTER macro_flags EXCLUDE REGEX "^-[DUI]")
    add_custom_command(OUTPUT "${self_predefines}"
        COMMAND "${CMAKE_C_COMPILER}" -dM -E ${macro_flags} ${buster_optimization} -x c /dev/null -o "${self_predefines}"
        DEPENDS "${CMAKE_C_COMPILER}"
        COMMENT "Writing clang's predefined macros for the previous stage's units"
        ${self_explicit}
        VERBATIM)
endif()
function(buster_self_unit name source)
    set(object "${CMAKE_BINARY_DIR}/$<CONFIG>/self/${name}.c.o")
    add_custom_command(OUTPUT "${object}"
        COMMAND "${CMAKE_COMMAND}" -E env "BUSTER_CLANG_RESOURCE_DIR=${self_resources}"
            "${self_compiler}" --tier1 -c "${CMAKE_SOURCE_DIR}/${source}" -o "${object}" ${self_flags} ${self_definitions}
            --predefines "${self_predefines}" -MD -MF "${object}.d"
        DEPFILE "${object}.d"
        DEPENDS "${self_compiler}" "${self_predefines}"
        COMMENT "Building ${source} with the previous stage"
        ${self_explicit}
        VERBATIM)
endfunction()
if(buster_develop AND buster_unit_parts AND BUSTER_DEVELOP_SOURCE_PIECES)
    buster_source_piece_tools()
endif()

# Each source is an object library of its own, defined in the compile order, which is the order a clean build starts
# them in; the executable links their objects in the sources' order.
buster_compile_order(order)
set(develop_absent_sources "")
foreach(index IN LISTS order)
    list(GET BUSTER_SOURCES ${index} source)
    get_filename_component(name "${source}" NAME_WE)
    get_filename_component(file "${source}" NAME)
    buster_source_pieces_enabled("${name}" source_pieces)
    if(absent_tree AND file IN_LIST absent_units)
        # No object library in a sanitizer or BUSTER_OMIT_BENCHMARKS tree, and no object in its link (unit_names
        # below): no configuration compiles the unit.
        list(APPEND develop_absent_sources "${CMAKE_SOURCE_DIR}/${source}")
        continue()
    elseif(absent_reason STREQUAL "develop" AND file IN_LIST absent_units)
        # No source in Develop: the link names this object library's objects in every configuration, which would
        # otherwise make Develop's executable wait for the unit's compile, though it doesn't link it.
        add_library(buster_${name} OBJECT "$<$<NOT:$<CONFIG:Develop>>:${CMAKE_SOURCE_DIR}/${source}>")
        set_target_properties(buster_${name} PROPERTIES LINKER_LANGUAGE C)
        list(APPEND develop_absent_sources "${CMAKE_SOURCE_DIR}/${source}")
    elseif(file IN_LIST buster_self_built)
        # No source in Develop, which compiles it with the previous stage (buster_self_unit, below), as for an absent
        # unit: the link names this object library's objects in every configuration.
        add_library(buster_${name} OBJECT "$<$<NOT:$<CONFIG:Develop>>:${CMAKE_SOURCE_DIR}/${source}>")
        set_target_properties(buster_${name} PROPERTIES LINKER_LANGUAGE C)
        buster_self_unit("${name}" "${source}")
    elseif(source_pieces)
        add_library(buster_${name} OBJECT "$<$<NOT:$<CONFIG:Develop>>:${CMAKE_SOURCE_DIR}/${source}>")
        set_target_properties(buster_${name} PROPERTIES LINKER_LANGUAGE C)
        buster_source_pieces_unit("${name}" "${source}")
        if(CMAKE_EXPORT_COMPILE_COMMANDS)
            # Keep the original unity input and flags visible to editors and analysis tools.
            add_library(buster_${name}_develop_commands OBJECT EXCLUDE_FROM_ALL "$<$<CONFIG:Develop>:${CMAKE_SOURCE_DIR}/${source}>")
            set_target_properties(buster_${name}_develop_commands PROPERTIES LINKER_LANGUAGE C)
            buster_unit_options(buster_${name}_develop_commands "${defines_group}" "")
            target_compile_options(buster_${name}_develop_commands PRIVATE "SHELL:-Xclang -disable-llvm-passes" -emit-llvm)
        endif()
    else()
        add_library(buster_${name} OBJECT "${source}")
    endif()
    set(unit_profile_use "${profile_use}")
    if(name STREQUAL buster_tape_unit)
        set(unit_profile_use "${tape_profile_use}")
    endif()
    buster_unit_options(buster_${name} "${defines_group}" "${unit_profile_use}")
    # A fuzzing build's entry (BUSTER_FUZZ_ENTRY) is the driver unit's alone, which includes it: switching the entry
    # recompiles main.c and relinks, and no other unit's command changes (#4616).
    if(name STREQUAL "main" AND buster_fuzz_entry_flags)
        buster_shell_group(entry_group ${buster_fuzz_entry_flags})
        target_compile_options(buster_${name} PRIVATE "${entry_group}")
    endif()
    buster_codegen_split_unit("${name}" split)
    buster_unit_partitions("${name}" partitions)
    if(file IN_LIST buster_self_built AND NOT buster_release_parts)
        # Develop takes the previous stage's object, and Release whole has no parts.
        set(partitions 0)
    endif()
    if(split)
        # This is the ordinary O3 pipeline through optimized IR, not LTO's pre-link pipeline. The source target
        # remains the dependency owner and the sole compile database entry for this C translation unit.
        target_compile_options(buster_${name} PRIVATE "$<$<CONFIG:Release>:-emit-llvm>")
        buster_codegen_unit("${name}")
    endif()
    if(NOT partitions EQUAL 0 AND (NOT source_pieces OR buster_release_parts))
        # Develop's unit (and Release's in parts) stops before LLVM's optimizer, which its parts' jobs run
        # (BusterCodegen.cmake).
        buster_parts_unit("${name}")
    endif()
endforeach()
set(unit_names "")
# The units the executable links: all but those a sanitizer or BUSTER_OMIT_BENCHMARKS tree leaves out (#2639, #4617).
# unit_names stays BUSTER_SOURCES' names, index for index.
set(linked_names "")
foreach(source IN LISTS BUSTER_SOURCES)
    get_filename_component(name "${source}" NAME_WE)
    get_filename_component(file "${source}" NAME)
    list(APPEND unit_names ${name})
    if(NOT (absent_tree AND file IN_LIST absent_units))
        list(APPEND linked_names ${name})
    endif()
endforeach()


# Each lexer variant, after the units: a copy of c_lexer.c compiled through c_lexer_variant.c into
# c_lexer_variant_NAME, or that function's assembly (build.sh lexer-variant-assembly), assembled as it is.
set(lexer_objects "")
foreach(variant IN LISTS lexer_variants)
    string(REGEX MATCH "^([^=]+)=(.*)$" variant "${variant}")
    set(name "${CMAKE_MATCH_1}")
    set(path "${CMAKE_MATCH_2}")
    if(path MATCHES "\\.s$")
        set(object "${CMAKE_BINARY_DIR}/lexer-variants/${name}.o")
        add_custom_command(OUTPUT "${object}"
            COMMAND "${CMAKE_C_COMPILER}" ${buster_sysroot_flags} -c "${path}" -o "${object}"
            DEPENDS "${path}"
            COMMENT "Assembling the lexer variant ${name}"
            VERBATIM)
        list(APPEND lexer_objects "${object}")
    else()
        add_library(buster_lexer_variant_${name} OBJECT src/buster/compiler/c_lexer_variant.c)
        buster_shell_group(variant_group "-DBUSTER_LEXER_VARIANT_SOURCE=\"${path}\"" "-DBUSTER_LEXER_VARIANT_NAME=c_lexer_variant_${name}")
        buster_unit_options(buster_lexer_variant_${name} "${variant_group}" "${profile_use}")
        list(APPEND lexer_objects "$<TARGET_OBJECTS:buster_lexer_variant_${name}>")
    endif()
endforeach()

# The link of `target`, an executable of objects: fixed-address (-no-pie) but for TSan's and MSan's PIEs, by the
# selected linker. As a PIE, its 10.6 MB of pointer tables (.data.rel.ro) took 366,684 relative relocations at every
# start, whose 2,800 page faults made a run that does nothing take 8 to 13 ms, where linked at its address it takes
# 1.5 ms with 113 (#86: link-foreign and the tests run it as a process of its own, and a small link's work is 0.8 ms).
# The link's arguments before the objects and after them: into `before` and `after`. libm is a needed library only where the link references it (#652): the compiler's own
# floating operations are host_math.h's and its tests' libm calls go through dlopen (test_libm.c), so that a compile
# doesn't load libm.so.6 at its start, 24 microseconds and 12 page faults on the 9700X; a build whose code still calls
# libm (a fuzzing runtime) takes it.
function(buster_link_arguments before after)
    set(options ${buster_sysroot_flags} ${buster_link_mode} ${buster_sanitizer_flags} ${buster_linker_flags})
    if(buster_start_order)
        list(APPEND options "-Wl,-T,${start_order_script}" "-Wl,--symbol-ordering-file=${start_order_symbols}" -Wl,--no-warn-symbol-ordering)
    endif()
    set(${before} ${options} PARENT_SCOPE)
    set(${after} ${buster_fuzz_libraries} -Wl,--push-state,--as-needed -lm -Wl,--pop-state -ldl PARENT_SCOPE)
endfunction()

function(buster_link target)
    if(ARGC GREATER 1)
        set(start_order_script "${ARGV1}")
    endif()
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE C)
    buster_link_arguments(before after)
    if(buster_sysroot_flags)
        list(REMOVE_ITEM before ${buster_sysroot_flags})
    endif()
    target_link_options(${target} PRIVATE ${before})
    target_link_libraries(${target} PRIVATE ${after})
    if(buster_start_order)
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${start_order_script}" "${start_order_symbols}")
    endif()
endfunction()

# The post-link step (cmake/BusterPostLink.cmake) of `target`'s linked file into `output`: the backend's tables baked
# in, and the stack canary's absence checked in OBJECTS, the objects it links of the compiler's own code. ARGUMENTS go
# to the step, which also depends on DEPENDS.
function(buster_post_link target output)
    cmake_parse_arguments(PARSE_ARGV 2 post "" "" "ARGUMENTS;DEPENDS;OBJECTS")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=$<TARGET_FILE:${target}>" "-DOUTPUT=${output}" "-DBAKE=${buster_bake}"
            "-DNM=${BUSTER_NM}" "-DOBJECTS=${post_OBJECTS}" ${post_ARGUMENTS} -P "${CMAKE_SOURCE_DIR}/cmake/BusterPostLink.cmake"
        DEPENDS ${target} "${CMAKE_SOURCE_DIR}/cmake/BusterPostLink.cmake" ${post_DEPENDS}
        COMMENT "Baking and checking ${target}'s executable"
        VERBATIM)
endfunction()

# BUSTER_PGO's profile of the compiler's own compiles (#880), under pgo/: the sources compiled with
# -fprofile-instr-generate, without debug information, into an executable left unbaked (its counters are writable
# memory outside buster_baked, which bake-tables refuses); that executable compiles each source as -E -P,
# -fsyntax-only and -c (or runs BUSTER_PGO_TRAIN, a bash script, in pgo/train with BUSTER_PGO_COMPILER naming it), a
# profile per process; and llvm-profdata, beside clang or on PATH, merges them into pgo/compiler.profdata, which every
# unit then compiles with. Each step reruns when its inputs change: an edited source retrains the profile, and the new
# profile recompiles every unit. On the 9700X, the compiler's own sources took 3.8 to 5.2% off -c's time
# (docs/compile-time.md).
if(buster_pgo)
    get_filename_component(compiler_directory "${compiler_file}" DIRECTORY)
    find_program(BUSTER_LLVM_PROFDATA NAMES llvm-profdata HINTS "${compiler_directory}" NO_CACHE)
    if(NOT BUSTER_LLVM_PROFDATA)
        message(FATAL_ERROR "buster: BUSTER_PGO needs llvm-profdata")
    endif()
    set(instrumented_objects "")
    foreach(name IN LISTS unit_names)
        list(FIND unit_names "${name}" index)
        list(GET BUSTER_SOURCES ${index} source)
        # UNIT.c.o, as the start's code order's script names a unit's object (cmake/BusterStartOrder.cmake), which the
        # instrumented link takes too.
        set(object "${pgo}/objects/${name}.c.o")
        add_custom_command(OUTPUT "${object}"
            COMMAND "${CMAKE_C_COMPILER}" -c "${CMAKE_SOURCE_DIR}/${source}" -o "${object}" ${flags} ${clang_timing_flags} -fprofile-instr-generate
                ${buster_optimization} ${buster_defines} "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=" -MD -MF "${object}.d"
            DEPFILE "${object}.d"
            COMMENT "Building ${source} with -fprofile-instr-generate"
            VERBATIM)
        list(APPEND instrumented_objects "${object}")
    endforeach()
    buster_link_arguments(before after)
    add_custom_command(OUTPUT "${pgo}/compiler"
        COMMAND "${CMAKE_C_COMPILER}" ${before} -fprofile-instr-generate ${instrumented_objects} ${after} -o "${pgo}/compiler"
        DEPENDS ${instrumented_objects}
        COMMENT "Linking the instrumented executable"
        VERBATIM)
    set(trained "")
    set(trained_directories "")
    # The training's compiles are the compiler's own, with the flags its sources are built with but the one that is the
    # host compiler's alone: a static build's -ffunction-sections (the start's code order), which the compiler refuses.
    set(train_flags ${buster_flags})
    list(REMOVE_ITEM train_flags -ffunction-sections)
    if(buster_pgo_train STREQUAL "")
        foreach(name IN LISTS unit_names)
            list(FIND unit_names "${name}" index)
            list(GET BUSTER_SOURCES ${index} source)
            set(profiles "${pgo}/profiles/${name}")
            set(run "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${profiles}/%p.profraw" "${pgo}/compiler")
            add_custom_command(OUTPUT "${pgo}/train/${name}.stamp"
                COMMAND "${CMAKE_COMMAND}" -E rm -rf "${profiles}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${profiles}" "${pgo}/train"
                COMMAND ${run} -E -P "${source}" ${train_flags} ${buster_defines} -o /dev/null
                COMMAND ${run} -fsyntax-only "${source}" ${train_flags} ${buster_defines}
                COMMAND ${run} -c "${source}" ${train_flags} ${buster_defines} -o "${pgo}/train/${name}.o"
                COMMAND "${CMAKE_COMMAND}" -E touch "${pgo}/train/${name}.stamp"
                DEPENDS "${pgo}/compiler" "${CMAKE_SOURCE_DIR}/${source}"
                WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                COMMENT "Training the profile on ${source}"
                VERBATIM)
            list(APPEND trained "${pgo}/train/${name}.stamp")
            if(trained_directories STREQUAL "")
                set(trained_directories "${name}")
            else()
                string(APPEND trained_directories ",${name}")
            endif()
        endforeach()
    else()
        add_custom_command(OUTPUT "${pgo}/train/script.stamp"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${pgo}/profiles" "${pgo}/train"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${pgo}/profiles/script" "${pgo}/train"
            COMMAND "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${pgo}/profiles/script/%p.profraw"
                "BUSTER_PGO_COMPILER=${pgo}/compiler" bash "${buster_pgo_train}"
            COMMAND "${CMAKE_COMMAND}" -E touch "${pgo}/train/script.stamp"
            DEPENDS "${pgo}/compiler" "${buster_pgo_train}"
            WORKING_DIRECTORY "${pgo}"
            COMMENT "Training the profile with ${buster_pgo_train}"
            VERBATIM)
        set(trained "${pgo}/train/script.stamp")
        set(trained_directories script)
    endif()
    add_custom_command(OUTPUT "${pgo}/compiler.profdata"
        COMMAND "${CMAKE_COMMAND}" "-DLLVM_PROFDATA=${BUSTER_LLVM_PROFDATA}" "-DPROFILES=${pgo}/profiles"
            "-DDIRECTORIES=${trained_directories}" "-DOUTPUT=${pgo}/compiler.profdata"
            -P "${CMAKE_SOURCE_DIR}/cmake/BusterMergeProfile.cmake"
        DEPENDS ${trained} "${CMAKE_SOURCE_DIR}/cmake/BusterMergeProfile.cmake"
        COMMENT "Merging the profile"
        VERBATIM)
    set(profiles_built "${pgo}/compiler.profdata")
    # The tape path's profile (#3582's, the direct path's before #3820): the instrumented executable's plain -c of the
    # corpus's sqlite3.c, which takes the tape path as a build's -c of a unit does, with the corpus's own headers. None
    # of the compiler's own compiles takes it: their -Wall and -Werror keep a unit off it. It is the tape path's unit's
    # alone, whose code no other compile runs, so that the compiler's profile, which the other units take, is the same
    # with it and without.
    if(NOT buster_pgo_corpus STREQUAL "")
        set(corpus "${buster_pgo_corpus}")
        set(profiles "${pgo}/tape/profiles")
        add_custom_command(OUTPUT "${pgo}/tape/train.stamp"
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${profiles}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${profiles}/sqlite3"
            COMMAND "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${profiles}/sqlite3/%p.profraw" "${pgo}/compiler" -c
                "${corpus}/sqlite/sqlite3.c" -std=gnu17 -nostdinc -isystem "${corpus}/headers/usr/lib/clang/23/include"
                -isystem "${corpus}/headers/usr/local/include" -isystem "${corpus}/headers/usr/include"
                -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=0 -DSQLITE_ENABLE_MEMSYS5 -DSQLITE_ENABLE_RTREE
                -o "${pgo}/tape/sqlite3.o"
            COMMAND "${CMAKE_COMMAND}" -E touch "${pgo}/tape/train.stamp"
            DEPENDS "${pgo}/compiler" "${corpus}/sqlite/sqlite3.c"
            WORKING_DIRECTORY "${pgo}"
            COMMENT "Training the tape path's profile on ${corpus}/sqlite/sqlite3.c"
            VERBATIM)
        add_custom_command(OUTPUT "${pgo}/tape.profdata"
            COMMAND "${CMAKE_COMMAND}" "-DLLVM_PROFDATA=${BUSTER_LLVM_PROFDATA}" "-DPROFILES=${profiles}"
                "-DDIRECTORIES=sqlite3" "-DOUTPUT=${pgo}/tape.profdata"
                -P "${CMAKE_SOURCE_DIR}/cmake/BusterMergeProfile.cmake"
            DEPENDS "${pgo}/tape/train.stamp" "${CMAKE_SOURCE_DIR}/cmake/BusterMergeProfile.cmake"
            COMMENT "Merging the tape path's profile"
            VERBATIM)
        list(APPEND profiles_built "${pgo}/tape.profdata")
    endif()
    add_custom_target(pgo-profile DEPENDS ${profiles_built})
    foreach(name IN LISTS unit_names)
        list(FIND unit_names "${name}" index)
        list(GET BUSTER_SOURCES ${index} source)
        if(NOT name STREQUAL buster_tape_unit)
            set_source_files_properties("${source}" PROPERTIES OBJECT_DEPENDS "${pgo}/compiler.profdata")
        elseif(NOT buster_pgo_corpus STREQUAL "")
            set_source_files_properties("${source}" PROPERTIES OBJECT_DEPENDS "${pgo}/tape.profdata")
        endif()
        # A unit a sanitizer tree leaves out has no target (#2639).
        if(TARGET buster_${name})
            add_dependencies(buster_${name} pgo-profile)
        endif()
    endforeach()
endif()

set(objects "")
foreach(name IN LISTS linked_names)
    buster_native_object(object "${name}")
    list(APPEND objects "${object}")
endforeach()
# The stand-ins for the benchmark units the tree leaves out (cmake/BusterDevelopAbsent.cmake): each of their run_*
# entry points says which builds have its command. Develop's in Develop alone; a sanitizer or BUSTER_OMIT_BENCHMARKS
# tree's in every configuration (#2639, #4617).
if(develop_absent_sources)
    set(absent "${CMAKE_BINARY_DIR}/$<CONFIG>/develop/absent.o")
    add_custom_command(OUTPUT "${absent}"
        COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${absent}" "-DSOURCES=${develop_absent_sources}" "-DCLANG=${CMAKE_C_COMPILER}"
            "-DFLAGS=${flags};${buster_optimization}" "-DREASON=${absent_reason}" -P "${CMAKE_SOURCE_DIR}/cmake/BusterDevelopAbsent.cmake"
        DEPENDS ${develop_absent_sources} "${CMAKE_SOURCE_DIR}/cmake/BusterDevelopAbsent.cmake"
        COMMENT "Writing the stand-ins for the benchmark units the build leaves out"
        VERBATIM)
    # Joined to the last object, so that Release's and Debug's lists, the post-link step's argument among them, stay
    # as they were rather than gain an empty element (in a tree that leaves no unit out of every configuration).
    list(POP_BACK objects last)
    if(absent_tree)
        list(APPEND objects "${last}" "${absent}")
    else()
        list(APPEND objects "${last}$<$<CONFIG:Develop>:$<SEMICOLON>${CMAKE_BINARY_DIR}/Develop/develop/absent.o>")
    endif()
endif()
# The hosted ASan or MSan owner can compile the other link inputs and its own checker IR while item 2
# generates native code from the same instrumented IR. This target never links a partial compiler.
if(buster_split_parts AND buster_sanitizer MATCHES "^(address|memory)$")
    set(peers ${objects})
    buster_native_object(checker main_unit_checker)
    list(REMOVE_ITEM peers "${checker}")
    add_custom_target(buster_sanitizer_product_inputs DEPENDS ${peers} ${lexer_objects} "$<TARGET_OBJECTS:buster_main_unit_checker>")
elseif(BUSTER_CI_SANITIZER_CHECKER)
    message(FATAL_ERROR "The CI checker object requires a split AddressSanitizer or MemorySanitizer build")
endif()
set(compiler "${CMAKE_BINARY_DIR}/$<CONFIG>/compiler")
add_executable(compiler_link ${objects} ${lexer_objects})
set_target_properties(compiler_link PROPERTIES OUTPUT_NAME compiler.link)
buster_link(compiler_link)
buster_post_link(compiler_link "${compiler}" OBJECTS ${objects} ${lexer_objects})
add_custom_target(compiler ALL DEPENDS "${compiler}")

# Filter the multi-config database only when CMake regenerates it or the filter changes. Keeping this in Ninja's graph
# avoids parsing the whole JSON again after every unchanged build or source edit. Direct CMake builds may leave
# export disabled; build.sh and the presets enable it and publish the selected configuration's cached copy.
function(buster_compile_commands target)
    if(CMAKE_EXPORT_COMPILE_COMMANDS)
        set(commands "${CMAKE_BINARY_DIR}/$<CONFIG>/compile_commands.json")
        add_custom_command(OUTPUT "${commands}"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${CMAKE_BINARY_DIR}/compile_commands.json" "-DOUTPUT=${commands}"
                "-DCONFIG=$<CONFIG>" -P "${CMAKE_SOURCE_DIR}/cmake/BusterCompileCommands.cmake"
            DEPENDS "${CMAKE_BINARY_DIR}/compile_commands.json" "${CMAKE_SOURCE_DIR}/cmake/BusterCompileCommands.cmake"
            COMMENT "Selecting $<CONFIG> compile commands"
            VERBATIM)
        add_custom_target(${target}_compile_commands DEPENDS "${commands}")
        add_dependencies(${target} ${target}_compile_commands)
    endif()
endfunction()
buster_compile_commands(compiler)

add_executable(buster-ld EXCLUDE_FROM_ALL src/buster/compiler/buster_ld.c)
buster_unit_options(buster-ld "" "")
set_target_properties(buster-ld PROPERTIES
    LINKER_LANGUAGE C
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
)
target_link_options(buster-ld PRIVATE ${buster_link_mode} ${buster_sanitizer_flags} ${buster_linker_flags})
target_link_libraries(buster-ld PRIVATE ${buster_fuzz_libraries} -Wl,--push-state,--as-needed -lm -Wl,--pop-state -ldl)

add_executable(buster-ldc EXCLUDE_FROM_ALL src/buster/compiler/buster_ld_client.c)
set_target_properties(buster-ldc PROPERTIES
    LINKER_LANGUAGE C
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
)
if(buster_sanitizer_flags)
    target_compile_definitions(buster-ldc PRIVATE BUSTER_LD_CLIENT_LIBC=1)
    target_compile_options(buster-ldc PRIVATE ${buster_sanitizer_flags} -Wall -Wextra -Werror)
    target_link_options(buster-ldc PRIVATE ${buster_sanitizer_flags})
else()
    target_compile_options(buster-ldc PRIVATE -Os -ffreestanding -fno-stack-protector -fno-asynchronous-unwind-tables -Wall -Wextra -Werror)
    target_link_options(buster-ldc PRIVATE -nostdlib -static -Wl,--build-id=none)
endif()

# build.sh shifts: the same objects linked again with BUSTER_SHIFTS' bytes of padding in .text before
# BUSTER_SHIFT_SOURCE's (cmake/BusterShiftPadding.cmake), into CONFIG/shifts/compiler-SHIFT, for time-runs to compare
# builds over their code's placements: the same code ran up to 2% faster or slower so on the 9700X (#509).
set(shifted "")
if(NOT BUSTER_SHIFTS STREQUAL "")
    # A shift given twice is linked once.
    set(shifts ${BUSTER_SHIFTS})
    list(REMOVE_DUPLICATES shifts)
    get_filename_component(shift_name "${BUSTER_SHIFT_SOURCE}" NAME_WE)
    list(FIND unit_names "${shift_name}" shift_index)
    if(shift_index EQUAL -1 OR NOT BUSTER_SHIFT_SOURCE STREQUAL "${shift_name}.c")
        message(FATAL_ERROR "build.sh shifts: ${BUSTER_SHIFT_SOURCE} isn't a source's file name")
    endif()
    if(BUSTER_CHECKER_PLACEMENTS AND (NOT buster_start_order OR NOT shift_name STREQUAL "main_unit_checker"))
        message(FATAL_ERROR "build.sh shifts: --checker-placements requires main_unit_checker.c and a static lld link")
    endif()
    find_program(BUSTER_READELF NAMES readelf llvm-readelf NO_CACHE REQUIRED)
    buster_native_object(shift_object "${shift_name}")
    foreach(bytes IN LISTS shifts)
        if(NOT bytes MATCHES "^(0|[1-9][0-9]?[0-9]?[0-9]?[0-9]?[0-9]?[0-9]?)$")
            message(FATAL_ERROR "build.sh shifts: ${bytes} isn't a shift of 0 to 9,999,999 bytes")
        endif()
        set(directory "${CMAKE_BINARY_DIR}/$<CONFIG>/shifts")
        set(output "${directory}/compiler-${bytes}")
        set(shift_objects ${objects})
        set(shift_script "${start_order_script}")
        set(post_link_args "")
        set(post_link_depends "")
        if(BUSTER_CHECKER_PLACEMENTS)
            math(EXPR remainder "${bytes} % 16")
            if(bytes GREATER_EQUAL 4096 OR remainder)
                message(FATAL_ERROR "build.sh shifts: checker placements must be multiples of 16 below 4096")
            endif()
            if(bytes EQUAL 0)
                # Use the ordinary executable as the exact layout control.
                add_custom_command(OUTPUT "${output}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
                    COMMAND "${CMAKE_COMMAND}" -E rm -f "${output}"
                    COMMAND "${CMAKE_COMMAND}" -E create_hardlink "${compiler}" "${output}"
                    DEPENDS "${compiler}"
                    VERBATIM)
                list(APPEND shifted "${output}")
                continue()
            endif()
            set(shift_script "${CMAKE_BINARY_DIR}/start-order-checker-${bytes}.ld")
            buster_start_order_files("${start_order_list}" "${shift_script}" "${start_order_symbols}" "${BUSTER_SHIFT_SOURCE}" "${bytes}")
            set(post_link_args "-DCHECKER_SHIFT=${bytes}" "-DUNSHIFTED=${compiler}")
            set(post_link_depends "${compiler}")
        else()
            set(padding "${directory}/padding-${bytes}.o")
            # Where the start's code order puts the padding before the source's start-ordered functions, the padding
            # also goes first in .text, which every unit's other code sits in (#2728).
            set(text_padding 0)
            if(buster_start_order AND buster_start_order_shift_padded)
                set(text_padding 1)
            endif()
            add_custom_command(OUTPUT "${padding}"
                COMMAND "${CMAKE_COMMAND}" "-DOBJECT=${shift_object}" "-DSOURCE=${BUSTER_SHIFT_SOURCE}" "-DSHIFT=${bytes}"
                    "-DOUTPUT=${padding}" "-DCLANG=${CMAKE_C_COMPILER}" "-DCLANG_FLAGS=${buster_sysroot_flags}"
                    "-DREADELF=${BUSTER_READELF}" "-DTEXT=${text_padding}"
                    -P "${CMAKE_SOURCE_DIR}/cmake/BusterShiftPadding.cmake"
                DEPENDS "${shift_object}" "${CMAKE_SOURCE_DIR}/cmake/BusterShiftPadding.cmake"
                VERBATIM)
            list(INSERT shift_objects ${shift_index} "${padding}")
            set(post_link_args -DPADDING=1)
            if(NOT bytes EQUAL 0)
                list(APPEND post_link_args "-DUNSHIFTED=${compiler}" "-DMOVED=${text_padding}" "-DSHIFT=${bytes}")
                set(post_link_depends "${compiler}")
            endif()
        endif()
        add_executable(compiler_shift_${bytes} EXCLUDE_FROM_ALL ${shift_objects})
        set_target_properties(compiler_shift_${bytes} PROPERTIES OUTPUT_NAME compiler-${bytes}.link
            RUNTIME_OUTPUT_DIRECTORY "${directory}")
        buster_link(compiler_shift_${bytes} "${shift_script}")
        buster_post_link(compiler_shift_${bytes} "${output}" ARGUMENTS ${post_link_args}
            DEPENDS ${post_link_depends} OBJECTS ${shift_objects})
        list(APPEND shifted "${output}")
    endforeach()
    add_custom_target(shifts DEPENDS ${shifted})
    add_dependencies(shifts compiler)
endif()

# check-call-graph: each unit's LLVM IR, before any LLVM pass, at the Release configuration's optimization, with the
# flags but debug information and BUSTER_BUILD_DEFINES, and without sanitizer instrumentation, whose generated globals
# and runtime calls are not compiler state or source recursion (cmake/BusterCallGraph.cmake). The IR is the same for
# both configurations; the check runs the configuration's executable on it.
set(call_graph "${CMAKE_BINARY_DIR}/call-graph")
set(captures "")
function(buster_capture source output)
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_C_COMPILER}" -S -emit-llvm ${buster_optimization} -Xclang -disable-llvm-passes ${flags} ${ARGN}
            "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=" -fno-sanitize=all "${CMAKE_SOURCE_DIR}/${source}" -o "${output}"
            -MD -MF "${output}.d"
        DEPFILE "${output}.d"
        COMMENT "Capturing ${source}'s call graph"
        VERBATIM)
    set(captures ${captures} "${output}" PARENT_SCOPE)
endfunction()
buster_capture(src/buster/compiler/call_graph_capture/inline.c "${call_graph}/capture/inline.ll")
buster_capture(src/buster/compiler/call_graph_capture/strong.c "${call_graph}/capture/strong.ll")
foreach(index IN LISTS order)
    list(GET BUSTER_SOURCES ${index} source)
    get_filename_component(name "${source}" NAME_WE)
    # main.c with its unit's own definitions too: a fuzzing build's entry.
    set(unit_flags "")
    if(name STREQUAL "main")
        set(unit_flags ${buster_fuzz_entry_flags})
    endif()
    buster_capture("${source}" "${call_graph}/${name}.ll" ${unit_flags})
endforeach()
add_custom_target(call-graph-ir DEPENDS ${captures})
add_custom_target(check-call-graph
    COMMAND "${CMAKE_COMMAND}" "-DCOMPILER=${compiler}" "-DIR=${call_graph}"
        -P "${CMAKE_SOURCE_DIR}/cmake/BusterCallGraph.cmake"
    DEPENDS ${captures} "${compiler}"
    COMMENT "Checking the no-recursion rule on the call graph"
    VERBATIM USES_TERMINAL)
add_dependencies(check-call-graph compiler)

# Tests (CTest): `build` checks what the build made and needs nothing else; `correctness` runs the whole correctness
# inventory, tools/ci/correctness.tests, through the configuration's executable's parallel runner, which gives each
# command that executable as BUSTER_COMPILER. The inventory needs CI's tools and frozen inputs (docs/ci.md), and its
# commands take every core, so it runs alone. Its commands' own ./build.sh calls (print-*, check-call-graph) get this
# tree's settings.
enable_testing()
set(settings_environment
    "BUSTER_HOST_ARCH=${BUSTER_HOST_ARCH}"
    "BUSTER_SYSROOT=${BUSTER_SYSROOT}"
    "BUSTER_GCC_TOOLCHAIN=${BUSTER_GCC_TOOLCHAIN}"
    "BUSTER_DEBUG_INFO=${BUSTER_DEBUG_INFO}"
    "BUSTER_LINKER=${BUSTER_LINKER}"
    "BUSTER_BUILD_DEFINES=${BUSTER_BUILD_DEFINES}"
    "BUSTER_SANITIZER=${BUSTER_SANITIZER}"
    "BUSTER_SANITIZER_OPTIMIZATION=${BUSTER_SANITIZER_OPTIMIZATION}"
    "BUSTER_FUZZ_AVAILABLE=${BUSTER_FUZZ_AVAILABLE}"
    "BUSTER_FUZZ_ENTRY=${BUSTER_FUZZ_ENTRY}"
    "BUSTER_BAKE=${BUSTER_BAKE}"
    "BUSTER_OMIT_BENCHMARKS=${BUSTER_OMIT_BENCHMARKS}"
    "BUSTER_PGO=${BUSTER_PGO}"
    "BUSTER_PGO_TRAIN=${BUSTER_PGO_TRAIN}"
    "BUSTER_PARALLEL_CODEGEN=${BUSTER_PARALLEL_CODEGEN}"
    "BUSTER_SELF_BUILT=${BUSTER_SELF_BUILT}"
    "BUSTER_SELF_COMPILER=${BUSTER_SELF_COMPILER}")
add_test(NAME baked-tables COMMAND "${compiler}" test-baked-tables)
add_test(NAME parallel-runner COMMAND "${compiler}" test-parallel)
set_tests_properties(baked-tables parallel-runner PROPERTIES LABELS build)
add_test(NAME correctness COMMAND "${compiler}" parallel --timeout 600 "${CMAKE_SOURCE_DIR}/tools/ci/correctness.tests"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(correctness PROPERTIES LABELS correctness RUN_SERIAL TRUE TIMEOUT 21600
    ENVIRONMENT "${settings_environment}")
