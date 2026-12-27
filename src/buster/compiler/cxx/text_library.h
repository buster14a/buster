// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#pragma once
// Where the C++ library's headers are (#6428). compiler/cxx/text_macros.c includes it for the driver, with an empty root, and
// wf_cxx_check's self-test with trees that it makes, so that every layout is tested on any distribution.

#include <buster/base.h>
#include <string.h>
#include <unistd.h>

#define BUSTER_CXX_LIBRARY_BYTES 160u // of a path with its root and the header that is looked for

typedef struct CxxLibraryDirs CxxLibraryDirs;
struct CxxLibraryDirs
{
    char text[3][BUSTER_CXX_LIBRARY_BYTES]; // the library's, its target's and the old names', in search order
};

// Writes the COUNT parts to OUT. False, and an empty text, where they don't fit.
static bool cxx_library_path(char out[BUSTER_CXX_LIBRARY_BYTES], const char* const* parts, uint32_t count)
{
    size_t used = 0u;
    bool ok = true;
    for (uint32_t i = 0u; i < count && ok; i += 1u)
    {
        const size_t length = strlen(parts[i]);
        ok = used + length < BUSTER_CXX_LIBRARY_BYTES;
        if (ok)
        {
            memcpy(out + used, parts[i], length);
            used += length;
        }
    }
    out[ok ? used : 0u] = '\0';
    return ok;
}

// libstdc++'s directories under ROOT: those of the highest GCC from 30 to 5 that has its headers, as clang picks it. The target's own
// directory is where Debian and Ubuntu have it, or inside the library's, as GCC installs it and Arch keeps it; where a version has both, the
// first is taken. A version counts only with a header in each: `vector`, and the target's `bits/c++config.h`, which every header
// of the library includes. So directories that a removed or half-installed GCC left are passed over.
static bool cxx_library_find(const char* root, CxxLibraryDirs* dirs)
{
    bool found = false;
    for (uint32_t choice = 0u; choice < 2u * 26u && !found; choice += 1u)
    {
        const uint32_t version = 30u - choice / 2u;
        const char tens[2] = { version >= 10u ? (char)('0' + version / 10u) : '\0', '\0' };
        const char ones[2] = { (char)('0' + version % 10u), '\0' };
        const bool inside = (choice & 1u) != 0u;
        const char* const library[] = { root, "/usr/include/c++/", tens, ones, "/vector" };
        const char* const target[] = { root, inside ? "/usr/include/c++/" : "/usr/include/x86_64-linux-gnu/c++/", tens, ones, inside ? "/x86_64-pc-linux-gnu" : "", "/bits/c++config.h" };
        const char* const backward[] = { root, "/usr/include/c++/", tens, ones, "/backward" };
        char probe[BUSTER_CXX_LIBRARY_BYTES];
        found = cxx_library_path(probe, library, 5u) && access(probe, R_OK) == 0 && cxx_library_path(probe, target, 6u) && access(probe, R_OK) == 0;
        found = found && cxx_library_path(dirs->text[0], library, 4u) && cxx_library_path(dirs->text[1], target, 5u) && cxx_library_path(dirs->text[2], backward, 5u);
    }
    return found;
}
