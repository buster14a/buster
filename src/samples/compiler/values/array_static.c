// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Arrays whose size comes from somewhere else than their own declarator (#6388): a static one from the compound literal that initializes it (GNU
// C), which also gives `sizeof` its answer, or from an earlier declaration, and one of complex numbers from its list.
int printf(const char*, ...);

typedef int Open[];
typedef struct { int a, b; } Pair;
typedef _Complex double Z;
typedef struct { Z z; int n; } Tagged;

int as_plain[] = (int[]){ 1, 2, 3 };
int as_sized[3] = (int[]){ 1, 2, 3 };
int as_longer[] = (int[5]){ 1, 2 };
int as_parens[] = ((((int[]){ [4] = 1, 2 }))), as_next[] = (int[]){ 9 }, as_last = 8;
int as_extension[] = __extension__ (int[]){ 4, 5 };
int as_extension_sized[2] = __extension__((int[]){ 6, 7 });
const int as_const[] = (const int[]){ 1, 2, 3 };
int as_uses = as_const[1] + (int)sizeof as_const;
Open as_open = (int[]){ 1, 2, 3, 4 };
int as_rows[][2] = (int[][2]){ { 1 }, 2, 3, { 4 } };
static Pair as_pairs[] = (Pair[]){ { 1 }, { 2, 3 }, 4, 5 };
char as_text[] = (char[]){ "abc" };
char as_letters[] = (char[]){ 'a', 'b' };
int* as_pointers[] = (int*[]){ (int[]){ 1, 2 }, 0, &as_last };
_Alignas(64) int as_aligned[] = (int[]){ 1, 2, 3 };
static _Thread_local int as_thread[] = (int[]){ 1, 2, 3 };
int as_count = sizeof as_plain / sizeof *as_plain;

extern int as_before[];
int as_before[] = (int[]){ 1, 2, 3 };
extern int as_known[4];
int as_known[] = { 1, 2 };
extern _Thread_local int as_known_thread[4];
_Thread_local int as_known_thread[] = { 1, 2 };

Z as_complex[] = { 1.0, 2.0, { 3.0, 4.0 } };
Tagged as_tagged[] = { 1.0, 2, 3.0, 4 };

#define AS_COUNT(a) ((int)(sizeof(a) / sizeof *(a)))

__attribute__((noinline)) static int as_sum(const int* p, int count)
{
    int s = 0;
    for (int i = 0; i < count; i += 1)
    {
        s = s * 10 + p[i];
    }
    return s;
}

__attribute__((noinline)) static int as_counter(void)
{
    static int calls[] = (int[]){ 1, 20, 300 };
    calls[1] += 1;
    return calls[1] * AS_COUNT(calls);
}

__attribute__((noinline)) static void as_in_function(void)
{
    static int plain[] = (int[]){ 1, 2, 3 }, next = 5;
    static int longer[] = (int[5]){ 1, 2, 3 };
    static char text[] = (char[]){ "abc" };
    static int* pointers[] = (int*[]){ &as_plain[1], 0, &next };
    static _Thread_local int thread[] = __extension__ (int[]){ 1, 2, 3 };
    printf("%d %d %d | %d %d\n", as_sum(plain, AS_COUNT(plain)), AS_COUNT(plain), next, as_sum(longer, AS_COUNT(longer)), AS_COUNT(longer));
    printf("%s %d | %d %d %d %d\n", text, AS_COUNT(text), pointers[0][0], pointers[1] == 0, *pointers[2], AS_COUNT(pointers));
    printf("%d %d\n", as_sum(thread, AS_COUNT(thread)), AS_COUNT(thread));
}

__attribute__((noinline)) static void as_automatic(double d)
{
    static Z s[] = { 1.0, 2.0, 3.0 };
    printf("%d %f\n", AS_COUNT(s), __real__ s[2]);
    printf("%d %f | %d %f %d\n", AS_COUNT(as_complex), __imag__ as_complex[2], AS_COUNT(as_tagged), __real__ as_tagged[1].z, as_tagged[1].n);
    Z z[] = { d, 2.0, [4] = d };
    Z rows[][2] = { d, 2.0, { 3.0, 4.0 }, 5.0 };
    Z literal[] = (Z[]){ 1.0, 2.0 };
    Tagged t[] = { d, 2, { 3.0, 4 }, { { 5.0, 6.0 } } };
    printf("%d %d %d %d %d\n", AS_COUNT(z), AS_COUNT(rows), AS_COUNT(literal), AS_COUNT(t), AS_COUNT(((Z[]){ 1.0, 2.0 })));
    printf("%f %f %f %d %f\n", __real__ z[4], __real__ rows[2][0], __real__ literal[1], t[1].n, __imag__ t[2].z);
}

__attribute__((noinline)) static void as_file(void)
{
    printf("%d %d %d\n", as_sum(as_plain, AS_COUNT(as_plain)), as_count, as_sum(as_sized, 3));
    printf("%d %d | %d %d | %d %d\n", as_sum(as_longer, AS_COUNT(as_longer)), AS_COUNT(as_longer), as_sum(as_parens, AS_COUNT(as_parens)), AS_COUNT(as_parens), as_next[0], as_last);
    printf("%d %d %d | %d\n", as_sum(as_extension, 2), AS_COUNT(as_extension), as_sum(as_extension_sized, 2), as_uses);
    printf("%d %d | %d %d | %d %d\n", as_sum(as_open, 4), AS_COUNT(as_open), as_sum(as_rows[0], 2 * AS_COUNT(as_rows)), AS_COUNT(as_rows), as_pairs[2].b, AS_COUNT(as_pairs));
    printf("%s %d %d %d\n", as_text, AS_COUNT(as_text), as_letters[1], AS_COUNT(as_letters));
    printf("%d %d %d %d\n", as_pointers[0][1], as_pointers[1] == 0, *as_pointers[2], AS_COUNT(as_pointers));
    printf("%d %d | %d %d\n", (int)((unsigned long)as_aligned & 63u), AS_COUNT(as_aligned), as_sum(as_thread, AS_COUNT(as_thread)), AS_COUNT(as_thread));
    printf("%d | %d %d | %d %d\n", AS_COUNT(as_before), as_sum(as_known, AS_COUNT(as_known)), AS_COUNT(as_known), as_sum(as_known_thread, 4), AS_COUNT(as_known_thread));
}

void as_run(void)
{
    as_file();
    printf("%d\n", as_counter());
    printf("%d\n", as_counter());
    as_in_function();
    as_automatic(1.5);
}
