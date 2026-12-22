// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// splice_escape.c includes this twice: a guarded group whose string and character constant close at a quote that a
// splice separates from its backslash (#5775), then a group outside the guard that only the second inclusion takes.
#ifndef SPLICE_ESCAPE_H
#define SPLICE_ESCAPE_H
static const char se_h_str[] = "p\\
"q";
enum { se_h_first = '\\
'' };
#endif
#ifdef SE_TWICE /* " ' */
enum { se_h_second = 1000 };
#endif
