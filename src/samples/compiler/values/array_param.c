// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 6.7.6.3 array parameter qualifiers and VLA prototype [*] forms (#5531):
// [static N], [const N], [restrict N], [volatile N], mixed qualifier/static orders, [*], [const *],
// and a constant expression extent must parse inside the brackets and leave one decayed pointer parameter,
// keeping every later parameter's SysV ABI register and stack slot. The forms are exercised before, between
// and after scalar, SSE and stack-passed parameters and through prototypes. array_param_main.c prints every
// function's values for comparison with clang.

#include <stddef.h>
#include <stdint.h>

uint32_t ap_plain(int32_t a, const uint8_t t[16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 17u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_static(int32_t a, const uint8_t t[static 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 17u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_static_simple(const uint8_t t[static 16], size_t i)
{
    return (uint32_t)t[i & 15u] * 29u + (uint32_t)(i & 15u) * 7u;
}

uint32_t ap_const(int32_t a, const uint8_t t[const 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 19u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_restrict(int32_t a, const uint8_t t[restrict 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 23u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_volatile(int32_t a, const uint8_t t[volatile 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 27u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_static_const_restrict(int32_t a, const uint8_t t[static const restrict 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 31u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_const_static(int32_t a, const uint8_t t[const static 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 37u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_restrict_static(int32_t a, const uint8_t t[restrict static 24], size_t i, uint32_t b)
{
    return (uint32_t)t[i % 24u] * 41u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_static_volatile_const(int32_t a, const uint8_t t[static volatile const 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 43u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_static_expr(int32_t a, const uint8_t t[static sizeof(uint64_t) * 2], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 47u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_unnamed_callee(int32_t a, const uint8_t [static 16], size_t i, uint32_t b);
uint32_t ap_unnamed_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b)
{
    return ap_unnamed_callee(a, t, i, b) + (uint32_t)(i & 7u) * 3u;
}

uint32_t ap_2d(int32_t a, const uint8_t t[static 8][4], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 7u][i & 3u] * 53u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_multi(int32_t a, const uint8_t x[static 16], int32_t b, const int16_t y[const 12], size_t i, const uint32_t z[restrict static 10], uint64_t tail)
{
    const uint32_t xv = x[i & 15u];
    const uint32_t yv = (uint32_t)(uint16_t)y[i % 12u];
    const uint32_t zv = z[i % 10u];
    return xv * 59u + (uint32_t)a * 3u + (uint32_t)b * 5u + yv * 7u + (uint32_t)(i & 7u) * 11u + zv * 13u + (uint32_t)tail;
}

uint64_t ap_many(const uint8_t t[static 16], int32_t a, uint32_t b, int64_t c, uint32_t d, uint32_t e, uint32_t f, size_t i, uint64_t g)
{
    return (uint64_t)t[i & 15u] * UINT64_C(61) + (uint64_t)(uint32_t)a * 3u + (uint64_t)b * 5u +
           (uint64_t)c * 7u + (uint64_t)d * 11u + (uint64_t)e * 13u + (uint64_t)f * 17u +
           (uint64_t)(i & 7u) * 19u + g * 23u;
}

double ap_mix(int32_t a, const uint8_t t[const 16], double x, size_t i, float y, uint32_t b)
{
    return (double)t[i & 15u] + (double)a * 0.25 + x * 0.5 + (double)(i & 7u) * 0.125 + (double)y * 0.75 + (double)b * 0.0625;
}

uint32_t ap_ptr_array(int32_t a, const uint16_t (*p)[3], size_t i, int32_t b)
{
    return (uint32_t)p[i & 1u][i % 3u] * 67u + (uint32_t)a * 3u + (uint32_t)b * 5u + (uint32_t)(i & 7u) * 7u;
}

uint32_t ap_proto_callee(int32_t a, const uint8_t t[static const restrict 16], size_t i, uint32_t b);
uint32_t ap_proto_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b)
{
    return ap_proto_callee(a, t, i, b) + (uint32_t)(i & 7u) * 3u;
}
uint32_t ap_proto_callee(int32_t a, const uint8_t t[static const restrict 16], size_t i, uint32_t b)
{
    return (uint32_t)t[i & 15u] * 71u + (uint32_t)a * 3u + (uint32_t)(i & 7u) * 5u + b;
}

uint32_t ap_star_callee(int32_t a, const uint8_t t[*], size_t i, uint32_t b);
uint32_t ap_const_star_callee(int32_t a, const uint8_t t[const *], size_t i, uint32_t b);
uint32_t ap_star_caller(int32_t a, const uint8_t* t, size_t i, uint32_t b)
{
    return ap_star_callee(a, t, i, b) + ap_const_star_callee(a, t, i, b) + (uint32_t)(i & 7u);
}

// A size that asks for the type of a parameter before it, in a list that is read before a definition binds them.
uint32_t ap_sizeof(uint8_t a, const uint8_t t[][sizeof(a) + 2], const uint16_t* p, const uint8_t u[][sizeof(*p)][sizeof(p) - 5], size_t i);
uint32_t ap_sizeof(uint8_t a, const uint8_t t[][sizeof(a) + 2], const uint16_t* p, const uint8_t u[][sizeof(*p)][sizeof(p) - 5], size_t i)
{
    return (uint32_t)sizeof(*t) * 1000000u + (uint32_t)sizeof(*u) * 10000u + t[1][i % 3u] * 3u + u[1][1][i % 3u] * 5u + a + p[i & 1u];
}

// The qualifiers in the brackets are the pointer's (6.7.6.3p7): what `&t` points to says so.
#define AP_QUALIFIERS(t) _Generic(&(t), const uint8_t**: 1u, const uint8_t* const*: 2u, const uint8_t* volatile*: 3u, const uint8_t* const volatile*: 4u, default: 5u)
uint32_t ap_qualifiers(const uint8_t a[16], const uint8_t b[const 16], const uint8_t c[volatile 16], const uint8_t d[static const volatile 16],
                       const uint8_t e[volatile static 16], const uint8_t f[const])
{
    uint32_t sum = AP_QUALIFIERS(a);
    sum = sum * 10u + AP_QUALIFIERS(b);
    sum = sum * 10u + AP_QUALIFIERS(c);
    sum = sum * 10u + AP_QUALIFIERS(d);
    sum = sum * 10u + AP_QUALIFIERS(e);
    sum = sum * 10u + AP_QUALIFIERS(f);
    return sum * 10u + (uint32_t)(sizeof(a) + sizeof(d) - 8u);
}
