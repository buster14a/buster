// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// ISO C17 6.2.2p4-5 internal-linkage inheritance and static-inline deferral (#5394).

// Only unreferenced static-inline functions call this undefined symbol; emitting them fails linking.
int sl_never_defined(int x);

// --- 1. Plain static prototype followed by non-static definition ---
static int sl_plain(int x);
int sl_plain(int x)
{
    return x * 3 + 1;
}

// --- 2. (void) static prototype followed by non-static definition ---
static int sl_void(void);
int sl_void(void)
{
    return 42;
}

// --- 3. Prior static prototype followed by extern definition ---
static int sl_ext_def(int x);
extern int sl_ext_def(int x)
{
    return x + 17;
}

// --- 4. Transitive redeclaration: static -> extern proto -> non-static def ---
static int sl_ext_proto(int x);
extern int sl_ext_proto(int x);
int sl_ext_proto(int x)
{
    return x + 23;
}

// --- 5. Called before definition (materializes lazy proto + SHN_UNDEF -> upgraded to STB_LOCAL) ---
static int sl_called_early(int x);
int sl_run_early(int x)
{
    return sl_called_early(x) + 1;
}
int sl_called_early(int x)
{
    return x * 5 - 2;
}

// --- 6. Special float signature (wf_bind_func_sig_cold) ---
static double sl_fp_sig(double x);
double sl_fp_sig(double x)
{
    return x * 2.5 + 1.0;
}

// --- 7. K&R function definition inheriting prior static prototype ---
static int sl_kr(int a, int b);
int sl_kr(a, b)
int a;
int b;
{
    return a * 10 + b;
}

// --- 8. Empty-parens static prototype refined to (void) then defined ---
static int sl_empty_proto();
int sl_empty_proto(void);
int sl_empty_proto(void)
{
    return 99;
}

// --- 9. Block-scope extern prototype after file-scope static prototype ---
static int sl_block_ext(int x);
int sl_run_block_ext(int x)
{
    extern int sl_block_ext(int x);
    return sl_block_ext(x);
}
int sl_block_ext(int x)
{
    return x + 31;
}

// --- 10. Block-scope local shadowing a file-scope static prototype ---
static int sl_block_shadow(int x);
int sl_run_shadow(int x)
{
    int sl_block_shadow = x + 4;
    return sl_block_shadow;
}
int sl_block_shadow(int x)
{
    return x + 5;
}

// --- 11. static inline prototype followed by non-static definition (live & dead) ---
static inline int sl_sinl_live(int x);
int sl_sinl_live(int x)
{
    return x + 101;
}

static inline int sl_sinl_dead(int x);
int sl_sinl_dead(int x)
{
    return sl_never_defined(x);
}

// --- 12. static prototype followed by inline definition (live & dead) ---
static int sl_plain_to_inl_live(int x);
inline int sl_plain_to_inl_live(int x)
{
    return x + 102;
}

static int sl_plain_to_inl_dead(int x);
inline int sl_plain_to_inl_dead(int x)
{
    return sl_never_defined(x + 1);
}

// --- 13. __attribute__((used)) on prototype or definition stays emitted as STB_LOCAL ---
static int sl_used_on_proto(int x) __attribute__((used));
int sl_used_on_proto(int x)
{
    return x + 201;
}

static int sl_used_on_def(int x);
int sl_used_on_def(int x) __attribute__((used))
{
    return x + 202;
}

static inline int sl_used_inl(int x) __attribute__((used));
int sl_used_inl(int x)
{
    return x + 203;
}

// --- 14. Function returning a function pointer (ret_fnptr path) ---
static int sl_fp_add(int x)
{
    return x + 7;
}
static int sl_fp_sub(int x)
{
    return x - 7;
}
static int (*sl_ret_fp(int sel))(int);
int (*sl_ret_fp(int sel))(int)
{
    return sel != 0 ? sl_fp_add : sl_fp_sub;
}

// --- 15. gnu_inline extern inline must NOT taint a later external definition as STB_LOCAL ---
extern inline __attribute__((gnu_inline)) int sl_gnu_inl(int x)
{
    return x + 1000;
}
int sl_gnu_inl(int x)
{
    return x + 2000;
}

// --- 16. File-scope object: static tentative + extern initializer inherits STB_LOCAL (C17 6.2.2p4) ---
static int sl_obj_ext;
extern int sl_obj_ext = 77;

// --- 17. Control: external function stays STB_GLOBAL ---
int sl_plain_global(int x);
int sl_plain_global(int x)
{
    return x + 300;
}

// --- Entry points called by static_linkage_main.c ---
int sl_check_int(int x)
{
    return sl_plain(x) + sl_void() + sl_ext_def(x) + sl_ext_proto(x) +
           sl_run_early(x) + sl_kr(x, 4) + sl_empty_proto() +
           sl_run_block_ext(x) + sl_run_shadow(x) + sl_block_shadow(x) +
           sl_sinl_live(x) + sl_plain_to_inl_live(x) +
           sl_ret_fp(1)(x) + sl_ret_fp(0)(x) + sl_obj_ext;
}

double sl_check_fp(double x)
{
    return sl_fp_sig(x);
}
