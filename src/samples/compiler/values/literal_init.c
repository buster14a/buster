// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compound literals that initialize whole static objects (#6664): the literal's type says how its list is read. An open array has the
// literal's size, a vector has the bits of a literal of another vector type, and an array literal is an address where the member is a pointer.
// A complex object converts the value of a literal of another arithmetic type, and a constant can be read back from what a literal made.
// Behind each open array stands an object that a wrong size would move into it.
#include <stddef.h>
int printf(const char*, ...);

typedef struct A
{
    int a;
    int b;
} A;
typedef struct Pointers
{
    int* p[2];
    A* q[2];
    int k;
} Pointers;
typedef int Open[];
typedef int I4 __attribute__((vector_size(16)));
typedef float F4 __attribute__((vector_size(16)));
typedef short S8 __attribute__((vector_size(16)));
typedef _Complex double Z;
typedef _Complex float ZF;
typedef void (*Function)(void);
enum E
{
    E0,
    E5 = 5,
};

static void first(void)
{
    printf("first\n");
}
static void second(void)
{
    printf("second\n");
}

int li_open[] = (int[3]){ 1 };
static int li_behind_open = 77;
static int li_parens[] = ((int[4]){ [1] = 2 });
int li_behind_parens = 78;
static int li_counted[] = (int[]){ 1, 2 }, li_between = 3, li_second[] = (int[3]){ 4 }, li_last = 5;
Open li_typedef = (Open){ 1, 2, 3 };
static Open li_typedef_sized = (int[5]){ 4 };
int li_rows[][2] = (int[][2]){ { 1, 2 }, { 3 } };
int li_sized_rows[2][2] = (int[2][2]){ [1] = { 7 } };
extern int li_declared[];
int li_declared[] = (int[4]){ 9 };
A li_records[] = (A[3]){ { 1 }, { 2, 3 } };
enum E li_enums[] = (enum E[]){ E5, E0, E5 };
_Bool li_bools[] = (_Bool[4]){ 3, 0, 1 };
int li_aligned[] __attribute__((aligned(64))) = (int[2]){ 1 };
int li_behind_aligned = 11;
_Thread_local int li_thread[] = (int[3]){ 5 };
static _Thread_local A li_thread_record = (A){ 6, 7 };

char li_text[] = (char[]){ "abc" };
char li_long_text[] = (char[6]){ "ab" };
static char li_text_parens[] = ((char[5]){ "z" });
const char li_const_text[] = (const char[]){ "de" };
wchar_t li_wide[] = (wchar_t[]){ L"xyz" };

I4 li_int_bits = (F4){ 1, 2 };
static F4 li_float_bits = (I4){ 1, 0x3f800000 };
S8 li_short_bits = ((I4){ 65537, -1 });
I4 li_lanes = (I4){ 1, 2, 3 };

const A li_const = (A){ 1, 2 };
A li_from_const = (const A){ 3, 4 };
A li_ranges[4] = { [0 ... 2] = (A){ 1, 2 }, [1].b = 9 };
const char* const li_names[] = (const char* const[]){ "a", "bc" };
Function li_functions[] = (Function[2]){ first, second };
int* li_addresses[3] = { (int[2]){ 1, 2 }, (int[]){ 3, 4, 5 } };
int* li_address_list[] = (int*[]){ &li_behind_open, li_rows[1], (int[]){ 4, 5 } };
Pointers li_pointers = { (int[2]){ 1, 2 }, (int[1]){ 3 }, (A[2]){ { 5, 6 } }, (A[1]){ { 7, 8 } }, 9 };
size_t li_sizes[] = (size_t[]){ sizeof(li_open), sizeof(li_typedef), sizeof(li_long_text) };

// GNU C's __extension__ before a literal and inside its parentheses, arrays without an element, and sizes from an earlier declaration.
int li_extension[] = __extension__ (int[]){ 1, 2 };
int li_extension_sized[3] = (__extension__ ((int[3]){ 3, 4 }));
A li_extension_record = __extension__ (A){ 5, 6 };
I4 li_extension_bits = __extension__ (F4){ 1 };
Pointers li_extension_members = { __extension__ (int[2]){ 1, 2 }, 0, (__extension__ (A[2]){ { 3, 4 } }), 0, 7 };
int li_none[] = (int[]){};
int li_behind_none = 15;
A li_no_records[] = (A[]){};
A li_zero_record = (A){};
extern int li_known_size[3];
int li_known_size[] = (int[]){ 1, 2, 3 };
int li_behind_known_size = 16;

Z li_complex = (Z){ 1, 2 };
Z li_from_int = (int){ 1 };
Z li_from_cut = (int){ 1.5 };
static Z li_from_float = (float){ 0.1 };
Z li_from_narrow = (ZF){ 0.1 };
ZF li_from_wide = ((Z){ 0.1 });
_Thread_local Z li_thread_complex = (long){ 3 };

// What one value of a list fills: a whole complex number, a vector of any type of its size, and a structure of the element's type.
Z li_complexes[] = (Z[]){ 1, { 2, 3 }, (int){ 4 }, (ZF){ 5, 6 } };
int li_behind_complexes = 17;
Z li_two_complexes[2] = (Z[]){ 1, 2 };
I4 li_vectors[] = (I4[]){ (F4){ 1 }, (I4){ 2 }, { 3 }, __extension__ (F4){ 4 } };
int li_behind_vectors = 18;
A li_mixed[] = (A[]){ (A){ 1, 2 }, 3, 4, { 5 }, __extension__ (A){ 6 } };
int li_behind_mixed = 19;

static const A li_source = (A){ 21, 22 };
static const Z li_complex_source = (int){ 2.5 };
int li_read_back = li_source.b + 1;
Z li_complex_back = li_complex_source;

// Arrays without a size whose elements name more literals, which lie behind the array.
int* li_nested[] = (int*[]){ (int[]){ 1, 2 }, (int[3]){ 3 }, 0, (int[]){ 4, 5, 6 } };
int li_behind_nested = 12;
int** li_nested_twice[] = (int**[]){ (int*[]){ (int[]){ 21 }, (int[]){ 22, 23 } }, (int*[2]){ &li_behind_nested } };
int li_behind_nested_twice = 13;
const char* li_strings[] = (const char*[]){ "abc", "abc", "de" "f", (char[]){ "local" } };
int li_behind_strings = 14;

static void dump(const char* name, const volatile void* object, size_t size)
{
    const volatile unsigned char* const bytes = object;
    printf("%s %zu:", name, size);
    for (size_t i = 0; i < size; i += 1)
    {
        printf("%02x", bytes[i]);
    }
    printf("\n");
}
#define DUMP(object) dump(#object, &object, sizeof(object))

static inline int li_inline(int i)
{
    static int list[] = (int[3]){ 7, 8 };
    static A record = (A){ 1, 2 };
    list[2] += i;
    record.a += 1;
    return list[0] + list[2] * 100 + record.a * 10000 + (int)sizeof(list) * 1000000;
}

void li_locals(void)
{
    static int counted[] = (int[]){ 1, 2, 3 }, longer[] = (int[4]){ 5 };
    static int behind = 80;
    static A records[] = (A[]){ { 1, 2 }, { 3, 4 } };
    static const char text[] = (const char[]){ "hello" };
    static Open open = (Open){ 6, 7 };
    static char texts[][3] = (char[][3]){ "ab", "c" };
    static I4 bits = (F4){ 1, 2 };
    static int extension[] = __extension__ (int[]){ 8, 9 };
    static A record = __extension__ (A){ 3 };
    static int none[] = (int[]){};
    static int behind_none = 81;
    DUMP(extension);
    DUMP(record);
    DUMP(none);
    DUMP(behind_none);
    DUMP(counted);
    DUMP(longer);
    DUMP(behind);
    DUMP(records);
    DUMP(text);
    DUMP(open);
    DUMP(texts);
    DUMP(bits);
}

// The same count for automatic arrays, whose size decides where the next object lies.
int li_automatic_counts(F4 v, A a)
{
    I4 vectors[] = { (F4){ 1 }, v, { 3 } };
    A records[] = { a, 3, 4, __extension__ (A){ 5, 6 }, a };
    int behind = 7;
    return (int)(sizeof(vectors) + sizeof(records)) * 1000 + vectors[2][0] * 100 + records[3].b * 10 + behind;
}

// buster-opt leaves a complex value and an automatic array from a literal to -O0's code. They have a function of their own, so that the static
// objects above take B1's.
void li_unoptimized(void)
{
    static Z complex = (int){ 4.5 };
    static Z complexes[] = { 1, 2, 3 };
    const Z automatic[] = { 4, { 5, 6 }, 7 };
    const int open[] = (const int[]){ 1, 2, 3 };
    DUMP(complexes);
    DUMP(automatic);
    DUMP(complex);
    DUMP(open);
}

// The same rule for the members of an automatic object, whose literals are automatic, too.
int li_automatic(int x)
{
    Pointers o = { (int[2]){ x, 2 }, (int[1]){ 3 }, (A[2]){ { 5, x } }, (A[1]){ { 7, 8 } }, 9 };
    int* list[3] = { (int[2]){ 1, x }, (int[]){ 3, 4, 5 } };
    struct
    {
        I4 v;
        int k;
    } bits = { (F4){ 1, 2 }, 3 };
    return o.p[0][0] + o.p[0][1] * 10 + o.p[1][0] * 100 + o.q[0][0].b * 1000 + o.q[1][0].b * 10000 + o.k * 100000 + list[0][1] * 1000000 + list[1][2] * 10000000 +
           (bits.v[1] == 0x40000000 && bits.k == 3) * 100000000;
}

void li_run(void)
{
    DUMP(li_open);
    DUMP(li_behind_open);
    DUMP(li_parens);
    DUMP(li_behind_parens);
    DUMP(li_counted);
    DUMP(li_between);
    DUMP(li_second);
    DUMP(li_last);
    DUMP(li_typedef);
    DUMP(li_typedef_sized);
    DUMP(li_rows);
    DUMP(li_sized_rows);
    DUMP(li_declared);
    DUMP(li_records);
    DUMP(li_enums);
    DUMP(li_bools);
    DUMP(li_aligned);
    DUMP(li_behind_aligned);
    DUMP(li_thread);
    DUMP(li_thread_record);
    DUMP(li_text);
    DUMP(li_long_text);
    DUMP(li_text_parens);
    DUMP(li_const_text);
    DUMP(li_wide);
    DUMP(li_int_bits);
    DUMP(li_float_bits);
    DUMP(li_short_bits);
    DUMP(li_lanes);
    DUMP(li_const);
    DUMP(li_from_const);
    DUMP(li_ranges);
    DUMP(li_sizes);
    DUMP(li_extension);
    DUMP(li_extension_sized);
    DUMP(li_extension_record);
    DUMP(li_extension_bits);
    printf("%d %d %d\n", li_extension_members.p[0][1], li_extension_members.q[0][0].b, li_extension_members.k);
    DUMP(li_none);
    DUMP(li_behind_none);
    DUMP(li_no_records);
    DUMP(li_zero_record);
    DUMP(li_known_size);
    DUMP(li_behind_known_size);
    DUMP(li_complex);
    DUMP(li_from_int);
    DUMP(li_from_cut);
    DUMP(li_from_float);
    DUMP(li_from_narrow);
    DUMP(li_from_wide);
    DUMP(li_thread_complex);
    DUMP(li_read_back);
    DUMP(li_complex_back);
    DUMP(li_complexes);
    DUMP(li_behind_complexes);
    DUMP(li_two_complexes);
    DUMP(li_vectors);
    DUMP(li_behind_vectors);
    DUMP(li_mixed);
    DUMP(li_behind_mixed);
    printf("%d\n", li_automatic_counts((F4){ 2 }, (A){ 8, 9 }));
    DUMP(li_behind_nested);
    DUMP(li_behind_nested_twice);
    DUMP(li_behind_strings);
    printf("%zu %d %d %d %d\n", sizeof(li_nested), li_nested[0][1], li_nested[1][2], li_nested[2] == 0, li_nested[3][2]);
    printf("%zu %d %d %d\n", sizeof(li_nested_twice), *li_nested_twice[0][0], li_nested_twice[0][1][1], *li_nested_twice[1][0]);
    printf("%zu %s %s %s %s\n", sizeof(li_strings), li_strings[0], li_strings[1], li_strings[2], li_strings[3]);
    printf("%zu %s %s\n", sizeof(li_names), li_names[0], li_names[1]);
    li_functions[0]();
    li_functions[1]();
    printf("%d %d %d\n", li_addresses[0][1], li_addresses[1][2], li_addresses[2] == 0);
    printf("%zu %d %d %d\n", sizeof(li_address_list), *li_address_list[0], *li_address_list[1], li_address_list[2][1]);
    printf("%d %d %d %d %d\n", li_pointers.p[0][1], li_pointers.p[1][0], li_pointers.q[0][0].b, li_pointers.q[1]->a, li_pointers.k);
    printf("%d %d\n", (int)((size_t)li_aligned % 64), li_inline(1));
    printf("%d %d\n", li_inline(2), li_automatic(4));
    li_locals();
    li_unoptimized();
}
