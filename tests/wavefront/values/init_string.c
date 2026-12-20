// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Short string initializer slice of #5578: brace-enclosed string initializers for file-scope, static-local and
// automatic character arrays (declared and unsized, C17 6.7.9p14), compound literals of unknown array size, and the
// address of a string literal in a static initializer. init_string_main.c prints every value.

#include <stddef.h>

struct IsRec
{
    char name[8];
    unsigned char tail;
};

static char is_s1[] = { "abc" };
static char is_s2[8] = { "de" };
static char is_gcomma[] = { "q", };
static char is_gcut[3] = { "xyz" };
static const char* is_glit = (const char[]){"lit"};
static char (*is_gpstr)[4] = &"abc";
static char is_gnest[2][6] = { {"ab"}, {"cde"} };
static struct IsRec is_grec = { {"mn"}, 9 };
static const char is_gwide[] = { "w\u00e9" };

const char* is_global_s1(void) { return is_s1; }
size_t is_global_s1_size(void) { return sizeof is_s1; }
const char* is_global_s2(void) { return is_s2; }
const char* is_global_comma(void) { return is_gcomma; }
const char* is_global_cut(void) { return is_gcut; }
const char* is_global_lit(void) { return is_glit; }
char is_global_pstr1(void) { return (*is_gpstr)[1]; }
const char* is_global_nest(int i) { return is_gnest[i]; }
const char* is_global_rec(void) { return is_grec.name; }
int is_global_rec_tail(void) { return is_grec.tail; }
int is_global_wide1(void) { return (unsigned char)is_gwide[1]; }

const char* is_auto(void)
{
    char t[] = {"xyz"};
    char t2[8] = {"de"};
    char t3[] = {"p", };
    char* q = (char[]){"hello"};
    char (*pstr)[4] = &"abc";
    static char s1[] = {"stat"};
    static char s2[8] = {"st2"};
    static char (*spstr)[4] = &"abc";
    if (sizeof t != 4 || t[3] != 0 || t[0] != 'x' || t[2] != 'z')
    {
        return "bad-auto";
    }
    if (sizeof t2 != 8 || t2[0] != 'd' || t2[1] != 'e' || t2[2] != 0)
    {
        return "bad-auto2";
    }
    if (sizeof t3 != 2 || t3[0] != 'p' || t3[1] != 0)
    {
        return "bad-auto3";
    }
    if (sizeof((char[]){"hello"}) != 6 || q[0] != 'h' || q[4] != 'o' || q[5] != 0)
    {
        return "bad-lit";
    }
    if ((*pstr)[1] != 'b' || (*spstr)[1] != 'b')
    {
        return "bad-pstr";
    }
    if (s1[0] != 's' || s1[4] != 't' || s1[5] != 0 || sizeof s1 != 6)
    {
        return "bad-static1";
    }
    if (s2[0] != 's' || s2[2] != '2' || s2[3] != 0 || sizeof s2 != 8)
    {
        return "bad-static2";
    }
    return "ok";
}
