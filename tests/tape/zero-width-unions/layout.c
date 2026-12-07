// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// A union of only unnamed bit-fields has its bits' bytes, not the field type's size (#4349).

union Int0 { int : 0; };
union Long0 { long : 0; };
union Char0 { char : 0; };
union Bool0 { _Bool : 0; };
union Int3 { int : 3; };
union Int9 { int : 9; };
union Mixed { char c; int : 0; };
union Named { int x : 3; };

struct A { char a; union Int0 u; char z; };
struct B { char a; union Long0 u; char z; };
struct C { short a : 9; union Char0 u; char z; };
struct D { int a : 3; union Int0 u; char z; };
struct E { unsigned long a : 41; union Bool0 u; short z; };
struct F { char a; union Int3 u; char z; };
struct G { char a; union Int9 u; char z; };
struct H { char a; union Named u; char z; };
struct I { char a; union Mixed u; char z; };

#define FOLD(v) (r = r * 32u + (unsigned long)(v))

long run(long x)
{
    unsigned long r = (unsigned long)x;
    FOLD(sizeof(union Int0));
    FOLD(sizeof(union Long0));
    FOLD(sizeof(union Char0));
    FOLD(sizeof(union Bool0));
    FOLD(_Alignof(union Int0));
    FOLD(_Alignof(union Long0));
    FOLD(sizeof(union Int3));
    FOLD(sizeof(union Int9));
    FOLD(sizeof(union Mixed));
    FOLD(sizeof(struct A));
    FOLD(__builtin_offsetof(struct A, z));
    FOLD(sizeof(struct B));
    FOLD(__builtin_offsetof(struct B, z));
    FOLD(sizeof(struct C));
    FOLD(__builtin_offsetof(struct C, z));
    FOLD(sizeof(struct D));
    FOLD(__builtin_offsetof(struct D, z));
    FOLD(sizeof(struct E));
    FOLD(__builtin_offsetof(struct E, z));
    FOLD(sizeof(struct F));
    FOLD(__builtin_offsetof(struct F, z));
    FOLD(sizeof(struct G));
    FOLD(__builtin_offsetof(struct G, z));
    FOLD(sizeof(struct H));
    FOLD(__builtin_offsetof(struct H, z));
    FOLD(sizeof(struct I));
    FOLD(__builtin_offsetof(struct I, z));
    return (long)r;
}
