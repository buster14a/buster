/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
   Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md. */ #undef HL_HEADER
// Included three times by hash_line.c, with no guard. The directive above is on the header's first logical line: a check
// that went on from a place in the including file would not find a line's end before it (#5912).
/* c */ #define HL_HEADER 21
/* int */ int /* c */ hl_header_(HL_COUNT) /* # */ = HL_HEADER + D(a /* c */ #) + HL_COUNT; /* two
  lines */
/* c */ #undef HL_HEADER
\
/* c */ #define HL_HEADER 22 /* the last
  comment */
