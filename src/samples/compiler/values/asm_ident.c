// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Strict ISO C17 keeps `asm` an ordinary identifier; __asm__ stays the GNU keyword (#5588). So it is with `typeof` and __typeof__ (#5637).
int asm = 3;

int asm_add(int asm, int b)
{
    int sum = asm + b;
    __asm__ volatile ("" : : "g" (sum) : "memory");
    return sum;
}

struct asm
{
    int asm;
};

int ai_use(int x)
{
    struct asm s = { .asm = x };
    int (*fp)(int, int) = asm_add;
    int asm_value = fp(s.asm, asm);
asm_label:
    if (asm_value < 0)
    {
        asm_value = -asm_value;
        goto asm_label;
    }
    return asm_value;
}

int ai_call(int (*asm)(int), int x)
{
    return asm(x);
}

int ai_renamed(int v) __asm__("ai_real_impl");

int ai_use_rename(int v)
{
    return ai_renamed(v);
}

#define asm ai_macro_target
int ai_macro_target = 41;
int ai_macro_use(void)
{
    return asm;
}
#undef asm

#ifdef asm
#error asm must stay an ordinary undefined identifier
#endif
#define asm 7
#if asm != 7
#error asm as a strict C17 macro failed in #if
#endif
#undef asm

#define AI_MACRO_BODY() (asm + 2)
int ai_macro_body(void)
{
    return AI_MACRO_BODY();
}

int typeof = 5;

struct typeof
{
    __typeof__(int) typeof;
};

int ai_typeof(int (*f)(int), int x)
{
    struct typeof s = { .typeof = typeof };
    __typeof(x) sum = s.typeof + x;
    {
        int (*typeof)(int) = f;
        sum += typeof(sum) * 3;
    }
    return sum;
}
