// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Names with a `$` (#6198), which clang and gcc take for a letter: as macros and their parameters, in macro bodies, pasted and
// spelled, in every directive that has a name, short and longer than the vectors that intern them. dollar_names_main.c prints
// every object, and the values suite compares clang's at every tile target from 16 to 80.

#include "dollar_names.h"
#include "dollar_names.h"

#define a$b 3
#define $c 4
#define d$ 5
#define $ 6
#define $$ 7
#define $1 8
#define F$(x) (x + a$b)
#define G(x$y, $z) (x$y * $z)
#define NAME p$q
#define FN(x) x$y
#define SPELL(x) #x
#define XSPELL(x) SPELL(x)
#define PASTE(a, b) a##b
#define long$name_of_more_than_twenty_four_bytes_in_all 77
#define long$name_of_more_than_twenty_four_bytes_in_al2 78
#define name_that_is_longer_than_sixty_four_bytes_so_that_it_crosses_a_vector$1 79
#define name_that_is_longer_than_sixty_four_bytes_so_that_it_crosses_a_vector$2 80
#define only$
#define spl\
it$name 81
#define split$\
name 82

int dn_macros[] = {
    a$b, $c, d$, $, $$, $1, F$(1), G(6, 7), long$name_of_more_than_twenty_four_bytes_in_all, long$name_of_more_than_twenty_four_bytes_in_al2,
    name_that_is_longer_than_sixty_four_bytes_so_that_it_crosses_a_vector$1, name_that_is_longer_than_sixty_four_bytes_so_that_it_crosses_a_vector$2,
    split$name, F$(a$b), PASTE(a, $b), PASTE(a$, b), PASTE(, $c), spl\
it$name, a\
$b,
};
int NAME = 8;
int FN(1) = 9;
int PASTE(z$, w) = 10;
const char* const dn_text[] = {
    SPELL(a$b), XSPELL(a$b), XSPELL(NAME), SPELL($c), SPELL(d$ x), SPELL(a $b), SPELL(a$ b), XSPELL(F$), SPELL(a$b$c d$), XSPELL(PASTE($, z)),
    SPELL(x$L"q"), XSPELL(FN(2)), SPELL(+$+), SPELL(1$), SPELL(a.$b), SPELL($"x"), SPELL('$'$), SPELL("$"),
};

#ifdef a$b
int dn_ifdef = 1;
#endif
#ifdef a
int dn_ifdef = 2;
#endif
#ifndef a$
int dn_ifndef = 1;
#else
int dn_ifndef = 0;
#endif
#if a$b == 3 && defined a$b && defined(d$) && !defined(d) && $c == 4 && $$ > $ && F$(2) == 5
int dn_if = 1;
#else
int dn_if = 0;
#endif
#if (a$b) == 3 && (long$name_of_more_than_twenty_four_bytes_in_all) > 76 && (undefined$name == 0) && !(0 && a$b)
int dn_if_flat = 1;
#else
int dn_if_flat = 0;
#endif
#if 0
#elif a$b + $c == 7
int dn_elif = 1;
#else
int dn_elif = 0;
#endif
#if defined(only$) && !defined(only)
int dn_defined = 1;
#else
int dn_defined = 0;
#endif
#pragma push_macro("$c")
#undef $c
#define $c 40
int dn_pushed = $c;
#pragma pop_macro("$c")
int dn_popped = $c;
#undef a$b
#if defined a$b || a$b
int dn_undef = 1;
#else
int dn_undef = 0;
#endif
#define a$b
#undef a
#ifdef a$b
int dn_undef_other = 1;
#else
int dn_undef_other = 0;
#endif

struct S$
{
    int m$;
    int $m;
} v$ = { 5, 6 };
typedef struct S$ T$;
enum E$
{
    E$a = 11,
    $E,
};
int dn_use(T$* p$)
{
    int $x = p$->m$ * 10 + v$.$m;
    goto l$;
l$:
    return $x + E$a + $E;
}
