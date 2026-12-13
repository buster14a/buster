// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// For wf_graft_gates --mutate (docs/commands/graft.md): bodies that use macros which a file reached by
// #include_next defines. The compiler's own <stdint.h> and <limits.h> hand over to the C library's with
// #include_next, and the engine keeps no reusable copy of a file reached that way; the recorder once took its list
// of files from those copies, lost every #define of such a file, and compiled an edited body with UINT64_C left
// unexpanded: inside a static initializer the engine takes `UINT64_C(1)` as two elements, and the array came out
// twice as long (buster#4991).
#include <limits.h>
#include <stdint.h>

static uint64_t scale_of(int p)
{
    static const uint64_t scale[] = {
        UINT64_C(0x8000000000000000),
        UINT64_C(0xa000000000000000),
        UINT64_C(0xc800000000000000),
        UINT64_C(0xfa00000000000000),
    };
    int at = p & 3;
    return scale[at] >> 60;
}

static int64_t offset_of(int p)
{
    static const int64_t offset[] = { INT64_C(-9), INT64_C(7), INT64_C(123456789012) };
    int at = p % 3;
    if (at < 0) at += 3;
    return offset[at];
}

static long clamp_long(long v)
{
    long r = v;
    if (r > LONG_MAX / 2) r = LONG_MAX / 2;
    if (r < LONG_MIN / 2) r = LONG_MIN / 2;
    return r;
}

int main(int argc, char** argv)
{
    (void)argv;
    uint64_t sum = 0u;
    for (int i = 0; i < 12; i += 1) sum += scale_of(i + argc) + (uint64_t)offset_of(i);
    sum += (uint64_t)clamp_long((long)sum) & UINT32_C(0xff);
    return sum == UINT64_C(493827156382) ? 0 : 1;
}
