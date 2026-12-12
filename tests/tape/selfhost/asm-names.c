// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: names in inline assembly's templates, as x86_semantics_test.c's trampoline writes them: a naked function's
// Intel-syntax template reads and writes `used` static objects by their names (`[rip + name]`), calls a `used` static
// function by its name, and defines a label the object names, whose address a later function's template takes
// (`leaq name(%rip)`) and run calls. run's value is clang -O0's.
static __attribute__((used)) long asm_names_value;
static __attribute__((used)) long asm_names_scratch;
static __attribute__((used)) unsigned char asm_names_wide;

static __attribute__((used, noinline)) long asm_names_helper(long x)
{
    return x * 7 + asm_names_wide;
}

static __attribute__((naked, noinline)) long asm_names_triple(long x)
{
    __asm__ volatile(".intel_syntax noprefix\n"
                     "mov qword ptr [rip + asm_names_value], rdi\n"
                     "cmp byte ptr [rip + asm_names_wide], 0\n"
                     "je .Lasm_names_plain\n"
                     "add rdi, 1000\n"
                     ".Lasm_names_plain:\n"
                     "push rbx\n"
                     "lea rbx, [rdi + rdi * 2]\n"
                     "add rbx, qword ptr [rip + asm_names_scratch]\n"
                     "call asm_names_helper\n"
                     "add rax, rbx\n"
                     "pop rbx\n"
                     "ret\n"
                     "asm_names_after:\n"
                     "mov eax, 77\n"
                     "add rax, qword ptr [rip + asm_names_value]\n"
                     "ret\n"
                     ".att_syntax prefix\n");
}

static long asm_names_after_address(void)
{
    long address;
    __asm__("leaq asm_names_after(%%rip), %0" : "=r"(address));
    return address;
}

long run(long x)
{
    asm_names_scratch = x * 5;
    asm_names_wide = (unsigned char)(x < 0);
    long r = asm_names_triple(x);
    long (*const after)(void) = (long (*)(void))asm_names_after_address();
    r = r * 1000 + after();
    r = r * 1000 + asm_names_value;
    return r;
}
