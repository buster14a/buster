# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The two ways to build a program (docs/structure.md, "Build"; docs/commands/build.md). A program's file in src/buster/unity/ includes all of its code. As one file
# it is compiled whole, as Release does. In a modules build each .c file that it includes is an object of its own.
#
# The objects are custom commands rather than CMake's targets, because Develop makes one in two steps, and because the same object goes into several programs.
# CMAKE_BINARY_DIR/CONFIG/objects/ has them, by the paths of their sources.

include_guard(GLOBAL)

# The .c files that a program's file includes, in their order, into `output`.
function(buster_parts output unity)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/${unity}")
    file(STRINGS "${CMAKE_SOURCE_DIR}/${unity}" lines REGEX "^#include <[^>]*\\.c>$")
    if(NOT lines)
        message(FATAL_ERROR "buster: ${unity} includes no code")
    endif()
    list(TRANSFORM lines REPLACE "^#include <(.*)>$" "src/\\1")
    set(${output} "${lines}" PARENT_SCOPE)
endfunction()

# Whether a file's compile in Develop has two steps. A sanitizer's or a fuzzer's tree has one, which CI's cache of objects knows (BUSTER_CI_OBJECT_LAUNCHER), and
# no precompiled headers.
set(buster_two_steps TRUE)
if(NOT buster_sanitizer STREQUAL "none" OR buster_fuzz)
    set(buster_two_steps FALSE)
endif()

# What a file's compile adds to the flags in each configuration, into `output`: a test isn't optimized in any. Without the declarations of what a file calls
# (-gno-call-site-info) a line that a header gains leaves the text of Develop's first step the same. The result is one argument: its expressions hold lists.
function(buster_configuration_flags output test)
    set(release ${buster_optimization})
    set(develop ${BUSTER_DEVELOP_CONFIGURATION_OPTIMIZATION})
    if(test)
        set(release -O0)
        set(develop -O0)
    endif()
    set(${output}
        "$<$<CONFIG:Debug>:${BUSTER_DEBUG_CONFIGURATION_DEBUG};${BUSTER_DEBUG_CONFIGURATION_OPTIMIZATION}>"
        "$<$<CONFIG:Release>:${buster_debug};${buster_release_line_tables};${release}>"
        "$<$<CONFIG:Develop>:${BUSTER_DEVELOP_CONFIGURATION_DEBUG};${BUSTER_LINE_TABLES_CODEGEN};-gno-call-site-info;${develop}>" PARENT_SCOPE)
endfunction()

# The name of a configuration's own precompiled header, up to its kind.
set(buster_pch_prefix "system-$<$<CONFIG:Develop>:one-step->")

# The precompiled system headers: CONFIG/system-code.pch for the code and system-test.pch for the tests, since clang takes one only with the optimization that it
# was made with. Nothing makes them if no file is compiled with them. Develop's have a rule in each configuration, as the texts of its first step do, which
# check-call-graph reads whatever it checks. So Develop's own CONFIG/ has another name for the ones that its files would have in one step, and nothing makes those.
function(buster_precompile)
    foreach(kind IN ITEMS code test)
        string(COMPARE EQUAL ${kind} test test)
        buster_configuration_flags(options ${test})
        set(level ${BUSTER_DEVELOP_CONFIGURATION_OPTIMIZATION})
        if(test)
            set(level -O0)
        endif()
        buster_precompile_rule("${CMAKE_BINARY_DIR}/$<CONFIG>/${buster_pch_prefix}${kind}.pch" ${kind} "${options}")
        buster_precompile_rule("${CMAKE_BINARY_DIR}/Develop/system-${kind}.pch" ${kind} "${BUSTER_DEVELOP_CONFIGURATION_DEBUG};${BUSTER_LINE_TABLES_CODEGEN};-gno-call-site-info;${level}")
    endforeach()
endfunction()

function(buster_precompile_rule pch kind options)
    add_custom_command(OUTPUT "${pch}"
        COMMAND "${CMAKE_C_COMPILER}" "${options}" ${flags} ${BUSTER_FILE_FLAGS} ${buster_defines} -x c-header "${CMAKE_SOURCE_DIR}/src/buster/system.h" -o "${pch}" -MD -MF "${pch}.d" -MT "${pch}"
        DEPENDS "${CMAKE_SOURCE_DIR}/src/buster/system.h"
        DEPFILE "${pch}.d"
        COMMENT "Precompiling the system's headers for the ${kind}"
        COMMAND_EXPAND_LISTS
        VERBATIM)
endfunction()

# The object of `source`, a path from the repository's root, into `output`. TEST: a test. WHOLE: a program's own file, which is compiled in one step in every
# configuration and has its system headers itself. NAME: the object's name, for a file that can be anywhere. FLAGS are more flags of this file alone.
function(buster_object output source)
    cmake_parse_arguments(PARSE_ARGV 2 object "TEST;WHOLE" "NAME" "FLAGS")
    string(REGEX REPLACE "^src/(.*)\\.c$" "\\1" name "${source}")
    set(path "${CMAKE_SOURCE_DIR}/${source}")
    if(object_NAME)
        set(name "${object_NAME}")
        set(path "${source}")
    endif()
    set(kind code)
    if(object_TEST)
        set(kind test)
    endif()
    buster_configuration_flags(options ${object_TEST})
    set(file_flags ${BUSTER_FILE_FLAGS})
    set(steps ${buster_two_steps})
    if(object_WHOLE)
        set(file_flags "")
        set(steps FALSE)
    endif()
    set(compile_flags ${flags} ${file_flags} ${buster_defines} ${object_FLAGS} "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
    # In Develop a file with two steps has other commands than in the other configurations, and so another name.
    set(object "${CMAKE_BINARY_DIR}/$<CONFIG>/objects/${name}.c.o")
    set(headers "")
    set(pch "")
    if(steps)
        set(pch "${CMAKE_BINARY_DIR}/$<CONFIG>/${buster_pch_prefix}${kind}.pch")
        set(headers -include-pch "${pch}")
    endif()
    add_custom_command(OUTPUT "${object}"
        COMMAND ${BUSTER_CI_OBJECT_LAUNCHER} "${CMAKE_C_COMPILER}" ${clang_timing_flags} "${options}" ${compile_flags} ${headers} -c "${path}" -o "${object}" -MD -MF "${object}.d" -MT "${object}"
        DEPENDS "${path}" ${pch}
        DEPFILE "${object}.d"
        COMMENT "Compiling ${source}"
        COMMAND_EXPAND_LISTS
        VERBATIM)
    if(steps)
        # From C to the text of its IR, and from there to the object. The second command runs only where the first one's result has changed.
        set(level ${BUSTER_DEVELOP_CONFIGURATION_OPTIMIZATION})
        if(object_TEST)
            set(level -O0)
        endif()
        set(text "${CMAKE_BINARY_DIR}/Develop/objects/${name}.ll")
        set(pch "${CMAKE_BINARY_DIR}/Develop/system-${kind}.pch")
        # The text goes to the step's standard input, so clang has no output to name its trace by.
        set(read_timing ${clang_timing_flags})
        list(TRANSFORM read_timing REPLACE "^-ftime-trace$" "-ftime-trace=${CMAKE_BINARY_DIR}/Develop/objects/${name}.read.json")
        set(read "${CMAKE_C_COMPILER}" ${read_timing} ${BUSTER_DEVELOP_CONFIGURATION_DEBUG} ${BUSTER_LINE_TABLES_CODEGEN} -gno-call-site-info ${level} ${compile_flags}
            -include-pch "${pch}" -Xclang -disable-llvm-passes -emit-llvm -S "${path}" -o - -MD -MF "${text}.d" -MT "${text}")
        add_custom_command(OUTPUT "${text}"
            COMMAND "${BUSTER_BUILD_STEP}" ir "OUTPUT=${text}" "COMMAND=${read}"
            DEPENDS "${path}" "${pch}" "${BUSTER_BUILD_STEP}"
            DEPFILE "${text}.d"
            COMMENT "Reading ${source}"
            VERBATIM)
        add_custom_command(OUTPUT "${text}.o"
            COMMAND "${CMAKE_C_COMPILER}" -x ir ${clang_timing_flags} ${buster_sysroot_flags} ${buster_host_flags} ${BUSTER_LINE_TABLES_CODEGEN} -fno-stack-protector ${level}
                -Wno-unused-command-line-argument -c "${text}" -o "${text}.o"
            DEPENDS "${text}"
            COMMENT "Optimizing ${source}"
            VERBATIM)
        set(object "$<IF:$<CONFIG:Develop>,${text}.o,${object}>")
    endif()
    set(${output} "${object}" PARENT_SCOPE)
endfunction()

# The objects of FILES into `output`, in their order.
function(buster_objects output)
    cmake_parse_arguments(PARSE_ARGV 1 objects "TEST" "" "FILES;FLAGS")
    set(test "")
    if(objects_TEST)
        set(test TEST)
    endif()
    set(list "")
    foreach(file IN LISTS objects_FILES)
        buster_object(object "${file}" ${test} FLAGS ${objects_FLAGS})
        list(APPEND list "${object}")
    endforeach()
    set(${output} "${list}" PARENT_SCOPE)
endfunction()

# The editor's database, which each configuration's build publishes: FILES with their flags, whether anything has been built or not. Without the precompiled
# headers, which the first build makes, and without tuning, which an older clangd may not know.
function(buster_editor_database)
    set(arguments "\"${CMAKE_C_COMPILER}\"")
    foreach(flag IN LISTS flags BUSTER_FILE_FLAGS buster_defines)
        string(REPLACE "\\" "\\\\" flag "${flag}")
        string(REPLACE "\"" "\\\"" flag "${flag}")
        if(NOT flag MATCHES "^-mtune=")
            string(APPEND arguments ", \"${flag}\"")
        endif()
    endforeach()
    set(entries "")
    foreach(file IN LISTS ARGN)
        list(APPEND entries "  { \"directory\": \"${CMAKE_SOURCE_DIR}\", \"file\": \"${file}\", \"arguments\": [${arguments}, \"-c\", \"${file}\"] }")
    endforeach()
    list(JOIN entries ",\n" entries)
    foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/${config}/compile_commands.json" CONTENT "[\n${entries}\n]\n" @ONLY)
    endforeach()
endfunction()
