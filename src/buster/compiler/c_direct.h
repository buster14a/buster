// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fused AVX-512 direct-to-ELF64 C17 single-TU compiler (#2850).
// Compiles clean single-TU -c object builds in a single arena-backed pass without building ASTs,
// IR graphs, or intermediate link objects. Bails out silently (writing nothing) on any diagnostic,
// warning-sensitive construct, or unsupported extension so the driver falls back to the full pipeline.

#ifndef BUSTER_C_DIRECT_H
#define BUSTER_C_DIRECT_H

#include <stdbool.h>
#include <stdint.h>

// What a builtin feature query (__has_attribute, __is_target_os, ...) in an #if asks (#3577): the driver answers it from
// the full pipeline's tables (pp_feature), so that both paths take every #if alike.
typedef enum CDirectQuery
{
    C_DIRECT_QUERY_HAS_ATTRIBUTE,
    C_DIRECT_QUERY_HAS_BUILTIN,
    C_DIRECT_QUERY_HAS_FEATURE,
    C_DIRECT_QUERY_HAS_EXTENSION,
    C_DIRECT_QUERY_HAS_C_ATTRIBUTE,
    C_DIRECT_QUERY_HAS_DECLSPEC_ATTRIBUTE,
    C_DIRECT_QUERY_HAS_CONSTEXPR_BUILTIN,
    C_DIRECT_QUERY_IS_TARGET_ARCH,
    C_DIRECT_QUERY_IS_TARGET_VENDOR,
    C_DIRECT_QUERY_IS_TARGET_OS,
    C_DIRECT_QUERY_IS_TARGET_ENVIRONMENT,
    C_DIRECT_QUERY_IS_TARGET_VARIANT_OS,
    C_DIRECT_QUERY_IS_TARGET_VARIANT_ENVIRONMENT,
    C_DIRECT_QUERY_BUILDING_MODULE,
    // Not a query of #if's: whether a function of that name, with external linkage, is one of the library's builtins
    // that are const or pure (abs, isalpha, ...), whose discarded call the full pipeline warns of.
    C_DIRECT_QUERY_PURE_LIBRARY_FUNCTION,
    // The same, as the tape path asks it (#3820): BUSTER_C_DIRECT_LIBRARY_PURE where the builtin is const or pure, and
    // BUSTER_C_DIRECT_LIBRARY_NORETURN where it doesn't return (abort, exit), whose call ends what follows it.
    C_DIRECT_QUERY_LIBRARY_FUNCTION_MARKS,
    // The tape path's (#3820): the features of a function whose target attribute's string is `name` (NULL: of one
    // without, the unit's), as code generation's check of target features reads them (check_target_feature_text_map):
    // BUSTER_C_DIRECT_FEATURE_*.
    C_DIRECT_QUERY_TARGET_FEATURES,
} CDirectQuery;

// C_DIRECT_QUERY_TARGET_FEATURES' answer: of a function's feature map, the features the tape path's code and builtins
// need (an instruction of VEX's encoding AVX and AVX2, of EVEX's AVX512F, BW, DQ and VL; a builtin its own), whether
// every feature of the map is the unit's and every one of the unit's the map's, and whether clang takes the string as
// the function's features at all (not "default", and not one it ignores with a warning).
#define BUSTER_C_DIRECT_FEATURE_SSE2 0x0001u
#define BUSTER_C_DIRECT_FEATURE_SSSE3 0x0002u
#define BUSTER_C_DIRECT_FEATURE_AVX 0x0004u
#define BUSTER_C_DIRECT_FEATURE_AVX2 0x0008u
#define BUSTER_C_DIRECT_FEATURE_AVX512F 0x0010u
#define BUSTER_C_DIRECT_FEATURE_AVX512BW 0x0020u
#define BUSTER_C_DIRECT_FEATURE_AVX512DQ 0x0040u
#define BUSTER_C_DIRECT_FEATURE_AVX512VL 0x0080u
#define BUSTER_C_DIRECT_FEATURE_AVX512VBMI 0x0100u
#define BUSTER_C_DIRECT_FEATURE_BMI2 0x0200u
#define BUSTER_C_DIRECT_FEATURE_SHA 0x0400u
#define BUSTER_C_DIRECT_FEATURE_XSAVE 0x0800u
#define BUSTER_C_DIRECT_FEATURE_WITHIN_UNIT 0x1000u
#define BUSTER_C_DIRECT_FEATURE_HOLDS_UNIT 0x2000u
#define BUSTER_C_DIRECT_FEATURE_READ 0x4000u
#define BUSTER_C_DIRECT_FEATURES 0x0fffu

#define BUSTER_C_DIRECT_LIBRARY_PURE 1u
#define BUSTER_C_DIRECT_LIBRARY_NORETURN 2u
// A printf or scanf of the library, its format checked (#3820): its kind (BUSTER_TAPE_FORMAT_*, c_tape_expr.c) from bit
// 4, its format's argument index from bit 8.
#define BUSTER_C_DIRECT_LIBRARY_FORMAT 4u

// A file the unit read, for -MD and its kin (#3592): its path as the include search spelled it, whether the rule lists
// it (the main file's record is read but not listed, as the full pipeline's pp_dependencies has it) and whether every
// reading of it was a system header's.
typedef struct CDirectDependency CDirectDependency;
struct CDirectDependency
{
    const char* path;
    uint32_t length;
    bool used;
    bool system;
};

typedef struct CDirectRequest CDirectRequest;
struct CDirectRequest
{
    const char* input_path;
    const char* output_path;         // NULL -> default <basename>.o in current directory
    const char* predefines_text;     // built-in predefines buffer (when predefines_path == NULL)
    uint32_t predefines_length;
    uint32_t flt_eval_method;        // the builtin __FLT_EVAL_METHOD__'s value, with either predefines (#3577)
    const char* predefines_path;     // optional --predefines FILE path
    const char* const* directories;
    const uint8_t* directory_system;
    uint32_t directory_count;
    uint32_t angled_first;
    const char* const* macros;       // "Dname", "Dname=val", or "Uname"
    uint32_t macro_count;
    const char* const* includes;     // -include files
    uint32_t include_count;
    bool pic;
    bool popcnt;                     // the selected output target permits POPCNT
    bool unwind_tables;
    bool unsigned_char;
    bool c23;
    bool strict_iso;                 // -std=cNN without GNU's extensions: `, ## __VA_ARGS__` and main as clang has them there
    bool no_gnu_keywords;            // asm, and typeof before C23, are identifiers (-std=cNN, -fno-gnu-keywords, -fno-asm)
    bool trigraphs;                  // trigraphs are replaced (-std=c99/c11/c17, -trigraphs): a unit that has one leaves
    uint8_t raw_strings;             // raw string literals (#3600): 1 their R and LR forms (GNU's modes from C99, as the full
                                     // pipeline's pp_raw_strings), 2 also u8R, uR and UR (from C11); a unit with one leaves
    bool quiet;                      // -w (suppress warnings)
    bool release;                    // release arenas before return (false for terminal CLI exit)
    bool avoid_huge_pages;           // busy host (#672/#1561): advise MADV_NOHUGEPAGE to avoid 8-core THP lock contention
    void (*mark_stage)(void* context, uint32_t stage_id);
    void* clock_context;
    uint32_t stage_setup;
    uint32_t stage_preprocess;
    uint32_t stage_codegen;
    uint32_t stage_object_write;
    uint32_t* out_token_count;       // optional: receives preprocessed token count for --time-stages
    const char** out_bail_reason;    // optional: on a bailout, receives the rule that refused (a static string, #3577)
    // The full pipeline's answer to a feature query on a name as written (CDirectQuery, #3577); NULL refuses them all.
    uint32_t (*feature_query)(void* context, uint32_t query, const uint8_t* name, uint32_t length);
    void* feature_context;
    // The tape path's check of target features (#3820), of feature_context: whether a function whose target
    // attribute's string is `callee` (NULL: one without) holds only features one whose string is `caller` (NULL:
    // likewise) holds, as code generation's check reads them (check_target_feature_text_map). NULL: never.
    bool (*target_covers)(void* context, const uint8_t* caller, uint32_t caller_length, const uint8_t* callee, uint32_t callee_length);
    // -MD and its kin (#3592): once the unit has compiled and before its object is written, the files it read, one
    // record a file (by device and inode, under the first path it was read by) in the order of their first reading, as
    // the full pipeline's pp_dependency_observe records them. A false return leaves the unit to the full pipeline.
    // NULL collects nothing.
    bool (*dependencies)(void* context, const CDirectDependency* files, uint32_t count);
    void* dependency_context;
};

// Returns 0 on success (object written), 1 on clean bailout (nothing written -> caller runs full pipeline),
// or -1 on fatal output-file I/O error (reported on stderr).
int c_direct_try_compile(const CDirectRequest* request);

// Self-tests for the fused direct-to-ELF compiler (`build/compiler test-direct`).
int run_c_direct_tests(int argc, char** argv);

#endif
