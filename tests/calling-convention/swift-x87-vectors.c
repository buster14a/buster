// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef long double One __attribute__((ext_vector_type(1)));
typedef long double Two __attribute__((vector_size(32)));
typedef long double Three __attribute__((ext_vector_type(3)));
typedef long double Eight __attribute__((vector_size(128)));
typedef double Doubles __attribute__((ext_vector_type(3)));

#define A 0x1.0000000000000002p0L
#define B 0x1.0000000000000004p0L
#define C 0x1.0000000000000006p0L
#define SWIFT __attribute__((swiftcall,noinline))

struct Single { One v; };
struct Record { Two v; };
struct Triple { Three v; };
extern const Two two;
extern const Three three;
extern const Eight eight;
SWIFT struct Single single(struct Single);
SWIFT struct Record combine(struct Record, struct Record);
SWIFT struct Triple choose(struct Triple, struct Triple);
int inspect(const Two *, const Three *, const Eight *, unsigned);
void replace(Three *, const Three *);
void edit(Three *, unsigned, long double);
void convert(Three *, const Doubles *);
void shuffle(Three *, const Three *);
long double array_lane(const long double *, unsigned);

#ifdef CALLER
int main(void)
{
    if (sizeof(Two) != 32 || sizeof(Three) != 64 || sizeof(Eight) != 128 ||
        two[0] != A || two[1] != B || three[1] != B || three[2] != C || eight[7] != A)
    {
        return 1;
    }
    Two v = {3,A};
    Eight w = {5,6,7,8,9,10,11,C};
    Three pair[2] = {{4,B,C},{7,8,9}};
    if (!inspect(&v,&pair[0],&w,1))
    {
        return 2;
    }
    edit(&pair[0],1,A);
    if (pair[0][0] != 4 || pair[0][1] != A || pair[0][2] != C)
    {
        return 3;
    }
    replace(&pair[0],&three);
    if (pair[0][0] != A || pair[0][1] != B || pair[0][2] != C || pair[1][0] != 7 || pair[1][2] != 9)
    {
        return 4;
    }
    convert(&pair[0],&(Doubles){1,2.25,3.5});
    shuffle(&pair[0],&pair[1]);
    if (pair[0][0] != 7 || pair[0][1] != 3.5 || pair[0][2] != 2.25)
    {
        return 5;
    }
    long double array[] = {A,B,C};
    struct Record r = combine((struct Record){{1.5L,2.25L}},(struct Record){{4.375L,8.75L}});
    struct Triple t = choose((struct Triple){{A,B,C}},(struct Triple){{C,A,B}});
    return single((struct Single){{B}}).v[0] != B || array_lane(array,1) != B || r.v[0] != 10.25L || r.v[1] != 6.625L ||
           t.v[0] != C || t.v[1] != A || t.v[2] != B;
}
#else
const Two two = {A,B};
const Three three = {A,B,C};
const Eight eight = {0,0,0,0,0,0,0,A};
int inspect(const Two *v, const Three *e, const Eight *w, unsigned i)
{
    return (*v)[i] == A && (*e)[i] == B && (*e)[i+1] == C && (*w)[i+6] == C;
}
void replace(Three *dst, const Three *src) { *dst = *src; }
void edit(Three *dst, unsigned i, long double x) { (*dst)[i] = x; }
void convert(Three *dst, const Doubles *src) { *dst = __builtin_convertvector(*src,Three); }
void shuffle(Three *dst, const Three *src) { *dst = __builtin_shufflevector(*dst,*src,3,2,1); }
long double array_lane(const long double *v, unsigned i) { return v[i]; }
SWIFT struct Single single(struct Single x) { return x; }
SWIFT struct Record combine(struct Record a, struct Record b)
{
    return (struct Record){{a.v[0]+b.v[1],a.v[1]+b.v[0]}};
}
SWIFT struct Triple choose(struct Triple a, struct Triple b)
{
    return a.v[0] == A && a.v[2] == C ? b : a;
}
#endif
