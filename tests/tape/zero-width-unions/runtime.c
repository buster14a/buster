// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Members on either side of a union of unnamed zero-width bit-fields keep their values (#4349).

union Int0 { int : 0; };
union Long0 { long : 0; };

struct A { char a; union Int0 u; char z; };
struct B { short a : 9; union Long0 u; char z; };

struct A pass(struct A s, long x)
{
    s.z = (char)(s.z + x);
    return s;
}

long run(long x)
{
    struct A arr[3];
    struct B b;
    struct A s;
    s.a = (char)x;
    s.z = 7;
    unsigned long r = 0;
    arr[0].a = 1;
    arr[0].z = 2;
    arr[1].a = 3;
    arr[1].z = 4;
    arr[2] = pass(arr[1], x);
    b.a = (short)(x + 300);
    b.z = 9;
    s = pass(s, 1);
    r = (unsigned long)(arr[0].a + arr[0].z * 3 + arr[2].a * 7 + arr[2].z * 11);
    r = r * 1000u + (unsigned long)(b.a & 511) * 10u + (unsigned long)b.z;
    r = r * 1000u + (unsigned long)(s.a + s.z);
    r = r * 32u + sizeof(struct A);
    r = r * 32u + __builtin_offsetof(struct A, z);
    r = r * 32u + sizeof(struct B);
    r = r * 32u + __builtin_offsetof(struct B, z);
    return (long)r;
}
