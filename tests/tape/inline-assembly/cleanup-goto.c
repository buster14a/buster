// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An asm goto under a cleanup on the tape path (#4247): each label stays inside the cleanup variable's scope, on
// the fallthrough and on the label edge alike, and the cleanup runs once where the scope is left (a return, a
// break or a continue past it, the block's end), as clang's object does. `run` checks each helper's result and
// the count the cleanups left, in order, and returns that count.
static long count;
static void hit(long *p) { count = count * 10 + *p; }

static long via_in(long x)
{
    { long k __attribute__((cleanup(hit))) = 2;
      __asm__ goto("testq %0, %0; je %l[in]" : : "r"(x) : "cc" : in);
      return 10;
in:   return 20; }
}

static long via_outer(long x)
{
    { long k __attribute__((cleanup(hit))) = 3;
      { __asm__ goto("testq %0, %0; je %l[out]" : : "r"(x) : "cc" : out);
        return 100; }
out:  return 30; }
}

static long via_break(long x)
{
    long total = 0;
    for (long i = 0; i < 3; i++) {
        { long k __attribute__((cleanup(hit))) = 4;
          __asm__ goto("testq %0, %0; je %l[in]" : : "r"(i - 1) : "cc" : in);
          if (i == 2) break;
          total += 1;
          continue;
in:       total += 10; }
    }
    return total;
}

static long via_block(long x)
{
    long total = 1;
    { long k __attribute__((cleanup(hit))) = 5;
      __asm__ goto("testq %0, %0; je %l[in]" : : "r"(x) : "cc" : in);
      total = 2;
      return total;
in:   total = 3;
      return total; }
}

static long via_addr(long x)
{
    void *p = &&in;
    (void)p;
    { long k __attribute__((cleanup(hit))) = 6;
      __asm__ goto("testq %0, %0; je %l[in]" : : "r"(x) : "cc" : in);
      return 10;
in:   return 20; }
}

long run(long x)
{
    if (via_in(0) != 20 || count != 2) return -1;
    if (via_in(7) != 10 || count != 22) return -2;
    if (via_outer(0) != 30 || count != 223) return -3;
    if (via_outer(9) != 100 || count != 2233) return -4;
    if (via_break(x) != 11 || count != 2233444) return -5;
    if (via_block(0) != 3 || count != 22334445) return -6;
    if (via_block(5) != 2 || count != 223344455) return -7;
    if (via_addr(0) != 20 || count != 2233444556L) return -8;
    return count;
}
