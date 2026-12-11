// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the same of __bf16s (c_tape_atomic_float.c), compiled for Cooper Lake (x86-64-v4 and AVX512-BF16, whose
// vcvtneps2bf16 clang's code takes): run checks its hash against clang -O0's for each seed where the processor has
// AVX512-BF16, and is 1 where it hasn't (the code can't run there).

typedef unsigned long u64;
typedef union B16 { unsigned short bits; __bf16 value; } B16;

static u64 bf16(int id, unsigned short a, unsigned short b, int order)
{
    B16 cell = { .bits = a };
    volatile __bf16* object = &cell.value;
    B16 desired = { .bits = b };
    B16 previous;
    switch (id)
    {
        case 0: previous.value = __atomic_fetch_fmaximum(object, desired.value, order); break;
        case 1: previous.value = __atomic_fetch_fmaximum_num(object, desired.value, order); break;
        case 2: previous.value = __atomic_fetch_fminimum(object, desired.value, order); break;
        default: previous.value = __atomic_fetch_fminimum_num(object, desired.value, order); break;
    }
    return (u64)previous.bits * 65536u + cell.bits;
}

static u64 bf16_hash(long x)
{
    static const unsigned short ieeebf[] = { 0, 0x8000, 0x3f80, 0xbf80, 0x7f80, 0xff80, 0x7fc0, 0xffc1, 0x7f81, 0xffab, 1, 0x8001, 0x4020, 0xc020 };
    u64 h = (u64)x;
    for (int a = 0; a < 14; a += 1)
    {
        const unsigned short old = ieeebf[a];
        // (clang's code loops forever on these old values: its loop compares the old value converted back.)
        const int signaling = (old & 0x7f80) == 0x7f80 && (old & 0x7f) != 0 && (old & 0x40) == 0;
        const int denormal = (old & 0x7f80) == 0 && (old & 0x7f) != 0;
        for (int b = 0; b < 14 && !signaling && !denormal; b += 1)
        {
            for (int id = 0; id < 4; id += 1)
            {
                h = h * 31 + bf16(id, old, ieeebf[b], (int)((a + b + x) % 6));
            }
        }
    }
    return h;
}

// AVX512-BF16 where the processor has it (CPUID 7.1's EAX bit 5): only then can the code run.
static int has_bf16(void)
{
    unsigned a = 7;
    unsigned b = 0;
    unsigned c = 1;
    unsigned d = 0;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return (int)((a >> 5) & 1u);
}

long run(long x)
{
    return !has_bf16() || bf16_hash(x) == (x == 1 ? 17310881544016110365ul : 11522756858025038613ul);
}
