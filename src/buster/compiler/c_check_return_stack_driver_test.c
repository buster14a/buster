// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original sources of -Wreturn-stack-address, which warns only when the returned value is itself an address of a local,
// and not a pointer difference, an integer (#4342, c_check_common_warnings.c's check_common_return_stack). Clang supplies
// the external diagnostic oracle. Include after c_check_warning_driver_test.c, whose fixture runner compares complete
// no-caret diagnostics through both kernels and lane requests, under the default, -Werror and -w policies, with
// -fsyntax-only and -c.

static void check_test_driver_return_stack(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_driver_warning_suite(test, clang, executable, directory, "driver/warnings/return-stack", false);
}
