// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields of packed structs whose bits cross the end of their unit (#5558). Packing starts such a field at any
// bit of its first byte, so a char, short, int or long field covers one byte more than its unit; it must be read and
// written in full, with sign extension, and never past its last byte. Each struct is used as a global with a static
// initializer, as a local and through a pointer that pb_values gets at the end of a page whose successor is
// PROT_NONE. packed_bitfield_main.c prints the values and the bytes; the values suite compares them with clang.

#pragma pack(push, 1)
struct PbInt
{
    unsigned o : 7;
    signed p : 29;
    unsigned char tail;
};

struct PbUns
{
    unsigned a : 3;
    unsigned b : 30;
    unsigned c : 31;
};
#pragma pack(pop)

struct __attribute__((packed)) PbChar
{
    unsigned char a : 5;
    signed char b : 7;
    unsigned char c : 4;
};

struct __attribute__((packed)) PbShort
{
    unsigned char a : 2;
    short b : 16;
    unsigned short c : 15;
};

struct __attribute__((packed)) PbLong
{
    unsigned char a : 3;
    long b : 63;
    unsigned long c : 64;
};

struct PbInt pb_int = { 5u, -231049, 0xaau };
struct PbUns pb_uns = { 7u, 0x2abcdef1u, 0x7fffffffu };
struct PbChar pb_char = { 31u, -9, 15u };
struct PbShort pb_short = { 3u, -12345, 0x7ff1u };
struct PbLong pb_long = { 6u, -0x123456789abcdefL, 0xfedcba9876543210ul };

static unsigned pb_bytes(unsigned char* bytes, unsigned at, const void* p, unsigned n)
{
    const unsigned char* c = p;
    for (unsigned i = 0u; i < n; i += 1u)
    {
        bytes[at + i] = c[i];
    }
    return at + n;
}

// page_end is the first byte of a PROT_NONE page: each struct used through a pointer ends right before it.
unsigned pb_values(long long* vals, unsigned char* bytes, unsigned char* page_end)
{
    unsigned n = 0u;
    unsigned b = 0u;
    b = pb_bytes(bytes, b, &pb_int, sizeof pb_int);
    b = pb_bytes(bytes, b, &pb_uns, sizeof pb_uns);
    b = pb_bytes(bytes, b, &pb_char, sizeof pb_char);
    b = pb_bytes(bytes, b, &pb_short, sizeof pb_short);
    b = pb_bytes(bytes, b, &pb_long, sizeof pb_long);
    vals[n++] = pb_int.p;
    vals[n++] = pb_uns.b;
    vals[n++] = pb_char.b;
    vals[n++] = pb_short.b;
    vals[n++] = pb_long.b;
    vals[n++] = (long long)pb_long.c;

    struct PbInt li;
    struct PbUns lu;
    for (unsigned i = 0u; i < sizeof li; i += 1u)
    {
        ((unsigned char*)&li)[i] = 0u;
    }
    for (unsigned i = 0u; i < sizeof lu; i += 1u)
    {
        ((unsigned char*)&lu)[i] = 0xffu;
    }
    li.tail = 0xaau;
    li.p = -231049;
    b = pb_bytes(bytes, b, &li, sizeof li);
    vals[n++] = li.p;
    vals[n++] = li.o;
    vals[n++] = li.tail;
    lu.b = 0u;
    b = pb_bytes(bytes, b, &lu, sizeof lu);
    lu.b = 0x2abcdef1u;
    vals[n++] = lu.b;
    vals[n++] = lu.a;
    vals[n++] = lu.c;

    struct PbInt* pi = (struct PbInt*)(page_end - sizeof(struct PbInt));
    pi->o = 3u;
    pi->tail = 0x55u;
    pi->p = 0x0abcdef1;
    vals[n++] = pi->p;
    pi->p |= 1 << 28;
    vals[n++] = pi->p;
    pi->p += 7;
    vals[n++] = pi->p;
    b = pb_bytes(bytes, b, pi, sizeof *pi);

    struct PbChar* pc = (struct PbChar*)(page_end - sizeof(struct PbChar));
    pc->a = 1u;
    pc->c = 9u;
    pc->b = -9;
    vals[n++] = pc->b;
    pc->b = 40;
    pc->b -= 100;
    vals[n++] = pc->b;
    b = pb_bytes(bytes, b, pc, sizeof *pc);

    struct PbShort* ps = (struct PbShort*)(page_end - sizeof(struct PbShort));
    ps->a = 2u;
    ps->c = 0x1234u;
    ps->b = -12345;
    vals[n++] = ps->b;
    ps->b = 3;
    ps->b *= -7;
    vals[n++] = ps->b;
    ps->c += 0x7000u;
    vals[n++] = ps->c;
    b = pb_bytes(bytes, b, ps, sizeof *ps);

    struct PbLong* pl = (struct PbLong*)(page_end - sizeof(struct PbLong));
    pl->a = 5u;
    pl->b = 0x3edcba9876543210L;
    pl->c = 0x8000000000000001ul;
    vals[n++] = pl->b;
    vals[n++] = (long long)pl->c;
    pl->b = -1;
    pl->b++;
    pl->c--;
    vals[n++] = pl->b;
    vals[n++] = (long long)pl->c;
    vals[n++] = pl->a;
    b = pb_bytes(bytes, b, pl, sizeof *pl);
    vals[n++] = (long long)b;
    return n;
}
