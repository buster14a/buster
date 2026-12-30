// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The callee side of the narrow call-boundary fixture (#5557, #5669). Each function widens a _Bool, char or short
// parameter, or returns one computed in a wider type, so that an optimizing build shows what the other side of the
// call left in the rest of the register or stack slot: clang trusts its caller's 32-bit extension of an argument, and
// both clang and gcc leave the bits of a result above its type as they fell. nc_apply_args() and nc_apply_rets() call
// back through pointers, so this file is a caller too. The values suite builds it with wavefront, clang and gcc.

#include <stdarg.h>
#include "narrow_call.h"

static long nc_state;

void nc_set_state(long v)
{
    nc_state = v;
}

long nc_get_state(void)
{
    return nc_state;
}

void nc_store_u8(unsigned char v)
{
    nc_state = v;
}

void nc_store_s16(short v)
{
    nc_state = v;
}

void nc_store_b(_Bool v)
{
    nc_state = v;
}

int nc_arg_u8(unsigned char v)
{
    return v;
}

int nc_arg_s8(signed char v)
{
    return v;
}

int nc_arg_c(char v)
{
    return v;
}

int nc_arg_u16(unsigned short v)
{
    return v;
}

int nc_arg_s16(short v)
{
    return v;
}

int nc_arg_b(_Bool v)
{
    return v;
}

long nc_argl_u8(unsigned char v)
{
    return v;
}

long nc_argl_s8(signed char v)
{
    return v;
}

long nc_argl_c(char v)
{
    return v;
}

long nc_argl_u16(unsigned short v)
{
    return v;
}

long nc_argl_s16(short v)
{
    return v;
}

long nc_argl_b(_Bool v)
{
    return v;
}

unsigned long nc_argul_s8(signed char v)
{
    return (unsigned long)v;
}

unsigned long nc_argul_s16(short v)
{
    return (unsigned long)v;
}

double nc_argd_u8(unsigned char v)
{
    return v;
}

double nc_argd_s16(short v)
{
    return v;
}

static const unsigned char nc_table[256] = {
    [0] = 3, [1] = 5, [0x34] = 7, [0x35] = 9, [0x56] = 11, [0x78] = 13, [0x7f] = 17, [0x80] = 19, [0xac] = 21, [0xfe] = 23, [0xff] = 29,
};

int nc_tab_u8(unsigned char v)
{
    return nc_table[v];
}

int nc_tab_s8(signed char v)
{
    return (nc_table + 128)[v];
}

int nc_tab_b(_Bool v)
{
    static const int t[2] = { 41, 43 };
    return t[v];
}

int nc_cmp_u8(unsigned char v, int w)
{
    return (v == w) + 2 * (v < w) + 4 * (v > 200);
}

int nc_cmp_s16(short v, int w)
{
    return (v == w) + 2 * (v < w) + 4 * (v < 0);
}

int nc_sw_u8(unsigned char v)
{
    int r;
    switch (v)
    {
        case 0: r = 100; break;
        case 0x34: r = 101; break;
        case 0x80: r = 102; break;
        case 0xff: r = 103; break;
        default: r = 104; break;
    }
    return r;
}

long nc_mix6(unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f)
{
    return a + 3L * b + 5L * c + 7L * d + 11L * e + 13L * f;
}

long nc_mix6_rev(char f, _Bool e, short d, unsigned short c, signed char b, unsigned char a)
{
    return a + 3L * b + 5L * c + 7L * d + 11L * e + 13L * f;
}

long nc_mix5(unsigned char a, signed char b, unsigned short c, short d, char f)
{
    return a + 3L * b + 5L * c + 7L * d + 13L * f;
}

long nc_stack5(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, char f)
{
    return r1 + r2 + r3 + r4 + r5 + r6 + a + 3L * b + 5L * c + 7L * d + 13L * f;
}

double nc_fp_mix(double x, unsigned char a, float y, short b, _Bool c, double z, signed char d)
{
    return x + a + 2.0 * y + 3.0 * b + 5.0 * c + z + 7.0 * d;
}

long nc_stack(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f)
{
    return r1 + r2 + r3 + r4 + r5 + r6 + a + 3L * b + 5L * c + 7L * d + 11L * e + 13L * f;
}

long nc_stack_fp(double x1, double x2, double x3, double x4, double x5, double x6, double x7, double x8, double x9,
                 long r1, long r2, long r3, long r4, long r5, long r6, short a, float y, unsigned char b, _Bool c, signed char d)
{
    const double fp = x1 + x2 + x3 + x4 + x5 + x6 + x7 + x8 + x9 + y;
    return (long)fp + r1 + r2 + r3 + r4 + r5 + r6 + 3L * a + 5L * b + 7L * c + 11L * d;
}

long nc_pair(NcPair p, unsigned char a, short b, _Bool c)
{
    return p.a - p.b + a + 3L * b + 5L * c;
}

long nc_small(NcSmall s, signed char a, unsigned short b)
{
    return s.a + 3L * s.b + 5L * s.c + 7L * a + 11L * b;
}

long nc_ptr(const long* p, unsigned char idx, short bias)
{
    return p[idx & 3] + idx + bias;
}

long nc_var(unsigned char a, short b, _Bool c, int n, ...)
{
    va_list ap;
    long sum = a + 3L * b + 5L * c;
    va_start(ap, n);
    for (int k = 0; k < n; k += 1)
    {
        sum += va_arg(ap, int);
    }
    va_end(ap);
    return sum;
}

long nc_var1(signed char a, ...)
{
    va_list ap;
    long sum = a;
    va_start(ap, a);
    sum += va_arg(ap, long);
    sum += (long)va_arg(ap, double);
    va_end(ap);
    return sum;
}

long nc_one_long(long a, unsigned char b)
{
    return a + b;
}

unsigned char nc_ret_u8(unsigned x)
{
    return x + 17u;
}

signed char nc_ret_s8(int x)
{
    return x + 1;
}

char nc_ret_c(int x)
{
    return x - 3;
}

unsigned short nc_ret_u16(unsigned x)
{
    return x + 0x10001u;
}

short nc_ret_s16(int x)
{
    return x - 2;
}

_Bool nc_ret_b(unsigned x)
{
    return x & 1u;
}

_Bool nc_ret_b_any(long x)
{
    return x;
}

_Bool nc_ret_b_dbl(double x)
{
    return x;
}

_Bool nc_ret_b_ptr(const void* p)
{
    return p;
}

unsigned char nc_ret_u8_long(long x)
{
    return x;
}

signed char nc_ret_s8_long(long x)
{
    return x;
}

unsigned short nc_ret_u16_long(long x)
{
    return x;
}

short nc_ret_s16_long(long x)
{
    return x;
}

short nc_ret_s16_dbl(double x)
{
    return x;
}

unsigned char nc_ret_u8_dbl(double x)
{
    return x;
}

unsigned char nc_ret_u8_many(long r1, long r2, long r3, long r4, long r5, long r6, long s1, unsigned char s2)
{
    return r1 + r2 + r3 + r4 + r5 + r6 + s1 + s2;
}

signed char nc_ret_s8_var(int n, ...)
{
    va_list ap;
    int sum = 0;
    va_start(ap, n);
    for (int k = 0; k < n; k += 1)
    {
        sum += va_arg(ap, int);
    }
    va_end(ap);
    return sum;
}

short nc_ret_s16_none(void)
{
    return nc_state;
}

unsigned char nc_ret_u8_pair(NcPair p)
{
    return p.a + p.b;
}

_Bool nc_ret_b_narrow(unsigned char a, short b)
{
    return a + b;
}

unsigned char nc_ret_u8_pass(unsigned char v)
{
    return v;
}

short nc_ret_s16_pass(short v)
{
    return v;
}

_Bool nc_ret_b_pass(_Bool v)
{
    return v;
}

unsigned char nc_kr_ret_u8(x)
unsigned x;
{
    return x + 17u;
}

short nc_kr_ret_s16(x)
int x;
{
    return x - 2;
}

_Bool nc_kr_ret_b(x)
long x;
{
    return x;
}

// Old-style parameters arrive promoted to int and are converted on entry.
int nc_kr_arg(c, s, b)
unsigned char c;
short s;
_Bool b;
{
    return c + 3 * s + 100000 * b;
}

signed char nc_dl_ret_s8(int x)
{
    return x + 2;
}

signed char nc_dl_ret_s8b(int x)
{
    return x - 2;
}

int nc_dl_arg_u16(unsigned short v)
{
    return v;
}

int nc_dl_arg_b(_Bool v)
{
    return v;
}

const unsigned short nc_q_ret_u16(unsigned x)
{
    return x + 0x20002u;
}

uint8_t nc_std_u8(int8_t a, uint16_t b, bool c)
{
    return a + b + c + 0x100;
}

int16_t nc_std_s16(uint8_t a, int16_t b)
{
    return a * 0x101 + b;
}

bool nc_std_b(uint8_t a, int8_t b)
{
    return a + b;
}

unsigned char* nc_ptr_ret(unsigned char* p, unsigned char off)
{
    return p + off;
}

short nc_blk_ret_s16(int x)
{
    return x - 4;
}

// Declared only at block scope in narrow_call_caller.c.
int nc_blk_arg_s8(signed char v);
int nc_blk_arg_u16(unsigned short v);
int nc_blk_arg_s16(short v);
long nc_blk_mix(unsigned char a, short b, _Bool c, long d, double e);

int nc_blk_arg_s8(signed char v)
{
    return v;
}

int nc_blk_arg_u16(unsigned short v)
{
    return v;
}

int nc_blk_arg_s16(short v)
{
    return v;
}

long nc_blk_mix(unsigned char a, short b, _Bool c, long d, double e)
{
    return a + 3L * b + 5L * c + 7L * d + (long)(11.0 * e);
}

static unsigned char nc_ret_u8_alt(unsigned x)
{
    return x * 3u + 0x1f0u;
}

static short nc_ret_s16_alt(int x)
{
    return x * 5 + 0x18000;
}

static const NcOps nc_ops_table = {
    .arg_u8 = nc_arg_u8,
    .arg_s8 = nc_arg_s8,
    .arg_c = nc_arg_c,
    .arg_u16 = nc_arg_u16,
    .arg_s16 = nc_arg_s16,
    .arg_b = nc_arg_b,
    .ret_u8 = nc_ret_u8,
    .ret_s8 = nc_ret_s8,
    .ret_c = nc_ret_c,
    .ret_u16 = nc_ret_u16,
    .ret_s16 = nc_ret_s16,
    .ret_b = nc_ret_b,
    .mix6 = nc_mix6,
    .stack = nc_stack,
};

const NcOps* nc_ops(void)
{
    return &nc_ops_table;
}

NcRetU8 nc_pick_u8(int which)
{
    return which ? nc_ret_u8_alt : nc_ret_u8;
}

NcRetS16 nc_pick_s16(int which)
{
    return which ? nc_ret_s16_alt : nc_ret_s16;
}

// This file as the caller, through pointers the other file supplies: arguments of wider types and results in wider
// contexts.
long nc_apply_args(const NcOps* ops, const NcIn* in)
{
    long sum = 0;
    sum += ops->arg_u8(in->i[0]);
    sum += 3L * ops->arg_s8(in->i[1]);
    sum += 5L * ops->arg_c(in->l[0] + in->i[0]);
    sum += 7L * ops->arg_u16(in->l[0]);
    sum += 11L * ops->arg_s16(in->l[1]);
    sum += 13L * ops->arg_b(in->i[4]);
    sum += 17L * ops->arg_b(in->l[3]);
    sum += 19L * ops->arg_u8(in->u[1] * 3u);
    sum += 23L * ops->arg_s16(0x12348001);
    sum += ops->mix6(in->i[0], in->i[1], in->l[0], in->l[1], in->i[4], in->i[3]);
    sum += ops->stack(1, 2, 3, 4, 5, 6, in->i[0], in->i[1], in->l[0], in->l[1], in->i[6], in->i[3]);
    return sum;
}

long nc_apply_rets(const NcOps* ops, const NcIn* in)
{
    long sum = 0;
    const int u8 = ops->ret_u8(in->u[0]);
    const long s8 = ops->ret_s8(in->i[5]);
    const int c = ops->ret_c(in->i[0]);
    const unsigned long u16 = ops->ret_u16(in->u[0]);
    const long s16 = ops->ret_s16(in->i[7]);
    const int b = ops->ret_b(in->u[1]);
    sum += u8 + 3L * s8 + 5L * c + 7L * (long)u16 + 11L * s16 + 13L * b;
    sum += 17L * (ops->ret_u8(in->u[0]) == 17);
    sum += 19L * (ops->ret_s16(in->i[7]) < 0);
    sum += ops->ret_b(in->u[1]) ? 1000 : 2000;
    sum += nc_table[ops->ret_u8(in->u[2])];
    return sum;
}

// This file as the caller of the other file's functions by name.
long nc_direct_back(const NcIn* in)
{
    long sum = 0;
    const int u8 = nc_back_ret_u8(in->u[0]);
    const long s16 = nc_back_ret_s16(in->i[7]);
    sum += nc_back_arg_u8(in->i[0]);
    sum += 3L * nc_back_arg_s8(in->i[1]);
    sum += 5L * nc_back_arg_c(in->i[3] + 1);
    sum += 7L * nc_back_arg_u16(in->l[0]);
    sum += 11L * nc_back_arg_s16(in->l[1]);
    sum += 13L * nc_back_arg_b(in->i[4]);
    sum += 17L * nc_back_arg_b(in->l[3]);
    sum += 19L * nc_back_arg_u8(0x1234);
    sum += nc_back_mix6(in->i[0], in->i[1], in->l[0], in->l[1], in->i[4], in->i[3]);
    sum += nc_back_stack(1, 2, 3, 4, 5, 6, in->i[0], in->i[1], in->l[0], in->l[1], in->i[6], in->i[3]);
    sum += u8 + 23L * s16;
    sum += 29L * nc_back_ret_s8(in->i[5]) + 31L * nc_back_ret_c(in->i[0]) + 37L * nc_back_ret_u16(in->u[0]) + 41L * nc_back_ret_b(in->u[1]);
    sum += 43L * (nc_back_ret_u8(in->u[0]) == 17) + (nc_back_ret_b(in->u[1]) ? 1000 : 2000);
    sum += nc_table[nc_back_ret_u8(in->u[2])];
    return sum;
}

long nc_packed_args(enum NcPackedU8 a, enum NcPackedS8 b, enum NcPackedU16 c, long r4, long r5, long r6, enum NcPackedU8 s1, enum NcPackedS8 s2)
{
    return a + 3L * b + 5L * c + r4 + r5 + r6 + 7L * s1 + 11L * s2;
}

enum NcPackedU8 nc_packed_ret_u8(unsigned x)
{
    return x + 0x101u;
}

enum NcPackedS8 nc_packed_ret_s8(int x)
{
    return x - 0x181;
}

NcPacked nc_packed_struct(NcPacked v, const NcPacked* from)
{
    v.a += from->a;
    v.b -= from->b;
    v.c += from->c;
    v.after = from->before;
    return v;
}

enum NcPackedU16 nc_packed_ret_u16(unsigned x)
{
    return x + 0x10001u;
}

long nc_packed_direct(const NcIn* in)
{
    const NcPacked one = { 1, NC_PACKED_U8, NC_PACKED_S8, NC_PACKED_U16, 2 };
    const NcPacked two = nc_back_packed_struct(one, &one);
    long sum = nc_back_packed_args((enum NcPackedU8)in->uc, (enum NcPackedS8)in->sc, (enum NcPackedU16)in->us, 1, 2, 3, NC_PACKED_U8, NC_PACKED_S8);
    sum = sum * 3 + nc_back_packed_ret_u8(in->uc) + 1000L * nc_back_packed_ret_s8(in->sc);
    sum = sum * 3 + two.before + 10L * two.a + 10000L * two.b + 10000000L * two.c + two.after;
    return sum;
}
