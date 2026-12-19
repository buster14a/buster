// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Brace-enclosed initializers of anonymous struct and union members (#5474): `{6, 5}` at an anonymous struct's
// position initializes the whole member (C17 6.7.2.1p13, 6.7.9p17), not its first field as a braced scalar with
// excess values, nor, when that field is an array or a struct, that field (#5480). Each function gives the members'
// values of such objects: globals, static locals and locals, with the member first, in the middle and nested in
// structs and unions, plain, designated, among elided braces and in brace-elided parents, with bit-fields, excess
// values, arrays, 2-D arrays and structs inside, in arrays, plus c-testsuite 00216.c's union. A union whose first
// member is a scalar, or a struct whose first fields another struct's repeat, keeps a braced scalar, whose excess
// values clang discards (#5422).

#include <stdint.h>

typedef unsigned char u8;

struct AmS
{
    u8 a;
    u8 b;
    unsigned short c[2];
};

// 00216.c's union: its first member is an anonymous struct.
union AmUV
{
    struct
    {
        u8 a, b;
    };
    struct AmS s;
};

struct AmMid
{
    int32_t x;
    struct
    {
        int32_t a;
        int32_t b;
    };
    int32_t c;
};

struct AmUn
{
    int32_t x;
    union
    {
        int32_t i;
        float f;
    };
    int32_t c;
};

union AmScalarFirst
{
    int32_t x;
    struct
    {
        int32_t a;
        int32_t b;
    };
};

struct AmNest
{
    union
    {
        struct
        {
            int16_t a;
            int16_t b;
        };
        int32_t w;
    };
    int32_t d;
};

struct AmBits
{
    struct
    {
        uint32_t a : 3;
        uint32_t b : 5;
    };
    int32_t c;
};

struct AmWrap
{
    struct AmMid m;
    int32_t z;
};

// A struct whose fields repeat the next one's first fields is no anonymous member of it.
struct AmLook;

struct AmPrev
{
    int32_t a;
    int32_t b;
};

struct AmLook
{
    int32_t a;
    int32_t b;
    int32_t c;
};

// Anonymous members whose first field is an aggregate (#5480).
struct AmArr
{
    struct
    {
        int32_t v[2];
        int32_t w;
    };
    int32_t z;
};

struct AmMidArr
{
    int32_t x;
    struct
    {
        int32_t v[2];
        int32_t w;
    };
    int32_t z;
};

struct AmPair
{
    int32_t p;
    int32_t q;
};

struct AmStFirst
{
    struct
    {
        struct AmPair pr;
        int32_t w;
    };
    int32_t z;
};

struct AmGrid
{
    struct
    {
        int32_t m[2][2];
        int32_t w;
    };
    int32_t z;
};

union AmUArr
{
    struct
    {
        u8 bytes[2];
        u8 tag;
    };
    uint32_t all;
};

struct AmNestArr
{
    union
    {
        struct
        {
            int32_t v[2];
        };
        int64_t q;
    };
    int32_t d;
};

#define AM_V(x) (out[n] = (uint64_t)(x), n += 1u)
#define AM_UV(o) (AM_V((o).a), AM_V((o).b))
#define AM_MID(o) (AM_V((o).x), AM_V((o).a), AM_V((o).b), AM_V((o).c))
#define AM_NEST(o) (AM_V((o).a), AM_V((o).b), AM_V((o).d))
#define AM_ARR(o) (AM_V((o).v[0]), AM_V((o).v[1]), AM_V((o).w), AM_V((o).z))
#define AM_MIDARR(o) (AM_V((o).x), AM_ARR(o))
#define AM_STF(o) (AM_V((o).pr.p), AM_V((o).pr.q), AM_V((o).w), AM_V((o).z))
#define AM_GRID(o) (AM_V((o).m[0][0]), AM_V((o).m[0][1]), AM_V((o).m[1][0]), AM_V((o).m[1][1]), AM_V((o).w), AM_V((o).z))
#define AM_UARR(o) (AM_V((o).bytes[0]), AM_V((o).bytes[1]), AM_V((o).tag))
#define AM_NARR(o) (AM_V((o).v[0]), AM_V((o).v[1]), AM_V((o).d))

union AmUV am_guv = { { 6, 5 } };
union AmUV am_guv2 = { { .b = 7, .a = 8 } };
union AmUV am_guv3 = { .b = 8, .a = 7 };
union AmUV am_guv_elided = { 9, 10 };
union AmUV am_guv_s = { .s = { 1, 2, { 3, 4 } } };
struct AmMid am_gmid = { 1, { 2, 3 }, 4 };
struct AmMid am_gmid_elided = { 1, 2, 3, 4 };
struct AmMid am_gmid_des = { 1, { .b = 3 }, 4 };
struct AmMid am_gmid_after_des = { .x = 5, { 6, 7 }, 8 };
struct AmMid am_gmid_excess = { 1, { 2, 3, 9 }, 4 };
struct AmMid am_gmid_inner_braced = { 1, { { 2 }, 3 }, 4 };
struct AmMid am_gmid_short = { 1, { 2 }, 4 };
struct AmMid am_gmid_empty = { 1, {}, 4 };
struct AmMid am_gmids[2] = { { 1, { 2, 3 }, 4 }, { 5, { 6, 7 }, 8 } };
struct AmMid am_gmids_elided[2] = { 1, { 2, 3 }, 4, 5, { 6, 7 }, 8 };
struct AmWrap am_gwrap_elided = { 1, { 2, 3 }, 4, 9 };
struct AmUn am_gun = { 1, { 5 }, 6 };
struct AmUn am_gun_des = { 1, { .f = 2.5f }, 6 };
union AmScalarFirst am_gscalar_first = { { 1, 2 } };
union AmScalarFirst am_gscalar_first_des = { .b = 3, .a = 4 };
struct AmNest am_gnest = { { { 1, 2 } }, 3 };
struct AmNest am_gnest_w = { { .w = 0x70008 }, 9 };
struct AmNest am_gnest_des = { { { .b = 4 } }, 5 };
struct AmNest am_gnest_elided = { 1, 2, 3 };
struct AmBits am_gbits = { { 1, 2 }, 3 };
struct AmArr am_garr = { { { 1, 2 }, 3 }, 4 };
struct AmArr am_garr_elided = { { 1, 2, 3 }, 4 };
struct AmArr am_garr_short = { { { 1 }, 2 }, 4 };
struct AmArr am_garr_des = { { .w = 3, .v = { 1, 2 } }, 4 };
struct AmArr am_garr_outer_des = { .w = 3, .v = { 1, 2 }, 4 };
struct AmMidArr am_garrs_elided[2] = { 1, { { 2, 3 }, 4 }, 5, 6, { { 7, 8 }, 9 }, 10 };
struct AmStFirst am_gstf = { { { 1, 2 }, 3 }, 4 };
struct AmStFirst am_gstf_elided = { { 1, 2, 3 }, 4 };
struct AmGrid am_ggrid = { { { { 1, 2 }, { 3, 4 } }, 5 }, 6 };
struct AmGrid am_ggrid_elided = { { 1, 2, 3, 4, 5 }, 6 };
union AmUArr am_guarr = { { { 1, 2 }, 3 } };
struct AmNestArr am_gnarr = { { { { 1, 2 } } }, 3 };
struct AmLook am_glook = { { 1, 2 }, 3 };

uint32_t am_globals(uint64_t* out)
{
    uint32_t n = 0u;
    AM_UV(am_guv);
    AM_V(am_guv.s.b);
    AM_UV(am_guv2);
    AM_UV(am_guv3);
    AM_UV(am_guv_elided);
    AM_V(am_guv_s.s.c[0] * 256u + am_guv_s.s.c[1]);
    AM_UV(am_guv_s);
    AM_MID(am_gmid);
    AM_MID(am_gmid_elided);
    AM_MID(am_gmid_des);
    AM_MID(am_gmid_after_des);
    AM_MID(am_gmid_excess);
    AM_MID(am_gmid_inner_braced);
    AM_MID(am_gmid_short);
    AM_MID(am_gmid_empty);
    AM_MID(am_gmids[0]);
    AM_MID(am_gmids[1]);
    AM_MID(am_gmids_elided[0]);
    AM_MID(am_gmids_elided[1]);
    AM_MID(am_gwrap_elided.m);
    AM_V(am_gwrap_elided.z);
    AM_V(am_gun.x);
    AM_V(am_gun.i);
    AM_V(am_gun.c);
    AM_V((int32_t)(am_gun_des.f * 2.0f));
    AM_V(am_gun_des.c);
    AM_V(am_gscalar_first.x);
    AM_V(am_gscalar_first_des.a);
    AM_V(am_gscalar_first_des.b);
    AM_NEST(am_gnest);
    AM_V(am_gnest_w.w);
    AM_V(am_gnest_w.d);
    AM_NEST(am_gnest_des);
    AM_NEST(am_gnest_elided);
    AM_V(am_gbits.a);
    AM_V(am_gbits.b);
    AM_V(am_gbits.c);
    AM_V(am_glook.a);
    AM_V(am_glook.b);
    AM_V(am_glook.c);
    AM_ARR(am_garr);
    AM_ARR(am_garr_elided);
    AM_ARR(am_garr_short);
    AM_ARR(am_garr_des);
    AM_ARR(am_garr_outer_des);
    AM_MIDARR(am_garrs_elided[0]);
    AM_MIDARR(am_garrs_elided[1]);
    AM_STF(am_gstf);
    AM_STF(am_gstf_elided);
    AM_GRID(am_ggrid);
    AM_GRID(am_ggrid_elided);
    AM_UARR(am_guarr);
    AM_NARR(am_gnarr);
    return n;
}

uint32_t am_static_locals(uint64_t* out)
{
    static union AmUV luv = { { 6, 5 } };
    static union AmUV luv2 = { { .b = 7, .a = 8 } };
    static struct AmMid lmid = { 1, { 2, 3 }, 4 };
    static struct AmMid lmid_excess = { 1, { 2, 3, 9 }, 4 };
    static struct AmNest lnest = { { { 1, 2 } }, 3 };
    static struct AmBits lbits = { { 1, 2 }, 3 };
    static struct AmLook llook = { { 1, 2 }, 3 };
    static struct AmArr larr = { { { 1, 2 }, 3 }, 4 };
    static struct AmGrid lgrid_elided = { { 1, 2, 3, 4, 5 }, 6 };
    uint32_t n = 0u;
    AM_UV(luv);
    AM_UV(luv2);
    AM_MID(lmid);
    AM_MID(lmid_excess);
    AM_NEST(lnest);
    AM_V(lbits.a);
    AM_V(lbits.b);
    AM_V(lbits.c);
    AM_V(llook.a);
    AM_V(llook.b);
    AM_V(llook.c);
    AM_ARR(larr);
    AM_GRID(lgrid_elided);
    return n;
}

uint32_t am_locals(int32_t s, uint64_t* out)
{
    union AmUV luv = { { 3, 4 } };
    union AmUV luv2 = { { .b = (u8)s, .a = 8 } };
    union AmUV luv3 = { .b = 8, .a = (u8)(s + 1) };
    union AmUV luv_elided = { (u8)s, 10 };
    struct AmMid lmid = { s, { s + 2, s + 3 }, s + 4 };
    struct AmMid lmid_const = { 1, { 2, 3 }, 4 };
    struct AmMid lmid_elided = { s, 2, s + 3, 4 };
    struct AmMid lmid_des = { s, { .b = s + 3 }, 4 };
    struct AmMid lmid_after_des = { .x = s, { 6, s + 7 }, 8 };
    struct AmMid lmid_excess = { 1, { s, 3, 9 }, s + 4 };
    struct AmMid lmid_inner_braced = { 1, { { s }, 3 }, 4 };
    struct AmMid lmid_short = { 1, { s }, 4 };
    struct AmMid lmids[2] = { { s, { 2, 3 }, 4 }, { 5, { s + 6, 7 }, 8 } };
    struct AmMid lmids_elided[2] = { s, { 2, 3 }, 4, 5, { 6, s + 7 }, 8 };
    struct AmWrap lwrap_elided = { 1, { s, 3 }, 4, 9 };
    struct AmUn lun = { s, { s + 5 }, 6 };
    struct AmUn lun_des = { 1, { .f = s + 0.5f }, 6 };
    union AmScalarFirst lscalar_first = { { s, 2 } };
    struct AmNest lnest = { { { (int16_t)s, 2 } }, 3 };
    struct AmNest lnest_w = { { .w = s }, 9 };
    struct AmNest lnest_des = { { { .b = (int16_t)(s + 4) } }, 5 };
    struct AmBits lbits = { { s & 7, 2 }, s + 3 };
    struct AmLook llook = { { s, 2 }, 3 };
    struct AmArr larr = { { { s, 2 }, 3 }, s + 4 };
    struct AmArr larr_elided = { { s, 2, 3 }, 4 };
    struct AmArr larr_short = { { { s }, 2 }, 4 };
    struct AmArr larr_des = { { .w = s + 3, .v = { 1, 2 } }, 4 };
    struct AmMidArr larrs_elided[2] = { s, { { 2, 3 }, 4 }, 5, 6, { { 7, s + 8 }, 9 }, 10 };
    struct AmStFirst lstf = { { { s, 2 }, 3 }, 4 };
    struct AmStFirst lstf_elided = { { s, 2, 3 }, 4 };
    struct AmGrid lgrid = { { { { s, 2 }, { 3, 4 } }, 5 }, s + 6 };
    struct AmGrid lgrid_elided = { { s, 2, 3, 4, 5 }, 6 };
    union AmUArr luarr = { { { (u8)s, 2 }, 3 } };
    struct AmNestArr lnarr = { { { { s, 2 } } }, 3 };
    uint32_t n = 0u;
    AM_UV(luv);
    AM_UV(luv2);
    AM_UV(luv3);
    AM_UV(luv_elided);
    AM_MID(lmid);
    AM_MID(lmid_const);
    AM_MID(lmid_elided);
    AM_MID(lmid_des);
    AM_MID(lmid_after_des);
    AM_MID(lmid_excess);
    AM_MID(lmid_inner_braced);
    AM_MID(lmid_short);
    AM_MID(lmids[0]);
    AM_MID(lmids[1]);
    AM_MID(lmids_elided[0]);
    AM_MID(lmids_elided[1]);
    AM_MID(lwrap_elided.m);
    AM_V(lwrap_elided.z);
    AM_V(lun.x);
    AM_V(lun.i);
    AM_V(lun.c);
    AM_V((int32_t)(lun_des.f * 2.0f));
    AM_V(lun_des.c);
    AM_V(lscalar_first.x);
    AM_NEST(lnest);
    AM_V(lnest_w.w);
    AM_V(lnest_w.d);
    AM_NEST(lnest_des);
    AM_V(lbits.a);
    AM_V(lbits.b);
    AM_V(lbits.c);
    AM_V(llook.a);
    AM_V(llook.b);
    AM_V(llook.c);
    AM_ARR(larr);
    AM_ARR(larr_elided);
    AM_ARR(larr_short);
    AM_ARR(larr_des);
    AM_MIDARR(larrs_elided[0]);
    AM_MIDARR(larrs_elided[1]);
    AM_STF(lstf);
    AM_STF(lstf_elided);
    AM_GRID(lgrid);
    AM_GRID(lgrid_elided);
    AM_UARR(luarr);
    AM_NARR(lnarr);
    return n;
}
