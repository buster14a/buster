// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// One-instruction AT&T integer add/sub inline asm on register operands (#6801):
// 32- and 64-bit add/sub, matching and read/write constraints, named and numbered operands,
// literal and constrained immediates, clobbers and =@cc<cond> flag outputs, modulo wraparound,
// tied and live inputs, storage classes, volatile, and spelling variants.
#include <stddef.h>
#include <stdint.h>

typedef struct AaFlags AaFlags;
struct AaFlags
{
    unsigned o;
    unsigned no;
    unsigned c;
    unsigned b;
    unsigned nae;
    unsigned nc;
    unsigned ae;
    unsigned nb;
    unsigned z;
    unsigned e;
    unsigned nz;
    unsigned ne;
    unsigned be;
    unsigned na;
    unsigned a;
    unsigned nbe;
    unsigned s;
    unsigned ns;
    unsigned p;
    unsigned np;
    unsigned l;
    unsigned nge;
    unsigned ge;
    unsigned nl;
    unsigned le;
    unsigned ng;
    unsigned g;
    unsigned nle;
};

typedef struct AaBits AaBits;
struct AaBits
{
    unsigned f0 : 1;
    unsigned f1 : 3;
    int f2 : 4;
};

enum AaConsts
{
    AA_K5 = 5,
    AA_K31 = 31,
    AA_K63 = 63,
    AA_K127 = 127,
    AA_K255 = 255,
};

int aa_eval_log[32];
int aa_eval_count;

static int aa_record(int tag)
{
    aa_eval_log[aa_eval_count] = tag;
    aa_eval_count += 1;
    return tag;
}

static unsigned* aa_pick_u32(unsigned* p, int tag)
{
    (void)aa_record(tag);
    return p;
}

// Exact #6801 reproducer.
unsigned aa_repro_addl(unsigned a, unsigned b)
{
    __asm__("addl %1, %0" : "+r"(a) : "r"(b) : "cc");
    return a;
}

unsigned aa_basic_ops32(unsigned a, unsigned b, int which)
{
    unsigned r = a;
    if (which == 0)
    {
        __asm__("addl %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 1)
    {
        __asm__("subl %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 2)
    {
        __asm__("add %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 3)
    {
        __asm__("sub %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 4)
    {
        __asm__("ADDL %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else
    {
        __asm__("SUB %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    return r;
}

uint64_t aa_basic_ops64(uint64_t a, uint64_t b, int which)
{
    uint64_t r = a;
    if (which == 0)
    {
        __asm__("addq %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 1)
    {
        __asm__("subq %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 2)
    {
        __asm__("add %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 3)
    {
        __asm__("sub %1, %0" : "+r"(r) : "r"(b) : "cc");
    }
    else if (which == 4)
    {
        __asm__("ADDQ %q1, %q0" : "+r"(r) : "r"(b) : "cc");
    }
    else
    {
        __asm__("SUBQ %q1, %q0" : "+r"(r) : "r"(b) : "cc");
    }
    return r;
}

// Signed 32/64-bit modulo wraparound and pointer byte-offset arithmetic.
int32_t aa_signed_add32(int32_t a, int32_t b)
{
    __asm__("addl %1, %0" : "+r"(a) : "r"(b) : "cc");
    return a;
}

int64_t aa_signed_sub64(int64_t a, int64_t b)
{
    __asm__("subq %1, %0" : "+r"(a) : "r"(b) : "cc");
    return a;
}

ptrdiff_t aa_ptr_step(const char* base, uint64_t off)
{
    const char* p = base;
    __asm__("addq %1, %0" : "+r"(p) : "r"(off) : "cc");
    __asm__("subq $3, %0" : "+r"(p) : : "cc");
    return p - base;
}

// Matching, read/write, fixed-register, early-clobber, swapped-order, and named constraints.
uint64_t aa_constraints(uint32_t a32, uint32_t b32, uint64_t a64, uint64_t b64, uint64_t* out)
{
    uint32_t r0 = 0u;
    uint32_t r1 = 0u;
    uint32_t r2 = 0u;
    uint32_t r3 = 0u;
    uint32_t r4 = a32;
    uint32_t r5 = a32;
    uint32_t r6 = a32;
    uint32_t r7 = a32;
    uint64_t q0 = 0u;
    uint64_t q1 = 0u;
    uint64_t q2 = 0u;
    uint64_t q3 = a64;

    __asm__("addl %2, %0" : "=r"(r0) : "0"(a32), "r"(b32) : "cc");
    __asm__("subl %1, %0" : "=r"(r1) : "r"(b32), "0"(a32) : "cc");
    __asm__("addl %2, %1" : "=r"(r2) : "0"(a32), "r"(b32) : "cc");
    __asm__("subl %[rhs], %[lhs]" : [dst] "=r"(r3) : [lhs] "[dst]"(a32), [rhs] "r"(b32) : "cc");
    __asm__("addl %1, %0" : "+a"(r4) : "d"(b32) : "cc");
    __asm__("subl %1, %0" : "+q"(r5) : "c"(b32) : "cc");
    __asm__("addl %1, %0" : "+&r"(r6) : "S"(b32) : "cc");
    __asm__("subl %1, %0" : "+D"(r7) : "b"(b32) : "cc");

    __asm__("addq %2, %0" : "=a"(q0) : "a"(a64), "r"(b64) : "cc");
    __asm__("subq %1, %0" : "=d"(q1) : "r"(b64), "d"(a64) : "cc");
    __asm__("addq %[rhs], %0" : "=&r"(q2) : "0"(a64), [rhs] "Q"(b64) : "cc");
    __asm__("subq %1, %[dst]" : [dst] "+R"(q3) : "r"(b64) : "cc");

    out[0] = r0;
    out[1] = r1;
    out[2] = r2;
    out[3] = r3;
    out[4] = r4;
    out[5] = r5;
    out[6] = r6;
    out[7] = r7;
    out[8] = q0;
    out[9] = q1;
    out[10] = q2;
    out[11] = q3;
    return (uint64_t)a32 + (uint64_t)b32 + a64 + b64;
}

// Modifiers %k / %q, 32->64 tied zero-extension, and self add/sub (including write-only self-sub).
void aa_widths_and_self(int32_t neg32, uint64_t hi64, uint64_t rhs64, uint64_t* out)
{
    uint64_t z64 = hi64;
    __asm__("addl %1, %k0" : "+r"(z64) : "r"(neg32) : "cc");

    uint64_t z64_sub = 0u;
    __asm__("subl %2, %k0" : "=r"(z64_sub) : "0"(hi64), "r"(neg32) : "cc");

    uint32_t lo32 = (uint32_t)neg32;
    __asm__("addl %k1, %0" : "+r"(lo32) : "r"(hi64) : "cc");

    uint64_t tied32_to_64 = 0u;
    __asm__("addq %2, %0" : "=r"(tied32_to_64) : "0"(neg32), "r"(rhs64) : "cc");

    uint64_t tied32_sub = 0u;
    __asm__("subq %2, %0" : "=r"(tied32_sub) : "0"(neg32), "r"(rhs64) : "cc");

    uint32_t dbl32 = (uint32_t)hi64;
    __asm__("addl %0, %0" : "+r"(dbl32) : : "cc");

    uint64_t dbl64 = hi64;
    __asm__("addq %[x], %[x]" : [x] "+r"(dbl64) : : "cc");

    uint32_t zero_rw = 0x12345678u;
    __asm__("subl %0, %0" : "+r"(zero_rw) : : "cc");

    uint32_t zero_tied = 0xdeadbeefu;
    __asm__("subl %0, %0" : "=r"(zero_tied) : "0"(lo32) : "cc");

    uint32_t zero_wo = 0x55555555u;
    unsigned zf = 0u;
    unsigned cf = 1u;
    __asm__("subl %0, %0" : "=r"(zero_wo), "=@ccz"(zf), "=@ccc"(cf) : : "cc");

    uint32_t dbl_fixed = 0u;
    __asm__("addl %0, %0" : "=a"(dbl_fixed) : "a"(dbl32) : "cc");

    uint64_t zero_wo64 = 0x1122334455667788ULL;
    __asm__("subq %0, %0" : "=r"(zero_wo64) : : "cc");

    out[0] = z64;
    out[1] = z64_sub;
    out[2] = lo32;
    out[3] = tied32_to_64;
    out[4] = tied32_sub;
    out[5] = dbl32;
    out[6] = dbl64;
    out[7] = zero_rw;
    out[8] = zero_tied;
    out[9] = ((uint64_t)zero_wo << 16) | ((uint64_t)zf << 8) | cf;
    out[10] = zero_wo64;
    out[11] = dbl_fixed;
}

// Literal and constrained immediates, $%c modifier, and mixed register/immediate constraints.
void aa_immediates(uint32_t a32, uint64_t a64, uint32_t rt32, uint64_t rt64, uint64_t* out)
{
    uint32_t u = a32;
    __asm__("addl $0, %0" : "+r"(u) : : "cc");
    __asm__("addl $1, %0" : "+r"(u) : : "cc");
    __asm__("subl $-1, %0" : "+r"(u) : : "cc");
    __asm__("addl $+7, %0" : "+r"(u) : : "cc");
    __asm__("addl $0x10, %0" : "+r"(u) : : "cc");
    __asm__("subl $0X08, %0" : "+r"(u) : : "cc");
    __asm__("addl $010, %0" : "+r"(u) : : "cc");
    __asm__("addl $0b1010, %0" : "+r"(u) : : "cc");
    __asm__("addl $0x80000000, %0" : "+r"(u) : : "cc");
    __asm__("subl $0xffffffff, %0" : "+r"(u) : : "cc");
    out[0] = u;

    uint64_t q = a64;
    __asm__("addq $0x7fffffff, %0" : "+r"(q) : : "cc");
    __asm__("subq $-2147483648, %0" : "+r"(q) : : "cc");
    __asm__("addq $-1, %0" : "+r"(q) : : "cc");
    out[1] = q;

    uint32_t c32 = a32;
    __asm__("addl %1, %0" : "+r"(c32) : "i"(AA_K5 + (int)sizeof(int)) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "n"(1 ? 11 : 99) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "I"(AA_K31) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "J"(AA_K63) : "cc");
    __asm__("subl %1, %0" : "+r"(c32) : "K"(-128) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "K"(AA_K127) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "N"(AA_K255) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "e"(0x80000000u) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "K"(0xffffffffu) : "cc");
    __asm__("addl %1, %0" : "+r"(c32) : "i"((unsigned char)0xff) : "cc");
    __asm__("addl $%c1, %0" : "+r"(c32) : "i"(42) : "cc");
    __asm__("subl $%c[k], %[dst]" : [dst] "+r"(c32) : [k] "K"(-17) : "cc");
    out[2] = c32;

    uint64_t c64 = a64;
    __asm__("addq %1, %0" : "+r"(c64) : "i"(0xffffffffu) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "i"(0xffffffffffffffffULL) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "K"(0xffffffffffffffffULL) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "e"(0x80000000u) : "cc");
    __asm__("subq $%c1, %0" : "+r"(c64) : "e"(-2147483648L) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "re"(0x100000005ULL) : "cc");
    __asm__("subq %1, %0" : "+r"(c64) : "re"(rt64) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "g"(rt64) : "cc");
    __asm__("addq %1, %0" : "+r"(c64) : "g"(123) : "cc");
    out[3] = c64;

    uint32_t m32 = a32;
    __asm__("addl %1, %0" : "+r"(m32) : "ri"(19) : "cc");
    __asm__("addl %1, %0" : "+r"(m32) : "ri"(rt32) : "cc");
    __asm__("addl %1, %0" : "+r"(m32) : "rI"(100) : "cc");
    __asm__("subl %1, %0" : "+r"(m32) : "rK"(300) : "cc");
    __asm__("addl %1, %0" : "+r"(m32) : "rm"(rt32) : "cc");
    __asm__("addl %1, %0" : "+r"(m32) : "ri"((aa_record(77), 5u)) : "cc");
    out[4] = m32;
}

// All 30 x86-64 =@cc<cond> flag outputs across 32-bit and 64-bit add/sub.
uint32_t aa_all_flags32(uint32_t a, uint32_t b, int is_sub, AaFlags* f)
{
    uint32_t r = a;
    if (!is_sub)
    {
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@cco"(f->o), "=@ccno"(f->no), "=@ccc"(f->c), "=@ccb"(f->b), "=@ccnae"(f->nae)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnc"(f->nc), "=@ccae"(f->ae), "=@ccnb"(f->nb), "=@ccz"(f->z), "=@cce"(f->e)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnz"(f->nz), "=@ccne"(f->ne), "=@ccbe"(f->be), "=@ccna"(f->na), "=@cca"(f->a)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnbe"(f->nbe), "=@ccs"(f->s), "=@ccns"(f->ns), "=@ccp"(f->p), "=@ccnp"(f->np)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccl"(f->l), "=@ccnge"(f->nge), "=@ccge"(f->ge), "=@ccnl"(f->nl)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccle"(f->le), "=@ccng"(f->ng), "=@ccg"(f->g), "=@ccnle"(f->nle)
                : [rhs] "r"(b)
                : "cc");
    }
    else
    {
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@cco"(f->o), "=@ccno"(f->no), "=@ccc"(f->c), "=@ccb"(f->b), "=@ccnae"(f->nae)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnc"(f->nc), "=@ccae"(f->ae), "=@ccnb"(f->nb), "=@ccz"(f->z), "=@cce"(f->e)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnz"(f->nz), "=@ccne"(f->ne), "=@ccbe"(f->be), "=@ccna"(f->na), "=@cca"(f->a)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnbe"(f->nbe), "=@ccs"(f->s), "=@ccns"(f->ns), "=@ccp"(f->p), "=@ccnp"(f->np)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccl"(f->l), "=@ccnge"(f->nge), "=@ccge"(f->ge), "=@ccnl"(f->nl)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subl %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccle"(f->le), "=@ccng"(f->ng), "=@ccg"(f->g), "=@ccnle"(f->nle)
                : [rhs] "r"(b)
                : "cc");
    }
    return r;
}

uint64_t aa_all_flags64(uint64_t a, uint64_t b, int is_sub, AaFlags* f)
{
    uint64_t r = a;
    if (!is_sub)
    {
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@cco"(f->o), "=@ccno"(f->no), "=@ccc"(f->c), "=@ccb"(f->b), "=@ccnae"(f->nae)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnc"(f->nc), "=@ccae"(f->ae), "=@ccnb"(f->nb), "=@ccz"(f->z), "=@cce"(f->e)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnz"(f->nz), "=@ccne"(f->ne), "=@ccbe"(f->be), "=@ccna"(f->na), "=@cca"(f->a)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnbe"(f->nbe), "=@ccs"(f->s), "=@ccns"(f->ns), "=@ccp"(f->p), "=@ccnp"(f->np)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccl"(f->l), "=@ccnge"(f->nge), "=@ccge"(f->ge), "=@ccnl"(f->nl)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("addq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccle"(f->le), "=@ccng"(f->ng), "=@ccg"(f->g), "=@ccnle"(f->nle)
                : [rhs] "r"(b)
                : "cc");
    }
    else
    {
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@cco"(f->o), "=@ccno"(f->no), "=@ccc"(f->c), "=@ccb"(f->b), "=@ccnae"(f->nae)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnc"(f->nc), "=@ccae"(f->ae), "=@ccnb"(f->nb), "=@ccz"(f->z), "=@cce"(f->e)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnz"(f->nz), "=@ccne"(f->ne), "=@ccbe"(f->be), "=@ccna"(f->na), "=@cca"(f->a)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccnbe"(f->nbe), "=@ccs"(f->s), "=@ccns"(f->ns), "=@ccp"(f->p), "=@ccnp"(f->np)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccl"(f->l), "=@ccnge"(f->nge), "=@ccge"(f->ge), "=@ccnl"(f->nl)
                : [rhs] "r"(b)
                : "cc");
        r = a;
        __asm__("subq %[rhs], %[dst]"
                : [dst] "+r"(r), "=@ccle"(f->le), "=@ccng"(f->ng), "=@ccg"(f->g), "=@ccnle"(f->nle)
                : [rhs] "r"(b)
                : "cc");
    }
    return r;
}

// Flag output first (operand 0), diverse flag destination types (bool, char, short, long, bit-fields).
uint64_t aa_flag_shapes(uint32_t a, uint32_t b, AaBits* bits)
{
    _Bool fb = 0;
    signed char fc = 0;
    unsigned short fs = 0u;
    uint64_t fl = 0u;
    uint32_t r1 = a;
    __asm__("addl %5, %1" : "=@ccc"(fb), "+r"(r1), "=@cco"(fc), "=@ccs"(fs), "=@ccp"(fl) : "r"(b));

    uint32_t r2 = 0u;
    __asm__("subl %5, %1" : "=@ccz"(bits->f0), "=r"(r2), "=@ccc"(bits->f1), "=@cco"(bits->f2) : "1"(a), "r"(b) : "cc");

    return (uint64_t)r1 ^ ((uint64_t)r2 << 32) ^ ((uint64_t)fb << 1) ^ ((uint64_t)(unsigned char)fc << 2) ^
           ((uint64_t)fs << 3) ^ (fl << 4);
}

// Live inputs across the statement, register pressure, loops, aliasing output/input.
uint64_t aa_live_and_pressure(uint32_t a, uint32_t b)
{
    uint32_t v0 = a + 1u;
    uint32_t v1 = b + 2u;
    uint32_t v2 = a ^ b;
    uint32_t v3 = a * 3u;
    uint32_t v4 = b * 5u;
    uint32_t v5 = v0 + v1;
    uint32_t v6 = v2 + v3;
    uint32_t v7 = v4 + v5;
    uint32_t acc = 0u;

    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        uint32_t s = 0u;
        __asm__("addl %2, %0" : "=r"(s) : "0"(a), "r"(b) : "cc");
        uint32_t d = 0u;
        __asm__("subl %2, %0" : "=r"(d) : "0"(s), "r"(v0) : "cc");
        acc += s + d + a + b;
    }

    // Aliasing output/input: "=r"(x) : "0"(y), "r"(x) must read both y and old x before writing x.
    uint32_t x = a;
    uint32_t y = b;
    __asm__("subl %2, %0" : "=r"(x) : "0"(y), "r"(x) : "cc");

    return (uint64_t)acc + (uint64_t)x + (uint64_t)y + (uint64_t)v0 + (uint64_t)v1 + (uint64_t)v2 +
           (uint64_t)v3 + (uint64_t)v4 + (uint64_t)v5 + (uint64_t)v6 + (uint64_t)v7;
}

// Single evaluation, storage classes, volatile, _Atomic, array/function decay, and spelling variants.
static uint32_t aa_static_u32 = 100u;
static _Thread_local uint64_t aa_tls_u64 = 200u;
static _Atomic uint32_t aa_atom_u32 = 300u;
static _Atomic uint64_t aa_atom_u64 = 400u;
static int aa_sample_arr[8];

static int aa_sample_fn(int x)
{
    return x + 1;
}

uint64_t aa_storage_and_spellings(uint32_t x, uint64_t y)
{
    uint32_t arr[4] = { 10u, 20u, 30u, 40u };
    uint32_t fbuf[2] = { 9u, 9u };
    volatile uint32_t vol = x;
    register uint32_t reg_v = x;

    __asm__("addl %2, %0" : "+r"(*aa_pick_u32(&arr[1], 1)), "=@ccc"(*aa_pick_u32(&fbuf[0], 2)) : "r"((aa_record(3), x)) : "cc");
    __asm__("subl %2, %0" : "=r"(*aa_pick_u32(&arr[2], 4)) : "0"((aa_record(5), arr[0])), "r"((aa_record(6), x)) : "cc");

    __asm__("addl %1, %0" : "+r"(aa_static_u32) : "r"(x) : "cc");
    __asm__("addq %1, %0" : "+r"(aa_tls_u64) : "r"(y) : "cc");
    __asm__("addl %1, %0" : "+r"(aa_atom_u32) : "r"(x) : "cc");
    __asm__("subq %1, %0" : "+r"(aa_atom_u64) : "r"(y) : "cc");
    __asm__("addl %1, %0" : "+r"(vol) : "r"(x) : "cc");
    __asm__("addl %1, %0" : "+r"(reg_v) : "r"(x) : "cc");

    // Spelling variants, clobber variants, adjacent strings, whitespace/comma spacing, volatile, inline.
    uint32_t sp = x;
    asm("addl %1,%0" : "+r"(sp) : "r"(x));
    __asm volatile("subl\t%1 , %0" : "+r"(sp) : "r"(x) : "flags");
    __asm__ __volatile__("  add" "l  %1 ,  %0  " : "+r"(sp) : "r"(x) : "c" "c", "mem" "ory");
    asm __volatile__ inline("addl $3, %0" : "+r"(sp) : : "memory", "cc");
    __asm__ __inline__("subl $1, %0" : "+r"(sp) : :);

    // Dead volatile asm must still compile cleanly.
    uint32_t dead = sp;
    __asm__ volatile("addl %1, %0" : "+r"(dead) : "r"(x) : "cc");

    // Array and function designator decay as 64-bit register inputs (deterministic delta).
    uint64_t pa = 16u;
    __asm__("addq %1, %0" : "+r"(pa) : "r"(aa_sample_arr) : "cc");
    __asm__("subq %1, %0" : "+r"(pa) : "r"(aa_sample_arr) : "cc");
    uint64_t pf = 32u;
    __asm__("addq %1, %0" : "+r"(pf) : "r"(aa_sample_fn) : "cc");
    __asm__("subq %1, %0" : "+r"(pf) : "r"(aa_sample_fn) : "cc");

    return (uint64_t)arr[1] + (uint64_t)arr[2] + (uint64_t)fbuf[0] + (uint64_t)aa_static_u32 +
           aa_tls_u64 + (uint64_t)aa_atom_u32 + aa_atom_u64 + (uint64_t)vol + (uint64_t)reg_v +
           (uint64_t)sp + pa + pf;
}
