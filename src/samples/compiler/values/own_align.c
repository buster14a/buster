// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `_Alignof` of an object or a member is its own alignment, which its declaration can raise above its type's or lower (GNU C, #6063):
// at file scope and in blocks, in packed records, under `#pragma pack` and in anonymous members, through `.`, `->`, parentheses and
// `_Generic`, for each of several declarators and by what is declared up to the place that asks. Any other expression has its type's.
// The values suite compares each with clang's; gcc gives the same.
#define ALIGNED(n) __attribute__((aligned(n)))
#define PACKED __attribute__((packed))
#define OWN(e) emit(#e, (int)_Alignof(e))

typedef void (*OaEmit)(const char* name, int value);
typedef int OaInt ALIGNED(64);

int oa_a ALIGNED(32);
_Alignas(32) int oa_b;
int oa_c ALIGNED(2);
char oa_d ALIGNED(1);
int oa_e[4] ALIGNED(64), oa_e2;
int oa_f ALIGNED(32), oa_f2, *oa_f3 ALIGNED(64), oa_f4;
_Alignas(16) int oa_g, oa_g2 ALIGNED(64), oa_g3;
extern int oa_x ALIGNED(64);
extern int oa_x;
extern int oa_unsized[] ALIGNED(32);
OaInt oa_t;
OaInt oa_t8 ALIGNED(8);
OaInt* oa_tp;
void (*oa_fp)(void) ALIGNED(32);
int oa_list[] ALIGNED(64) = { 1, 2, 3 };
char oa_text[] ALIGNED(32) = "x";
int oa_big ALIGNED(32) = 4, *oa_big_p ALIGNED(16) = &oa_big;
static _Thread_local int oa_tls ALIGNED(32);
static int oa_static;
static int oa_static ALIGNED(32);

struct OaS
{
    char c;
    _Alignas(32) int l;
    int m;
    char n ALIGNED(8);
    int k PACKED;
    short z;
    struct
    {
        int in1 ALIGNED(16);
        int in2;
    };
    union
    {
        char u1;
        long u2;
    };
    OaInt t;
    int v[3] ALIGNED(16);
    OaInt t4 ALIGNED(4);
    void (*fp)(void) ALIGNED(32);
} oa_s, *oa_sp = &oa_s;

struct PACKED OaP
{
    char c;
    int i;
    int j ALIGNED(4);
    long g;
    struct
    {
        int in;
    };
    struct OaIn
    {
        int a;
    } s;
} oa_p;

#pragma pack(2)
struct OaPack
{
    char c;
    int i;
    int j ALIGNED(8);
    OaInt t;
} oa_pack;
#pragma pack()

struct OaV
{
    int first;
    long x;
    int f1 : 3;
    int w;
} ALIGNED(64) oa_v;

struct OaNest
{
    struct OaS s ALIGNED(128);
    struct OaV v;
    struct
    {
        int a;
    } x ALIGNED(32), y;
} oa_n;

// What a constant expression and an initializer see.
enum
{
    OA_ENUM = _Alignof(oa_f)
};
_Static_assert(_Alignof(oa_g2) == 64, "in a static assertion");
int oa_init = _Alignof(oa_list);
int oa_size[_Alignof(oa_text)];

// The alignment that a later declaration asks for isn't an earlier function's, whenever that is compiled.
int oa_late;
int oa_before(void)
{
    return (int)_Alignof(oa_late);
}
static inline int oa_before_static(void)
{
    return (int)_Alignof(oa_late);
}
static inline __attribute__((always_inline)) int oa_before_always(void)
{
    return (int)_Alignof(oa_late);
}
static inline __attribute__((always_inline)) int oa_before_nested(void)
{
    return oa_before_always() * 3 + (int)_Alignof(oa_late);
}
extern int oa_late ALIGNED(32);
int oa_after(void)
{
    char oa_x = 0;
    return oa_before_nested() * 10000 + oa_before_always() * 100 + (int)_Alignof(oa_late) + (int)_Alignof(oa_x) - 1;
}
static inline __attribute__((always_inline)) int oa_after_always(void)
{
    return (int)_Alignof(oa_late);
}

static void oa_file(OaEmit emit)
{
    char oa_late ALIGNED(2) = 0;
    OWN(oa_a), OWN(oa_b), OWN(oa_c), OWN(oa_d), OWN(oa_e), OWN(oa_e2), OWN(oa_f), OWN(oa_f2), OWN(oa_f3), OWN(oa_f4), OWN(oa_g), OWN(oa_g2), OWN(oa_g3);
    OWN(oa_x), OWN(oa_unsized), OWN(oa_t), OWN(oa_t8), OWN(*oa_tp), OWN(oa_fp), OWN(oa_list), OWN(oa_text), OWN(oa_big), OWN(oa_big_p), OWN(oa_tls), OWN(oa_static);
    OWN(oa_e[0]), OWN(*oa_e), OWN((oa_a)), OWN(((oa_a))), OWN(__extension__ oa_a), OWN(_Generic(0, int: oa_a)), OWN(_Generic(0, int: oa_s.l));
    OWN(+oa_a), OWN((0, oa_a)), OWN((int)oa_a), OWN(1 ? oa_a : oa_a), OWN(oa_a = 1), OWN(oa_a++), OWN(&oa_a), OWN(*&oa_a), OWN(({ oa_a; })), OWN(__func__), OWN("x");
    emit("enum", OA_ENUM);
    emit("init", oa_init);
    emit("size", (int)sizeof(oa_size));
    emit("before", oa_before());
    emit("before, static", oa_before_static());
    emit("after", oa_after());
    emit("after, always", oa_after_always() * 100 + (int)_Alignof(oa_late));
}

static void oa_members(OaEmit emit)
{
    OWN(oa_s.c), OWN(oa_s.l), OWN(oa_s.m), OWN(oa_s.n), OWN(oa_s.k), OWN(oa_s.z), OWN(oa_s.in1), OWN(oa_s.in2), OWN(oa_s.u1), OWN(oa_s.u2), OWN(oa_s.t), OWN(oa_s.v);
    OWN(oa_s.v[0]), OWN(oa_s.t4), OWN(oa_s.fp), OWN(oa_sp->l), OWN((*oa_sp).l), OWN((oa_s).l), OWN(((struct OaS*)0)->l), OWN((struct OaS){ 0 }.l), OWN(oa_s);
    OWN(oa_p.c), OWN(oa_p.i), OWN(oa_p.j), OWN(oa_p.g), OWN(oa_p.in), OWN(oa_p.s), OWN(oa_p.s.a), OWN(oa_p);
    OWN(oa_pack.i), OWN(oa_pack.j), OWN(oa_pack.t), OWN(oa_v.first), OWN(oa_v.x), OWN(oa_v.w), OWN(oa_v);
    OWN(oa_n.s), OWN(oa_n.s.l), OWN(oa_n.v), OWN(oa_n.v.x), OWN(oa_n.x), OWN(oa_n.y), OWN(oa_n.x.a);
}

static int oa_block_extern(void)
{
    extern int oa_unseen ALIGNED(64);
    {
        extern int oa_unseen;
        return (int)_Alignof(oa_unseen);
    }
}

// A register variable's name stands beside its alignment, and both leave scope with it (#5903): mmap still gets its last arguments.
static int oa_registers(void)
{
    long result;
    register long r10 __asm__("r10") ALIGNED(16) = 0x22;
    register long r8 __asm__("r8") ALIGNED(32) = -1;
    register long r9 __asm__("r9") = 0;
    int aligned = 0;
    {
        long r10 ALIGNED(64) = 1;
        long r8 = 2;
        register long r9 __asm__("rdx") = 5;
        aligned = _Alignof(r10) == 64 && _Alignof(r8) == 8 && _Alignof(r9) == 8 && r10 + r8 + r9 == 8;
    }
    aligned = aligned && _Alignof(r10) == 16 && _Alignof(r8) == 32 && _Alignof(r9) == 8;
    __asm__ __volatile__("syscall" : "=a"(result) : "a"(9L), "D"(0L), "S"(4096L), "d"(3L), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return aligned && result > 0 ? 1 + *(int*)result : 0;
}

// buster-opt leaves these to -O0's code.
static void oa_variable(OaEmit emit, int n)
{
    int v[n] ALIGNED(64), v2[n];
    int a ALIGNED(32) = 1;
    __auto_type t2 = a;
    OWN(v), OWN(v2), OWN(v[0]), OWN(a), OWN(t2);
}

static void oa_locals(OaEmit emit, int n)
{
    int a ALIGNED(32) = _Alignof(a), a2 = _Alignof(a2);
    _Alignas(16) char b = 0;
    int c[2] ALIGNED(64), c2;
    static int d ALIGNED(32) = _Alignof(d);
    static char d2[] ALIGNED(64) = "abc";
    static _Thread_local int e ALIGNED(64);
    register int f ALIGNED(16) = 0;
    int g ALIGNED(2);
    OaInt h;
    OaInt h2 ALIGNED(8);
    struct
    {
        int a ALIGNED(32);
        int b;
    } s;
    char text[] ALIGNED(32) = "abc";
    __typeof__(a) t;
    typedef int Local ALIGNED(32), Plain;
    Local l;
    Plain l2;
    extern int oa_x;
    emit("a", a);
    emit("a2", a2);
    emit("d", d);
    OWN(a), OWN(b), OWN(c), OWN(c[0]), OWN(c2), OWN(d), OWN(d2), OWN(e), OWN(f), OWN(g), OWN(h), OWN(h2), OWN(s.a), OWN(s.b), OWN(text);
    OWN(t), OWN(l), OWN(l2), OWN(oa_x), OWN(n);
    {
        int a = 0;
        char oa_a = 0;
        OWN(a), OWN(oa_a);
        {
            extern int oa_a;
            OWN(oa_a);
        }
    }
    OWN(a), OWN(oa_a);
    for (int i ALIGNED(16) = 0; i < 1; i += 1)
    {
        OWN(i);
    }
    emit("block extern", oa_block_extern());
    emit("in a statement expression", ({ int x ALIGNED(64); (int)_Alignof(x); }));
}

// Names have an alignment, a visibility, `weak` and `used` side by side, and a later one of them keeps the others (#6580). A block's names
// with an alignment and a register stand over those.
extern int oa_marked ALIGNED(16);
extern int oa_marked __attribute__((visibility("hidden")));
int oa_marked ALIGNED(64) = 3;
__attribute__((weak)) int oa_weak ALIGNED(32) = 4;
static inline int oa_kept(void) __attribute__((used));
static inline int oa_called(void)
{
    return _Alignof(oa_marked) + _Alignof(oa_weak);
}
static inline int oa_kept(void)
{
    int oa_marked ALIGNED(16) = 1;
    register long oa_weak __asm__("r12") ALIGNED(128) = 2;
    __asm__ __volatile__("" : "+r"(oa_weak));
    return (int)(_Alignof(oa_marked) * 1000 + _Alignof(oa_weak)) + oa_marked + (int)oa_weak;
}
extern int oa_weak ALIGNED(256);

static int oa_marks(void)
{
    int result = 0;
    {
        char oa_kept ALIGNED(8) = 0;
        result = _Alignof(oa_kept) + oa_kept;
    }
    return result * 100000 + oa_kept() + oa_called() + oa_marked + oa_weak;
}

void oa_run(OaEmit emit)
{
    oa_file(emit);
    oa_members(emit);
    oa_locals(emit, 3);
    oa_variable(emit, 3);
    emit("registers", oa_registers());
    emit("marks", oa_marks());
    emit("marked", _Alignof(oa_marked));
    emit("weak", _Alignof(oa_weak));
}
