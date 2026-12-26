// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pointers of more levels than a type's word counts, seven to an object and four to a function (#6077): read, written,
// stepped, passed and told apart by each level's qualifiers. No enum here is used before its body: the engine looks a type
// up again only in a unit that has such an enum or such a pointer. deep_pointers_values() writes the values;
// deep_pointers_main.c prints them.

#define PUT(e) (out[n] = (long)(e), n += 1)
#define AT(p, base) ((long)((const char*)(p) - (const char*)(base)))

static int twice(int x)
{
    return 2 * x;
}
static int depth_kept(x)
    int *const *********volatile *x;
{
    return _Generic(x, int *const *********volatile *: 1, int *const ***********: 2, int ***********volatile *: 3, default: 4);
}
static long******** depth_pass(long******** x, int up)
{
    return x + up;
}
static int depths(long* out, int n, int one)
{
    typedef long Row[3];
    struct deep
    {
        char first;
        long********* member;
        int (*****call)(int);
    };
    Row row = { 51, 52, 53 };
    long* p1 = &row[1];
    long** p2 = &p1;
    long*** p3 = &p2;
    long**** p4 = &p3;
    long***** p5 = &p4;
    long****** p6 = &p5;
    long******* p7[3] = { &p6, 0, &p6 };
    long******** p8 = &p7[1];
    long********* p9 = &p8;
    long* spare = &row[0];
    int (*f1)(int) = twice;
    int (**f2)(int) = &f1;
    int (***f3)(int) = &f2;
    int (****f4)(int) = &f3;
    int (*****f5)(int) = &f4;
    int (******f6)(int) = &f5;
    Row* r1 = &row;
    Row** r2 = &r1;
    Row*** r3 = &r2;
    Row**** r4 = &r3;
    Row***** r5 = &r4;
    Row****** r6 = &r5;
    Row******* r7 = &r6;
    Row******** r8 = &r7;
    struct deep s = { 1, &p8, &f4 };
    const long* const* volatile**********const* far = 0;
    PUT(********(p8 + one));
    PUT(*p8 == 0);
    PUT(*******p8[-one] + *******s.member[0][1]);
    PUT(sizeof(*p8) * 100 + sizeof(p7) + sizeof(********p9));
    PUT(AT(depth_pass(p8, 1), p7) * 100 + AT(--*s.member, p7));
    PUT(********p8);
    ******p8 = &spare;
    PUT(********p8);
    *******p8 += 1;
    PUT(*******p7[2]);
    p8[1] = p7[0];
    PUT(p7[1] == *p8 && !!*p8);
    PUT((*****f5)(20) + (**f6)[0][0][0](21) + (*****s.call)(22));
    PUT((***f6 == f3) * 10 + (*&f5 == *f6));
    PUT((********r8)[2] + sizeof(********r8) + AT(*******r8 + 1, row));
    PUT(depth_kept(0));
    PUT(_Generic(far, const long* const* volatile***********: 1, const long* const* volatile**********const*: 2, default: 3));
    PUT(_Generic(**far, const long* const* volatile*********: 1, const long* const* *********: 2, default: 3));
    PUT(_Generic(p8, long*******: 1, long*********: 2, long********: 3, default: 4) * 10 + _Generic(*p8, long*******: 1, long********: 2, default: 3));
    // The address of a pointer that has all the levels a word counts, with no variable between that has the type.
    PUT(*******(&p7[0])[2]);
    PUT(*******(&p7[1] + one)[0]);
    PUT(*******(one ? &p7[2] : 0)[0]);
    PUT(*****(*(&p7[0] + 2)) == &spare);
    PUT(********(p7 + 2));
    PUT(********(one ? p7 : 0));
    PUT(*******(p7 + one + 1)[0]);
    PUT(sizeof((&p7[0])[1]) * 100 + sizeof(*(&p7 + 0)));
    PUT((**&f4 == f3) * 10 + (***&f4)[0](30));
    PUT((&f4)[0] == *f5);
    PUT(*******(*depth_pass(p7, 2)));
    PUT((*******(&r7)[0])[1]);
    return n;
}

int deep_pointers_values(long* out)
{
    return depths(out, 0, 1);
}
