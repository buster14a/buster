// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: GNU range designators, `[low ... high] = value`, in static tables of scalars, as executable.c's and
// c_preprocessor_impl.c's: the value read once (one string for the range's pointers), a later entry going on after
// high, an unsized array as long as its highest element, and constants converted to the element's type. run's values
// are clang -O0's.
enum section
{
    SECTION_TEXT,
    SECTION_NOTE,
    SECTION_NOTE_LAST = SECTION_NOTE + 3,
    SECTION_DATA,
    SECTION_COUNT,
};
static const char* const names[SECTION_COUNT] = {
    [SECTION_TEXT] = ".text",
    [SECTION_NOTE ... SECTION_NOTE_LAST] = ".note",
    [SECTION_DATA] = ".data",
};
static const char letters[6] = { [1 ... 2] = 'q', 'r' };
static const unsigned char wide[] = { [0 ... 3] = 200, [6 ... 7] = 7 };
static const unsigned short kinds[128] = { [40 ... 47] = 'a', ['0' ... '9'] = '0', 'x', [100 ... 127] = 'z' };
long run(long x)
{
    const long i = x & 7;
    const long same = (long)(names[SECTION_NOTE] == names[SECTION_NOTE_LAST]) + (long)(names[SECTION_NOTE + 1] == names[SECTION_NOTE + 2]);
    long sum = 0;
    for (long k = 0; k < 128; k += 1)
    {
        sum += kinds[k] * (k + 1);
    }
    return same * 100000000 + names[(x & 3) + 1][1] * 1000000 + letters[i % 6] * 1000 + letters[3] + (long)sizeof wide * 7 + wide[i] + sum * 10 + kinds[x & 127];
}
