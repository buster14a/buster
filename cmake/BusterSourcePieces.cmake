# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

set(BUSTER_SOURCE_PIECE_COUNT 8)

function(buster_source_pieces_enabled name output)
    set(enabled FALSE)
    if(buster_develop AND buster_unit_parts AND BUSTER_DEVELOP_SOURCE_PIECES
        AND name MATCHES "^main_unit_(checker|backend)$" AND NOT "${name}.c" IN_LIST buster_self_built)
        set(enabled TRUE)
    endif()
    set(${output} ${enabled} PARENT_SCOPE)
endfunction()

function(buster_source_piece_tools)
    set(directory "${CMAKE_BINARY_DIR}/codegen-tools")
    get_filename_component(tools "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/codegen" ABSOLUTE)
    add_custom_command(OUTPUT "${directory}/source-pieces"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
        COMMAND "${CMAKE_C_COMPILER}" -O2 -Wall -Wextra -Werror "-DBUSTER_SOURCE_PIECES=${BUSTER_SOURCE_PIECE_COUNT}"
            "${tools}/source_pieces.c" -o "${directory}/source-pieces"
        DEPENDS "${tools}/source_pieces.c"
        COMMENT "Building the unity source partitioner"
        VERBATIM)
    add_custom_command(OUTPUT "${directory}/piece-symbols"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
        COMMAND "${CMAKE_C_COMPILER}" -O2 -Wall -Wextra -Werror ${BUSTER_CODEGEN_LLVM_cflags}
            -c "${tools}/piece_symbols.c" -o "${directory}/piece_symbols.o"
        COMMAND "${BUSTER_CODEGEN_CXX}" -o "${directory}/piece-symbols" "${directory}/piece_symbols.o" "${directory}/split_bitcode.o"
            ${BUSTER_CODEGEN_LLVM_ldflags} ${BUSTER_CODEGEN_LLVM_libs} ${BUSTER_CODEGEN_LLVM_system_libs}
        DEPENDS "${tools}/piece_symbols.c" "${directory}/split_bitcode.o" "${BUSTER_CODEGEN_CONFIG}"
        COMMENT "Building the source pieces' symbol reconciler"
        COMMAND_EXPAND_LISTS
        VERBATIM)
    add_custom_target(buster_source_piece_tools DEPENDS "${directory}/source-pieces" "${directory}/piece-symbols")
endfunction()

function(buster_source_pieces_unit name source)
    set(scripts "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(tools "${CMAKE_BINARY_DIR}/codegen-tools")
    set(directory "${CMAKE_BINARY_DIR}/$<CONFIG>/source-pieces/${name}")
    set(source "${CMAKE_SOURCE_DIR}/${source}")
    set(explicit "")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
        set(explicit DEPENDS_EXPLICIT_ONLY)
    endif()
    math(EXPR last_piece "${BUSTER_SOURCE_PIECE_COUNT} - 1")
    buster_unit_partitions("${name}" unit_partitions)
    math(EXPR partitions "(${unit_partitions} + ${last_piece}) / ${BUSTER_SOURCE_PIECE_COUNT}")
    buster_codegen_merges(merges)
    set(first "")
    set(options ${BUSTER_DEVELOP_SPLIT_OPTIONS} --source-piece)
    if(buster_split_order)
        set(first "${CMAKE_BINARY_DIR}/start-order/${name}.txt")
        buster_start_order_unit("${start_order_list}" "${name}" "${first}" own)
        if(own EQUAL 0)
            set(first "")
        else()
            list(APPEND options --first "${first}")
        endif()
    endif()

    set(piece_sources "")
    set(publish "")
    set(inventories "")
    set(owner_files "")
    set(publish_owners "")
    foreach(piece RANGE ${last_piece})
        list(APPEND piece_sources "${directory}/piece${piece}.i")
        list(APPEND inventories "${directory}/piece${piece}.symbols")
        list(APPEND owner_files "${directory}/owners${piece}.txt")
        list(APPEND publish COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${directory}/sources/piece${piece}.i" "${directory}/piece${piece}.i")
        list(APPEND publish_owners COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${directory}/owners/owners${piece}.txt" "${directory}/owners${piece}.txt")
    endforeach()
    # The depfile covers the active include graph, including a new include added to any of its files. The stable
    # generated sources are direct dependencies of their own front ends, so Ninja's restat stops an unchanged piece.
    set(stamp "${directory}/source.stamp")
    set(defines "-DCMAKE_INTDIR=\"Develop\"" ${buster_defines} "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
    add_custom_command(OUTPUT "${stamp}"
        BYPRODUCTS ${piece_sources} "${directory}/statics.txt"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}/sources"
        COMMAND "${CMAKE_C_COMPILER}" ${flags} ${buster_optimization} ${defines} -E "${source}"
            -MD -MF "${directory}/source.d" -MT "${stamp}" -o "${directory}/sources/unit.i"
        COMMAND "${tools}/source-pieces" "${CMAKE_SOURCE_DIR}/src" "${directory}/sources/unit.i" "${directory}/sources"
        ${publish}
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${directory}/sources/statics.txt" "${directory}/statics.txt"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${directory}/sources"
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS "${source}" "${tools}/source-pieces"
        DEPFILE "${directory}/source.d"
        COMMENT "Preparing ${name}'s Develop source pieces"
        COMMAND_EXPAND_LISTS
        ${explicit}
        VERBATIM)
    add_custom_target(buster_${name}_piece_sources DEPENDS "${stamp}")

    set(stamp "${directory}/owners.stamp")
    add_custom_command(OUTPUT "${stamp}"
        BYPRODUCTS ${owner_files} "${directory}/private.txt"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}/owners"
        COMMAND "${tools}/piece-symbols" owners "${directory}/owners" ${inventories}
        ${publish_owners}
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${directory}/owners/private.txt" "${directory}/private.txt"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${directory}/owners"
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS ${inventories} "${tools}/piece-symbols"
        COMMENT "Assigning ${name}'s shared definitions to their source pieces"
        ${explicit}
        VERBATIM)
    add_custom_target(buster_${name}_piece_owners DEPENDS "${stamp}")

    set(objects "")
    set(exports "")
    set(locals "")
    set(sections "")
    foreach(piece RANGE ${last_piece})
        set(input "${directory}/piece${piece}.i")
        set(raw "${directory}/piece${piece}.raw.bc")
        set(module "${directory}/piece${piece}.bc")
        set(inventory "${directory}/piece${piece}.symbols")
        set(owner "${directory}/owners${piece}.txt")
        set(timing_flags ${clang_timing_flags})
        if("-ftime-trace" IN_LIST timing_flags)
            list(REMOVE_ITEM timing_flags -ftime-trace)
            list(APPEND timing_flags "-ftime-trace=${raw}.json")
        endif()
        add_custom_command(OUTPUT "${raw}"
            BYPRODUCTS "${inventory}"
            # Clang cannot attribute expansion diagnostics to their macros in a preprocessed file. A sliced
            # declaration can also retain a definition-only attribute, and many inline definitions go unused.
            COMMAND "${CMAKE_C_COMPILER}" ${timing_flags} ${BUSTER_DEVELOP_CONFIGURATION_DEBUG} ${BUSTER_LINE_TABLES_CODEGEN}
                ${flags} ${buster_optimization} ${buster_defines}
                -Wno-unused-command-line-argument -Wno-unused-function -Wno-ignored-attributes
                -Wno-bitwise-instead-of-logical -Wno-tautological-compare
                -Xclang -disable-llvm-passes -emit-llvm -c "${input}" -o "${raw}.next"
            COMMAND "${tools}/piece-symbols" inventory "${raw}.next" "${inventory}.next"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${inventory}.next" "${inventory}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${raw}.next" "${raw}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${inventory}.next" "${raw}.next"
            DEPENDS "${input}" "${tools}/piece-symbols"
            COMMENT "Compiling ${name}'s Develop source piece ${piece}"
            COMMAND_EXPAND_LISTS
            ${explicit}
            VERBATIM)
        add_custom_command(OUTPUT "${module}"
            COMMAND "${tools}/piece-symbols" normalize "${raw}" "piece${piece}" "${owner}" "${module}.next"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${module}.next" "${module}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${module}.next"
            DEPENDS "${raw}" "${owner}" "${tools}/piece-symbols"
            COMMENT "Resolving ${name}'s source piece ${piece} definitions"
            ${explicit}
            VERBATIM)
        set(split "${directory}/piece${piece}")
        set(parts "")
        foreach(part RANGE ${partitions})
            list(APPEND parts "${split}/part${part}.bc")
        endforeach()
        set(stamp "${split}/split.stamp")
        list(APPEND exports "${split}/exports.txt")
        list(APPEND locals "${split}/locals.txt")
        list(APPEND sections "${split}/sections.txt")
        add_custom_command(OUTPUT "${stamp}"
            BYPRODUCTS ${parts} "${split}/exports.txt" "${split}/locals.txt" "${split}/sections.txt"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${module}" "-DDIRECTORY=${split}"
                "-DSPLIT=${BUSTER_CODEGEN_PRESPLIT}" "-DNM=${BUSTER_CODEGEN_NM}" "-DPARTITIONS=${partitions}"
                "-DOPTIONS=${options}" -P "${scripts}/BusterCodegenSplit.cmake"
            DEPENDS "${module}" "${BUSTER_CODEGEN_PRESPLIT}" "${BUSTER_CODEGEN_NM}" "${scripts}/BusterCodegenSplit.cmake" ${first}
            COMMENT "Partitioning ${name}'s Develop source piece ${piece}"
            ${explicit}
            VERBATIM)
        add_custom_target(buster_${name}_piece_${piece}_split DEPENDS "${stamp}")
        foreach(part RANGE ${partitions})
            set(object "${split}/part${part}.o")
            add_custom_command(OUTPUT "${object}"
                COMMAND "${CMAKE_C_COMPILER}" -x ir ${clang_timing_flags} ${buster_sysroot_flags} ${buster_host_flags}
                    ${BUSTER_DEVELOP_CONFIGURATION_DEBUG}
                    ${BUSTER_LINE_TABLES_CODEGEN} -fno-stack-protector ${buster_optimization}
                    -Wall -Werror -Wno-unused-command-line-argument -c "${split}/part${part}.bc" -o "${object}"
                DEPENDS "${split}/part${part}.bc"
                COMMENT "Optimizing ${name}'s source piece ${piece}, part ${part}"
                ${explicit}
                VERBATIM)
            list(APPEND objects "${object}")
        endforeach()
    endforeach()

    set(native "${directory}/native.o")
    add_custom_command(OUTPUT "${native}"
        COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${native}" "-DOBJECTS=${objects}" "-DEXPORTS=${exports}" "-DLOCALS=${locals}"
            "-DSECTIONS=${sections}" "-DPRIVATE_NAMES=${directory}/statics.txt;${directory}/private.txt"
            "-DLLD=${BUSTER_CODEGEN_LLD}" "-DOBJCOPY=${BUSTER_CODEGEN_OBJCOPY}" "-DNM=${BUSTER_CODEGEN_NM}"
            "-DREADELF=${BUSTER_CODEGEN_READELF}" "-DCOMDAT=${BUSTER_CODEGEN_COMDAT}" "-DMERGES=${merges}"
            "-DUNREFERENCED=${BUSTER_CODEGEN_UNREFERENCED}" -P "${scripts}/BusterCodegenMerge.cmake"
        DEPENDS ${objects} ${exports} ${locals} ${sections} "${directory}/statics.txt" "${directory}/private.txt"
            "${BUSTER_CODEGEN_LLD}" "${BUSTER_CODEGEN_OBJCOPY}" "${BUSTER_CODEGEN_NM}" "${BUSTER_CODEGEN_READELF}"
            "${BUSTER_CODEGEN_COMDAT}" "${BUSTER_CODEGEN_UNREFERENCED}" "${scripts}/BusterCodegenMerge.cmake"
        COMMENT "Combining ${name}'s Develop source pieces"
        ${explicit}
        VERBATIM)
endfunction()
