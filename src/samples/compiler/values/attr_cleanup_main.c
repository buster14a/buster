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

struct ac_ld
{
    long double x;
};

struct ac_f128
{
    __float128 x;
};

struct ac_is
{
    long a;
    double b;
};

struct ac_si
{
    double a;
    long b;
};

struct ac_pi
{
    int : 32;
    int : 32;
    long a;
};

struct ac_ps
{
    int : 32;
    int : 32;
    double d;
};

struct ac_big_ldc
{
    long double _Complex z;
};

struct ac_empty
{
};

typedef int AcV4 __attribute__((vector_size(4)));
typedef int AcV8i __attribute__((vector_size(8)));
typedef double AcV8d __attribute__((vector_size(8)));
typedef int AcV16 __attribute__((vector_size(16)));

void ac_clobber_regs(int* p)
{
    (void)p;
    __asm__ volatile(
        "movabs $0xdeadbeefcafebabe, %%rax\n\t"
        "movabs $0x1122334455667788, %%rcx\n\t"
        "movabs $0x99aabbccddeeff00, %%rdx\n\t"
        "movabs $0x123456789abcdef0, %%rsi\n\t"
        "movabs $0x0fedcba987654321, %%rdi\n\t"
        "movabs $0xaaaaaaaaaaaaaaaa, %%r8\n\t"
        "movabs $0xbbbbbbbbbbbbbbbb, %%r9\n\t"
        "movabs $0xcccccccccccccccc, %%r10\n\t"
        "movabs $0xdddddddddddddddd, %%r11\n\t"
        "pcmpeqd %%xmm0, %%xmm0\n\t"
        "pcmpeqd %%xmm1, %%xmm1\n\t"
        "fldpi\n\t"
        "fldl2e\n\t"
        "fstp %%st(0)\n\t"
        "fstp %%st(0)\n\t"
        :
        :
        : "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "st", "st(1)", "memory", "cc");
}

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
long double _Complex ac_ret_ldc_rec(int n);
long double _Complex ac_ret_ldc_br(int n);
long double ac_ret_ld_rec(int n);
struct ac_ld ac_ret_sld(int n);
__float128 ac_ret_f128_rec(int n);
struct ac_f128 ac_ret_sf128(int n);
float _Complex ac_ret_fc(int n);
double _Complex ac_ret_dc(int n);
struct ac_is ac_ret_is(int n);
struct ac_si ac_ret_si(int n);
struct ac_pi ac_ret_pi(int n);
struct ac_ps ac_ret_ps(int n);
struct ac_big_ldc ac_ret_big_ldc(int n);
struct ac_empty ac_ret_empty(int n);
AcV4 ac_ret_v4(int n);
AcV8i ac_ret_v8i(int n);
AcV8d ac_ret_v8d(int n);
AcV16 ac_ret_v16(int n);
int ac_check_v32(int n);
int ac_check_v64(int n);
int ac_ret_var_cleanup(int n);
int ac_for_init(int n);
int ac_for_leading_attr(int n);
int ac_for_exit(int mode);
int ac_for_nested_se(int mode);
int ac_se_values(int n);
int ac_se_jumps(int mode);
int ac_computed_goto(int k);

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
    const long double _Complex ldc1 = ac_ret_ldc_rec(3);
    dump("ldc_rec", (long)(__real__ ldc1 * 100) * 10000 + (long)(__imag__ ldc1 * 100));
    const long double _Complex ldc2 = ac_ret_ldc_br(4);
    dump("ldc_br1", (long)(__real__ ldc2 * 100) * 10000 + (long)(__imag__ ldc2 * 100));
    const long double _Complex ldc3 = ac_ret_ldc_br(0);
    dump("ldc_br0", (long)(__real__ ldc3 * 100) * 10000 + (long)(__imag__ ldc3 * 100));
    const long double ldr = ac_ret_ld_rec(3);
    dump("ld_rec", (long)(ldr * 1000));
    const struct ac_ld sld = ac_ret_sld(5);
    dump("sld", (long)(sld.x * 100));
    const __float128 f128 = ac_ret_f128_rec(3);
    dump("f128_rec", (long)((double)f128 * 100));
    const struct ac_f128 sf128 = ac_ret_sf128(4);
    dump("sf128", (long)((double)sf128.x * 100));
    const float _Complex fc = ac_ret_fc(2);
    dump("fc", (long)(__real__ fc * 10) * 1000 + (long)(__imag__ fc * 10));
    const double _Complex dc = ac_ret_dc(2);
    dump("dc", (long)(__real__ dc * 100) * 10000 + (long)(__imag__ dc * 100));
    const struct ac_is isv = ac_ret_is(3);
    dump("is", isv.a * 100 + (long)(isv.b * 10));
    const struct ac_si siv = ac_ret_si(3);
    dump("si", (long)(siv.a * 100) * 100 + siv.b);
    const struct ac_pi piv = ac_ret_pi(3);
    dump("pi", piv.a);
    const struct ac_ps psv = ac_ret_ps(3);
    dump("ps", (long)(psv.d * 100));
    const struct ac_big_ldc bldc = ac_ret_big_ldc(2);
    dump("big_ldc", (long)(__real__ bldc.z * 10) * 1000 + (long)(__imag__ bldc.z * 10));
    const struct ac_empty em = ac_ret_empty(7);
    (void)em;
    dump("empty", 1);
    const AcV4 v4 = ac_ret_v4(3);
    dump("v4", v4[0]);
    const AcV8i v8i = ac_ret_v8i(3);
    dump("v8i", v8i[0] * 100 + v8i[1]);
    const AcV8d v8d = ac_ret_v8d(3);
    dump("v8d", (long)(v8d[0] * 10));
    const AcV16 v16 = ac_ret_v16(3);
    dump("v16", v16[0] + v16[1] * 10 + v16[2] * 100 + v16[3] * 1000);
    dump("v32", ac_check_v32(3));
    dump("v64", ac_check_v64(3));
    dump("var_cleanup", ac_ret_var_cleanup(4));
    dump("for_init0", ac_for_init(0));
    dump("for_init3", ac_for_init(3));
    dump("for_lead", ac_for_leading_attr(3));
    dump("for_exit0", ac_for_exit(0));
    dump("for_exit1", ac_for_exit(1));
    dump("for_exit2", ac_for_exit(2));
    dump("for_se0", ac_for_nested_se(0));
    dump("for_se1", ac_for_nested_se(1));
    dump("for_se2", ac_for_nested_se(2));
    dump("for_se3", ac_for_nested_se(3));
    dump("se_values", ac_se_values(3));
    dump("se_jumps0", ac_se_jumps(0));
    dump("se_jumps1", ac_se_jumps(1));
    dump("se_jumps2", ac_se_jumps(2));
    dump("se_jumps3", ac_se_jumps(3));
    dump("cgoto0", ac_computed_goto(0));
    dump("cgoto1", ac_computed_goto(1));
    return 0;
}
