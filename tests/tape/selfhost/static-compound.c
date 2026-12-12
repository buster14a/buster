// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: a static initializer's elements written as compound literals of their own type, in parentheses or not, as
// c_check_program_vector_convert.c's tables of BUSTER_CHECK_VECTOR_FORMS are (GNU's constants): beside braced elements
// and designated members, of a record with an array member, partly listed (the rest zero), in function-scope and
// file-scope tables, and a static object's whole initializer. run's value is clang -O0's.

typedef struct Forms
{
    unsigned short forms[3];
} Forms;

typedef struct Pair
{
    int key;
    long value;
    char tag;
} Pair;

#define FORMS(a, b, c) ((Forms){ { a, b, c } })

static const Pair pairs[4] = { (Pair){ 1, 10, 'a' }, ((Pair){ .key = 2, .value = 20 }), { 3, 30, 'c' }, ((((Pair){ .key = 4 }))) };

static long forms_at(int signed_side, int e, int k)
{
    static const Forms signed_max[4] = { FORMS(11, 12, 13), FORMS(21, 22, 23), FORMS(31, 32, 33), FORMS(41, 42, 43) };
    static const Forms unsigned_max[4] = { FORMS(51, 52, 53), FORMS(61, 62, 63), { { 71, 72 } }, FORMS(81, 82, 83) };
    static const Forms single = FORMS(91, 92, 93);
    const Forms forms = signed_side ? signed_max[e] : unsigned_max[e];
    return forms.forms[k] + single.forms[(k + e) % 3];
}

long run(long x)
{
    long r = 0;
    for (int e = 0; e < 4; e += 1)
    {
        for (int k = 0; k < 3; k += 1)
        {
            r = r * 3 + forms_at((int)(x + e) & 1, e, k) + forms_at(0, (e + (int)x) & 3, k);
        }
        r = r * 5 + pairs[e].key * 100 + pairs[e].value + pairs[e].tag;
    }
    return (r ^ (long)sizeof(pairs)) * 7 + x;
}
