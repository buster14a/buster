// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU range designators on struct elements followed by another braced element (#6918): crosses designator forms,
// element types (flexible array member, pointer, double, __int128, sub-struct, sub-array, union, _Bool, plain),
// and storage classes (file-scope, sized/unsized, _Thread_local, local static, local TLS, automatic, compound literal).
int printf(const char*, ...);

typedef struct
{
    int n;
    char c[];
} IrsFam;

typedef struct
{
    const char* s;
    int n;
} IrsPtr;

typedef struct
{
    int* p;
    int n;
} IrsGptr;

typedef struct
{
    double d;
    int n;
} IrsDbl;

typedef struct
{
    __int128 x;
    int n;
} IrsI128;

typedef struct
{
    struct
    {
        int k;
    } i;
    int n;
} IrsSub;

typedef struct
{
    int x[2];
    int n;
} IrsArr;

typedef struct
{
    union
    {
        int a;
        short b;
    } u;
    int n;
} IrsUni;

typedef struct
{
    _Bool f;
    int n;
} IrsBool;

typedef struct
{
    int a;
    int b;
} IrsPlain;

static int irs_g1 = 10;
static int irs_g2 = 20;
static int irs_g3 = 30;

// File-scope flexible-array-member arrays: first one sets si->complete |= 4u on its trailing element.
IrsFam irs_fam_g1[] = { [0 ... 2] = { 3 }, { 3 } };
IrsFam irs_fam_g2[] = { [0 ... 2] = { 3 }, { 3 } };
static IrsFam irs_fam_diff[] = { [0 ... 2] = { 3 }, { 9 } };
static IrsFam irs_fam_two[] = { [0 ... 2] = { 3 }, { 7 }, { 9 } };
static IrsFam irs_fam_sized[4] = { [0 ... 2] = { 3 }, { 9 } };
_Thread_local IrsFam irs_fam_ft[] = { [0 ... 2] = { 3 }, { 3 } };
static _Thread_local IrsFam irs_fam_ft_diff[] = { [0 ... 2] = { 3 }, { 9 } };
static IrsFam* irs_fam_clit = (IrsFam[]){ [0 ... 2] = { 3 }, { 9 } };

// Pointer-first structs across designator forms and storage classes.
static IrsPtr irs_ptr_1[] = { [0 ... 2] = { "a", 3 }, { "b", 9 } };
static IrsPtr irs_ptr_2[] = { [0 ... 2] = { "a", 3 }, { "b", 7 }, { "c", 9 } };
static IrsPtr irs_ptr_lo[] = { [1 ... 3] = { "a", 3 }, { "b", 9 } };
static IrsPtr irs_ptr_pair[] = { [0 ... 1] = { "a", 3 }, [2 ... 3] = { "b", 7 }, { "c", 9 } };
static IrsPtr irs_ptr_lead[] = { { "c", 11 }, [1 ... 3] = { "a", 3 }, { "b", 9 } };
static IrsPtr irs_ptr_ovb[3] = { [0 ... 2] = { "a", 3 }, [1] = { "b", 7 }, { "c" } };
static IrsPtr irs_ptr_ovf[3] = { [2] = { "a", 3 }, [0 ... 1] = { "b", 7 }, { "c" } };
static IrsPtr irs_ptr_2d[3][3] = { [0 ... 1][0 ... 1] = { "a", 3 }, { "b", 9 } };
static _Thread_local IrsPtr irs_ptr_tls[] = { [0 ... 2] = { "a", 3 }, { "b", 9 } };
static IrsPtr* irs_ptr_clit = (IrsPtr[]){ [0 ... 2] = { "a", 3 }, { "b", 9 } };

// Other element types whose first field is non-int or sets si->complete |= 4u.
static IrsGptr irs_gptr[] = { [0 ... 2] = { &irs_g1, 3 }, { &irs_g2, 9 }, { &irs_g3, 11 } };
static IrsDbl irs_dbl[] = { [0 ... 2] = { 1.5, 3 }, { 2.5, 9 } };
static IrsI128 irs_i128[] = { [0 ... 2] = { 100, 3 }, { 200, 9 } };
static IrsSub irs_sub[] = { [0 ... 2] = { { 7 }, 3 }, { { 8 }, 9 } };
static IrsArr irs_arr[] = { [0 ... 2] = { { 1, 2 }, 3 }, { { 4, 5 }, 9 } };
static const IrsUni irs_uni[] = { [0 ... 2] = { { .a = 3 }, 4 }, { { .a = 9 }, 8 } };
static IrsBool irs_bool_warm[] = { { 1, 1 }, { 0, 2 }, { 1, 3 }, { 0, 4 } };
static IrsBool irs_bool[] = { [0 ... 2] = { 1, 3 }, { 0, 9 } };
static IrsPlain irs_plain[] = { [0 ... 2] = { 3, 4 }, { 9, 10 } };

#define IRS_R4 { "z", 1 }, { "z", 1 }, { "z", 1 }, { "z", 1 }
#define IRS_R16 IRS_R4, IRS_R4, IRS_R4, IRS_R4
#define IRS_R64 IRS_R16, IRS_R16, IRS_R16, IRS_R16
#define IRS_R256 IRS_R64, IRS_R64, IRS_R64, IRS_R64
#define IRS_R1024 IRS_R256, IRS_R256, IRS_R256, IRS_R256
static IrsPtr irs_big[] = { [0 ... 2] = { "a", 3 }, { "b", 9 }, IRS_R1024 };

static int irs_hp(IrsPtr e)
{
    return (e.s != 0 ? (int)e.s[0] : 0) * 100 + e.n;
}

__attribute__((noinline)) static void irs_check_fam(void)
{
    static IrsFam ls[] = { [0 ... 2] = { 3 }, { 3 } };
    static IrsFam ls_diff[] = { [0 ... 2] = { 3 }, { 9 } };
    static _Thread_local IrsFam lt[] = { [0 ... 2] = { 3 }, { 3 } };
    static _Thread_local IrsFam lt_diff[] = { [0 ... 2] = { 3 }, { 9 } };
    IrsFam la[] = { [0 ... 2] = { 3 }, { 9 } };
    printf("fam g1=%d%d%d%d g2=%d%d%d%d diff=%d%d%d%d two=%d%d%d%d%d sz=%d%d%d%d\n",
           irs_fam_g1[0].n, irs_fam_g1[1].n, irs_fam_g1[2].n, irs_fam_g1[3].n,
           irs_fam_g2[0].n, irs_fam_g2[1].n, irs_fam_g2[2].n, irs_fam_g2[3].n,
           irs_fam_diff[0].n, irs_fam_diff[1].n, irs_fam_diff[2].n, irs_fam_diff[3].n,
           irs_fam_two[0].n, irs_fam_two[1].n, irs_fam_two[2].n, irs_fam_two[3].n, irs_fam_two[4].n,
           irs_fam_sized[0].n, irs_fam_sized[1].n, irs_fam_sized[2].n, irs_fam_sized[3].n);
    printf("fam ft=%d%d%d%d ftd=%d%d%d%d cl=%d%d%d%d ls=%d%d%d%d lsd=%d%d%d%d lt=%d%d%d%d ltd=%d%d%d%d la=%d%d%d%d\n",
           irs_fam_ft[0].n, irs_fam_ft[1].n, irs_fam_ft[2].n, irs_fam_ft[3].n,
           irs_fam_ft_diff[0].n, irs_fam_ft_diff[1].n, irs_fam_ft_diff[2].n, irs_fam_ft_diff[3].n,
           irs_fam_clit[0].n, irs_fam_clit[1].n, irs_fam_clit[2].n, irs_fam_clit[3].n,
           ls[0].n, ls[1].n, ls[2].n, ls[3].n,
           ls_diff[0].n, ls_diff[1].n, ls_diff[2].n, ls_diff[3].n,
           lt[0].n, lt[1].n, lt[2].n, lt[3].n,
           lt_diff[0].n, lt_diff[1].n, lt_diff[2].n, lt_diff[3].n,
           la[0].n, la[1].n, la[2].n, la[3].n);
}

__attribute__((noinline)) static void irs_check_ptr(void)
{
    static IrsPtr ls[] = { [0 ... 2] = { "a", 3 }, { "b", 9 } };
    static _Thread_local IrsPtr lt[] = { [0 ... 2] = { "a", 3 }, { "b", 9 } };
    IrsPtr la[] = { [0 ... 2] = { "a", 3 }, { "b", 9 } };
    printf("ptr1 %d %d %d %d | ptr2 %d %d %d %d %d | lo %d %d %d %d %d\n",
           irs_hp(irs_ptr_1[0]), irs_hp(irs_ptr_1[1]), irs_hp(irs_ptr_1[2]), irs_hp(irs_ptr_1[3]),
           irs_hp(irs_ptr_2[0]), irs_hp(irs_ptr_2[1]), irs_hp(irs_ptr_2[2]), irs_hp(irs_ptr_2[3]), irs_hp(irs_ptr_2[4]),
           irs_hp(irs_ptr_lo[0]), irs_hp(irs_ptr_lo[1]), irs_hp(irs_ptr_lo[2]), irs_hp(irs_ptr_lo[3]), irs_hp(irs_ptr_lo[4]));
    printf("pair %d %d %d %d %d | lead %d %d %d %d %d | ov %d %d %d / %d %d %d\n",
           irs_hp(irs_ptr_pair[0]), irs_hp(irs_ptr_pair[1]), irs_hp(irs_ptr_pair[2]), irs_hp(irs_ptr_pair[3]), irs_hp(irs_ptr_pair[4]),
           irs_hp(irs_ptr_lead[0]), irs_hp(irs_ptr_lead[1]), irs_hp(irs_ptr_lead[2]), irs_hp(irs_ptr_lead[3]), irs_hp(irs_ptr_lead[4]),
           irs_hp(irs_ptr_ovb[0]), irs_hp(irs_ptr_ovb[1]), irs_hp(irs_ptr_ovb[2]),
           irs_hp(irs_ptr_ovf[0]), irs_hp(irs_ptr_ovf[1]), irs_hp(irs_ptr_ovf[2]));
    printf("2d %d %d %d %d %d %d | st %d %d %d %d | tl %d %d %d %d | cl %d %d %d %d\n",
           irs_hp(irs_ptr_2d[0][0]), irs_hp(irs_ptr_2d[0][1]), irs_hp(irs_ptr_2d[0][2]),
           irs_hp(irs_ptr_2d[1][0]), irs_hp(irs_ptr_2d[1][1]), irs_hp(irs_ptr_2d[1][2]),
           irs_hp(ls[0]), irs_hp(ls[1]), irs_hp(ls[2]), irs_hp(ls[3]),
           irs_hp(lt[0]), irs_hp(lt[1]), irs_hp(lt[2]), irs_hp(lt[3]),
           irs_hp(irs_ptr_clit[0]), irs_hp(irs_ptr_clit[1]), irs_hp(irs_ptr_clit[2]), irs_hp(irs_ptr_clit[3]));
    printf("ft %d %d %d %d | la %d %d %d %d | big %d %d %d %d %d\n",
           irs_hp(irs_ptr_tls[0]), irs_hp(irs_ptr_tls[1]), irs_hp(irs_ptr_tls[2]), irs_hp(irs_ptr_tls[3]),
           irs_hp(la[0]), irs_hp(la[1]), irs_hp(la[2]), irs_hp(la[3]),
           irs_hp(irs_big[0]), irs_hp(irs_big[1]), irs_hp(irs_big[2]), irs_hp(irs_big[3]), irs_hp(irs_big[1027]));
}

__attribute__((noinline)) static void irs_check_other(void)
{
    printf("gptr %d:%d %d:%d %d:%d %d:%d %d:%d\n",
           irs_gptr[0].p != 0 ? *irs_gptr[0].p : -1, irs_gptr[0].n,
           irs_gptr[1].p != 0 ? *irs_gptr[1].p : -1, irs_gptr[1].n,
           irs_gptr[2].p != 0 ? *irs_gptr[2].p : -1, irs_gptr[2].n,
           irs_gptr[3].p != 0 ? *irs_gptr[3].p : -1, irs_gptr[3].n,
           irs_gptr[4].p != 0 ? *irs_gptr[4].p : -1, irs_gptr[4].n);
    printf("dbl %d:%d %d:%d %d:%d %d:%d | i128 %d:%d %d:%d %d:%d %d:%d\n",
           (int)(irs_dbl[0].d * 2.0), irs_dbl[0].n, (int)(irs_dbl[1].d * 2.0), irs_dbl[1].n,
           (int)(irs_dbl[2].d * 2.0), irs_dbl[2].n, (int)(irs_dbl[3].d * 2.0), irs_dbl[3].n,
           (int)irs_i128[0].x, irs_i128[0].n, (int)irs_i128[1].x, irs_i128[1].n,
           (int)irs_i128[2].x, irs_i128[2].n, (int)irs_i128[3].x, irs_i128[3].n);
    printf("sub %d:%d %d:%d %d:%d %d:%d | arr %d:%d %d:%d %d:%d %d:%d\n",
           irs_sub[0].i.k, irs_sub[0].n, irs_sub[1].i.k, irs_sub[1].n,
           irs_sub[2].i.k, irs_sub[2].n, irs_sub[3].i.k, irs_sub[3].n,
           irs_arr[0].x[0], irs_arr[0].n, irs_arr[1].x[0], irs_arr[1].n,
           irs_arr[2].x[0], irs_arr[2].n, irs_arr[3].x[0], irs_arr[3].n);
    printf("uni %d:%d %d:%d %d:%d %d:%d | bool %d:%d %d:%d %d:%d %d:%d %d | plain %d:%d %d:%d %d:%d %d:%d\n",
           irs_uni[0].u.a, irs_uni[0].n, irs_uni[1].u.a, irs_uni[1].n,
           irs_uni[2].u.a, irs_uni[2].n, irs_uni[3].u.a, irs_uni[3].n,
           (int)irs_bool[0].f, irs_bool[0].n, (int)irs_bool[1].f, irs_bool[1].n,
           (int)irs_bool[2].f, irs_bool[2].n, (int)irs_bool[3].f, irs_bool[3].n, irs_bool_warm[0].n,
           irs_plain[0].a, irs_plain[0].b, irs_plain[1].a, irs_plain[1].b,
           irs_plain[2].a, irs_plain[2].b, irs_plain[3].a, irs_plain[3].b);
}

__attribute__((noinline)) static void irs_check_label(void)
{
    typedef struct
    {
        void* p;
        int n;
    } IrsLbl;
    static const IrsLbl a[] = { [0 ... 2] = { &&L1, 3 }, { &&L2, 9 } };
    int m = (a[0].p == &&L1) * 1000 + (a[1].p == &&L1) * 100 + (a[2].p == &&L1) * 10 + (a[3].p == &&L2);
    printf("lbl %d %d %d %d %d\n", m, a[0].n, a[1].n, a[2].n, a[3].n);
    if (m < 0)
    {
    L1:
        printf("L1\n");
    L2:
        printf("L2\n");
    }
}

void irs_run(void)
{
    irs_check_fam();
    irs_check_ptr();
    irs_check_other();
    irs_check_label();
}
