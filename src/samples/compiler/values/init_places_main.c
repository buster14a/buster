// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of init_places.c, which show the words of their objects.
#include <stdio.h>
#include <string.h>

typedef struct
{
    const char* text;
    long number;
} IpNamed;
typedef struct
{
} IpNone;
int ip_objects[4] = { 1, 2, 3, 4 };

IpNone ip_none(void)
{
    return (IpNone){ };
}

int ip_show(const void* bytes, unsigned long size)
{
    printf("%lu:", size);
    for (unsigned long i = 0; i + 4 <= size; i += 4)
    {
        unsigned word;
        memcpy(&word, (const char*)bytes + i, 4);
        printf(" %x", word);
    }
    printf("\n");
    return (int)size;
}

#define IP_NUMBERS(X) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(10) X(11) X(12) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) X(32) X(33) X(40) X(41) X(42) X(43)
#define IP_DECLARE(number) int ip_static_##number(void), ip_automatic_##number(void), ip_literal_##number(void);
IP_NUMBERS(IP_DECLARE)
int ip_static_34(void), ip_automatic_35(void), ip_automatic_36(void), ip_whole(IpNamed*, IpNamed (*)[2], int);

int main(void)
{
#define IP_CALL(number) printf(#number " %d %d %d\n", ip_static_##number(), ip_automatic_##number(), ip_literal_##number());
    IP_NUMBERS(IP_CALL)
    IpNamed list[2] = { { "a", 1 }, { "b", 2 } };
    IpNamed rows[2][2] = { { { "c", 3 }, { "d", 4 } }, { { "e", 5 }, { "f", 6 } } };
    printf("34 %d 35 %d 36 %d whole %d\n", ip_static_34(), ip_automatic_35(), ip_automatic_36(), ip_whole(list, rows, 1));
    return 0;
}
