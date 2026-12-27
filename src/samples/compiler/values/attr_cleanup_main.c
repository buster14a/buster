// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

struct ac_big
{
    long a, b, c;
};

struct ac_dd
{
    double x, y;
};

extern int ac_trace[256];
extern int ac_ntrace;
int ac_loop(int n);
int ac_nested(int n);
int ac_gotos(int n);
int ac_goto_back_past(int n);
int ac_goto_before_decl(int n);
struct ac_big ac_ret_big(void);
struct ac_dd ac_ret_dd(void);
long double ac_ret_ld(void);
double ac_ret_d(void);
__int128 ac_ret_i128(void);
int ac_switch(int k);
int ac_do_while(void);
int ac_spellings(void);
void ac_void(int n);
int ac_if_else(int n);
int ac_while(int n);
int ac_fall_off(int* out);

static void dump(const char* what, long v)
{
    printf("%s=%ld:", what, v);
    for (int i = 0; i < ac_ntrace; i++)
    {
        printf(" %d", ac_trace[i]);
    }
    printf("\n");
    ac_ntrace = 0;
}

int main(void)
{
    dump("loop", ac_loop(5));
    dump("nested0", ac_nested(0));
    dump("nested1", ac_nested(1));
    dump("nested2", ac_nested(2));
    dump("gotos0", ac_gotos(0));
    dump("gotos1", ac_gotos(1));
    dump("goto_back", ac_goto_back_past(3));
    dump("goto_before_decl", ac_goto_before_decl(3));
    const struct ac_big b = ac_ret_big();
    dump("big", b.a + b.b * 10 + b.c * 100);
    const struct ac_dd d = ac_ret_dd();
    dump("dd", (long)(d.x * 10 + d.y * 100));
    const long double ld = ac_ret_ld();
    dump("ld", (long)(ld * 100));
    const double dv = ac_ret_d();
    dump("d", (long)(dv * 10));
    const __int128 w = ac_ret_i128();
    dump("i128", (long)(w >> 64) * 10 + (long)w);
    dump("switch1", ac_switch(1));
    dump("switch2", ac_switch(2));
    dump("do_while", ac_do_while());
    dump("spellings", ac_spellings());
    ac_void(0);
    dump("void0", 0);
    ac_void(1);
    dump("void1", 1);
    dump("if1", ac_if_else(1));
    dump("if0", ac_if_else(0));
    dump("while", ac_while(3));
    int o = 0;
    dump("fall_off", ac_fall_off(&o) + o);
    return 0;
}
