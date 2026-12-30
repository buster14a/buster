// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of driver.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/resolve.h>
#include <elf.h>

// Structures of later modules, of which this one only has pointers.
typedef struct ForeignTestSystem ForeignTestSystem;
typedef struct ForeignTestTally ForeignTestTally;

#define BUSTER_FOREIGN_DRIVER_TEST_ARGUMENTS 64

typedef enum ForeignDriverTestFixture
{
    FOREIGN_DRIVER_TEST_START,
    FOREIGN_DRIVER_TEST_ENTRY,
    FOREIGN_DRIVER_TEST_DEAD,
    FOREIGN_DRIVER_TEST_CALL,
    FOREIGN_DRIVER_TEST_SCOPED_CALL,
    FOREIGN_DRIVER_TEST_FIRST,
    FOREIGN_DRIVER_TEST_SECOND,
    FOREIGN_DRIVER_TEST_POISON,
    FOREIGN_DRIVER_TEST_UNUSED,
    FOREIGN_DRIVER_TEST_STRINGS,
    FOREIGN_DRIVER_TEST_STRINGS_PC,
    FOREIGN_DRIVER_TEST_MAIN,
    FOREIGN_DRIVER_TEST_OPTION_NAMES,
    FOREIGN_DRIVER_TEST_ABSOLUTE,
    FOREIGN_DRIVER_TEST_IFUNC,
    FOREIGN_DRIVER_TEST_IFUNC_INERT,
    FOREIGN_DRIVER_TEST_IFUNC_INERT_DYNAMIC,
    FOREIGN_DRIVER_TEST_IFUNC_APPLIED,
    FOREIGN_DRIVER_TEST_IFUNC_PIE_APPLIED,
    FOREIGN_DRIVER_TEST_IFUNC_MAIN,
    FOREIGN_DRIVER_TEST_INERT_START,
    FOREIGN_DRIVER_TEST_INERT_START_PIE,
    FOREIGN_DRIVER_TEST_OWN_LIBC_START,
    FOREIGN_DRIVER_TEST_OWN_RELOCATOR,
    FOREIGN_DRIVER_TEST_LTO,
    FOREIGN_DRIVER_TEST_LTO_LLVM,
    FOREIGN_DRIVER_TEST_LTO_FUNCTION,
    FOREIGN_DRIVER_TEST_LTO_CALL,
    FOREIGN_DRIVER_TEST_LTO_FAT,
    FOREIGN_DRIVER_TEST_LTO_FAT_FUNCTION,
    FOREIGN_DRIVER_TEST_SCRIPT_SORT,
    FOREIGN_DRIVER_TEST_COVFUN,
    FOREIGN_DRIVER_TEST_SCRIPT_CONST,
    FOREIGN_DRIVER_TEST_SCRIPT_EXT,
    FOREIGN_DRIVER_TEST_SCRIPT_EXPORTS,
    FOREIGN_DRIVER_TEST_TAB_BEGIN,
    FOREIGN_DRIVER_TEST_TAB_MID,
    FOREIGN_DRIVER_TEST_TAB_END,
    FOREIGN_DRIVER_TEST_TAB_MAIN,
    FOREIGN_DRIVER_TEST_DOT_TAB_BEGIN,
    FOREIGN_DRIVER_TEST_DOT_TAB_MID,
    FOREIGN_DRIVER_TEST_DOT_TAB_END,
    FOREIGN_DRIVER_TEST_DATA_A,
    FOREIGN_DRIVER_TEST_DATA_B,
    FOREIGN_DRIVER_TEST_DATA_MAIN,
    FOREIGN_DRIVER_TEST_PROPERTY_CET,
    FOREIGN_DRIVER_TEST_BIGALIGN,
    FOREIGN_DRIVER_TEST_SYMVER_DEF,
    FOREIGN_DRIVER_TEST_SYMVER_LONG,
    FOREIGN_DRIVER_TEST_AWX,
    FOREIGN_DRIVER_TEST_AT_LMA,
    FOREIGN_DRIVER_TEST_NOTE,
    FOREIGN_DRIVER_TEST_PREINIT,
    FOREIGN_DRIVER_TEST_DEFSYM_MAIN,
    FOREIGN_DRIVER_TEST_DEFSYM_LIB,
    FOREIGN_DRIVER_TEST_TLSDEF,
    FOREIGN_DRIVER_TEST_TLSREF_PLAIN,
    FOREIGN_DRIVER_TEST_PLAINDEF,
    FOREIGN_DRIVER_TEST_TLSREF,
    FOREIGN_DRIVER_TEST_COMDAT_ONE,
    FOREIGN_DRIVER_TEST_COMDAT_TWO,
    FOREIGN_DRIVER_TEST_TEXTREL,
    FOREIGN_DRIVER_TEST_IFUNC_LIB,
    FOREIGN_DRIVER_TEST_IFUNC_LIB_MAIN,
    FOREIGN_DRIVER_TEST_WARNING,
    FOREIGN_DRIVER_TEST_WARNING_CALLER,
    FOREIGN_DRIVER_TEST_EXECSTACK,
    FOREIGN_DRIVER_TEST_EXECSTACK_PLAIN,
    FOREIGN_DRIVER_TEST_WRAP_MAIN,
    FOREIGN_DRIVER_TEST_WRAP_LIB,
    FOREIGN_DRIVER_TEST_GROUP_PLAIN_A,
    FOREIGN_DRIVER_TEST_GROUP_PLAIN_B,
    FOREIGN_DRIVER_TEST_GROUP_CHECK,
    FOREIGN_DRIVER_TEST_GROUP_GC,
    FOREIGN_DRIVER_TEST_CTORS,
    FOREIGN_DRIVER_TEST_INIT_PRIORITIES,
    FOREIGN_DRIVER_TEST_SMALLRELOC,
    FOREIGN_DRIVER_TEST_SMALLRELOC_END,
    FOREIGN_DRIVER_TEST_SMALLRELOC_OVERFLOW,
    FOREIGN_DRIVER_TEST_SMALLRELOC_MOVABLE,
    FOREIGN_DRIVER_TEST_ABI_TAG,
    FOREIGN_DRIVER_TEST_NOTEPKG,
    FOREIGN_DRIVER_TEST_NOTES_START,
    FOREIGN_DRIVER_TEST_NOTES_WORDS,
    FOREIGN_DRIVER_TEST_NOTES_ALIGNED,
    FOREIGN_DRIVER_TEST_NOTES_PROPERTY,
    FOREIGN_DRIVER_TEST_EMPTY_ORPHAN,
    FOREIGN_DRIVER_TEST_SCRIPT_UNWIND,
    FOREIGN_DRIVER_TEST_FIXTURES,
} ForeignDriverTestFixture;

typedef struct ForeignDriverTestSource ForeignDriverTestSource;
struct ForeignDriverTestSource
{
    const char* name;
    const char* text;
};

typedef struct ForeignDriverTestFiles ForeignDriverTestFiles;
struct ForeignDriverTestFiles
{
    ForeignTestPath objects[FOREIGN_DRIVER_TEST_FIXTURES];
    char* first;
    char* second;
    char* poison;
    char* entry;
    char* alternate;
    char* options;
    char* choice;
    ForeignTestPath needed;
    ForeignTestPath unused;
    ForeignTestPath choice_library;
    // Two libraries by one soname, libfdriver_clash.so, each in a directory of its own (#4194): the first exports
    // driver_unused, the second driver_pick.
    ForeignTestPath clash[2];
    // An object of _start and twice BUSTER_FOREIGN_DRIVER_LANE_BYTES of data, whose bytes pay for lanes by default (#594).
    ForeignTestPath large;
};

bool foreign_driver_test_same(String8 left, String8 right);

int foreign_driver_test_run(const char* directory, const char* executable, const char* output, const char* errors, Arena* arena);

String8 foreign_driver_test_invoke(ForeignTestTally* tally, const char* directory, const char* name, const char* output_option, char* const* inputs, uint32_t count, bool success, int exit_status, Arena* arena);

bool foreign_driver_test_contains(String8 text, const char* needle);

String8 foreign_driver_test_diagnostic(ForeignTestTally* tally, const char* directory, const char* name, char* const* inputs, uint32_t count, Arena* arena);

Elf64_Sym foreign_driver_test_symbol(String8 bytes, const char* name);

bool foreign_driver_test_compile_c(ForeignTestTally* tally, const char* what, const char* source, const char* object, const char* text,
                                          const char* const* flags, uint32_t flag_count);

bool foreign_driver_test_link_shared(ForeignTestTally* tally, const char* directory, const char* name, const char* library, char* const* inputs,
                                            uint32_t input_count);

void foreign_driver_test_exports(String8 bytes, const char* const* names, uint32_t count, bool sizes, char* text, uint64_t capacity);

bool foreign_driver_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system);
