// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared types and prototypes of the narrow call-boundary fixture (#5557, #5669): narrow_call_callee.c and
// narrow_call_caller.c are each built by wavefront, clang and gcc, and every pairing must print the same values.

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct NcIn NcIn;
struct NcIn
{
    int i[8];
    long l[4];
    unsigned u[4];
    double d[4];
    unsigned char uc;
    signed char sc;
    char c;
    unsigned short us;
    short sh;
    _Bool b;
    unsigned bf3 : 3;
    int sbf5 : 5;
    unsigned char ubf7 : 7;
};

typedef struct NcPair NcPair;
struct NcPair
{
    long a;
    long b;
};

typedef struct NcSmall NcSmall;
struct NcSmall
{
    unsigned char a;
    signed char b;
    short c;
};

typedef int (*NcArgU8)(unsigned char);
typedef int (*NcArgS8)(signed char);
typedef int (*NcArgC)(char);
typedef int (*NcArgU16)(unsigned short);
typedef int (*NcArgS16)(short);
typedef int (*NcArgB)(_Bool);
typedef unsigned char (*NcRetU8)(unsigned);
typedef signed char (*NcRetS8)(int);
typedef char (*NcRetC)(int);
typedef unsigned short (*NcRetU16)(unsigned);
typedef short (*NcRetS16)(int);
typedef _Bool (*NcRetB)(unsigned);
typedef long (*NcMix6)(unsigned char, signed char, unsigned short, short, _Bool, char);
typedef long (*NcStack)(long, long, long, long, long, long, unsigned char, signed char, unsigned short, short, _Bool, char);

typedef struct NcOps NcOps;
struct NcOps
{
    NcArgU8 arg_u8;
    NcArgS8 arg_s8;
    NcArgC arg_c;
    NcArgU16 arg_u16;
    NcArgS16 arg_s16;
    NcArgB arg_b;
    NcRetU8 ret_u8;
    NcRetS8 ret_s8;
    NcRetC ret_c;
    NcRetU16 ret_u16;
    NcRetS16 ret_s16;
    NcRetB ret_b;
    NcMix6 mix6;
    NcStack stack;
};

// narrow_call_callee.c: the parameters' side.
int nc_arg_u8(unsigned char v);
int nc_arg_s8(signed char v);
int nc_arg_c(char v);
int nc_arg_u16(unsigned short v);
int nc_arg_s16(short v);
int nc_arg_b(_Bool v);
long nc_argl_u8(unsigned char v);
long nc_argl_s8(signed char v);
long nc_argl_c(char v);
long nc_argl_u16(unsigned short v);
long nc_argl_s16(short v);
long nc_argl_b(_Bool v);
unsigned long nc_argul_s8(signed char v);
unsigned long nc_argul_s16(short v);
double nc_argd_u8(unsigned char v);
double nc_argd_s16(short v);
int nc_tab_u8(unsigned char v);
int nc_tab_s8(signed char v);
int nc_tab_b(_Bool v);
int nc_cmp_u8(unsigned char v, int w);
int nc_cmp_s16(short v, int w);
int nc_sw_u8(unsigned char v);
long nc_mix6(unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f);
long nc_mix6_rev(char f, _Bool e, short d, unsigned short c, signed char b, unsigned char a);
long nc_mix5(unsigned char a, signed char b, unsigned short c, short d, char f);
long nc_stack5(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, char f);
double nc_fp_mix(double x, unsigned char a, float y, short b, _Bool c, double z, signed char d);
long nc_stack(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f);
long nc_stack_fp(double x1, double x2, double x3, double x4, double x5, double x6, double x7, double x8, double x9,
                 long r1, long r2, long r3, long r4, long r5, long r6, short a, float y, unsigned char b, _Bool c, signed char d);
long nc_pair(NcPair p, unsigned char a, short b, _Bool c);
long nc_small(NcSmall s, signed char a, unsigned short b);
long nc_ptr(const long* p, unsigned char idx, short bias);
long nc_var(unsigned char a, short b, _Bool c, int n, ...);
long nc_var1(signed char a, ...);
long nc_one_long(long a, unsigned char b);

// narrow_call_callee.c: the results' side.
unsigned char nc_ret_u8(unsigned x);
signed char nc_ret_s8(int x);
char nc_ret_c(int x);
unsigned short nc_ret_u16(unsigned x);
short nc_ret_s16(int x);
_Bool nc_ret_b(unsigned x);
_Bool nc_ret_b_any(long x);
_Bool nc_ret_b_dbl(double x);
_Bool nc_ret_b_ptr(const void* p);
unsigned char nc_ret_u8_long(long x);
signed char nc_ret_s8_long(long x);
unsigned short nc_ret_u16_long(long x);
short nc_ret_s16_long(long x);
short nc_ret_s16_dbl(double x);
unsigned char nc_ret_u8_dbl(double x);
unsigned char nc_ret_u8_many(long r1, long r2, long r3, long r4, long r5, long r6, long s1, unsigned char s2);
signed char nc_ret_s8_var(int n, ...);
short nc_ret_s16_none(void);
unsigned char nc_ret_u8_pair(NcPair p);
_Bool nc_ret_b_narrow(unsigned char a, short b);
unsigned char nc_ret_u8_pass(unsigned char v);
short nc_ret_s16_pass(short v);
_Bool nc_ret_b_pass(_Bool v);
void nc_set_state(long v);
long nc_get_state(void);
void nc_store_u8(unsigned char v);
void nc_store_s16(short v);
void nc_store_b(_Bool v);
const NcOps* nc_ops(void);
NcRetU8 nc_pick_u8(int which);
NcRetS16 nc_pick_s16(int which);

// Declared in other ways: without a prototype (defined old-style), in one declaration with two declarators, with a
// qualified result, and with the <stdint.h> and <stdbool.h> names.
unsigned char nc_kr_ret_u8();
short nc_kr_ret_s16();
_Bool nc_kr_ret_b();
int nc_kr_arg();
signed char nc_dl_ret_s8(int x), nc_dl_ret_s8b(int x);
int nc_dl_arg_u16(unsigned short v), nc_dl_arg_b(_Bool v);
const unsigned short nc_q_ret_u16(unsigned x);
uint8_t nc_std_u8(int8_t a, uint16_t b, bool c);
int16_t nc_std_s16(uint8_t a, int16_t b);
bool nc_std_b(uint8_t a, int8_t b);
unsigned char* nc_ptr_ret(unsigned char* p, unsigned char off);

// GNU C's packed enums (#6691) are passed, returned and laid out as the unsigned char, signed char and unsigned short that hold them.
enum NcPackedU8 { NC_PACKED_U8 = 0xfe } __attribute__((packed));
enum NcPackedS8 { NC_PACKED_S8 = -2 } __attribute__((packed));
enum __attribute__((packed)) NcPackedU16 { NC_PACKED_U16 = 0xff80 };
typedef struct NcPacked
{
    char before;
    enum NcPackedU8 a;
    enum NcPackedS8 b;
    enum NcPackedU16 c;
    char after;
} NcPacked;
long nc_packed_args(enum NcPackedU8 a, enum NcPackedS8 b, enum NcPackedU16 c, long r4, long r5, long r6, enum NcPackedU8 s1, enum NcPackedS8 s2);
enum NcPackedU8 nc_packed_ret_u8(unsigned x);
enum NcPackedS8 nc_packed_ret_s8(int x);
enum NcPackedU16 nc_packed_ret_u16(unsigned x);
NcPacked nc_packed_struct(NcPacked v, const NcPacked* from);
long nc_packed_direct(const NcIn* in);

// narrow_call_callee.c calls back into narrow_call_caller.c through these, so that each file calls the other.
long nc_apply_args(const NcOps* ops, const NcIn* in);
long nc_apply_rets(const NcOps* ops, const NcIn* in);
int nc_back_arg_u8(unsigned char v);
int nc_back_arg_s8(signed char v);
int nc_back_arg_c(char v);
int nc_back_arg_u16(unsigned short v);
int nc_back_arg_s16(short v);
int nc_back_arg_b(_Bool v);
unsigned char nc_back_ret_u8(unsigned x);
signed char nc_back_ret_s8(int x);
char nc_back_ret_c(int x);
unsigned short nc_back_ret_u16(unsigned x);
short nc_back_ret_s16(int x);
_Bool nc_back_ret_b(unsigned x);
long nc_back_mix6(unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f);
long nc_back_stack(long r1, long r2, long r3, long r4, long r5, long r6, unsigned char a, signed char b, unsigned short c, short d, _Bool e, char f);
long nc_direct_back(const NcIn* in);
long nc_back_packed_args(enum NcPackedU8 a, enum NcPackedS8 b, enum NcPackedU16 c, long r4, long r5, long r6, enum NcPackedU8 s1, enum NcPackedS8 s2);
enum NcPackedU8 nc_back_packed_ret_u8(unsigned x);
enum NcPackedS8 nc_back_packed_ret_s8(int x);
NcPacked nc_back_packed_struct(NcPacked v, const NcPacked* from);

// narrow_call_caller.c: each fills out[] and returns the count.
int nc_run_args(const NcIn* in, long* out);
int nc_run_rets(const NcIn* in, long* out);
int nc_run_ptrs(const NcIn* in, long* out);
int nc_run_back(const NcIn* in, long* out);
int nc_run_decls(const NcIn* in, long* out);
