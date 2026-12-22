// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Variable length arrays have the alignment that their declaration asks for, or their element type's, where that is more than
// the stack's 16 bytes (#5994). They are made and left in a loop, beside each other, plain ones and locals whose alignment is
// as large. wf_gates compares what vla_align_main.c prints from buster-wf-opt's code with clang's. The values suite doesn't
// have it, because buster-wf-cc has no variable length arrays yet (#5560).
typedef unsigned long U64;

struct VaLine
{
    _Alignas(64) int v;
    char c;
};

struct VaPage
{
    _Alignas(256) char c[3];
};

typedef int VaWide __attribute__((aligned(32)));

#define VA_OFF(p, a) ((int)((U64)(p) % (a)))

int va_loop(int n, int* off)
{
    int sum = 0;
    for (int i = 1; i <= n; i++)
    {
        _Alignas(64) int asked[i];
        struct VaLine typed[i];
        char plain[i];
        struct VaPage pages[i];
        asked[i - 1] = i;
        typed[i - 1].v = i * 2;
        typed[0].c = (char)i;
        plain[0] = plain[i - 1] = 1;
        pages[i - 1].c[2] = 3;
        *off += VA_OFF(asked, 64) + VA_OFF(typed, 64) + VA_OFF(&typed[i - 1], 64) + VA_OFF(pages, 256) + VA_OFF(&pages[i - 1], 256);
        sum += asked[i - 1] * 1000 + typed[i - 1].v * 10 + typed[0].c + plain[0] + pages[i - 1].c[2];
    }
    return sum;
}

int va_beside(int n, int* off)
{
    _Alignas(128) char fixed[5];
    int row[n] __attribute__((aligned(128)));
    char block[n * 3];
    VaWide wide = n;
    double _Alignas(32) reals[n + 1];
    for (int i = 0; i < n * 3; i++)
    {
        block[i] = (char)i;
    }
    for (int i = 0; i < n; i++)
    {
        row[i] = i * i;
        reals[i + 1] = i;
    }
    fixed[4] = 7;
    *off += VA_OFF(fixed, 128) + VA_OFF(row, 128) + VA_OFF(&wide, 32) + VA_OFF(reals, 32) + VA_OFF(block, 16);
    return row[n - 1] * 1000 + block[n * 3 - 1] * 10 + fixed[4] + wide + (int)reals[n];
}

int va_deep(int n, int* off)
{
    struct VaLine lines[n + 1];
    lines[n].v = n;
    const int below = n > 0 ? va_deep(n - 1, off) : 0;
    *off += VA_OFF(lines, 64);
    return below * 3 + lines[n].v;
}
