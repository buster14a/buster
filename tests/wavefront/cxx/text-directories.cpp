// std: all
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A directory with a header's name is no match, with a dot in its name or without, and the search goes on (#6217). In
// include-first, which is searched first, every name here is a directory; include-second has two of them as headers.
#include <dotted.h>
#include <plain>
#include "dotted.h"
#include "plain"
#if __has_include(<dotted.h>) && __has_include(<plain>) && __has_include("dotted.h") && __has_include("plain")
int headers_found;
#endif
#if __has_include(<only.h>) || __has_include(<only>) || __has_include("only.h") || __has_include("only") || __has_include("include-first")
int directory_found;
#else
int directory_passed_over;
#endif
