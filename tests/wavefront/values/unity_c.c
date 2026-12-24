// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Third part of unity.c: the functions with external linkage, which name the others.

int un_check_chain(int x)
{
    return un_a_mid(x) + un_b_early(x) + un_b_uses_inl(x) + un_b_knr(x, 3) +
           un_b_inh_live(x) + un_b_inh_ext_live(x);
}

int un_check_parity(unsigned n)
{
    return un_a_even(n) * 2 + un_a_odd(n);
}

int un_check_counter(void)
{
    const int first = un_a_counter(3);
    return first + un_a_counter(4) * 100;
}

int un_check_table(int a, int b)
{
    int r = 0;
    for (int i = 0; i < 3; i += 1)
    {
        r = r * 31 + un_b_ops[i](a, b);
    }
    return r;
}

int un_check_pick(int x)
{
    return un_b_pick(0)(x) * 1000 + un_b_pick(1)(x) + (un_b_pick(1) == un_b_twice ? 7 : 0);
}

double un_check_vec(double x)
{
    const UnVec a = { x, 2.0, 5 };
    const UnVec b = { 0.5, x, 12 };
    const UnVec r = un_a_vec_add(a, b);
    return un_a_scale(r.x, 3.0f) + r.y + (double)r.tag;
}

long un_check_va(void)
{
    return un_a_sum_va(4, 10, 20, 30, 40) + un_a_sum_va(0);
}

unsigned un_check_pack(void)
{
    return un_a_packed_size() * 1000u + un_a_plain_size();
}

unsigned un_check_body_pragmas(void)
{
    return un_b_pack_live() * 1000000u + (unsigned)(sizeof(struct UnBOpened) * 10000u + sizeof(struct UnBTwo) * 100u + sizeof(struct UnBShut));
}

unsigned un_check_sizeof(void)
{
    return (unsigned)sizeof(un_b_sized());
}

uint64_t un_check_packed_payloads(int x)
{
    return un_a_packed_payloads(x) + (uint64_t)(unsigned)(un_a_tail_61(x) + un_a_tail_64(x));
}

double un_check_kr(float x)
{
    return un_b_kr_half(x) * 1000 + un_b_kr_many(x, 3, 1.5f, 2.5f, x, 4.5f, 5.5f, x, 7.5f, 8.5f, x + 9);
}
