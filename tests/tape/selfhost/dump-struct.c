// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: __builtin_dump_struct, as c_check_attested_test.c's census of CheckInput's fields calls it: a record of members
// of every shape the path spells (typedef names, size_t's and a typedef's of it, pointers with their const levels,
// _Bool, narrow signed and unsigned integers, a nested record by its typedef and by its tag, an anonymous member's
// fields, bit-fields and an unnamed one, an array, a 128-bit integer), printed through a printer that hashes its format
// and each argument by its conversion (a string's bytes, a pointer's offset in the record), with the record's
// pointer, the printer's name and an object's address as the call's arguments. run's value is clang -O0's.
typedef unsigned long size_t;
typedef size_t usize;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct Inner Inner;
struct Inner
{
    int a;
    unsigned short b;
};

struct Outer
{
    u32 count;
    const u8* bytes;
    char* name;
    _Bool flag;
    signed char small;
    unsigned char tiny;
    short half;
    long wide;
    unsigned long long huge;
    size_t size;
    usize usize_value;
    Inner inner;
    struct Inner direct;
    struct
    {
        int x;
        int y;
    };
    unsigned bits : 3;
    int signed_bits : 5;
    unsigned : 0;
    unsigned long long long_bits : 40;
    u32 array[4];
    void* opaque;
    int** pointers;
    const int* const constant;
    __int128 big;
};

static const char* dump_base;

static unsigned long dump_mix(unsigned long h, unsigned long value)
{
    return (h ^ value) * 1099511628211ul;
}

static unsigned long dump_text(unsigned long h, const char* text, unsigned long most)
{
    if (text == 0)
    {
        text = "(null)";
    }
    for (unsigned long i = 0; i < most && text[i] != 0; i += 1)
    {
        h = dump_mix(h, (unsigned char)text[i]);
    }
    return h;
}

static int dump_printer(unsigned long* h, const char* format, ...)
{
    __builtin_va_list list;
    __builtin_va_start(list, format);
    *h = dump_text(*h, format, ~0ul);
    for (const char* f = format; *f != 0; f += 1)
    {
        if (*f == '%')
        {
            f += 1;
            unsigned long most = ~0ul;
            if (*f == '.')
            {
                most = 32;
                f += 3;
            }
            int longs = 0;
            int shorts = 0;
            while (*f == 'l' || *f == 'z' || *f == 'h' || *f == 't' || *f == 'j')
            {
                longs += *f == 'l' || *f == 'z' || *f == 't' || *f == 'j';
                shorts += *f == 'h';
                f += 1;
            }
            if (*f == 's')
            {
                *h = dump_text(*h, __builtin_va_arg(list, const char*), most);
            }
            else if (*f == 'p')
            {
                // (A pointer into the record by its offset, any other by whether it is null: frames differ.)
                const char* const p = __builtin_va_arg(list, const char*);
                const unsigned long offset = (unsigned long)(p - dump_base);
                *h = dump_mix(*h, p == 0 ? 7u : offset < sizeof(struct Outer) ? offset : 9u);
            }
            else if (longs != 0)
            {
                *h = dump_mix(*h, __builtin_va_arg(list, unsigned long));
            }
            else
            {
                *h = dump_mix(*h, (unsigned)__builtin_va_arg(list, int) + (unsigned)shorts * 1000u);
            }
        }
    }
    __builtin_va_end(list);
    return 0;
}

long run(long x)
{
    static int target = 5;
    int* pointer = &target;
    struct Outer o = {
        .count = (u32)x * 3u,
        .bytes = (const u8*)"bytes",
        .name = 0,
        .flag = x > 0,
        .small = (signed char)(-x),
        .tiny = (unsigned char)(x + 200),
        .half = (short)(x * -100),
        .wide = x * -100000,
        .huge = (unsigned long long)x << 40,
        .size = (size_t)x + 1u,
        .usize_value = (usize)x + 2u,
        .inner = { .a = (int)x, .b = 7 },
        .direct = { .a = -(int)x, .b = 9 },
        .x = 11,
        .y = (int)x,
        .bits = (unsigned)x & 7u,
        .signed_bits = (int)x,
        .long_bits = (unsigned long long)x * 12345u,
        .array = { 1, 2, 3, (u32)x },
        .opaque = 0,
        .pointers = &pointer,
        .constant = 0,
        .big = (__int128)x << 70,
    };
    o.opaque = &o.count;
    dump_base = (const char*)&o;
    unsigned long h = 14695981039346656037ul;
    __builtin_dump_struct(&o, dump_printer, &h);
    return (long)h;
}
