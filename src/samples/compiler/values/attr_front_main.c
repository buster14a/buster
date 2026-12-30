// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for attr_front.c: calls each function at eight depths of the stack, so that none is aligned by luck.
int printf(const char*, ...);
int af_buffer(void), af_two(void), af_each(void), af_lists(void), af_static(void), af_named_type(void), af_of_type(void), af_case(int n), af_const(int n), af_typedef(void);
int af_cleanup(void), af_statements(int n), af_functions(void);

static void show(int depth)
{
    volatile char room[16 * depth + 1];
    room[0] = (char)depth;
    printf("%d: %d %d %d %d %d %d %d", room[0], af_buffer(), af_two(), af_each(), af_lists(), af_static(), af_named_type(), af_of_type());
    printf(" %d %d %d %d %d %d %d\n", af_case(1), af_const(1), af_typedef(), af_cleanup(), af_statements(0), af_statements(1), af_functions());
}

int main(void)
{
    for (int depth = 0; depth < 8; depth += 1)
    {
        show(depth);
    }
    return 0;
}
