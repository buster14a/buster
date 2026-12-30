// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <tests/linker/run.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// Its path, for a command's first word. Every build has it beside the tests' program (CMakeLists.txt), and so has a product that is unpacked somewhere else.
char* foreign_linker(void)
{
    static const char name[] = "buster-ld";
    static char path[PATH_MAX + sizeof(name)];
    if (path[0] == 0)
    {
        const ssize_t length = readlink("/proc/self/exe", path, PATH_MAX);
        path[length > 0 ? length : 0] = 0;
        char* const slash = strrchr(path, '/');
        memcpy(slash != NULL ? slash + 1 : path, name, sizeof(name));
    }
    return path;
}
