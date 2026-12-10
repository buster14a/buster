// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4736: names that begin with `$` (-fdollars-in-identifiers, the default) are quoted in -S's text, where AT&T syntax
// would read a bare one as an immediate: defined and undefined objects, a static one, functions called, their addresses
// taken and reached through the GOT. A `$` inside or at the end of a name stays plain.

int $x = 2;
static int $s = 3;
extern int $e;
int $e = 5;
int a$b = 7;
int f$ = 11;

int $f(int a)
{
    return a + $x + $s;
}

static int $g(int a)
{
    return a * 2;
}

int* $p(void)
{
    return &$x;
}

int (*$q(void))(int)
{
    return $g;
}

int main(void)
{
    return $f(1) + *$p() + $q()(1) + $e + a$b + f$ - 33;
}
