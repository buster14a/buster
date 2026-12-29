// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The sections attributes add (#5572): constructors and destructors with and without priorities, and section(...)
// on read-only, writable, zero, .bss.*-named, .rodata.*-named and relocated objects. the suite compares each added
// section's name, type and flags with clang's.

__attribute__((constructor(101))) static void as_a(void)
{
}

__attribute__((constructor)) void as_b(void)
{
}

__attribute__((destructor(200))) static void as_c(void)
{
}

__attribute__((constructor(65535))) static void as_d(void)
{
}

__attribute__((section("as_cmds"), used)) static const int as_k1 = 1;
__attribute__((section("as_rw"), used)) static int as_k2 = 2;
__attribute__((section("as_zz"), used)) static int as_k3;
__attribute__((section(".bss.as_foo"), used)) static int as_k4;
__attribute__((section(".rodata.as_x"), used)) static const int as_k5 = 5;
__attribute__((section("as_ptrs"), used)) static const void* as_k6 = &as_k5;
// A section name longer than the writer's old 80-byte name buffer, holding a relocated pointer so that its .rela
// name is long too (the fuzzer's stack-buffer-overflow in wf_extra_write_cold).
__attribute__((section("as_long_name_xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"))) int as_long_value = 7;
__attribute__((section("as_long_name_xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"))) int* as_long_ptr = &as_long_value;

// Functions placed in custom executable sections (#5792).
__attribute__((section(".text.as_hot"))) int as_fn_hot(int x)
{
    return x + as_long_value;
}

__attribute__((section("as_custom_sec"))) int as_fn_custom(int x)
{
    return as_fn_hot(x) + 1;
}
