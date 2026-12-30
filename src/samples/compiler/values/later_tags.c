// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions that name a tag which the file declares behind them. That one isn't visible there (C17 6.2.1p7), so each function has a type of its
// own, which its outermost block completes for its parameters, too (6.2.1p4, 6.7.2.3). Most of these bodies are read once the unit ends. The
// other way around, a struct's body that waits to be read has declared the tags that it names, and a function behind it means those (#6202, T4).
// later_tags_main.c prints the values; the values suite builds it with clang.

#define PUT(e) (out[n] = (long)(e), n += 1)

static inline int lt_list(struct lt_own *p)
{
    struct lt_own
    {
        char bytes[9];
    };
    return (int)sizeof *p;
}

static inline int lt_block(void)
{
    struct lt_own *p;
    struct lt_own
    {
        char bytes[10];
    };
    return (int)sizeof *p;
}

static int lt_queued(int a)
{
    struct lt_own *p;
    struct lt_own
    {
        char bytes[11];
    };
    return a + (int)sizeof *p;
}

static inline __attribute__((always_inline)) int lt_expanded(struct lt_own *p)
{
    struct lt_own
    {
        char bytes[12];
    };
    return (int)((char *)(p + 1) - (char *)p);
}

static inline int lt_typedef(void)
{
    typedef struct lt_own *pointer;
    struct lt_own
    {
        char bytes[13];
    };
    return (int)sizeof *(pointer)0;
}

static inline int lt_declares(void)
{
    extern struct lt_own *lt_pointer(void);
    struct lt_own
    {
        char bytes[14];
    };
    return (int)sizeof *lt_pointer();
}

static inline int lt_returns(struct lt_own (*f)(struct lt_own *))
{
    struct lt_own
    {
        char bytes[15];
    };
    return (int)sizeof f(0);
}

static inline int lt_inner(void)
{
    struct lt_own *p = 0;
    {
        struct lt_own
        {
            char bytes[16];
        };
        return (int)sizeof(struct lt_own) * 10 + _Generic(p, struct lt_own *: 1, default: 2);
    }
}

static inline int lt_union(union lt_either *p)
{
    union lt_either
    {
        char bytes[17];
        short number;
    };
    return (int)sizeof *p;
}

// These two tags are the file's from here on.
struct lt_node
{
    struct lt_item *first;
    union lt_word *word;
};

static inline void lt_put(struct lt_node *node, struct lt_item *item, union lt_word *word)
{
    node->first = item;
    node->word = word;
}

static inline struct lt_item *lt_get(struct lt_node *node)
{
    return node->first;
}

static inline int lt_same(struct lt_node *node, struct lt_item *item, union lt_word *word)
{
    return _Generic(node->first, __typeof__(item): 1, default: 0) + _Generic(node->word, __typeof__(word): 2, default: 0);
}

// The first member declares struct lt_early for the file. The `struct lt_mixed` of the member that points to a function ends with the list, and the
// one behind it is the file's again. So the body is read in place, once its reader has seen that far: with a few tokens in front, and with more than 64.
struct lt_near
{
    struct lt_early *first;
    int (*function)(struct lt_mixed *p, char (*q)[sizeof(struct lt_mixed *)]);
    struct lt_mixed *second;
    struct lt_early *third;
};

struct lt_far
{
    struct lt_early *first;
    int a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, c0, c1, c2, c3, c4, c5, c6, c7, c8, c9;
    int (*function)(struct lt_outer *p, char (*q)[sizeof(struct lt_outer *)]);
    struct lt_outer *second;
    struct lt_early *third;
};

static inline int lt_mixes(struct lt_near *near, struct lt_far *far)
{
    const int lists = __builtin_types_compatible_p(__typeof__(near->function), int (*)(struct lt_mixed *, char (*)[8])) +
                      __builtin_types_compatible_p(__typeof__(far->function), int (*)(struct lt_outer *, char (*)[8]));
    const int members = _Generic(near->first, __typeof__(far->third): 1, default: 0) + _Generic(near->second, struct lt_mixed *: 1, default: 0) +
                        _Generic(far->second, struct lt_outer *: 1, default: 0);
    return lists * 10 + members;
}

struct lt_early
{
    char bytes[3];
};

struct lt_mixed
{
    char bytes[5];
};

struct lt_outer
{
    char bytes[7];
};

struct lt_own
{
    short numbers[2];
};

union lt_either
{
    char byte;
};

struct lt_item
{
    int value;
};

union lt_word
{
    int value;
};

int later_tags_values(long *out);

int later_tags_values(long *out)
{
    int n = 0;
    struct lt_item item = { 7 };
    union lt_word word = { 40 };
    struct lt_node node = { 0 };
    PUT(lt_list(0));
    PUT(lt_block());
    PUT(lt_queued(100));
    PUT(lt_expanded((void *)out));
    PUT(lt_typedef());
    PUT(lt_declares());
    PUT(lt_returns(0));
    PUT(lt_inner());
    PUT(lt_union(0));
    lt_put(&node, &item, &word);
    PUT(lt_get(&node)->value + node.word->value);
    PUT(lt_same(&node, &item, &word));
    PUT(sizeof(struct lt_own) * 10 + sizeof(union lt_either));
    PUT(lt_mixes(0, 0));
    PUT((sizeof *((struct lt_near *)0)->second * 10 + sizeof *((struct lt_far *)0)->second) * 10 + sizeof *((struct lt_far *)0)->third);
    return n;
}
