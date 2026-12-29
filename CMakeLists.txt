# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The build of build/cmake/VARIANT/CONFIG/compiler: Ninja Multi-Config, Debug, Release and Develop in one tree per
# toolchain and variant (CMakePresets.json, build.sh). docs/commands/build.md has the configurations, the settings, the
# targets and the outputs. cmake/BusterSettings.cmake holds the sources and the flags; this file applies them.

cmake_minimum_required(VERSION 3.25)

# Debug, Release and Develop, and Develop when a build names no configuration, as ./build.sh builds (Release where a
# tree has no Develop). Release is the configuration every timing measures.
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
set(BUSTER_HOST_ARCH native CACHE STRING "The host ISA: clang's -march with AVX-512 and isa.h's extensions (native, ...), or znver5 or vector, the Zen 5 version's flags")
set(BUSTER_DEBUG_INFO 1 CACHE STRING "1: Release has -g; 0: Release has no debug information")
set(BUSTER_LINKER auto CACHE STRING "auto, system, wild, mold, lld, bfd or an absolute path")
set(BUSTER_BUILD_DEFINES "" CACHE STRING "Arguments every unit's compile adds, split on whitespace")
set(BUSTER_SANITIZER "" CACHE STRING "none, address, undefined, thread or memory; empty: address when fuzzing, else none")
set(BUSTER_SANITIZER_OPTIMIZATION 3 CACHE STRING "A sanitizer build's Release optimization level: 1, 2 or 3")
set(BUSTER_FUZZ_AVAILABLE 0 CACHE STRING "1 builds in libFuzzer and the --fuzz driver")
set(BUSTER_FUZZ_ENTRY "" CACHE FILEPATH "The fuzzing entry's C file (src/tests/fuzz.c when empty)")
set(BUSTER_OMIT_BENCHMARKS 0 CACHE STRING "1 leaves the benchmark units a sanitizer tree leaves out of every configuration's executable (a -nobench tree)")
set(BUSTER_PARALLEL_CODEGEN auto CACHE STRING "auto, 1 or 0: the two longest Release units' native code, and Develop's units, in parallel parts")
set(BUSTER_CI_OBJECT_LAUNCHER "" CACHE FILEPATH "Verified first-parent object launcher for hosted sanitizer products")
if(BUSTER_CI_OBJECT_LAUNCHER)
    set(CMAKE_C_COMPILER_LAUNCHER "${BUSTER_CI_OBJECT_LAUNCHER}")
endif()
set(BUSTER_RELEASE_PARTS 0 CACHE STRING "1 builds Release's main.c units in parts before the optimizer, as Develop's (a -parts tree)")
set(BUSTER_SHIFT_SOURCE "" CACHE STRING "The source whose code the shifted links move (build.sh shifts)")
set(BUSTER_SHIFTS "" CACHE STRING "The shifted links' padding sizes in bytes (build.sh shifts)")

include(cmake/BusterSettings.cmake)
buster_settings_normalize()
buster_settings_tools("${CMAKE_C_COMPILER}")
buster_settings_linker()
# The start's code order (#1444, cmake/BusterStartOrder.cmake): in a static link, whatever the linker, so that switching
# it relinks alone, every unit's functions in sections of their own; and with lld or buster-ld (#5848), the functions
# the commands run at their start (cmake/BusterStartOrder.txt) placed together before .text.
#
# The executable's pages in huge pages (#2873, docs/commands/build.md): a static link places each segment as far from
# its bytes in the file as a multiple of 2 MB (-z max-page-size), which is what lets the kernel map a 2 MB range of the
# file that the page cache holds as one huge page by one fault, where main's text was a page off. The segments' sizes
# and contents are the same; the addresses between them skip to the next 2 MB.
set(buster_start_order FALSE)
set(ld_start_order_options "")
if(buster_static)
    list(APPEND buster_host_flags -ffunction-sections)
    list(APPEND buster_flags -ffunction-sections)
    list(APPEND buster_linker_flags -Wl,-z,max-page-size=0x200000)
    include(cmake/BusterStartOrder.cmake)
    set(start_order_list "${CMAKE_SOURCE_DIR}/cmake/BusterStartOrder.txt")
    set(ld_start_order_list "${CMAKE_SOURCE_DIR}/cmake/BusterLdStartOrder.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${start_order_list}" "${ld_start_order_list}" "${CMAKE_SOURCE_DIR}/cmake/BusterStartOrder.cmake")
endif()
if(buster_static AND (buster_lld OR buster_own_linker))
    set(buster_start_order TRUE)
    set(start_order_script "${CMAKE_BINARY_DIR}/start-order.ld")
    set(start_order_symbols "${CMAKE_BINARY_DIR}/start-order.symbols")
    buster_start_order_files("${start_order_list}" "${start_order_script}" "${start_order_symbols}" "${BUSTER_SHIFT_SOURCE}")
    # buster-ld's, in which a small link's functions are together: 15 fewer page faults, about 2% to 3% of the smallest (#5848).
    set(ld_start_order_symbols "${CMAKE_BINARY_DIR}/ld-start-order.symbols")
    buster_start_order_names("${ld_start_order_symbols}" "${ld_start_order_list}" "${start_order_list}")
    set(ld_start_order_options "-Wl,--symbol-ordering-file=${ld_start_order_symbols}" -Wl,--no-warn-symbol-ordering)
endif()
message(STATUS "buster: variant ${buster_variant}, stage 1 linker: ${buster_linker}, static: ${buster_static}, start order: ${buster_start_order}")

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
buster_shell_group(defines_group ${buster_defines})

# The compile options of a unit of the executable: the Release configuration's debug information and optimization
# (BusterSettings.cmake), the Debug configuration's or the Develop configuration's (Release's optimization with line
# tables), around the flags, then the definitions, as print-compile-flags prints them.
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
function(buster_unit_options target definitions)
    target_compile_options(${target} PRIVATE ${clang_timing_flags}
        "$<$<CONFIG:Release>:${release_debug_group}>"
        "$<$<CONFIG:Debug>:${BUSTER_DEBUG_CONFIGURATION_DEBUG}>"
        "$<$<CONFIG:Develop>:${develop_debug_group}>"
        "${flags_group}"
        "$<IF:$<CONFIG:Debug>,${BUSTER_DEBUG_CONFIGURATION_OPTIMIZATION},${buster_optimization}>"
        ${definitions}
        "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
endfunction()

include(cmake/BusterCodegen.cmake)
buster_build_step()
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

# The benchmark units a tree leaves out, which stand-ins replace (build_step absent): a sanitizer tree's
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

# Each source is an object library of its own, defined in the compile order, which is the order a clean build starts
# them in; the executable links their objects in the sources' order.
buster_compile_order(order)
set(develop_absent_sources "")
foreach(index IN LISTS order)
    list(GET BUSTER_SOURCES ${index} source)
    get_filename_component(name "${source}" NAME_WE)
    get_filename_component(file "${source}" NAME)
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
    else()
        add_library(buster_${name} OBJECT "${source}")
    endif()
    buster_unit_options(buster_${name} "${defines_group}")
    # A fuzzing build's entry (BUSTER_FUZZ_ENTRY) is the driver unit's alone, which includes it: switching the entry
    # recompiles main.c and relinks, and no other unit's command changes (#4616).
    if(name STREQUAL "main" AND buster_fuzz_entry_flags)
        buster_shell_group(entry_group ${buster_fuzz_entry_flags})
        target_compile_options(buster_${name} PRIVATE "${entry_group}")
    endif()
    buster_codegen_split_unit("${name}" split)
    buster_unit_partitions("${name}" partitions)
    if(split)
        # This is the ordinary O3 pipeline through optimized IR, not LTO's pre-link pipeline. The source target
        # remains the dependency owner and the sole compile database entry for this C translation unit.
        target_compile_options(buster_${name} PRIVATE "$<$<CONFIG:Release>:-emit-llvm>")
        buster_codegen_unit("${name}")
    endif()
    if(NOT partitions EQUAL 0)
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

# The post-link step (build_step post-link) of `target`'s linked file into `output`: a copy, with the stack
# canary's absence checked in OBJECTS, the objects it links of the compiler's own code. ARGUMENTS go
# to the step, which also depends on DEPENDS.
function(buster_post_link target output)
    cmake_parse_arguments(PARSE_ARGV 2 post "" "" "ARGUMENTS;DEPENDS;OBJECTS")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${BUSTER_BUILD_STEP}" post-link "INPUT=$<TARGET_FILE:${target}>" "OUTPUT=${output}"
            "NM=${BUSTER_NM}" "OBJECTS=${post_OBJECTS}" ${post_ARGUMENTS}
        DEPENDS ${target} "${BUSTER_BUILD_STEP}" ${post_DEPENDS}
        COMMENT "Checking ${target}'s executable"
        VERBATIM)
endfunction()

set(objects "")
foreach(name IN LISTS linked_names)
    buster_native_object(object "${name}")
    list(APPEND objects "${object}")
endforeach()
# The stand-ins for the benchmark units the tree leaves out (build_step absent): each of their run_*
# entry points says which builds have its command. Develop's in Develop alone; a sanitizer or BUSTER_OMIT_BENCHMARKS
# tree's in every configuration (#2639, #4617).
if(develop_absent_sources)
    set(absent "${CMAKE_BINARY_DIR}/$<CONFIG>/develop/absent.o")
    add_custom_command(OUTPUT "${absent}"
        COMMAND "${BUSTER_BUILD_STEP}" absent "OUTPUT=${absent}" "SOURCES=${develop_absent_sources}" "CLANG=${CMAKE_C_COMPILER}"
            "FLAGS=${flags};${buster_optimization}" "REASON=${absent_reason}"
        DEPENDS ${develop_absent_sources} "${BUSTER_BUILD_STEP}"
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
set(compiler "${CMAKE_BINARY_DIR}/$<CONFIG>/compiler")
add_executable(compiler_link ${objects})
set_target_properties(compiler_link PROPERTIES OUTPUT_NAME compiler.link)
buster_link(compiler_link)
buster_post_link(compiler_link "${compiler}" OBJECTS ${objects})
add_custom_target(compiler ALL DEPENDS "${compiler}")

# Filter the multi-config database only when CMake regenerates it or the filter changes. Keeping this in Ninja's graph
# avoids parsing the whole JSON again after every unchanged build or source edit. Direct CMake builds may leave
# export disabled; build.sh and the presets enable it and publish the selected configuration's cached copy. The target
# and every further argument, each a target build.sh publishes after (compiler and buster-ld), depend on it, so that a
# build of either alone, in a tree that has never built the other, leaves the database to publish (#5708).
function(buster_compile_commands target)
    if(CMAKE_EXPORT_COMPILE_COMMANDS)
        set(commands "${CMAKE_BINARY_DIR}/$<CONFIG>/compile_commands.json")
        add_custom_command(OUTPUT "${commands}"
            COMMAND "${BUSTER_BUILD_STEP}" compile-commands "INPUT=${CMAKE_BINARY_DIR}/compile_commands.json" "OUTPUT=${commands}"
                "CONFIG=$<CONFIG>"
            DEPENDS "${CMAKE_BINARY_DIR}/compile_commands.json" "${BUSTER_BUILD_STEP}"
            COMMENT "Selecting $<CONFIG> compile commands"
            VERBATIM)
        add_custom_target(${target}_compile_commands DEPENDS "${commands}")
        foreach(dependent IN ITEMS ${target} ${ARGN})
            add_dependencies(${dependent} ${target}_compile_commands)
        endforeach()
    endif()
endfunction()

# buster-ld, the linker's executable (docs/commands/driver.md): one unity unit with the compiler's host ISA, sanitizer,
# optimization, linker and launcher. build.sh builds it with the compiler in Release, outside fuzzing trees, and
# publishes it as build/buster-ld, so that the correctness inventory runs the configuration's own (#5465). It is out
# of `all` because it is one whole -O3 unit: in Develop it took an edit of linker/resolve.c from 4 s to 25 s.
add_executable(buster-ld EXCLUDE_FROM_ALL src/buster/app/ld.c)
buster_unit_options(buster-ld "")
set_target_properties(buster-ld PROPERTIES
    LINKER_LANGUAGE C
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>"
)
target_link_options(buster-ld PRIVATE ${buster_link_mode} ${buster_sanitizer_flags} ${buster_linker_flags} ${ld_start_order_options})
if(buster_start_order)
    set_property(TARGET buster-ld APPEND PROPERTY LINK_DEPENDS "${ld_start_order_symbols}")
endif()
# The static executable enters at buster_ld_entry before glibc's startup, which can itself need an ISA variant
# newer than the CPU this check refuses (#5672).
if(buster_static)
    target_link_options(buster-ld PRIVATE -Wl,-e,buster_ld_entry)
    # buster-ld refuses a static link's IFUNCs unless the entry is glibc's own startup or the line says that the
    # program applies their IRELATIVE relocations: it can't tell that an entry which first calls other code gets to
    # _start. This one does, or exits before any IFUNC is called (app/ld.c's buster_ld_entry, #5848).
    if(buster_own_linker)
        target_link_options(buster-ld PRIVATE -Wl,--startup-applies-irelative)
    endif()
endif()
target_link_libraries(buster-ld PRIVATE ${buster_fuzz_libraries} -Wl,--push-state,--as-needed -lm -Wl,--pop-state -ldl)
buster_compile_commands(compiler buster-ld)

# Local Wavefront fixtures. Keep these out of all, the published compile database and the
# Release gate's directory. Ninja follows the unity includes and rebuilds just the edited side.
if(buster_sanitizer STREQUAL "none" AND NOT buster_fuzz)
    set(wf_flags_file "${CMAKE_SOURCE_DIR}/src/buster/app/drivers.flags")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wf_flags_file}")
    function(wf_edit_driver name source)
        foreach(phase IN ITEMS compile link)
            file(STRINGS "${wf_flags_file}" line REGEX "^buster-${name} ${phase} ")
            list(LENGTH line count)
            if(NOT count EQUAL 1)
                message(FATAL_ERROR "Expected one buster-${name} ${phase} line in ${wf_flags_file}")
            endif()
            string(REGEX REPLACE "^buster-${name} ${phase} " "" line "${line}")
            separate_arguments(${phase} UNIX_COMMAND "${line}")
        endforeach()
        # Preserve repeated -mllvm options and override the optimization level last.
        buster_shell_group(options ${compile} -O0)
        add_executable(wf-edit-${name} EXCLUDE_FROM_ALL "${source}")
        set_target_properties(wf-edit-${name} PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
        target_include_directories(wf-edit-${name} PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_compile_options(wf-edit-${name} PRIVATE ${buster_host_flags} "${options}" ${buster_defines})
        # drivers.flags names linker scripts from the checkout. Ninja links from the build directory.
        foreach(option IN LISTS link)
            if(option MATCHES "^-Wl,-T,(.+)$")
                set(script "${CMAKE_SOURCE_DIR}/${CMAKE_MATCH_1}")
                set_property(TARGET wf-edit-${name} APPEND PROPERTY LINK_DEPENDS "${script}")
                target_link_options(wf-edit-${name} PRIVATE "-Wl,-T,${script}")
            else()
                target_link_libraries(wf-edit-${name} PRIVATE "${option}")
            endif()
        endforeach()
    endfunction()
    wf_edit_driver(cc src/buster/app/cc.c)
    wf_edit_driver(opt src/buster/app/opt.c)
    wf_edit_driver(wf src/tests/compiler/driver.c)
    wf_edit_driver(cxx src/buster/app/cxx.c)
    add_executable(wf-edit-gates EXCLUDE_FROM_ALL src/tests/compiler/gates.c)
    set_target_properties(wf-edit-gates PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
    target_compile_options(wf-edit-gates PRIVATE -O0 -Wall -Wextra -Werror)
    add_custom_target(wf-edit
        COMMAND wf-edit-gates --fixture cond "$<TARGET_FILE:wf-edit-cc>" "${CMAKE_C_COMPILER}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        VERBATIM)
endif()

add_executable(buster-ldc EXCLUDE_FROM_ALL src/buster/app/ldc.c)
target_include_directories(buster-ldc PRIVATE "${CMAKE_SOURCE_DIR}/src")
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

# own-linker: the executable and buster-ld linked again, from the same objects by the lines above, but by the tree's own
# buster-ld (#5848), into CONFIG/own/compiler and CONFIG/own/buster-ld. The correctness inventory runs their checks
# (src/buster/tools/ci/correctness.tests), so that a change of the linker that breaks buster's own link fails on the
# change. A static build's alone: the sanitizers' dynamic links are the toolchain's lines rather than the build's.
if(buster_static)
    # The settings' linker replaced, whose path and level are lld's or another's; what buster-ld needs said besides.
    function(buster_own_link target)
        cmake_parse_arguments(PARSE_ARGV 1 own "" "" "OPTIONS;LIBRARIES")
        list(FILTER own_OPTIONS EXCLUDE REGEX "^(--ld-path=.*|-Wl,-O0)$")
        set_target_properties(${target} PROPERTIES LINKER_LANGUAGE C RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>/own")
        target_link_options(${target} PRIVATE ${own_OPTIONS} "--ld-path=$<TARGET_FILE:buster-ld>")
        target_link_libraries(${target} PRIVATE ${own_LIBRARIES})
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:buster-ld>")
        add_dependencies(${target} buster-ld)
    endfunction()
    buster_link_arguments(own_before own_after)
    add_executable(compiler_own EXCLUDE_FROM_ALL ${objects})
    set_target_properties(compiler_own PROPERTIES OUTPUT_NAME compiler)
    buster_own_link(compiler_own OPTIONS ${own_before} LIBRARIES ${own_after})
    if(buster_start_order)
        set_property(TARGET compiler_own APPEND PROPERTY LINK_DEPENDS "${start_order_script}" "${start_order_symbols}")
    endif()
    add_executable(buster_ld_own EXCLUDE_FROM_ALL $<TARGET_OBJECTS:buster-ld>)
    set_target_properties(buster_ld_own PROPERTIES OUTPUT_NAME buster-ld)
    buster_own_link(buster_ld_own OPTIONS ${buster_link_mode} ${buster_linker_flags} ${ld_start_order_options} -Wl,-e,buster_ld_entry -Wl,--startup-applies-irelative
        LIBRARIES -Wl,--push-state,--as-needed -lm -Wl,--pop-state -ldl)
    add_custom_target(own-linker DEPENDS compiler_own buster_ld_own)
endif()

# build.sh shifts: the same objects linked again with BUSTER_SHIFTS' bytes of padding in .text before
# BUSTER_SHIFT_SOURCE's (build_step shift-padding), into CONFIG/shifts/compiler-SHIFT, for time-runs to compare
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
        set(padding "${directory}/padding-${bytes}.o")
        # Where the start's code order puts the padding before the source's start-ordered functions, the padding
        # also goes first in .text, which every unit's other code sits in (#2728).
        set(text_padding 0)
        if(buster_start_order AND buster_start_order_shift_padded)
            set(text_padding 1)
        endif()
        add_custom_command(OUTPUT "${padding}"
            COMMAND "${BUSTER_BUILD_STEP}" shift-padding "OBJECT=${shift_object}" "SOURCE=${BUSTER_SHIFT_SOURCE}" "SHIFT=${bytes}"
                "OUTPUT=${padding}" "CLANG=${CMAKE_C_COMPILER}" "CLANG_FLAGS=${buster_sysroot_flags}"
                "READELF=${BUSTER_READELF}" "TEXT=${text_padding}"
            DEPENDS "${shift_object}" "${BUSTER_BUILD_STEP}"
            VERBATIM)
        list(INSERT shift_objects ${shift_index} "${padding}")
        set(post_link_args PADDING=1)
        if(NOT bytes EQUAL 0)
            list(APPEND post_link_args "UNSHIFTED=${compiler}" "MOVED=${text_padding}" "SHIFT=${bytes}")
            set(post_link_depends "${compiler}")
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
# and runtime calls are not compiler state or source recursion (build_step call-graph). The IR is the same for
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
buster_capture(src/samples/tools/dev/call-graph/inline.c "${call_graph}/capture/inline.ll")
buster_capture(src/samples/tools/dev/call-graph/strong.c "${call_graph}/capture/strong.ll")
# The units' captures in the sources' order, which the check reads them in.
set(call_graph_units "")
foreach(name IN LISTS unit_names)
    string(APPEND call_graph_units "${name}.ll\n")
endforeach()
file(CONFIGURE OUTPUT "${call_graph}/units.txt" CONTENT "${call_graph_units}" @ONLY)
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
# The wavefront engine's drivers & IR stack, each checked one at a time against the engine's own allowlist (#5365, #5522, #5523, #5524).
buster_capture(src/buster/app/cc.c "${call_graph}/wavefront/wf_cc.ll")
buster_capture(src/buster/app/opt.c "${call_graph}/wavefront/wf_opt_cc.ll")
buster_capture(src/tests/compiler/driver.c "${call_graph}/wavefront/wf_driver.ll")
buster_capture(src/tests/compiler/opt/opt.c "${call_graph}/wavefront/wf_opt_test.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/opt/b1.c "${call_graph}/wavefront/wf_opt_b1_test.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/opt/b2.c "${call_graph}/wavefront/wf_opt_b2_test.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/opt/corpus.c "${call_graph}/wavefront/wf_opt_corpus_test.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/opt/x86_64/enc.c "${call_graph}/wavefront/wf_opt_enc_test.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/objcheck.c "${call_graph}/wavefront/wf_objcheck.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/equiv.c "${call_graph}/wavefront/wf_equiv.ll" -Wno-unused-function)
buster_capture(src/tests/compiler/number.c "${call_graph}/wavefront/wf_number_test.ll" -Wno-unused-function)
# buster-ld's unity unit, the linker's sources with its own main, checked alone against the compiler's allowlist (#5465).
buster_capture(src/buster/app/ld.c "${call_graph}/buster-ld/buster_ld.ll")
add_custom_target(call-graph-ir DEPENDS ${captures} "${BUSTER_BUILD_STEP}")
add_custom_target(check-call-graph
    COMMAND "${BUSTER_BUILD_STEP}" call-graph "COMPILER=${compiler}" "IR=${call_graph}"
    DEPENDS ${captures} "${compiler}" "${BUSTER_BUILD_STEP}"
    COMMENT "Checking the no-recursion rule on the call graph"
    VERBATIM USES_TERMINAL)
add_dependencies(check-call-graph compiler)

# Tests (CTest): `build` checks what the build made and needs nothing else; `correctness` runs the whole correctness
# inventory, src/buster/tools/ci/correctness.tests, through the configuration's executable's parallel runner, which
# gives each command that executable as BUSTER_COMPILER. The inventory needs CI's tools and frozen inputs (docs/ci.md),
# and its commands take every core, so it runs alone. Its commands' own ./build.sh calls (print-*, check-call-graph) get
# this tree's settings.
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
    "BUSTER_OMIT_BENCHMARKS=${BUSTER_OMIT_BENCHMARKS}"
    "BUSTER_PARALLEL_CODEGEN=${BUSTER_PARALLEL_CODEGEN}")
add_test(NAME parallel-runner COMMAND "${compiler}" test-parallel)
set_tests_properties(parallel-runner PROPERTIES LABELS build)
add_test(NAME correctness COMMAND "${compiler}" parallel --timeout 600 "${CMAKE_SOURCE_DIR}/src/buster/tools/ci/correctness.tests"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(correctness PROPERTIES LABELS correctness RUN_SERIAL TRUE TIMEOUT 21600
    ENVIRONMENT "${settings_environment}")
