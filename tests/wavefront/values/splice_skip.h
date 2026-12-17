// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Included twice by splice_skip.c (#5293). The `#endif` that closes SPLICE_SKIP_H is the one after
// SPLICE_SKIP_A's line, so the text after it runs on each include and SPLICE_SKIP_SEEN reads 2. The `#if 1` and
// the last `#endif` continue the #define lines before them: a scan that took them for directives would find a
// complete include guard and skip the second include, leaving SPLICE_SKIP_SEEN at 1.
#ifndef SPLICE_SKIP_H
#define SPLICE_SKIP_H
#define SPLICE_SKIP_A 1 \
#if 1
#endif
#ifdef SPLICE_SKIP_ONCE
#undef SPLICE_SKIP_SEEN
#define SPLICE_SKIP_SEEN 2
#endif
#define SPLICE_SKIP_ONCE
#define SPLICE_SKIP_B 2 \
#endif
