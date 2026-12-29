// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Where each value of an initializer goes, by one walk for static and automatic objects and for the elements of an array without a size
// (#6202, slice C5). init_places_main.c shows what the objects have. No object here has padding.

typedef int IpLanes __attribute__((vector_size(16)));

// Forty structures inside one another, deeper than any fixed table of the walks before (#5607).
#define IP_IN(outer, inner)                                                                                                                         \
    typedef struct                                                                                                                                  \
    {                                                                                                                                               \
        inner in;                                                                                                                                   \
        int behind;                                                                                                                                 \
    } outer;
#define IP_FIVE(a, b, c, d, e, inner) IP_IN(a, inner) IP_IN(b, a) IP_IN(c, b) IP_IN(d, c) IP_IN(e, d)
IP_FIVE(Ip01, Ip02, Ip03, Ip04, Ip05, int)
IP_FIVE(Ip06, Ip07, Ip08, Ip09, Ip10, Ip05)
IP_FIVE(Ip11, Ip12, Ip13, Ip14, Ip15, Ip10)
IP_FIVE(Ip16, Ip17, Ip18, Ip19, Ip20, Ip15)
IP_FIVE(Ip21, Ip22, Ip23, Ip24, Ip25, Ip20)
IP_FIVE(Ip26, Ip27, Ip28, Ip29, Ip30, Ip25)
IP_FIVE(Ip31, Ip32, Ip33, Ip34, Ip35, Ip30)
IP_FIVE(Ip36, Ip37, Ip38, Ip39, Ip40, Ip35)
#define IP_IN5 .in.in.in.in.in
#define IP_IN20 IP_IN5 IP_IN5 IP_IN5 IP_IN5
#define IP_BRACES5(...) { { { { { __VA_ARGS__ } } } } }
#define IP_BRACES20(...) IP_BRACES5(IP_BRACES5(IP_BRACES5(IP_BRACES5(__VA_ARGS__))))

typedef struct
{
    struct
    {
        int x, y;
    };
    int z;
} IpAnonymous;
typedef struct
{
    struct
    {
        struct
        {
            int p, q;
        };
        int r;
    };
    int s;
} IpAnonymousTwice;

// Unions whose members don't start where their first name does, that are inside one another and that stand side by side.
typedef union
{
    unsigned raw;
    struct
    {
        unsigned : 4;
        unsigned mode : 3;
        unsigned : 9;
        unsigned rate : 4;
        unsigned : 12;
    };
} IpRegister;
typedef struct
{
    IpRegister control;
    int next;
    int last;
} IpDevice;
typedef struct
{
    union
    {
        struct
        {
            union
            {
                int a;
                float b;
            };
            int c;
        };
        long l;
    };
    long d;
} IpUnionInUnion;
typedef struct
{
    union
    {
        int a;
        int b;
    };
    union
    {
        int c;
        struct
        {
            int : 8;
            char e;
            short f;
        };
    };
    int d;
} IpUnionsInRow;
typedef union
{
    struct
    {
        int left, right;
    };
    struct
    {
        int from, to;
    };
    int both[2];
} IpRange;
typedef struct
{
    int head;
    struct
    {
        int i;
        union
        {
            int j;
            struct
            {
                char : 8;
                char k;
                short l;
            };
        };
        int m;
    };
    int n;
} IpInStruct;

typedef struct
{
    void* pair[2];
    _Bool flags[2];
    short after;
    int last;
} IpAddresses;
typedef struct
{
    int narrow : 5;
    int wide : 27;
    int next;
} IpBits;
typedef struct
{
    _Complex double z;
    long n;
} IpComplex;
typedef struct
{
    int pair[2];
    int behind;
} IpRow;
typedef struct
{
    const char* text;
    long number;
} IpNamed;
typedef struct
{
} IpNone;

extern IpNone ip_none(void);
extern int ip_show(const void* bytes, unsigned long size);
extern int ip_objects[4];

#define IP_BOTH(number, type, ...)                                                                                                                  \
    int ip_static_##number(void)                                                                                                                    \
    {                                                                                                                                               \
        static type object = __VA_ARGS__;                                                                                                           \
        return ip_show(&object, sizeof(object));                                                                                                    \
    }                                                                                                                                               \
    int ip_automatic_##number(void)                                                                                                                 \
    {                                                                                                                                               \
        type object = __VA_ARGS__;                                                                                                                  \
        return ip_show(&object, sizeof(object));                                                                                                    \
    }                                                                                                                                               \
    int ip_literal_##number(void) { return ip_show(&(type)__VA_ARGS__, sizeof(type)); }
#define IP_ELEMENTS(number, type, ...)                                                                                                              \
    int ip_static_##number(void)                                                                                                                    \
    {                                                                                                                                               \
        static type object[] = __VA_ARGS__;                                                                                                         \
        return ip_show(object, sizeof(object));                                                                                                     \
    }                                                                                                                                               \
    int ip_automatic_##number(void)                                                                                                                 \
    {                                                                                                                                               \
        type object[] = __VA_ARGS__;                                                                                                                \
        return ip_show(object, sizeof(object));                                                                                                     \
    }                                                                                                                                               \
    int ip_literal_##number(void) { return ip_show((type[])__VA_ARGS__, sizeof((type[])__VA_ARGS__)); }

// Deep structures: without braces, with all of them, by a designator, and with values that go on behind it.
IP_BOTH(1, Ip40, { 1, 2, 3, 4 })
IP_BOTH(2, Ip40, IP_BRACES20(IP_BRACES20(7)))
IP_BOTH(3, Ip40, { IP_IN20 IP_IN20 = 5, 6, 7, .behind = 8 })
IP_BOTH(4, Ip17, { { { { { { { { { { { { { { { { { 7, 8 }, 9 }, 10 } } } } } } } } } } } } }, 11 }, 12 })
IP_BOTH(5, Ip18, { 0 })
IP_BOTH(6, Ip20, { .in = { .in = { 3, 4 } }, IP_IN20 = 9 })
IP_ELEMENTS(7, Ip17, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 })
IP_ELEMENTS(8, Ip20, { IP_BRACES20(1), IP_BRACES20(2), [4] IP_IN20 = 5 })

// Braces around an anonymous member hold all of it, for the count too (#6890).
IP_ELEMENTS(10, IpAnonymous, { { { 1, 2 }, 3 }, 4, 5, 6, { { 7 }, 8 } })
IP_ELEMENTS(11, IpAnonymous, { 1, 2, 3, { 4 }, { { 5, 6 } }, 7 })
IP_ELEMENTS(12, IpAnonymousTwice, { { { { 1, 2 }, 3 }, 4 }, { { { 5 } }, 6 }, 7, 8, 9, 10 })

// A union takes one value, whatever its members look like.
IP_BOTH(20, IpDevice, { 5, 7, 9 })
IP_BOTH(21, IpDevice, { { 5 }, 7, 9 })
IP_BOTH(22, IpDevice, { { .raw = 0xffffffff, .mode = 5 }, 7 })
IP_BOTH(23, IpDevice, { .control.mode = 5, .control.rate = 9, 7 })
IP_ELEMENTS(24, IpRegister, { 1, 2, 3, { .rate = 4 }, 5 })
IP_ELEMENTS(25, IpDevice, { 1, 2, 3, 4, 5, 6, { 7 } })
IP_ELEMENTS(26, IpUnionInUnion, { 1, 2, 3, 4, 5, 6, { .l = 7, 3 }, { .a = 1, .l = 2, .c = 3, 4 } })
IP_ELEMENTS(27, IpUnionsInRow, { 1, 2, 3, 4, 5, 6, { .a = 1, .e = 2, 3, 4 }, { .e = 2, .c = 5 }, { .c = 5, .e = 2 }, { .b = 7, 8 } })
IP_ELEMENTS(28, IpRange, { 1, 2, 3, 4, { .to = 5 }, { .right = 6, .from = 7, 8 }, { { 9 } } })
IP_ELEMENTS(29, IpInStruct, { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, { .j = 1, .k = 2, 3, 4, 5 }, { .k = 1, .j = 2, 3, 4 } })

// The first value of a vector may be a whole one, and the braces of a scalar, a bit-field too, may have others inside.
IP_BOTH(30, IpLanes, { (IpLanes){ 1, 2, 3, 4 } })
IP_BOTH(31, IpBits, { { { 5 } }, { { 6 } }, { { 7 }, 8 } })
IP_BOTH(32, IpBits, { .wide = 9, .narrow = { 3 }, .wide = { }, 4 })

// A complex number's braces hold its two parts, or one value. A function that has no other complex number is the optimizer's.
IP_BOTH(40, IpComplex, { { 1.5, 2.5 }, 3 })
IP_ELEMENTS(41, IpComplex, { { 1.5, 4 }, 5, 6, { { 7 }, 8 }, [3].z = { 9, 10 }, 11 })

// Rows behind a range of them (#6918): the range's row is copied, and none of those that come after it.
IP_ELEMENTS(42, IpRow, { [1 ... 3] = { { 1, 2 }, 3 }, { { 4, 5 }, 6 }, { { 7, 8 }, 9 } })
IP_ELEMENTS(43, IpRow, { { { 1, 2 }, 3 }, [2 ... 4] = { { 4, 5 }, 6 }, { { 7 } }, [0 ... 1] = { { 8, 9 }, 10 }, { { 11, 12 }, 13 }, { { 14 }, 15 } })

// A value replaces an earlier one whole, in each element of a range (C17 6.7.9p19).
IP_ELEMENTS(33, IpBits, { [0 ... 3] = { 1, 2, 3 }, [1 ... 2].wide = { 4, 5 }, [1].narrow = { } })
int ip_static_34(void)
{
    static IpNamed object[] = { [0 ... 2] = { "abc", 5 }, [1].text = { 0 }, [2].text = { }, [0].number = { 6, 7 } };
    return object[0].text[1] * 1000 + (object[1].text == 0) * 100 + (object[2].text == 0) * 10 + (int)(object[0].number + object[1].number);
}

// An array inside an object has no value of its own: a compound literal is an address there, which its first element may hold.
int ip_automatic_35(void)
{
    IpAddresses object = { (void*[2]){ &ip_objects[1], &ip_objects[2] }, .flags = (_Bool[2]){ 0, 1 }, 3, 4 };
    return (*(void**)object.pair[0] == &ip_objects[1]) * 10000 + (object.pair[1] == 0) * 1000 + object.flags[0] * 100 + object.flags[1] * 10 + object.after + object.last;
}

// A structure without members has no byte to store: the next member is where it is.
int ip_automatic_36(void)
{
    struct
    {
        IpNone none;
        int number;
    } object = { .number = 9, .none = ip_none() }, later;
    later.number = 8;
    later.none = ip_none();
    return object.number * 10 + later.number;
}

// Structures by an expression, whose type is read from the names in it.
int ip_whole(IpNamed* pointer, IpNamed (*rows)[2], int i)
{
    struct
    {
        IpNamed in;
        IpNamed* to;
    } holder = { pointer[i], &rows[1][0] };
    IpNamed list[] = { *pointer, pointer[1], (*rows)[1], *rows[1], ((&holder)->in), (*(&holder)).in, *holder.to, *(&holder)->to, ((&*holder.to)[1]), rows[i][0], (i ? holder.in : *pointer), ({ holder.in; }), "last", 9 };
    long sum = 0;
    for (unsigned long k = 0; k < sizeof(list) / sizeof(list[0]); k += 1)
    {
        sum = sum * 7 + list[k].number + list[k].text[0];
    }
    return (int)(sum % 1000003) + (int)(sizeof(list) / sizeof(list[0]));
}
