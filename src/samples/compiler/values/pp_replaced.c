// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What an argument's own replacement has settled stays so where the argument is pasted or its line is asked for.
#define JOIN_(x, y) x##y
#define JOIN(x, y) JOIN_(x, y)
#define TEXT_(x) #x
#define TEXT(x) TEXT_(x)

// The name of a macro that comes out of the macro itself, at the end of an operand of `##`: nothing replaces it again.
#define own one own
#define ends(x) x ends
const char pp_replaced_own[] = TEXT(JOIN(own, own) / JOIN(to, own) / JOIN(to, ends(2)) (3) / JOIN(own, ));

// __LINE__ through an argument's macro, in front of an #if that asks for its own line first.
#define LINE __LINE__
#define EACH(m) m(1) + m(2)
#define WITH(x) x * LINE
#line 100
const int pp_replaced_lines[] = { EACH(WITH),
    EACH(WITH) };


#if LINE != 104
#error "the line of an #if"
#endif
