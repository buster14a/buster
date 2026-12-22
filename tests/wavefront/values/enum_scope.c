// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Block-scoped enumeration constants (#5595): an enumerator declared in a block shadows an outer constant only until
// that block ends, and a function's local enumerators do not leak to later functions or outlive their block.
// enum_scope_main.c prints every result; the values suite compares it with clang.

enum
{
    ES_RED,
    ES_GREEN = 5,
    ES_LIMIT = 100,
};

typedef int EsT;

long es_first(void)
{
    enum
    {
        ES_LIMIT = 3,
        ES_LOCAL = 9,
    };
    return ES_LIMIT;
}

long es_second(void)
{
    return ES_LIMIT;
}

long es_no_param(void)
{
    enum
    {
        ES_LIMIT = 17,
    };
    return ES_LIMIT;
}

long es_after_no_param(void)
{
    return ES_LIMIT;
}

long es_variables_and_blocks(void)
{
    int ES_GREEN = 77;
    {
        int ES_RED = 1;
        ES_GREEN += ES_RED;
    }
    return ES_GREEN + ES_RED;
}

long es_typedef_block(void)
{
    EsT outer = (EsT)4;
    {
        typedef char EsT;
        outer += (EsT)sizeof(EsT);
    }
    return outer + (long)sizeof(EsT);
}

long es_nested_blocks(void)
{
    int x = ES_RED;
    {
        enum
        {
            ES_RED = 40,
        };
        x += ES_RED;
        {
            enum
            {
                ES_RED = 7,
            };
            x += ES_RED;
        }
        x += ES_RED;
    }
    return x + ES_RED;
}

long es_array_sizes(void)
{
    char outer[ES_LIMIT];
    long total = (long)sizeof outer;
    {
        enum
        {
            ES_LIMIT = 7,
        };
        char inner[ES_LIMIT];
        total += (long)sizeof inner;
    }
    char again[ES_LIMIT];
    total += (long)sizeof again;
    return total;
}

long es_for_body(void)
{
    long total = 0;
    for (int i = 0; i < 3; i++)
    {
        enum
        {
            ES_GREEN = 11,
        };
        total += ES_GREEN;
    }
    return total + ES_GREEN;
}

long es_cross_function(void)
{
    enum
    {
        ES_CROSS = 21,
    };
    return ES_CROSS;
}

long es_cross_function_use(void)
{
    enum
    {
        ES_CROSS = 22,
    };
    return ES_CROSS + ES_LIMIT;
}
