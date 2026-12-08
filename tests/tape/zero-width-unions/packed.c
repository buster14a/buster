// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Packed records with unions of unnamed bit-fields keep their sizes and offsets (#4349).

union __attribute__((packed)) Int0 { int : 0; };
union __attribute__((packed)) Int3 { int : 3; };
union Int9 { int : 9; };

struct __attribute__((packed)) P { char a; union Int0 u; char z; };
struct __attribute__((packed)) Q { char a; union Int3 u; char z; };
struct R { char a; union Int9 u; char z; };
struct __attribute__((packed)) S { short a : 5; union Int9 u; char z; };

#define FOLD(v) (r = r * 32u + (unsigned long)(v))

long run(long x)
{
    unsigned long r = (unsigned long)x;
    FOLD(sizeof(union Int0));
    FOLD(sizeof(union Int3));
    FOLD(sizeof(struct P));
    FOLD(__builtin_offsetof(struct P, z));
    FOLD(sizeof(struct Q));
    FOLD(__builtin_offsetof(struct Q, z));
    FOLD(sizeof(struct R));
    FOLD(__builtin_offsetof(struct R, z));
    FOLD(sizeof(struct S));
    FOLD(__builtin_offsetof(struct S, z));
    return (long)r;
}
