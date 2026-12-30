// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Block-scope extern visibility under #pragma GCC visibility and __attribute__((visibility(...))) (#6378):
// covers ordinary, static (called and unused), static inline, C99 inline with external definition, extern inline,
// always_inline, dead branches, statement expressions, no-extern-keyword function prototypes, TLS, multi-declarator
// leading/trailing attributes, first-visibility-wins (including push(default) and visibility("default")), and
// shadowing by parameters and locals. Every symbol's st_other and linked output must match clang on both drivers.
#pragma GCC visibility push(hidden)
int vb_ord(void)
{
    extern int vb_ord_v;
    extern int vb_ord_f(void);
    return vb_ord_v + vb_ord_f();
}
static int vb_st_used(void)
{
    extern int vb_st_v;
    return vb_st_v;
}
static int vb_st_unused(void)
{
    extern int vb_st_un_v;
    return vb_st_un_v;
}
static inline int vb_si_used(void)
{
    extern int vb_si_v;
    extern int vb_si_f(void);
    return vb_si_v + vb_si_f();
}
inline int vb_c99_ext(void)
{
    extern int vb_c99_v;
    return vb_c99_v;
}
extern inline int vb_c99_ext(void);
extern inline int vb_ext_inl(void)
{
    extern int vb_ext_inl_v;
    return vb_ext_inl_v;
}
static __attribute__((always_inline)) inline int vb_ai_used(void)
{
    extern int vb_ai_v;
    extern int vb_ai_f(void);
    return vb_ai_v + vb_ai_f();
}
int vb_dead_if0(void)
{
    if (0)
    {
        extern int vb_dead_v;
        return vb_dead_v;
    }
    return (int)sizeof(({ extern int vb_sizeof_v; vb_sizeof_v; }));
}
int vb_no_extern_kw(void)
{
    int vb_proto_f(void);
    return vb_proto_f();
}
int vb_tls_fn(void)
{
    extern __thread int vb_tls_v;
    return vb_tls_v;
}
int vb_block_attr_default(void)
{
    extern int vb_blk_def_v __attribute__((visibility("default")));
    int vb_blk_def_f(void) __attribute__((visibility("default")));
    return vb_blk_def_v + vb_blk_def_f();
}
int vb_later_def_user(void)
{
    extern int vb_later_def_v;
    extern int vb_later_tent_v;
    extern int vb_later_def_f(void);
    return vb_later_def_v + vb_later_tent_v + vb_later_def_f();
}
#pragma GCC visibility pop

// Uses and definitions outside the hidden block still keep the hidden visibility set inside each body above.
extern int vb_st_un_v;
extern int vb_dead_v;
extern int vb_sizeof_v;
int vb_later_def_v = 41;
int vb_later_tent_v;
int vb_later_def_f(void)
{
    return 43;
}
int vb_use_all_after(void)
{
    return vb_st_used() + vb_si_used() + vb_ai_used() + vb_st_un_v + vb_dead_v + vb_sizeof_v;
}

// Block-scope leading and trailing visibility attributes outside any pragma.
int vb_in_body_attrs(void)
{
    __attribute__((visibility("hidden"))) extern int vb_ma, vb_mb;
    extern int vb_mc __attribute__((visibility("protected"))), vb_md;
    return vb_ma + vb_mb + vb_mc + vb_md;
}

// First explicit visibility stays: push(default) and push(protected) before a hidden block-scope extern.
#pragma GCC visibility push(default)
extern int vb_first_def;
#pragma GCC visibility pop
#pragma GCC visibility push(protected)
extern int vb_first_prot;
#pragma GCC visibility pop
extern int vb_first_none;
#pragma GCC visibility push(hidden)
int vb_check_first(void)
{
    extern int vb_first_def;
    extern int vb_first_prot;
    extern int vb_first_none;
    return vb_first_def + vb_first_prot + vb_first_none;
}
#pragma GCC visibility pop

// Shadowing by parameters or local variables must never give visibility to a file-scope name,
// and a for-header declaration shadowing a file-scope typedef ends at the loop's close.
typedef int VbInt;
#pragma GCC visibility push(hidden)
int vb_for_shadow_typedef(void)
{
    for (int VbInt = 0; VbInt < 1; VbInt += 1)
    {
    }
    extern VbInt vb_for_td_v;
    return vb_for_td_v;
}
int vb_shadow_param(int vb_not_hidden)
{
    int vb_not_hidden_local = 1;
    static int vb_not_hidden_static = 2;
    return vb_not_hidden + vb_not_hidden_local + vb_not_hidden_static;
}
#pragma GCC visibility pop
extern int vb_not_hidden;
extern int vb_not_hidden_local;
extern int vb_not_hidden_static;
int vb_use_unshadowed(void)
{
    return vb_not_hidden + vb_not_hidden_local + vb_not_hidden_static;
}

// A table of more than the 262,144 tokens that a tile holds, behind a pragma: its initializer is streamed, and its default visibility is
// explicit, so that the block's declaration doesn't hide it.
struct VbRow
{
    int a;
    const char *b;
};
#define VB_8(...) __VA_ARGS__, __VA_ARGS__, __VA_ARGS__, __VA_ARGS__, __VA_ARGS__, __VA_ARGS__, __VA_ARGS__, __VA_ARGS__
#define VB_64(...) VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__), VB_8(__VA_ARGS__)
#define VB_512(...) VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__), VB_64(__VA_ARGS__)
#define VB_4096(...) VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__), VB_512(__VA_ARGS__)
#pragma GCC visibility push(default)
struct VbRow vb_big[] = {
    VB_4096({ 0, "a1" }), VB_4096({ 1, "d" }), VB_4096({ 2, "g" }), VB_4096({ 3, "j" }),
    VB_4096({ 4, "b1" }), VB_4096({ 5, "e" }), VB_4096({ 6, "h" }), VB_4096({ 7, "k" }),
    VB_4096({ 8, "c1" }), VB_4096({ 9, "f" }), VB_4096({ 10, "i" }), VB_4096({ 11, "l" }),
    { 12, "end" },
};
#pragma GCC visibility pop
#pragma GCC visibility push(hidden)
int vb_big_sum(void)
{
    extern struct VbRow vb_big[];
    int sum = 0;
    for (int i = 0; i <= 49152; i += 1)
    {
        sum += vb_big[i].a * vb_big[i].b[0];
    }
    return sum;
}
#pragma GCC visibility pop
