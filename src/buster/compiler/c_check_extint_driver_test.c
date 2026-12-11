// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The deprecated `_ExtInt` type specifier (#4882) through the real driver against Clang:
// tests/driver/extint/diagnostics sources, each in the catalog's standards and warning policy, by the shared
// default-warning harness (both readers, one and three lanes, -Werror and -w, -fsyntax-only and -c, the last by the
// tape path first and the full pipeline alone after it leaves the unit). `_BitInt` itself stays quiet in them.

static void check_test_driver_extint(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_driver_warning_suite(test, clang, executable, directory, "driver/extint/diagnostics", false);
}
