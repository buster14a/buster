// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Splices that cut digraphs (#5937): `<:` `:>` `<%` `%>` `%:` and `%:%:` are one token each once phase 2 has deleted the
// backslash-newline (C17 5.1.1.2, 6.4.6). As brackets and braces, as a directive's `#` in active and skipped groups, and in
// macro bodies and arguments, where `#` spells them as written. splice_digraph_main.c prints every object. The values suite
// also builds a CRLF copy and one with blanks behind the backslashes, at every tile target from 16 to 80.

int sd_brackets<\
:3:\
>;
int sd_list<\
: :\
> = <\
% 4, 5, 6 %\
\
>;
int sd_function(void) <\
%
    return 7 %\
 4 < 5 ? 8:\
9; %\
>
int sd_not_digraphs = 7 %\
 4 + (3 <\
 5) + (1 ?\
 2:\
 3);

%\
:define SD_ACTIVE 5
 %\
\
: define SD_INDENTED 6
int sd_directives = SD_ACTIVE + SD_INDENTED;
#if 0
int bad;
%\
:if 1
int bad;
%\
:else
int bad;
%\
: endif
%\
:el\
if 1
int sd_skipped = 1;
%\
:endif
#if 0
#else
int sd_after = __LINE__;
#endif

#define T(x) #x
#define SD_PASTE(a, b) a %:\
%: b
#define SD_PASTE_CUT(a, b) a %\
:%\
: b
#define SD_SPELL(x) %\
:x
const char sd_open[] = T(<\
:);
const char sd_all[] = T(<\
: :\
> <\
% %\
>);
const char sd_apart[] = T(< \
: % \
>);
const char sd_spelled[] = SD_SPELL(q);
int SD_PASTE(sd_, pasted) = 10;
int SD_PASTE_CUT(sd_, pasted_cut) = 11;
