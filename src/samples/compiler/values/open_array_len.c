// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Open arrays with empty braces (#6716) and unsized array compound literals with commas in parentheses or brackets
// (#6727): file scope, block scope, static, compound literals, sizeof, typeof, _Generic, macros, and late-read inlines.
int printf(const char*, ...);

typedef struct
{
    int a;
    int b;
} OalPair;
typedef struct
{
} OalEmpty;
typedef struct
{
    int a[0];
} OalZeroField;
typedef int OalOpen[];
typedef int OalZero[0];

#define OAL_E4 {}, {}, {}, {}
#define OAL_E16 OAL_E4, OAL_E4, OAL_E4, OAL_E4
#define OAL_E64 OAL_E16, OAL_E16, OAL_E16, OAL_E16
#define OAL_E256 OAL_E64, OAL_E64, OAL_E64, OAL_E64
#define OAL_E1024 OAL_E256, OAL_E256, OAL_E256, OAL_E256
#define OAL_E4096 OAL_E1024, OAL_E1024, OAL_E1024, OAL_E1024
#define OAL_E24576 OAL_E4096, OAL_E4096, OAL_E4096, OAL_E4096, OAL_E4096, OAL_E4096

#define OAL_COUNT(...) (int)(sizeof((int[]){ __VA_ARGS__ }) / sizeof(int))
#define OAL_WRAP(...) OAL_COUNT(__VA_ARGS__)

static int oal_table[6] = { 10, 20, 30, 40, 50, 60 };

__attribute__((noinline)) static int oal_f2(int a, int b)
{
    return a * 10 + b;
}

__attribute__((noinline)) static int oal_f3(int a, int b, int c)
{
    return a * 100 + b * 10 + c;
}

int oal_file_empty[] = {};
static int oal_file_static_empty[] = {};
const int oal_file_const_empty[] = {};
static _Thread_local int oal_file_tls_empty[] = {};
extern int oal_ext_before[];
int oal_ext_before[] = {};
int oal_ext_after[] = {};
char oal_char_empty[] = {};
char oal_char_nul[] = { "" };
OalPair oal_pair_empty[] = {};
OalEmpty oal_empty_zero[] = {};
OalEmpty oal_empty_two[] = { {}, {} };
OalEmpty oal_empty_des[] = { [5] = {}, [1] = {} };
OalEmpty oal_empty_range[] = { [2 ... 7] = {}, [0] = {} };
static _Thread_local OalEmpty oal_tls_empty_three[] = { {}, {}, {} };
int oal_zrow_empty[][0] = {};
int oal_zrow_three[][0] = { {}, {}, {} };
OalZeroField oal_zfield_two[] = { {}, {} };
OalEmpty oal_empty_2d[][2] = { {}, {}, {} };
OalEmpty oal_stream_empty[] = { OAL_E24576 };
int oal_stream_zrow[][0] = { OAL_E24576 };
OalZeroField oal_stream_zfield[] = { OAL_E24576 };
OalEmpty oal_stream_back[] = { [30000] = {}, [0] = {}, OAL_E24576 };
OalEmpty oal_stream_range[] = { [100 ... 25000] = {}, [0] = {}, OAL_E24576 };
int oal_rows_empty[][2] = {};
OalOpen oal_td_open_empty = {};
OalZero oal_td_zero_empty = {};
int oal_const_generic[] = { _Generic(0, int: 1, long: 2, default: 3), 4 };

_Static_assert(sizeof oal_file_empty == 0, "file empty");
_Static_assert(sizeof oal_file_static_empty == 0, "file static empty");
_Static_assert(sizeof oal_file_const_empty == 0, "file const empty");
_Static_assert(sizeof oal_file_tls_empty == 0, "file tls empty");
_Static_assert(sizeof oal_ext_before == 0, "extern before");
_Static_assert(sizeof oal_ext_after == 0, "extern after");
_Static_assert(sizeof oal_char_empty == 0, "char empty");
_Static_assert(sizeof oal_char_nul == 1, "char nul");
_Static_assert(sizeof oal_pair_empty == 0, "pair empty");
_Static_assert(sizeof oal_empty_zero == 0, "empty struct zero");
_Static_assert(sizeof oal_empty_two == 0, "empty struct two");
_Static_assert(sizeof oal_rows_empty == 0, "rows empty");
_Static_assert(sizeof oal_td_open_empty == 0, "typedef open empty");
_Static_assert(sizeof oal_td_zero_empty == 0, "typedef zero empty");
_Static_assert(sizeof oal_const_generic == 2 * sizeof(int), "const generic");
_Static_assert(sizeof((int[]){}) == 0, "clit empty");
_Static_assert(sizeof *&(int[]){} == 0, "clit deref empty");
_Static_assert(sizeof((char[]){}) == 0, "char clit empty");
_Static_assert(sizeof((char[]){ "" }) == 1, "char clit nul");
_Static_assert(sizeof((OalEmpty[]){}) == 0, "empty struct clit");
_Static_assert(sizeof((OalEmpty[]){ {}, {} }) == 0, "empty struct clit 2");
_Static_assert(OAL_COUNT() == 0, "macro empty");
_Static_assert(OAL_WRAP() == 0, "macro wrap empty");
_Static_assert(OAL_COUNT(_Generic(0, int: 1, default: 2), 3) == 2, "macro generic");
_Static_assert(_Generic(&oal_file_empty, int(*)[0]: 1, default: 0), "file type");
_Static_assert(_Generic(&oal_file_const_empty, const int(*)[0]: 1, default: 0), "const type");
_Static_assert(_Generic(&oal_empty_two, OalEmpty(*)[2]: 1, default: 0), "empty struct type");
_Static_assert(_Generic(&oal_empty_zero, OalEmpty(*)[0]: 1, default: 0), "empty struct 0 type");
_Static_assert(_Generic(&oal_empty_des, OalEmpty(*)[6]: 1, default: 0), "empty struct des type");
_Static_assert(_Generic(&oal_empty_range, OalEmpty(*)[8]: 1, default: 0), "empty struct range type");
_Static_assert(_Generic(&oal_tls_empty_three, OalEmpty(*)[3]: 1, default: 0), "tls empty struct type");
_Static_assert(_Generic(&oal_zrow_empty, int(*)[0][0]: 1, default: 0), "zrow 0 type");
_Static_assert(_Generic(&oal_zrow_three, int(*)[3][0]: 1, default: 0), "zrow 3 type");
_Static_assert(_Generic(&oal_zfield_two, OalZeroField(*)[2]: 1, default: 0), "zfield 2 type");
_Static_assert(_Generic(&oal_empty_2d, OalEmpty(*)[3][2]: 1, default: 0), "empty 2d type");
_Static_assert(_Generic(&oal_stream_empty, OalEmpty(*)[24576]: 1, default: 0), "stream empty struct type");
_Static_assert(_Generic(&oal_stream_zrow, int(*)[24576][0]: 1, default: 0), "stream zrow type");
_Static_assert(_Generic(&oal_stream_zfield, OalZeroField(*)[24576]: 1, default: 0), "stream zfield type");
_Static_assert(_Generic(&oal_stream_back, OalEmpty(*)[30001]: 1, default: 0), "stream back des type");
_Static_assert(_Generic(&oal_stream_range, OalEmpty(*)[25001]: 1, default: 0), "stream range des type");
_Static_assert(sizeof oal_stream_empty == 0 && sizeof oal_stream_zrow == 0 && sizeof oal_stream_back == 0, "stream zero bytes");
_Static_assert(_Generic(&(OalEmpty[]){ {}, {}, {} }, OalEmpty(*)[3]: 1, default: 0), "clit empty struct 3 type");
_Static_assert(_Generic(&(int[][0]){ {}, {} }, int(*)[2][0]: 1, default: 0), "clit zrow 2 type");
_Static_assert(_Generic(&(int[]){}, int(*)[0]: 1, default: 0), "clit type");
_Static_assert(_Generic(&(int[]){ _Generic(0, int: 1, default: 2), 3 }, int(*)[2]: 1, default: 0), "clit generic type");

static inline int oal_late_inline(void)
{
    int loc[] = {};
    static int st[] = {};
    return (int)sizeof oal_ext_after + (int)sizeof loc + (int)sizeof st + (int)sizeof((int[]){}) +
           (int)sizeof((int[]){ oal_f2(1, 2), 3 }) + _Generic(&oal_ext_after, int(*)[0]: 1, default: 0);
}

static inline __attribute__((always_inline)) int oal_late_always(void)
{
    return (int)sizeof oal_ext_after + (int)sizeof((int[]){ (1, 2), 3 }) + oal_late_inline();
}

extern int oal_ext_after[];

__attribute__((noinline)) static void oal_empty_cases(void)
{
    int auto_i[] = {};
    const int auto_ci[] = {};
    char auto_c[] = {};
    OalPair auto_p[] = {};
    OalEmpty auto_e[] = {};
    OalEmpty auto_e2[] = { {}, {} };
    int auto_r[][2] = {};
    OalOpen auto_td = {};
    OalZero auto_z = {};
    static int stat_i[] = {};
    static const int stat_ci[] = {};
    static _Thread_local int stat_tls[] = {};
    static OalEmpty stat_e2[] = { {}, {}, {} };
    static _Thread_local OalEmpty stat_tls_e2[] = { {}, {} };
    int auto_zrow[][0] = { {}, {}, {} };
    static int stat_zrow[][0] = { {}, {} };
    OalZeroField auto_zf[] = { {}, {}, {} };
    typeof((OalEmpty[]){ {}, {} }) e2_copy;
    typeof((int[]){}) cl_copy;
    typeof(({ int inner[] = {}; inner; })) se_copy;
    printf("empty %d %d %d %d %d %d %d %d %d\n", (int)sizeof auto_i, (int)sizeof auto_ci, (int)sizeof auto_c,
           (int)sizeof auto_p, (int)sizeof auto_e, (int)sizeof auto_e2, (int)sizeof auto_r, (int)sizeof auto_td,
           (int)sizeof auto_z);
    printf("stat %d %d %d %d %d %d %d\n", (int)sizeof stat_i, (int)sizeof stat_ci, (int)sizeof stat_tls,
           (int)sizeof stat_e2, (int)sizeof cl_copy, (int)sizeof se_copy,
           (int)sizeof(({ int inner[] = {}; inner; })));
    printf("gen %d %d %d %d %d %d\n", _Generic(&auto_i, int(*)[0]: 1, default: 0),
           _Generic(&auto_ci, const int(*)[0]: 1, default: 0), _Generic(&stat_i, int(*)[0]: 1, default: 0),
           _Generic(&stat_ci, const int(*)[0]: 1, default: 0), _Generic(&auto_e2, OalEmpty(*)[2]: 1, default: 0),
           _Generic(&stat_e2, OalEmpty(*)[3]: 1, default: 0));
    printf("zgen %d %d %d %d %d %d %d %d\n", (int)sizeof e2_copy,
           _Generic(&e2_copy, OalEmpty(*)[2]: 1, default: 0),
           _Generic(&stat_tls_e2, OalEmpty(*)[2]: 1, default: 0),
           _Generic(&auto_zrow, int(*)[3][0]: 1, default: 0),
           _Generic(&stat_zrow, int(*)[2][0]: 1, default: 0),
           _Generic(&auto_zf, OalZeroField(*)[3]: 1, default: 0),
           _Generic(&oal_stream_empty, OalEmpty(*)[24576]: 1, default: 0),
           _Generic(&oal_stream_back, OalEmpty(*)[30001]: 1, default: 0));
}

__attribute__((noinline)) static void oal_comma_cases(void)
{
    int s1 = (int)sizeof((int[]){ oal_f2(1, 2), 3 });
    int s2 = (int)sizeof((long[]){ oal_f2(1, 2), oal_f2(3, 4), 5 });
    int s3 = (int)sizeof((int[]){ _Generic(0, int: 1, default: 2), 3 });
    int s4 = (int)sizeof((int[]){ (1, 2), 3 });
    int s5 = (int)sizeof((const char*[]){ "a", oal_f2(1, 2) ? "b" : "c" });
    int s6 = (int)sizeof((int[]){ oal_table[1, 2], 3 });
    int s7 = (int)sizeof((int[]){ oal_f2(oal_f2(1, 2), oal_f3(3, 4, 5)), (6, 7), });
    int s8 = (int)sizeof((int[]){ [0] = oal_f2(1, 2), [2] = (3, 4) });
    int s9 = (int)sizeof((int[]){ ((int[]){ oal_f2(1, 2), 3 })[1], 4 });
    int s10 = (int)sizeof((int[]){ ({ int x = 1, y = 2; x + y; }), 3 });
    int s11 = (int)sizeof((OalPair[]){ { oal_f2(1, 2), oal_f2(3, 4) }, { (5, 6), 7 } });
    int s12 = (int)sizeof((OalPair[]){ oal_f2(1, 2), oal_f2(3, 4), 5 });
    int s13 = (int)sizeof *&(int[]){ oal_f2(1, 2), 3 };
    typeof((int[]){ oal_f2(1, 2), 3 }) t_cl;
    int sub_decl[] = { oal_table[1, 2], oal_table[0, 4], 9 };
    int* vals = (int[]){ oal_f2(1, 2), (3, 4), oal_table[1, 5] };
    printf("sz %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11, s12,
           s13, (int)sizeof t_cl);
    printf("decl %d %d %d %d | vals %d %d %d\n", (int)sizeof sub_decl, sub_decl[0], sub_decl[1], sub_decl[2],
           vals[0], vals[1], vals[2]);
    printf("macro %d %d %d %d | late %d %d\n", OAL_COUNT(), OAL_WRAP(oal_f2(1, 2)),
           OAL_COUNT(oal_f2(1, 2), (3, 4), oal_table[0, 1]),
           _Generic(&(int[]){ oal_f2(1, 2), 3 }, int(*)[2]: 1, default: 0), oal_late_inline(), oal_late_always());
}

void oal_run(void)
{
    oal_empty_cases();
    oal_comma_cases();
}
