// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `++` and `--` on GNU C vectors (#6038), which gcc has and clang refuses in C: one is added to or taken from every lane
// of an object, a member, an element and what a pointer or a call's result names, and the operand is evaluated once. The
// values suite builds this whole program with wavefront and with gcc, whose output it must print.
int printf(const char* format, ...);

typedef unsigned __int128 u128;
static int calls;

static void show(const char* text, const void* value, int size)
{
    printf("%s:", text);
    for (int i = 0; i < size; i += 1)
    {
        printf("%02x", ((const unsigned char*)value)[i]);
    }
    printf("\n");
}

#define SHOW(text, value) show(text, &(value), (int)sizeof(value))

#define INCDEC(E, SIZE, NAME) \
    typedef E NAME __attribute__((vector_size(SIZE))); \
    static NAME global_##NAME; \
    static NAME array_##NAME[3]; \
    static struct { char before; NAME member; char after; } struct_##NAME; \
    static __attribute__((noinline)) NAME* pointer_##NAME(int i) { calls += 1; return &array_##NAME[i]; } \
    static void run_##NAME(void) \
    { \
        NAME v; \
        for (int i = 0; i < (int)(SIZE / sizeof(E)); i += 1) \
        { \
            v[i] = (E)(i * 7); \
        } \
        global_##NAME = v; \
        array_##NAME[1] = v; \
        struct_##NAME.member = v; \
        int one = 1; \
        NAME* p = array_##NAME; \
        NAME results[12]; \
        results[0] = v++; \
        results[1] = ++v; \
        results[2] = v--; \
        results[3] = --v; \
        results[4] = global_##NAME++; \
        results[5] = --global_##NAME; \
        results[6] = array_##NAME[one]++; \
        results[7] = --*pointer_##NAME(one); \
        results[8] = (*pointer_##NAME(one + 1))--; \
        results[9] = (*++p)++; \
        results[10] = ++struct_##NAME.member; \
        results[11] = v + (one++, ++*pointer_##NAME(one)) - v; \
        SHOW(#NAME " results", results); \
        v++; \
        ++global_##NAME; \
        --array_##NAME[0]; \
        struct_##NAME.member--; \
        struct_##NAME.member--; \
        SHOW(#NAME " object", v); \
        SHOW(#NAME " global", global_##NAME); \
        SHOW(#NAME " array", array_##NAME); \
        SHOW(#NAME " struct", struct_##NAME); \
        printf("%d %d %d\n", one, calls, (int)(p - array_##NAME)); \
    }

INCDEC(signed char, 1, V1c)
INCDEC(unsigned char, 16, V16uc)
INCDEC(short, 4, V2s)
INCDEC(unsigned short, 32, V16us)
INCDEC(int, 8, V2i)
INCDEC(int, 16, V4i)
INCDEC(unsigned, 64, V16u)
INCDEC(long long, 8, V1l)
INCDEC(long long, 16, V2l)
INCDEC(float, 4, V1f)
INCDEC(float, 16, V4f)
INCDEC(double, 8, V1d)
INCDEC(double, 32, V4d)
INCDEC(__int128, 16, V1q)
INCDEC(u128, 32, V2uq)
INCDEC(__float128, 32, V2t)
typedef long double V2x __attribute__((vector_size(32)));

int main(void)
{
    run_V1c();
    run_V16uc();
    run_V2s();
    run_V16us();
    run_V2i();
    run_V4i();
    run_V16u();
    run_V1l();
    run_V2l();
    run_V1f();
    run_V4f();
    run_V1d();
    run_V4d();
    run_V1q();
    run_V2uq();
    run_V2t();
    V2x x = { 1.5L, -2.25L };
    V2x old = x--;
    ++old;
    printf("%d %d %d %d\n", (int)(x[0] * 8), (int)(x[1] * 8), (int)(old[0] * 8), (int)(old[1] * 8));
    return 0;
}
