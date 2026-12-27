// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A small unit with many symbols for its tokens (#6460). A function of few tokens gets a table of a few hundred symbols, and this one has 900
// strings, each of which is one symbol and two tokens. So the table grows in the middle of a function, and the places of the symbols with it.
// The functions behind it are lowered when it has grown: they go into one another, name a string, call out of the unit, and use an object that has
// its place since a function before.
int printf(const char* format, ...);
int strcmp(const char* a, const char* b);

#define ONE(x) #x,
#define TEN(x) ONE(x##0) ONE(x##1) ONE(x##2) ONE(x##3) ONE(x##4) ONE(x##5) ONE(x##6) ONE(x##7) ONE(x##8) ONE(x##9)
#define HUNDRED(x) TEN(x##0) TEN(x##1) TEN(x##2) TEN(x##3) TEN(x##4) TEN(x##5) TEN(x##6) TEN(x##7) TEN(x##8) TEN(x##9)

static int counter = 17;

static __attribute__((noinline)) void before(int x)
{
    counter += x;
}

static int early(int x)
{
    counter += x;
    return x * 3 + 1;
}

static __attribute__((noinline)) unsigned many(unsigned s)
{
    const char* const all[] = { HUNDRED(1) HUNDRED(2) HUNDRED(3) HUNDRED(4) HUNDRED(5) HUNDRED(6) HUNDRED(7) HUNDRED(8) HUNDRED(9) };
    for (unsigned i = 0u; i < sizeof(all) / sizeof(all[0]); i += 1u)
    {
        for (const char* p = all[i]; *p != 0; p += 1)
        {
            s = s * 31u + (unsigned char)*p;
        }
    }
    return s;
}

static int late(int x)
{
    static int calls;
    calls += 1;
    return early(x) * 5 + calls;
}

// Each call changes the object that the next one reads, so each is a statement of its own.
static int latest(const char* s)
{
    const int some = late(strcmp(s, "in the middle") < 0 ? 2 : 3);
    const int more = late(counter);
    return some + more;
}

int main(void)
{
    before(4);
    printf("%u\n", many(1u));
    const int first = latest("first");
    const int last = latest("last");
    printf("%d %d\n", first, last);
    before(8);
    printf("%d\n", counter);
    return 0;
}
