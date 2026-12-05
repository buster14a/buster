// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef unsigned __int128 Word;
struct Two { Word a, b; };
__attribute__((swiftasynccall,noinline)) struct Two gather(struct Two, struct Two, long);
#ifdef CALLER
int main(void)
{
    struct Two x = {((Word)24 << 79) + 3, ((Word)25 << 79) + 4};
    struct Two y = {((Word)31 << 79) + 10, ((Word)32 << 79) + 11};
    struct Two r = gather(x, y, 13);
    return r.a != x.a + y.a + 13 || r.b != x.b + y.b + 13;
}
#else
__attribute__((swiftasynccall,noinline)) struct Two gather(struct Two x, struct Two y, long z)
{
    x.a += y.a + z;
    x.b += y.b + z;
    return x;
}
#endif
