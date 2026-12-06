// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions stay in this order for check_test_program_volatile_reads' frozen access expectations.

long narrow_local(unsigned value)
{
    volatile unsigned local = value;
    return (unsigned char)local;
}

void discard_local(unsigned value)
{
    volatile unsigned local = value;
    (void)local;
}

void discard_parameter(volatile unsigned value)
{
    (void)value;
}

unsigned twice_local(unsigned value)
{
    volatile unsigned local = value;
    return local + local;
}

struct Pair
{
    int a;
    int b;
};

void discard_record(volatile struct Pair* pointer)
{
    (void)*pointer;
}

void discard_comma(volatile struct Pair* pointer)
{
    (void)(*pointer, *pointer);
}

void discard_conditional(volatile struct Pair* a, volatile struct Pair* b, int choose)
{
    (void)(choose ? *a : *b);
}

void discard_mixed_conditional(volatile struct Pair* a, struct Pair* b, int choose)
{
    (void)(choose ? *a : *b);
}

void discard_plain(struct Pair* pointer)
{
    (void)*pointer;
}

struct VolatileMember
{
    volatile int a;
    int b;
};

void discard_unqualified(struct VolatileMember* pointer)
{
    (void)*pointer;
}

struct Odd
{
    unsigned char bytes[13];
};

void discard_odd(volatile struct Odd* pointer)
{
    (void)*pointer;
}

struct Large
{
    unsigned char bytes[4099];
};

void discard_large(volatile struct Large* pointer)
{
    (void)*pointer;
}

void assign_record(volatile struct Pair* destination, const struct Pair* source)
{
    (void)(*destination = *source);
}

void discard_address(volatile struct Pair* pointer)
{
    (void)&*pointer;
}

void discard_size(volatile struct Pair* pointer)
{
    (void)sizeof(*pointer);
}

void discard_statement(volatile struct Pair* pointer)
{
    (void)({ *pointer; });
}

void discard_selected(volatile struct Pair* pointer)
{
    (void)__builtin_choose_expr(1, *pointer, *(struct Pair*)0);
}

void discard_compound(volatile unsigned* count)
{
    (void)(volatile struct Pair){ (int)++*count, 7 };
}

void discard_conditional_assignment(volatile struct Pair* destination, const struct Pair* source, volatile struct Pair* alternate, int choose)
{
    (void)(choose ? (*destination = *source) : *alternate);
}

void discard_cast(volatile struct Pair* pointer)
{
    (void)(struct Pair)*pointer;
}

void discard_qualified_cast(volatile struct Pair* pointer)
{
    (void)(volatile struct Pair)*pointer;
}

union DiscardUnion
{
    int member;
};

void discard_union_cast(volatile int* pointer)
{
    (void)(union DiscardUnion)*pointer;
}
