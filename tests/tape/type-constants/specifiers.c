// Constants read inside specifiers that the folder (tape_cc_const_fold, c_tape_types.c) used to leave (#4244):
// enumerators' values, bit-field widths, attribute arguments and members' array sizes, each folded a token at
// a time (_Generic, __builtin_choose_expr, __builtin_types_compatible_p, sizeof of a function type or name,
// of a type name with a folded array size, of joined and wide strings, offsetof with a folded index).
struct S
{
    char c;
    int a[4];
    unsigned bf : _Generic(1, int: 5, default: 9);
    unsigned bf2 : __builtin_choose_expr(1, 3, 9);
    unsigned bf3 : sizeof(int (*)(int)) - 5;
};

enum {
    E1 = _Generic((char)0, char: 3, default: 8),
    E2 = __builtin_choose_expr(0, 20, 21),
    E3 = __builtin_types_compatible_p(int (*)(int), int (*)(int)) ? 30 : 31,
    E4 = sizeof(int[1 + 2]) + sizeof(int(char)) + sizeof(void),
    E5 = __builtin_offsetof(struct S, a[1 + 1]),
    E6 = sizeof("ab" "cd"),
    E7 = sizeof(u"hi") + sizeof(U"hi") + sizeof(L"hi"),
    E8 = __alignof__(int(void)) + sizeof(int[sizeof(int[3])]),
    E9 = _Generic(sizeof(int), unsigned long: 17, default: 19) + _Generic(1LL, long long: 3, long: 5, default: 7),
    E10 = __builtin_types_compatible_p(int(int), int(int)) ? 40 : 41,
};

struct __attribute__((aligned(_Generic(1u, unsigned: 32, default: 16)))) Aligned
{
    char c;
};

struct AlignedMember
{
    _Alignas(_Generic(1, int: 8, default: 4)) char c;
    char d;
};

struct Members
{
    int m[_Generic(1u, unsigned: 3, default: 9)];
    int n[sizeof(int[2])];
};

typedef int Vec __attribute__((vector_size(_Generic(1, int: 16, default: 8))));

__attribute__((alloc_size(_Generic(1, int: 2, default: 1)))) void* sized_alloc(unsigned long elem, unsigned long n);
__attribute__((constructor(__builtin_choose_expr(1, 120, 900)))) static void ctor_fn(void)
{
}

long run(long x)
{
    struct S s;
    s.c = 1;
    s.a[2] = 9;
    s.bf = 31;
    s.bf2 = 7;
    s.bf3 = 5;
    struct Aligned al;
    al.c = 2;
    struct AlignedMember alm;
    alm.c = 3;
    alm.d = 4;
    struct Members mb;
    mb.m[2] = 6;
    mb.n[1] = 8;
    Vec v;
    v[0] = 4;
    const long sizes = (long)sizeof(struct S) + (long)sizeof(struct Aligned) * 10 + (long)sizeof(struct AlignedMember) * 100 +
                       (long)sizeof(struct Members) * 1000 + (long)sizeof(Vec) * 10000;
    const long fields = s.bf + s.bf2 * 10 + s.bf3 * 100 + mb.m[2] * 1000 + mb.n[1] * 10000 + v[0] * 100000;
    return x + E1 + E2 * 10 + E3 * 100 + E4 * 1000 + E5 * 10000 + E6 * 100000 + E7 * 1000000 + E8 * 10000000 + E9 * 100000000L +
           E10 * 1000000000L + sizes * 7 + fields + alm.c + alm.d * 10 + al.c * 100;
}
