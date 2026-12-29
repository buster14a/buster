// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The declarations that wavefront reads by the phrase in front of their name (#5928): types, pointers, qualifiers, tags
// and attribute lists in every place C and GNU C allow them, and what each says of the name behind it.

#define DP_HIDDEN __attribute__((__visibility__("hidden")))
#define DP_NOTHROW __attribute__((__nothrow__, __leaf__))

struct dp_pair
{
    int a;
    short b;
};

typedef unsigned long int dp_size;
typedef dp_size* dp_size_p;
typedef const dp_size_p dp_fixed_p;
typedef signed char dp_schar;
typedef int long long unsigned dp_wide;
typedef struct dp_pair dp_pair;
typedef dp_pair* dp_pair_p;
__extension__ typedef long long dp_long;

// Names in parentheses, narrow parameters and results, lists behind the parameters.
extern int (dp_paren)(int a);
extern int dp_narrow(char c, short s, float f, _Bool b) DP_NOTHROW;
extern dp_schar dp_low(int a) DP_NOTHROW __attribute__((__const__));
extern unsigned char(dp_byte)(int) __attribute__((__pure__)) DP_NOTHROW;
extern double dp_half(int) __attribute__((__warn_unused_result__)), dp_twice(double);
char const* const* dp_names(void);
extern struct dp_pair* dp_tagged(int a);
struct dp_pair dp_by_value(int a, short b);
extern dp_pair_p dp_same(dp_pair* p) __attribute__((__nonnull__(1)));
int dp_many(int, int, int, int, int, int, int, int, char, short);
dp_wide dp_variadic(const char* format, ...) __attribute__((__format__(__printf__, 1, 2)));
extern int dp_apply(int (*fn)(int), const int x[3], dp_size n);

// Objects: a list behind the name, a tag, qualifiers on both sides of a star, arrays with and without a size.
extern signed char dp_trailing __attribute__((__unused__));
extern __attribute__((__visibility__("default"))) struct dp_pair dp_object;
extern volatile int dp_flag;
extern const char dp_text[];
extern int dp_table[4];
extern const int* const volatile dp_pointer;
extern dp_size_p dp_counter;

// Qualifiers of the name itself and of what it points to, written out and through typedefs.
typedef const int dp_const_int;
typedef int* dp_int_p;
extern const int dp_q_const;
extern int* const dp_q_fixed;
extern const int* dp_q_target;
extern dp_const_int dp_q_named;
extern const dp_int_p dp_q_named_fixed;
extern int const dp_q_row[3];
extern dp_int_p const* dp_q_twice;
extern signed char* const dp_q_narrow;
extern const long long* dp_q_wide;
const int* dp_q_result(void);
dp_const_int* dp_q_named_result(void);
dp_int_p const* dp_q_fixed_result(void);
const signed char* dp_q_narrow_result(int a);

// An inline attribute on a prototype alone, and a visibility the definition keeps.
static __attribute__((__always_inline__, __visibility__("hidden"))) int dp_local(int a);
DP_HIDDEN int dp_hidden(int a);
extern DP_HIDDEN int dp_hidden_object;

// Lists between a function's type and its name, as the intrinsics' headers have them.
static __inline__ int __attribute__((__always_inline__, __nodebug__, __target__("sse2"))) dp_inline(int a)
{
    return a * 3;
}
static __inline__ dp_size __attribute__((__always_inline__, __nodebug__, __target__("sse"))) dp_inline_wide(dp_size a, dp_schar b)
{
    return a * 5u + (dp_size)b;
}
static __inline__ __attribute__((__unused__)) struct dp_pair* dp_inline_tag(struct dp_pair* p, int n)
{
    return p + n;
}
static __inline__ __attribute__((__always_inline__)) dp_wide dp_unused(dp_wide never, dp_pair used)
{
    return never + (dp_wide)used.a;
}

// Parameter token counts on either side of the two copy boundaries (#6506). Changing the spelling of the
// attribute evicts the prefix at the same slot. Relearn it before the 31-token hit and the 32-token fallback.
#define DP_P16 const int a, const int b, int c, int d, int e
#define DP_P17 int a, int b, int c, int d, int e, int f
#define DP_P31 DP_P16, int f, int g, int h, int i, int j
#define DP_P32 DP_P17, int g, int h, int i, int j, int k
#define DP_SUM (a + 2 * b + 3 * c + 4 * d + 5 * e)
#define DP_MORE (DP_SUM + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j)
#define DP_STREAK(t, name, bias)                                                                 \
    static inline t __attribute__((unused)) name##_warm(void) { return bias; }                   \
    static inline t __attribute__((unused)) name##16(DP_P16) { return DP_SUM + bias; }          \
    static inline t __attribute__((unused)) name##17(DP_P17) { return DP_SUM + 6 * f + bias; }  \
    static inline t __attribute__((__unused__)) name##_evict(void) { return bias + 1; }         \
    static inline t __attribute__((unused)) name##_again(void) { return bias + 2; }             \
    static inline t __attribute__((unused)) name##_zero(void) { return bias + 3; }              \
    static inline t __attribute__((unused)) name##31(DP_P31) { return DP_MORE + bias; }         \
    static inline t __attribute__((unused)) name##32(DP_P32) { return DP_MORE + 11 * k + bias; }

DP_STREAK(int, dp_i, 5)
DP_STREAK(double, dp_d, 0.75)

// Each typedef is visible to the next declaration in the run. The two
// ten-parameter types differ at the last argument. A later name may hide
// a typedef if the rest of that list does not use it as a type (#6506).
typedef int (*dp_t16)(DP_P16);
typedef int (*dp_t17)(DP_P17);
typedef int (*dp_t31)(DP_P31);
typedef int (*dp_t_other)(DP_P16, int f, int g, int h, int i, double j);
typedef int (*dp_t32)(DP_P32);
typedef int (*dp_t_apply)(dp_t16 f, dp_size n);
typedef int (*dp_t_pair)(const dp_pair* p, dp_long x, dp_schar dp_size, const dp_wide* w);
typedef int (*dp_t_renamed)(const dp_pair* q, dp_long n, dp_schar c, const dp_wide* r);
typedef int (*dp_t_plain)(const dp_pair*, dp_long, dp_schar, const dp_wide*);
typedef int (*dp_t_change)(dp_pair* p, dp_long n, dp_schar c, const dp_wide* w);
typedef int (*dp_t_repeat)(void*, int, int, int, int, int, int, int, int, int, int, int, int, int, int);
typedef int (*dp_t_repeat)(void*, int, int, int, int, int, int, int, int, int, int, int, int, int, int);
typedef double (*dp_t_float)(DP_P31);

_Static_assert(_Generic((dp_t31)0, dp_t_other: 0, dp_t31: 1), "last parameter");
_Static_assert(_Generic((dp_t_pair)0, dp_t_renamed: 1, dp_t_change: 0), "pointee qualifier");
_Static_assert(_Generic((dp_t_plain)0, dp_t_pair: 1, default: 0), "unnamed parameters");
_Static_assert(_Generic((dp_t_apply)0, int (*)(dp_t16, unsigned long): 1, default: 0), "earlier alias");

// A run can share a check across both sides of a forward typedef.
// The aliases, nested tag and enumerators are all needed later, after
// reading more declarations and leaving the saved pack setting (#6506).
typedef struct dp_node dp_node;
struct dp_node
{
    char c;
    dp_node* next;
};
typedef union dp_choice dp_alias;
union dp_choice
{
    long value;
    dp_node* pointer;
};
typedef struct dp_leaf
{
    dp_alias item;
    union
    {
        short k;
        int n;
    };
} dp_leaf;
struct dp_cell
{
    dp_leaf leaf;
    dp_node list[2];
};
typedef struct dp_flags
{
    int tag;
    enum { dp_before = 19, dp_after } flag;
} dp_flags;
struct dp_outer
{
    char id;
    struct dp_inner { long id; } body;
};
struct dp_forward;
typedef struct dp_forward dp_forward;
struct dp_forward
{
    dp_leaf* p;
    unsigned bits : 5;
};
#pragma pack(push, 2)
typedef struct dp_slim dp_slim;
struct dp_slim
{
    char c;
    dp_alias a;
};
typedef union dp_more { struct dp_cell c; int n; } dp_more;
#pragma pack(pop)
typedef struct dp_bytes dp_bytes;
struct dp_bytes { char c; long v; } __attribute__((packed));

_Static_assert(dp_after == 20 && sizeof(struct dp_inner) == sizeof(long), "names from record members");
_Static_assert(_Generic((dp_alias*)0, union dp_choice*: 1, default: 0), "tag and alias");
_Static_assert(_Alignof(dp_more) == 2 && __builtin_offsetof(dp_slim, a) == 2, "saved pack");
_Static_assert(sizeof(dp_bytes) == 1 + sizeof(long), "postfix attribute");

static int dp_weight(const dp_pair* p, dp_long x, dp_schar c, const dp_wide* w)
{
    return p->a + (int)x + c + (int)*w;
}

#define DP_KIND(x)               \
    _Generic((x),                \
        signed char: 1,          \
        unsigned char: 2,        \
        char: 3,                 \
        short: 4,                \
        int: 5,                  \
        unsigned: 6,             \
        long: 7,                 \
        unsigned long: 8,        \
        long long: 9,            \
        unsigned long long: 10,  \
        double: 11,              \
        struct dp_pair*: 12,     \
        const char* const*: 13,  \
        unsigned long*: 14,      \
        const int*: 15,          \
        default: 16)

#define DP_POINTS(x)                    \
    _Generic((x),                       \
        int*: 1,                        \
        const int*: 2,                  \
        int**: 3,                       \
        int* const*: 4,                 \
        signed char**: 5,               \
        signed char* const*: 6,         \
        const long long*: 7,            \
        const long*: 8,                 \
        const signed char*: 9,          \
        default: 10)

int dp_hidden_object = 11;

int dp_hidden(int a)
{
    return a - 1;
}

static int dp_local(int a)
{
    return a * 7;
}

int dp_kinds(unsigned char* out)
{
    dp_size size = 0;
    dp_long wide = 0;
    int n = 0;
    out[n++] = DP_KIND(dp_low(1));
    out[n++] = DP_KIND(dp_byte(1));
    out[n++] = DP_KIND(dp_paren(1));
    out[n++] = DP_KIND(dp_half(1));
    out[n++] = DP_KIND(dp_names());
    out[n++] = DP_KIND(dp_tagged(1));
    out[n++] = DP_KIND(dp_same(&dp_object));
    out[n++] = DP_KIND(dp_variadic(""));
    out[n++] = DP_KIND(size);
    out[n++] = DP_KIND(wide);
    out[n++] = DP_KIND(dp_trailing);
    out[n++] = DP_KIND(dp_pointer);
    out[n++] = DP_KIND(dp_counter);
    out[n++] = (unsigned char)sizeof(dp_table);
    out[n++] = (unsigned char)sizeof(dp_object);
    out[n++] = (unsigned char)sizeof(dp_fixed_p);
    return n;
}

int dp_qualifiers(unsigned char* out)
{
    int n = 0;
    out[n++] = DP_POINTS(&dp_q_const);
    out[n++] = DP_POINTS(&dp_q_fixed);
    out[n++] = DP_POINTS(dp_q_target);
    out[n++] = DP_POINTS(&dp_q_named);
    out[n++] = DP_POINTS(&dp_q_named_fixed);
    out[n++] = DP_POINTS(dp_q_row);
    out[n++] = DP_POINTS(dp_q_twice);
    out[n++] = DP_POINTS(&dp_q_narrow);
    out[n++] = DP_POINTS(dp_q_wide);
    out[n++] = DP_POINTS(dp_q_result());
    out[n++] = DP_POINTS(dp_q_named_result());
    out[n++] = DP_POINTS(dp_q_fixed_result());
    out[n++] = DP_POINTS(dp_q_narrow_result(1));
    return n;
}

int dp_calls(long* out)
{
    const int three[3] = { 4, 5, 6 };
    int n = 0;
    out[n++] = dp_paren(2);
    out[n++] = dp_narrow(300, 70000, 1, 9);
    out[n++] = dp_low(200);
    out[n++] = dp_byte(300);
    out[n++] = (long)(dp_half(5) * 100.0);
    out[n++] = (long)dp_twice(3);
    out[n++] = dp_names()[1][0];
    out[n++] = dp_tagged(6)->b;
    out[n++] = dp_by_value(3, 4).a + dp_by_value(3, 4).b;
    out[n++] = dp_same(&dp_object)->a;
    out[n++] = dp_many(1, 2, 3, 4, 5, 6, 7, 8, 300, -70000);
    out[n++] = (long)dp_variadic("%d %f", 3, 1.5f);
    out[n++] = dp_apply(dp_paren, three, 3);
    out[n++] = dp_trailing;
    out[n++] = dp_object.b;
    out[n++] = dp_flag;
    out[n++] = dp_text[2];
    out[n++] = dp_table[3];
    out[n++] = *dp_pointer;
    out[n++] = (long)++*dp_counter;
    out[n++] = dp_local(6);
    out[n++] = dp_hidden(6) + dp_hidden_object;
    out[n++] = dp_inline(14);
    out[n++] = (long)dp_inline_wide(3, -1);
    out[n++] = dp_inline_tag(&dp_object, 2) - &dp_object;
#define DP_CALL(t, fn, params, ...)                         \
    do                                                       \
    {                                                        \
        t (*via)(params) = &fn;                              \
        out[n++] = (long)(4 * fn(__VA_ARGS__));              \
        out[n++] = (long)(4 * via(__VA_ARGS__));             \
    } while (0)
#define DP_CALLS(t, name)                                                    \
    DP_CALL(t, name##_zero, void,);                                           \
    DP_CALL(t, name##16, DP_P16, 1, 2, 3, 4, 5);                            \
    DP_CALL(t, name##17, DP_P17, 1, 2, 3, 4, 5, 6);                         \
    DP_CALL(t, name##31, DP_P31, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10);            \
    DP_CALL(t, name##32, DP_P32, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11)
    DP_CALLS(int, dp_i);
    DP_CALLS(double, dp_d);
    dp_t16 volatile a = dp_i16;
    dp_t17 volatile b = dp_i17;
    dp_t31 volatile c = dp_i31;
    dp_t32 volatile d = dp_i32;
    dp_t_float volatile e = dp_d31;
    dp_t_pair volatile f = dp_weight;
    const dp_wide w = 17;
    out[n++] = a(1, 2, 3, 4, 5);
    out[n++] = b(1, 2, 3, 4, 5, 6);
    out[n++] = c(1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
    out[n++] = d(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11);
    out[n++] = (long)(4 * e(1, 2, 3, 4, 5, 6, 7, 8, 9, 10));
    out[n++] = f(&dp_object, 3, -4, &w);
    dp_node tail = { 7, 0 };
    dp_node first = { 5, &tail };
    dp_leaf leaf = { .item.pointer = &first, .n = 31 };
    out[n++] = leaf.item.pointer->next->c + leaf.n;
    out[n++] = sizeof(struct dp_cell);
    out[n++] = sizeof(dp_flags);
    out[n++] = sizeof(dp_forward);
    out[n++] = sizeof(struct dp_outer);
    out[n++] = sizeof(dp_slim);
    out[n++] = sizeof(dp_more);
    return n;
}
