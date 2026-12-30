// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Structures and prototypes whose sizes ask for a type that a later declaration completes (#6490, #6172). They were read when something needed them,
// and had the sizes of the types as they were then.
#include "later_types.h"
int printf(const char*, ...);

extern int array[];
int function();
extern int (*pointer)[];
struct Selects
{
    char by_array[_Generic(&array, int (*)[5]: 1, default: 2)];
    char by_function[_Generic(&function, int (*)(int): 3, default: 4)];
    char by_pointer[_Generic(pointer, int (*)[7]: 5, default: 6)];
};
union Open
{
    int n;
    char inner[sizeof(struct { char c[_Generic(&array, int (*)[9]: 7, default: 8)]; })];
};
typedef struct
{
    int n;
    __typeof__(array) x;
} OpenEnd;
int list(int (*p)[_Generic(&array, int (*)[5]: 1, default: 2)]);
int twice(int (*p)[_Generic(&function, int (*)(int): 1, default: 2)], int (*q)(int (*)[_Generic(&array, int (*)[5]: 1, default: 2)]));

int array[3];
int function(double);
extern int (*pointer)[3];
int header_array[3];
int header_function(double);

struct Selects selects;
union Open open;
OpenEnd open_end;
struct HeaderSelects header_selects;
struct HeaderOpen header_open_end;

void later_types(void)
{
    printf("%d %d %d\n", (int)sizeof selects.by_array, (int)sizeof selects.by_function, (int)sizeof selects.by_pointer);
    printf("%d %d\n", (int)sizeof open.inner, (int)sizeof open_end);
    printf("%d %d %d\n", (int)sizeof header_selects.by_array, (int)sizeof header_selects.by_function, (int)sizeof header_open_end);
    printf("%d\n", _Generic(&list, int (*)(int (*)[1]): 1, int (*)(int (*)[2]): 2, default: 3));
    printf("%d\n", _Generic(&twice, int (*)(int (*)[1], int (*)(int (*)[1])): 1, int (*)(int (*)[2], int (*)(int (*)[2])): 2, default: 3));
    printf("%d\n", _Generic(&header_list, int (*)(int (*)[1]): 1, int (*)(int (*)[2]): 2, default: 3));
    printf("%d\n", _Generic(&header_open, int (*)(int (*)[9]): 1, int (*)(int (*)[10]): 2, default: 3));
}
