// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Address constants in static initializers (#5577). A cast to a pointer type scales the integers added after it by
// its pointee (`(char*)&s.c + 4` is 4 bytes on), a cast to an integer type makes them plain integers, two addresses
// in one object subtract and compare as their offsets do, an address tested for truth is nonzero, and `!` of one is
// 0. An object's initializer may name the object itself, before its definition gives it a symbol. File-scope objects,
// static locals, struct members and arrays of them must hold clang's values. The address of a string literal's element
// (#5860) is the literal's plus the index in elements, for each literal width, and a literal is offset by its own
// element or by what it is cast to.
#include <stddef.h>
#include <stdint.h>

struct AcIn
{
    short x;
    int y[3];
};

struct AcS
{
    int a;
    char b[6];
    double c;
    struct AcIn in;
    struct AcIn ins[2];
};

typedef int (*AcFn)(int);

struct AcOp
{
    const char* name;
    AcFn f;
    int* p;
    long off;
};

struct AcSelf
{
    int a;
    struct
    {
        const char* s;
        int n;
    } nf[3][2];
    const void* self;
};

int ac_arr[10];
int ac_mat[3][4];
struct AcS ac_gs;
struct AcS ac_gsa[3];

static int ac_f1(int x)
{
    return x + 1;
}

static int ac_f2(int x)
{
    return x + 2;
}

char* ac_p_cast = (char*)&ac_gs.c + 4;
char* ac_p_cast2 = (char*)ac_arr + 3;
unsigned char* ac_p_cast3 = (unsigned char*)&ac_arr[2] - 1;
uintptr_t ac_a_int = (uintptr_t)&ac_arr[1] + 8;
long ac_a_long = (long)ac_arr + 1;
ptrdiff_t ac_diff = &ac_arr[7] - &ac_arr[2];
long ac_diff2 = (char*)&ac_gs.c - (char*)&ac_gs;
_Bool ac_b_float = 0.5;
_Bool ac_b_ptr = &ac_arr[0] != 0;
_Bool ac_b_ptr2 = ac_arr;
int ac_i_cmp = &ac_arr[1] == &ac_arr[1];
int ac_i_not = !ac_arr;

struct AcOp ac_ops[] = {
    {"a", ac_f1, &ac_arr[3], (char*)&ac_gs.in.y[2] - (char*)&ac_gs},
    {"b", &ac_f2, ac_arr + 5, offsetof(struct AcS, ins[1].y[1])},
    {"c", 0, (int*)((char*)ac_arr + 8), (long)&((struct AcS*)0)->c},
};
AcFn ac_fns[] = {ac_f1, ac_f2, &ac_f1};
// `*` of a function is the function again (#6164).
AcFn ac_fderefs[] = {*ac_f1, **ac_f2, &*ac_f1, (*ac_f2), *&ac_f1, &**&ac_f2, *(AcFn)ac_f1, 1 ? *ac_f2 : 0, *(0 ? ac_f2 : ac_f1)};
static AcFn ac_fderef = ***ac_f2;
void* ac_fderef_void = (void*)*ac_f1;
// The address of a function pointer object is an object's, and its `*` is the object again.
AcFn ac_fp = ac_f1;
AcFn* ac_fps[] = {&ac_fp, &*(&ac_fp), &*&*&ac_fp, ac_fderefs + 1, &*(ac_fderefs + 2), &ac_fderefs[3]};
uintptr_t ac_fderef_int = (uintptr_t)*ac_f2;
int ac_fderef_true = !!*ac_f1 + (*ac_f1 != 0) + (*ac_f2 == ac_f2);
int* ac_pm = &ac_mat[1][2];
int* ac_pm2 = ac_mat[2] + 1;
int (*ac_prow)[4] = &ac_mat[1];
int (*ac_prow2)[4] = ac_mat + 2;
char* ac_pe = (char*)(&ac_gs + 1);
struct AcIn* ac_pin = &ac_gsa[2].ins[1];
short* ac_psx = &ac_gsa[1].in.x;
int* ac_py = ac_gsa[1].in.y + 2;
void* ac_vp = (void*)&ac_gs.b[3];
char* ac_vp2 = (char*)(void*)ac_arr + 5;
long ac_neg = &ac_arr[2] - &ac_arr[9];
int ac_cmp_lt = &ac_arr[2] < &ac_arr[3];
int ac_cmp_ge = &ac_arr[2] >= &ac_arr[3];
int ac_land = ac_arr && 1;
int ac_lor = 0 || &ac_gs;
int ac_tern = &ac_gs ? 7 : 8;
int* ac_ptern = 1 ? &ac_arr[4] : &ac_arr[5];
char* ac_pp = &((char*)ac_arr)[6];
int* ac_deref = &*(ac_arr + 7);
uintptr_t ac_up = (uintptr_t)(ac_arr + 2) + sizeof(int);
_Bool ac_bf = ac_f1;
int ac_i_ne = &ac_gs.c != 0;
long ac_off2 = (char*)&ac_gsa[2] - (char*)ac_gsa;
long ac_null_off = (char*)&((struct AcS*)0)->ins[1] - (char*)0;
// The arm of `?:` and the operand of `&&` or `||` the condition does not select are not evaluated (C17 6.6p3): an
// address operation no relocation can hold there does not fail the initializer, as under clang and gcc.
int* ac_lazy_t1 = 0 ? (int*)((long)&ac_arr[1] * 2) : &ac_arr[2];
int* ac_lazy_t2 = &ac_arr[1] ? &ac_arr[3] : (int*)((long)ac_arr * 2);
int ac_lazy_t3 = ac_arr ? 5 : (int)(long)ac_arr;
long ac_lazy_s1 = 0 && ((long)&ac_arr[1] * 2);
long ac_lazy_s2 = 1 || ((long)&ac_arr[1] | 1);
long ac_lazy_s3 = ac_arr && 7;
int* ac_lazy_t4 = 1 ? (0 ? (int*)0 : ac_arr + 4) : (int*)((long)ac_arr ^ 1);

// The address of a string literal's element (#5860).
const char* ac_str[] = {
    &"XY"[1],
    &("XY"[1]),
    &(("XY")[0]),
    &*"XY",
    &(*"XY"),
    "XY" + 1,
    1 + "XY",
    &1["XY"],
    &(1["XY"]),
    &"WXYZ"[3] - 1,
    &"XY"[3] - 2,
    &*("XY" + 1),
    &*&"XY"[1],
    &"UV" "WXYZ"[sizeof(int) - 1],
    "WXYZ" + 3 - 1,
    (const char*)(&"XY" + 1) - 2,
    &((const char*)"XY")[1],
    __extension__ &"XY"[1],
    0 ? "no" : &"XY"[1],
    &"WXYZ"["\1\2"[1]],
    &"WXYZ"[&ac_arr[3] - &ac_arr[1]],
    u8"XY" + 1,
    &u8"XY"[1],
};
const int ac_nstr = sizeof(ac_str) / sizeof(ac_str[0]);
void* ac_str_vp = (void*)&("X"[0]);
uintptr_t ac_str_int = (uintptr_t)&"WXYZ"[1] + 1;
_Bool ac_str_bool = &"XY"[1];
int ac_str_not = !&"XY"[1];
struct AcOp ac_str_op = {&"op"[1], ac_f1, &ac_arr[1], 3};
const __WCHAR_TYPE__* ac_wstr[] = {&L"XYZ"[1], &(L"XYZ"[2]), L"XYZ" + 1, &*L"XYZ", &1[L"XYZ"], &L"X" "YZ"[2]};
const unsigned short* ac_u16[] = {&u"XYZ"[1], u"XYZ" + 2, &2[u"XYZ"]};
const __CHAR32_TYPE__* ac_u32[] = {&U"XYZ"[1], U"XYZ" + 2, &2[U"XYZ"]};
const char* ac_wbytes = (const char*)L"XYZ" + 4;
// Target and compiler behaviour, not strict ISO C: arithmetic on a pointer cast to a type the array does not have.
const short* ac_sbytes = (const short*)L"XYZ" + 2;
// The element's value, not its address, is what a postfix operator after the subscript applies to.
int* ac_str_val = &("\1\2"[1])[ac_arr];
int* ac_str_val2 = &"\1\2"[1][ac_arr];

const char* ac_str_local(int i)
{
    static const char* const s[] = {&"XY"[1], &("XY"[0]), &*"XY", "XY" + 1, &1["XY"], (void*)&("X"[0])};
    static const char* const one = &"XY"[1];
    return i < 6 ? s[i] : one;
}

int ac_call(int i, int x)
{
    return ac_ops[i].f(x) + ac_fns[i](x);
}

int ac_call_deref(int i, int x)
{
    static AcFn local = *ac_f1;
    static struct AcOp op = {.f = **ac_f2};
    return i < 9 ? ac_fderefs[i](x) : i == 9 ? ac_fderef(x) : i == 10 ? local(x) : op.f(x);
}

int ac_fderef_values(void)
{
    int same = 0;
    static AcFn* const local = &*(&ac_fp);
    for (int i = 0; i < 6; i += 1)
    {
        same += (i < 3 ? ac_fps[i] == &ac_fp : ac_fps[i] == &ac_fderefs[i - 2]) && *ac_fps[i] == (i == 3 || i == 5 ? ac_f2 : ac_f1);
    }
    same += local == &ac_fp;
    return same * 1000 + ac_fderef_true + (ac_fderef_void == (void*)ac_f1) * 10 + (ac_fderef_int == (uintptr_t)ac_f2) * 100;
}

long ac_static(int i)
{
    static char* s_cast = (char*)&ac_gs.c + 4;
    static _Bool s_b = 0.5;
    static long s_diff = &ac_arr[7] - &ac_arr[2];
    static uintptr_t s_int = (uintptr_t)&ac_arr[1] + 8;
    static int s_not = !ac_arr;
    long result = s_not;
    if (i == 0)
    {
        result = (long)(s_cast - (char*)&ac_gs);
    }
    else if (i == 1)
    {
        result = s_b;
    }
    else if (i == 2)
    {
        result = s_diff;
    }
    else if (i == 3)
    {
        result = (long)(s_int - (uintptr_t)ac_arr);
    }
    return result;
}

const struct AcSelf ac_self = {1, {{{"x", 1}}}, &ac_self.nf[1][0]};

long ac_self_local(int i)
{
    static const struct AcSelf s = {2, {{{"y", 1}}}, &s.nf[2][1]};
    static const void* const q = &q;
    long result = (long)((const char*)q - (const char*)&q);
    if (i == 0)
    {
        result = (long)((const char*)s.self - (const char*)&s);
    }
    return result;
}
