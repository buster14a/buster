// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `&` of a string literal is a pointer to its array (#6167, C17 6.4.5p6 and 6.5.3.2p3): for each prefix, joined pieces, escapes,
// `__func__` and parentheses, in `_Generic`, sizeof, _Alignof, __typeof__, __auto_type and static initializers, and where the
// program reads, steps, passes and compares it. The elements of a char32_t literal are unsigned. str_address_main.c prints
// each value, and the values suite compares them with clang's.

typedef __WCHAR_TYPE__ wide;
typedef __CHAR16_TYPE__ c16;
typedef __CHAR32_TYPE__ c32;
#define PUT(e) (out[n] = (long)(e), n += 1)
#define IS(e, t) PUT(_Generic(e, t: 1, default: 2))

int sad_sg = _Generic(&"abc", char (*)[4]: 1, default: 2);
int sad_ss = sizeof(*&"abc");
int sad_sa[sizeof *&"abcd"];
_Static_assert(sizeof *&"abc" == 4, "");
_Static_assert(sizeof *&L"abc" == 16, "");
char (*sad_fp)[4] = &"abc";
const char (*sad_fp2)[4] = &"ab" "c";
char *sad_fq = *&"xyz";
char *sad_fr = (char *)(&"abc" + 0);
wide (*sad_fw)[3] = &L"ab";

static long f(char (*p)[4], int n) { return (long)sizeof *p * 1000 + (*p)[n]; }
static char *(*ret(void)) { static char *q = *&"qrs" + 1; return &q; }
static const char *g(int i) { return i ? *&"yes" : *(&"nope"); }
int sad_m;

static int str_address_deduced(long* out, int n)
{
    __auto_type a = &"abc";
    __auto_type b = *&"abc";
    __typeof__(&"abc") c = &"abc";
    PUT(sizeof *a);
    PUT((*a)[1]);
    PUT(sizeof b);
    PUT((*c)[0]);
    return n;
}

static int str_address_first(long* out, int n)
{
    static char (*sp)[4] = &"abc";
    static char *sq = *&"abc";
    char (*lp)[4] = &"abc";
    char *lq = *&"abc";
    PUT(sad_sg);
    PUT(sad_ss);
    PUT(sizeof sad_sa);
    IS(&"abc", char (*)[4]);
    IS((&"abc"), char (*)[4]);
    IS(&("abc"), char (*)[4]);
    IS(&(("a" "bc")), char (*)[4]);
    IS(&L"abc", wide (*)[4]);
    IS(&u"abc", c16 (*)[4]);
    IS(&U"abc", c32 (*)[4]);
    IS(&u8"abc", char (*)[4]);
    IS(&"a" L"bc", wide (*)[4]);
    IS(&u"\U0001F600", c16 (*)[3]);
    IS(&"\u00e9", char (*)[3]);
    IS(&"", char (*)[1]);
    IS(&"a\0b", char (*)[4]);
    IS(&"\x41\101", char(*)[3]);
    IS(&__func__, const char (*)[18]);
    IS(&__FUNCTION__, const char (*)[18]);
    IS(*&"abc", char *);
    IS(&*"abc", char *);
    IS(&"abc"[1], char *);
    IS(&*&"abc", char (*)[4]);
    IS(__extension__ &"abc", char (*)[4]);
    IS(__extension__ "abc", char *);
    IS(&__extension__ "abc", char (*)[4]);
    PUT(sizeof *&"abc");
    PUT(sizeof(*&"abc"));
    PUT(sizeof &"abc");
    PUT(sizeof *&__func__);
    PUT(sizeof *&L"ab" "c");
    PUT(sizeof (&"abc")[0]);
    PUT(sizeof (&"abc")[0][0]);
    PUT(sizeof **&"abc");
    PUT(_Alignof(*&L"abc"));
    PUT(_Alignof(*&"abc"));
    PUT(sizeof *&*&"abc");
    PUT(sizeof (__typeof__(*&"abc")));
    PUT(sizeof(__typeof__("abc")));
    IS((__typeof__(&"abc"))0, char (*)[4]);
    PUT(sizeof *(&"abc" + 1));
    PUT(sizeof(0, "abc"));
    PUT(sizeof(1 ? "abc" : "abc"));
    PUT(sizeof ({ "abc"; }));
    PUT(sizeof *({ &"abc"; }));
    PUT(sizeof *(0, &"abc"));
    PUT(sizeof *(sad_sg ? &"abc" : &"abc"));
    PUT(sizeof *(sad_sg ? &"abc" : 0));
    PUT(sizeof *_Generic(0, int: &"abc"));
    PUT(sizeof _Generic(0, int: "abc"));
    PUT(sizeof *&_Generic(0, int: "abc"));
    PUT((*&"abc")[1]);
    PUT(**&"abc");
    PUT((&"abc")[0][2]);
    PUT(*(*&"abc" + 1));
    PUT((*&L"abc")[1]);
    PUT((*&u"a" "bc")[2]);
    { char (*q)[4] = &"abc"; PUT((char *)(q + 1) - (char *)q); PUT((*q)[2]); }
    PUT((*lp)[1]);
    PUT(lq[2]);
    PUT((*sp)[1]);
    PUT(sq[2]);
    PUT((*sad_fp)[2]);
    PUT((*sad_fp2)[2]);
    PUT(sad_fq[1]);
    PUT(sad_fr[1]);
    PUT((*sad_fw)[1]);
    PUT(sizeof(&"abc")[0]);
    PUT((*(1 ? &"abc" : &"xyz"))[1]);
    PUT((*(sad_sg == 1 ? &"abc" : &"xyz"))[1]);
    PUT(((char *)&"abc")[1]);
    PUT(!&"abc");
    PUT(&"abc" != 0);
    PUT((*&__func__)[1]);
    PUT((*&"a" "b" "c")[2]);
    struct S { char (*m)[4]; char a[4]; } s = { &"abc", "xyz" };
    PUT((*s.m)[1]);
    PUT(s.a[1]);
    struct S *t = &(struct S){ .m = &"def" };
    PUT((*t->m)[2]);
    PUT(t->a[0]);
    return n;
}

static int str_address_second(long* out, int n)
{
    PUT(U"\xffffffff"[0] > 0);
    PUT(("a" U"\xffffffff")[1] > 0);
    PUT(L"\xffffffff"[0] < 0);
    PUT(_Generic(U"a"[0], c32: 1, default: 2));
    PUT(-U"a"[0] > 0);
    int z = 0;
    PUT(U"\xffffffff"[z] > 0);
    PUT(("a" U"\xffffffff")[z + 1] > 0);
    PUT(L"\xffffffff"[z] < 0);
    PUT(U"\xffffffff"[z] / 2);
    PUT((*&U"\xffffffff")[z] > 0);
    PUT((*&("a" U"\xffffffff"))[z+1] / 2);
    PUT(f(&"abc", 1));
    PUT(f(&("a" "bc"), 2));
    PUT(**ret());
    PUT(g(0)[1] + g(1)[1]);
    sad_m = sizeof *&"abc";
    PUT(sad_m);
    switch (4) { case sizeof *&"abc": PUT(77); }
    char arr[sizeof *&"hello"];
    PUT(sizeof arr);
    PUT((long)((*&"abcdefgh" + 3)[1]));
    PUT(*(*(&"abc" + z) + 1));
    PUT((&(*&"abc")[1])[1]);
    const char (*cp)[4] = z ? &"abc" : (const char (*)[4])&"xyz";
    PUT((*cp)[0]);
    PUT(&"abc" ? 1 : 0);
    if (&"x") PUT(1);
    while (!&"x") PUT(2);
    char *pp = (char *)&"0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789";
    PUT(pp[75]);
    PUT(sizeof *&"0123456789012345678901234567890123456789012345678901234567890123456789\n0123456789012345678901234567890123456789");
    { char (*q)[111] = &"0123456789012345678901234567890123456789012345678901234567890123456789\n012345678901234567890123456789012345678"; PUT((char*)(q+1)-(char*)q); }
    { long d = (char *)(&"abcdefg" + z + 1) != 0; PUT(d); }
    { wide (*w)[3] = &L"ab"; w++; PUT((char *)w - (char *)(w - 1)); }
    return n;
}

int str_address_values(long* out)
{
    return str_address_deduced(out, str_address_second(out, str_address_first(out, 0)));
}
