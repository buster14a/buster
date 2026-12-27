// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Included twice by splice_comment.c: the guard's directives stand behind and before spliced comment ends.

#ifndef SPLICE_COMMENT_H /* a *\
/
#define \
SPLICE_COMMENT_H
int sc_header_first = 1; /* b *\
/ int sc_header_second = 2;
#pragma pack(push, \
1)
struct sc_header_packed
{
    char a;
    int b;
};
#pragma pack(\
pop)
#else /* c *\
/
int sc_header_again = 3; /* d *\
\
/
#endif /* e *\
/
