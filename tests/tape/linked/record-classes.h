// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4694, #4695, #4698: records whose eightbytes have no class, and records with a flexible array member, passed and
// returned between a caller and a callee each compiler builds. As clang classes them: an empty record carries
// nothing (no register, no stack, no result's address), nor does a record of unnamed bit-fields alone; where the first
// eightbyte is only unnamed bit-fields or padding, the second travels alone, in its class's next register; a record
// with a flexible array member (a union's too, or a struct that ends with such a struct) is memory's.

struct Empty
{
};

struct Zero
{
    int z[0];
};

struct EmptyInside
{
    int m0;
    struct Empty m1;
    float m2;
    double m3;
};

struct EmptyFirst
{
    struct Empty e;
    long a;
};

struct EmptyLast
{
    long a;
    struct Empty e;
};

struct EmptyArray
{
    double a;
    struct Empty e[2];
};

struct PadDouble
{
    long : 64;
    double d;
};

struct PadLong
{
    long : 64;
    long l;
};

struct PadInts
{
    int : 32;
    int : 32;
    double d;
};

struct PadByte
{
    char : 8;
    double d;
};

struct PadSecond
{
    double d;
    long : 64;
};

struct PadOnly
{
    long : 64;
};

struct PadOnlyTwo
{
    int : 32;
    int : 32;
    long : 64;
};

struct Flexible
{
    unsigned short m0;
    double fam[];
};

struct FlexibleChars
{
    int m0;
    char fam[];
};

struct EndsFlexible
{
    long a;
    struct FlexibleChars f;
};

union FlexibleUnion
{
    long a;
    char fam[];
};

struct Empty give_empty(int a, long b);
struct Zero give_zero(int a, long b);
long take_empty(struct Empty e, int a, struct Empty f, long b);
long take_inside(struct EmptyInside p);
long take_first(struct EmptyFirst p);
long take_last(struct EmptyLast p);
long take_array(struct EmptyArray p);
struct EmptyLast give_last(long x);
struct EmptyFirst give_first(long x);

long take_pad_double(struct PadDouble s, long x, double y);
long take_pad_long(struct PadLong s, long x);
long take_pad_ints(struct PadInts s, long x);
long take_pad_byte(struct PadByte s, long x);
long take_pad_second(struct PadSecond s, long x);
long take_pad_only(struct PadOnly p, long x, struct PadOnlyTwo q, long y);
long take_pad_late(long a, long b, long c, long d, long e, long f, struct PadLong s, long g);
double take_pad_late_sse(double a, double b, double c, double d, double e, double f, double g, double h, struct PadDouble s, double i);
struct PadLong give_pad_long(long x);
struct PadDouble give_pad_double(long x);
struct PadOnly give_pad_only(long x);

long take_flexible(struct Flexible p);
long take_flexible_chars(struct FlexibleChars p, int x);
long take_ends_flexible(struct EndsFlexible p, long x);
long take_flexible_union(union FlexibleUnion p, long x);
struct FlexibleChars give_flexible_chars(int x);

extern int record_classes_seen;
