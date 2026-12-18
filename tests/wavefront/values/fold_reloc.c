// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5292: folding direct PC-relative .text -> .text relocations
// (R_X86_64_PLT32 / R_X86_64_PC32) targeting STB_LOCAL .text symbols while preserving
// STB_GLOBAL, STB_WEAK, weak aliases, SHN_UNDEF, cross-section (.rodata/.data/.bss),
// and .rela.data relocations across full 16-wide chunks and partial tails.

extern int ext_fn(int x);

static int st_fwd(int x);
static int st_odd(unsigned n);
static int st_bwd_2(int x);
static int st_bwd_3(int x);
static int st_bwd_4(int x);
static int st_bwd_5(int x);
static int st_bwd_6(int x);
static int st_bwd_7(int x);
static int st_bwd_8(int x);

static int st_data = 17;
static int st_bss;

static int st_bwd(int x)
{
    return x * 3 + 1;
}

static int st_bwd_2(int x)
{
    return x + 2;
}

static int st_bwd_3(int x)
{
    return x + 3;
}

static int st_bwd_4(int x)
{
    return x + 4;
}

static int st_bwd_5(int x)
{
    return x + 5;
}

static int st_bwd_6(int x)
{
    return x + 6;
}

static int st_bwd_7(int x)
{
    return x + 7;
}

static int st_bwd_8(int x)
{
    return x + 8;
}

static inline int st_inl(int x)
{
    return x * 2 + 5;
}

static int st_addr_target(int x)
{
    return x * 7 - 2;
}

static int st_aliased(int x)
{
    return x * 5 + 3;
}

int weak_alias_fn(int x) __attribute__((weak, alias("st_aliased")));

static int st_even(unsigned n)
{
    int result = 1;
    if (n != 0u)
    {
        result = st_odd(n - 1u);
    }
    return result;
}

static int st_odd(unsigned n)
{
    int result = 0;
    if (n != 0u)
    {
        result = st_even(n - 1u);
    }
    return result;
}

int glob_same_tu(int x)
{
    return x * 4 + 9;
}

__attribute__((weak))
int weak_same_tu(int x)
{
    return x * 6 + 11;
}

// Absolute R_X86_64_64 relocations in .rela.data must remain intact.
static int (*st_fn_table[2])(int) = {
    st_bwd,
    st_fwd,
};

// Prefix chunk: > 16 consecutive non-foldable calls (exercises out_pos == i && m_fold == 0 fast path).
int fr_prefix_global(int x)
{
    int acc = 0;
    acc += glob_same_tu(x + 0);
    acc += ext_fn(x + 1);
    acc += glob_same_tu(x + 2);
    acc += ext_fn(x + 3);
    acc += glob_same_tu(x + 4);
    acc += ext_fn(x + 5);
    acc += glob_same_tu(x + 6);
    acc += ext_fn(x + 7);
    acc += glob_same_tu(x + 8);
    acc += ext_fn(x + 9);
    acc += glob_same_tu(x + 10);
    acc += ext_fn(x + 11);
    acc += glob_same_tu(x + 12);
    acc += ext_fn(x + 13);
    acc += glob_same_tu(x + 14);
    acc += ext_fn(x + 15);
    acc += glob_same_tu(x + 16);
    acc += ext_fn(x + 17);
    return acc;
}

// All-foldable burst (> 16 consecutive static-to-static calls, hitting m_keep == 0 chunks).
int fr_all_static_burst(int x)
{
    int acc = 0;
    acc += st_bwd(x + 0);
    acc += st_fwd(x + 1);
    acc += st_bwd_2(x + 2);
    acc += st_bwd_3(x + 3);
    acc += st_bwd_4(x + 4);
    acc += st_bwd_5(x + 5);
    acc += st_bwd_6(x + 6);
    acc += st_bwd_7(x + 7);
    acc += st_bwd_8(x + 8);
    acc += st_inl(x + 9);
    acc += st_bwd(x + 10);
    acc += st_fwd(x + 11);
    acc += st_bwd_2(x + 12);
    acc += st_bwd_3(x + 13);
    acc += st_bwd_4(x + 14);
    acc += st_bwd_5(x + 15);
    acc += st_bwd_6(x + 16);
    acc += st_bwd_7(x + 17);
    acc += st_bwd_8(x + 18);
    acc += st_aliased(x + 19);
    return acc;
}

// Mixed foldable and non-foldable relocations: static calls, static fn-ptr (PC32),
// global/weak/weak-alias/external calls, global fn-ptr (PC32), .data/.bss/.rodata, .rela.data table.
int fr_mixed(int x)
{
    int (*fp_local)(int) = st_addr_target;
    int (*fp_global)(int) = glob_same_tu;
    const char* s = "fold_ok";
    int acc = 0;
    acc += st_bwd(x);
    acc += glob_same_tu(x);
    acc += st_fwd(x);
    acc += weak_same_tu(x);
    acc += st_aliased(x);
    acc += weak_alias_fn(x);
    acc += ext_fn(x);
    acc += fp_local(x);
    acc += fp_global(x);
    acc += st_even((unsigned)(x & 15));
    acc += st_odd((unsigned)(x & 15));
    st_bss += st_data + (int)(unsigned char)s[0];
    acc += st_bss;
    acc += st_fn_table[0](x);
    acc += st_fn_table[1](x);
    acc += st_inl(x);
    return acc;
}

static int st_fwd(int x)
{
    return x * 2 - 3;
}
