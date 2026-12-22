// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

struct tq_s
{
    int a;
};

const char** tq_file(const char** out);
const char** tq_calls(const char** out);
const char** tq_members(const char** out);
const char** tq_scopes(const char** out);
const char** tq_expressions(const char** out);
const char** tq_deduced(const char** out);
const char** tq_restricts(const char** out);
const char** tq_functions(const char** out);
const char** tq_deep_levels(const char** out);

volatile int tq_v = 1;
const int* tq_p;
const int* const tq_q = 0;
static const int* const* volatile tq_level;
const int* const* volatile* const tq_deep = &tq_level;
signed char tq_sc[2];
char tq_c[2];
long long tq_ll;
const long long* tq_llp;
void* tq_void;
static const void* tq_target;
const void** tq_cvoid = &tq_target;
volatile struct tq_s* tq_sp;

static const int tq_values[3];

const int* tq_ret(void)
{
    return tq_values;
}

const int* tq_ret2(void)
{
    return tq_values;
}

volatile int* tq_vret(int a, ...)
{
    return a != 0 ? &tq_v : 0;
}

const int (*tq_ret_array(void))[3]
{
    return &tq_values;
}

const int* (*tq_ret_fn(void))(void)
{
    return tq_ret;
}

int main(void)
{
    static const char** (*const groups[])(const char**) = { tq_file, tq_calls, tq_members, tq_scopes, tq_expressions, tq_deduced,
                                                             tq_restricts, tq_functions, tq_deep_levels };
    for (unsigned g = 0; g < sizeof(groups) / sizeof(groups[0]); g += 1)
    {
        const char* names[96];
        const char** const end = groups[g](names);
        for (const char** n = names; n < end; n += 1)
        {
            printf("type_quals %u %d %s\n", g, (int)(n - names), *n);
        }
    }
    return 0;
}
