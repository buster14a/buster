// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Each attribute where clang takes it silently: the unit stays on the tape path (#4344).
int (*report)(const char* format, ...) __attribute__((format(printf, 1, 2)));
void (*stop)(void) __attribute__((noreturn));
int (*quiet)(void) __attribute__((nothrow));
typedef void Stop(void) __attribute__((noreturn));
char name[4] __attribute__((nonstring));
char* label __attribute__((nonstring));
static int kept __attribute__((used)) = 3;
__attribute__((deprecated)) int old(void);
__attribute__((malloc)) void* make(void);
__attribute__((nonnull)) int take(int* p, int q);
__attribute__((nonnull(2))) int later(int* p, ...);
__attribute__((nonnull)) int many(int q, ...);
__attribute__((format(strftime, 1, 0))) int when(const char* format);
__attribute__((const)) int square(int v);
__attribute__((cold, noinline, leaf, nothrow)) int rare(void);
_Alignas(8) struct S
{
    int a;
} s;
struct T
{
    char tag[4] __attribute__((nonstring));
};

static __attribute__((noinline)) long helper(long v)
{
    static int count __attribute__((used)) = 1;
    return v + count;
}

long run(long x)
{
    struct T t = { { 'a', 'b', 'c', 'd' } };
    return helper(x) + kept + (t.tag[0] == 'a');
}
