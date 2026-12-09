// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the x86 builtins of one instruction that have no lowering row: lzcnt and tzcnt (of 0 too), rdtsc, stmxcsr and
// ldmxcsr, clflush, pause and the fences, by their __builtin_ia32_ names, as __rdtsc, and as the functions clang's
// headers declare (clang's library builtins of the target: a call of one is the instruction, no function's).

void _mm_pause(void);
void _mm_lfence(void);
void _mm_mfence(void);
void _mm_sfence(void);
unsigned int _mm_getcsr(void);
void _mm_setcsr(unsigned int);
void _mm_clflush(void const*);
unsigned long long __rdtsc(void);

static const unsigned long long values[] = { 0, 1, 2, 0x80, 0x100000000ull, 0x7fffffffffffffffull, 0x8000000000000000ull, ~0ull };

// Values live in rax, rcx and rdx across the instructions that write them.
static __attribute__((noinline)) unsigned long long live(unsigned long long a, unsigned long long b, unsigned long long c)
{
    const unsigned long long s = a * 3 + b;
    const unsigned long long t0 = __rdtsc();
    const unsigned long long t1 = __builtin_ia32_rdtsc();
    return s + c * 5 + (t1 >= t0 ? 1u : 0u) + a * (b + c * (a + (__rdtsc() != 0)));
}

long run(long x)
{
    long sum = 0;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i += 1)
    {
        const unsigned long long v = values[i];
        sum = sum * 3 + (long)(__builtin_ia32_lzcnt_u64(v) + __builtin_ia32_tzcnt_u64(v) * 7);
        sum = sum * 5 + (long)(__builtin_ia32_lzcnt_u32((unsigned)v) * 11 + __builtin_ia32_tzcnt_u32((unsigned)(v >> 32)) * 13);
    }
    _mm_pause();
    __builtin_ia32_pause();
    _mm_lfence();
    _mm_mfence();
    _mm_sfence();
    __builtin_ia32_lfence();
    __builtin_ia32_mfence();
    __builtin_ia32_sfence();
    const unsigned csr = _mm_getcsr();
    _mm_setcsr(csr | 0x8000u);
    const unsigned flushing = __builtin_ia32_stmxcsr();
    __builtin_ia32_ldmxcsr(csr);
    _mm_clflush(values);
    __builtin_ia32_clflush(&sum);
    const long flags = ((flushing & 0x8000u) != 0) + (_mm_getcsr() == csr) * 2;
    return (sum & 0xffffff) + flags * 100000000 + (long)live((unsigned long long)x, 2, 3) * 1000000000;
}
