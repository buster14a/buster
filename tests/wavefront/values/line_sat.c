// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #line line-number arithmetic saturates at INT32_MAX instead of overflowing (#5527). The huge spelling clamps to
// INT32_MAX in wf_pp_line_digits_cold (#5448); later lines keep that value rather than wrapping negative.
#line 00000000000000000000000000020000000000000000000000000000000000000000007
int line_sat_huge_first(void)
{
    return __LINE__;
}

int line_sat_huge_next(void)
{
    return __LINE__;
}

#line 2147483647
int line_sat_max_first(void)
{
    return __LINE__;
}

int line_sat_max_next(void)
{
    return __LINE__;
}
