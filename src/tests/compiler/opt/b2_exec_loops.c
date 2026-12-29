// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops of one block for wf_opt_b2_test --exec, which update variables with each operation and operand order, and whose last
// branch reads what the same block changes (#5601). Their twins (tests/compiler/opt/b2_exec_homes.c) keep each variable in
// one home, so that an operation has one register or spill slot for its result and an operand. Each loop is there alone,
// and with twenty more variables that take the registers.
// tests/compiler/opt/b2_exec_cases.c includes this file.
#pragma once

enum B2xCrowd
{
    B2X_CROWD_NONE,
    B2X_CROWD_INTS,
    B2X_CROWD_REALS,
    B2X_CROWDS,
};

#define BUSTER_B2X_CROWD 20u

// A type that a loop updates: the parameters its two operands come from, before the i64 %2 that counts the turns, the rows
// that make them, and their numbers.
typedef struct B2xLoopType B2xLoopType;
struct B2xLoopType
{
    const char* name;
    const char* params;
    const char* rows;
    uint32_t a;
    uint32_t b;
    enum B2xCrowd crowd;
};

enum B2xLoopTypes
{
    B2X_LOOP_I32 = 2,
    B2X_LOOP_F32 = 4,
    B2X_LOOP_I128 = 6,
    B2X_LOOP_F80 = 7,
    B2X_LOOP_V128 = 8,
};

static const B2xLoopType b2x_loop_types[9] = {
    { "i8", "i8, i8, i64", "", 0u, 1u, B2X_CROWD_INTS },
    { "i16", "i16, i16, i64", "", 0u, 1u, B2X_CROWD_INTS },
    { "i32", "i32, i32, i64", "", 0u, 1u, B2X_CROWD_INTS },
    { "i64", "i64, i64, i64", "", 0u, 1u, B2X_CROWD_INTS },
    { "f32", "f32, f32, i64", "", 0u, 1u, B2X_CROWD_REALS },
    { "f64", "f64, f64, i64", "", 0u, 1u, B2X_CROWD_REALS },
    { "i128", "i64, i64, i64", BUSTER_B2X_WIDE("50", "0", "1") BUSTER_B2X_WIDE("51", "1", "2"), 50u, 51u, B2X_CROWD_INTS },
    { "f80", "f64, f64, i64", "  %50:f80 = fpext %0\n  %51:f80 = fpext %1\n", 50u, 51u, B2X_CROWD_REALS },
    { "v128", "i64, i64, i64", BUSTER_B2X_VECTOR("50", "0", "1") BUSTER_B2X_VECTOR("51", "1", "2"), 50u, 51u, B2X_CROWD_REALS },
};

// Opens function NAME, with _crowded behind its name if CROWD, and its entry block: ROWS, and what the loop needs: 0, 1, the
// number of turns less one, and the crowd's first values. A register has to bring half of those constants to a spill slot.
static void b2x_loop_open(B2xGen* g, const char* name, const char* params, const char* rows, enum B2xCrowd crowd)
{
    b2x_def(g, B2X_LOOP, crowd != B2X_CROWD_NONE ? "loop_$a_crowded" : "loop_$a", params, "i64", rows, BUSTER_B2X_ARGS(name));
    g->used -= 2u; // reopen the body
    b2x_put(g, "  %%40:i64 = iconst 0\n  %%41:i64 = iconst 1\n  %%42:i64 = iconst 3\n  %%43:i64 = and %%2, %%42\n");
    for (uint32_t k = 0u; k < BUSTER_B2X_CROWD && crowd != B2X_CROWD_NONE; k += 1u)
    {
        b2x_put(g, crowd == B2X_CROWD_INTS ? "  %%%u:i64 = iconst 0x%s%x\n" : "  %%%u:f64 = fconst 0x3ff%s%x\n", 2000u + k, crowd == B2X_CROWD_INTS && k % 2u == 0u ? "" : "7654321",
                0x12345u + k * 0x1357u);
    }
}

// The loop's label, and its phis but for the kind's own: the counter %63 and the crowd, half of which shares its first values
// in pairs. A constant with one use is computed where it goes, and one with two is copied there.
static void b2x_loop_phis(B2xGen* g, enum B2xCrowd crowd)
{
    b2x_put(g, "  br bb1\nbb1:\n  %%63:i64 = phi2 %%40, %%64\n");
    for (uint32_t k = 0u; k < BUSTER_B2X_CROWD && crowd != B2X_CROWD_NONE; k += 1u)
    {
        b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", 2100u + k, crowd == B2X_CROWD_INTS ? "i64" : "f64", 2000u + k - (k % 4u == 1u ? 1u : 0u), 2300u + k);
    }
}

// The rest of the loop: the counter's next value %64 and the crowd's.
static void b2x_loop_step(B2xGen* g, enum B2xCrowd crowd)
{
    const bool reals = crowd == B2X_CROWD_REALS;
    b2x_put(g, "  %%64:i64 = add %%63, %%41\n");
    for (uint32_t k = 0u; k < BUSTER_B2X_CROWD && crowd != B2X_CROWD_NONE; k += 1u)
    {
        b2x_put(g, reals ? "  %%%u:f64 = fadd %%%u, %%%u\n  %%%u:f64 = fsub %%%u, %%%u\n" : "  %%%u:i64 = add %%%u, %%%u\n  %%%u:i64 = xor %%%u, %%%u\n", 2200u + k, 2100u + k,
                2100u + (k + 7u) % BUSTER_B2X_CROWD, 2300u + k, 2200u + k, 2100u + (k + 3u) % BUSTER_B2X_CROWD);
    }
}

// Rows that make an i64 of value V, a TYPE, numbered from ROW on. Returns its number. A wide value goes to @out instead.
static uint32_t b2x_loop_result(B2xGen* g, uint32_t type, uint32_t v, uint32_t row)
{
    if (type < B2X_LOOP_F32)
    {
        b2x_put(g, type == B2X_LOOP_F32 - 1u ? "  %%%u:i64 = not %%%u\n" : "  %%%u:i64 = sext %%%u\n", row + 2u, v);
    }
    else if (type < B2X_LOOP_I128)
    {
        b2x_put(g, type == B2X_LOOP_F32 ? "  %%%u:i32 = bitcast %%%u\n  %%%u:i64 = zext %%%u\n" : "  %%%u:i64 = bitcast %%%u\n  %%%u:i64 = not %%%u\n", row, v, row + 2u, row);
    }
    else
    {
        b2x_put(g, "  %%%u:ptr = symaddr @out\n  %%%u:i64 = iconst %u\n  %%%u:ptr = ptradd %%%u, %%%u\n  store %%%u, %%%u align 16 alias 0\n  %%%u:i64 = iconst 0\n", row, row + 1u, row % 100u, row + 3u, row, row + 1u,
                row + 3u, v, row + 2u);
    }
    return row + 2u;
}

// Folds the results in A, B and the crowd into one, in which their order counts, and returns it.
static void b2x_loop_close(B2xGen* g, uint32_t a, uint32_t b, enum B2xCrowd crowd)
{
    b2x_put(g, "  %%2600:i64 = iconst 31\n  %%2601:i64 = mul %%%u, %%2600\n  %%2602:i64 = add %%2601, %%%u\n  %%2603:i64 = mul %%2602, %%2600\n  %%2400:i64 = add %%2603, %%64\n", a, b);
    for (uint32_t k = 0u; k < BUSTER_B2X_CROWD && crowd != B2X_CROWD_NONE; k += 1u)
    {
        if (crowd == B2X_CROWD_REALS)
        {
            b2x_put(g, "  %%%u:i64 = bitcast %%%u\n", 2700u + k, 2300u + k);
        }
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%2600\n  %%%u:i64 = add %%%u, %%%u\n", 2500u + k, 2400u + k, 2401u + k, 2500u + k, (crowd == B2X_CROWD_REALS ? 2700u : 2300u) + k);
    }
    b2x_put(g, "  ret %%%u\n}\n", 2400u + (crowd != B2X_CROWD_NONE ? BUSTER_B2X_CROWD : 0u));
}

// Loops that update a variable of TYPE with ROW, whose $a and $b are the operands: the variable and another, the other way
// round, or the variable twice; then two variables from each other's old values, and two that move up. ROWS come first.
static void b2x_loop_updates(B2xGen* g, uint32_t type, const char* op, const char* rows, const char* row, uint32_t b, uint32_t forms)
{
    static const char* const names[5] = { "left", "right", "both", "pair", "shift" };
    const B2xLoopType* const t = &b2x_loop_types[type];
    for (uint32_t n = 0u; n < 10u; n += 1u)
    {
        const uint32_t form = n / 2u;
        const enum B2xCrowd crowd = n % 2u != 0u ? t->crowd : B2X_CROWD_NONE;
        if ((forms >> form & 1u) != 0u)
        {
            char name[48];
            char x[12];
            char y[12];
            snprintf(name, sizeof(name), "%s_%s_%s", op, t->name, names[form]);
            b2x_loop_open(g, name, t->params, t->rows, crowd);
            b2x_put(g, "%s", rows);
            b2x_loop_phis(g, crowd);
            const bool two = form >= 3u;
            b2x_put(g, "  %%61:%s = phi2 %%%u, %%%u\n", t->name, t->a, form == 4u ? 71u : 62u);
            if (two)
            {
                b2x_put(g, "  %%71:%s = phi2 %%%u, %%%u\n", t->name, b, form == 4u ? 62u : 72u);
            }
            snprintf(x, sizeof(x), "%%%u", form == 1u ? b : 61u);
            snprintf(y, sizeof(y), "%%%u", form == 0u ? b : two ? 71u : 61u);
            b2x_fill(g, row, BUSTER_B2X_ARGS(x, y, "62"));
            if (form == 3u)
            {
                b2x_fill(g, row, BUSTER_B2X_ARGS("%71", "%61", "72"));
            }
            b2x_loop_step(g, crowd);
            b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
            const uint32_t first = b2x_loop_result(g, type, form == 4u ? 61u : 62u, 100u);
            const uint32_t second = two ? b2x_loop_result(g, type, form == 4u ? 71u : 72u, 116u) : 40u;
            b2x_loop_close(g, first, second, crowd);
        }
    }
}

static void b2x_gen_loop_updates(B2xGen* g)
{
    static const char* const ops[6] = { "add", "sub", "mul", "and", "or", "xor" };
    static const char* const shifts[3] = { "shl", "lshr", "ashr" };
    static const char* const divs[4] = { "sdiv", "udiv", "srem", "urem" };
    static const char* const fops[4] = { "fadd", "fsub", "fmul", "fdiv" };
    char row[128];
    char rows[256];
    for (uint32_t type = 0u; type < BUSTER_B2X_COUNT(b2x_loop_types); type += 1u)
    {
        const B2xLoopType* const t = &b2x_loop_types[type];
        const bool real = type == B2X_LOOP_F32 || type == B2X_LOOP_F32 + 1u || type == B2X_LOOP_F80;
        const bool integer = !real && type != B2X_LOOP_V128;
        for (uint32_t o = 0u; o < 6u && integer; o += 1u)
        {
            snprintf(row, sizeof(row), "  %%$c:%s = %s $a, $b\n", t->name, ops[o]);
            b2x_loop_updates(g, type, ops[o], "", row, t->b, 31u);
        }
        for (uint32_t o = 0u; o < 4u && real; o += 1u)
        {
            snprintf(row, sizeof(row), "  %%$c:%s = %s $a, $b\n", t->name, fops[o]);
            b2x_loop_updates(g, type, fops[o], "", row, t->b, 31u);
        }
        // A shift's count, and a divisor from 1 to 15.
        if (integer && type >= B2X_LOOP_I32)
        {
            snprintf(rows, sizeof(rows), "  %%44:i64 = iconst 15\n  %%45:i64 = and %%2, %%44\n  %%46:i64 = or %%45, %%41\n  %%47:%s = %s %%46\n", t->name,
                     type == B2X_LOOP_I32 ? "trunc" : type == B2X_LOOP_I128 ? "zext" : "bitcast");
            for (uint32_t o = 0u; o < 7u; o += 1u)
            {
                const char* const op = o < 3u ? shifts[o] : divs[o - 3u];
                snprintf(row, sizeof(row), "  %%$c:%s = %s $a, $b\n", t->name, op);
                b2x_loop_updates(g, type, op, rows, row, 47u, 1u);
            }
        }
        // An address's forms, and a choice.
        for (uint32_t s = 1u; s < 4u && integer && type >= B2X_LOOP_I32 && type < B2X_LOOP_F32; s += 1u)
        {
            char name[16];
            snprintf(name, sizeof(name), "scaled%u", 1u << s);
            snprintf(row, sizeof(row), "  %%1$c:%s = iconst %u\n  %%2$c:%s = shl $b, %%1$c\n  %%$c:%s = add $a, %%2$c\n", t->name, s, t->name, t->name);
            b2x_loop_updates(g, type, name, "", row, t->b, 31u);
        }
        snprintf(row, sizeof(row), "  %%1$c:i1 = icmp ult %%63, %%41\n  %%$c:%s = select %%1$c, $a, $b\n", t->name);
        b2x_loop_updates(g, type, "select", "", row, t->b, 27u);
        for (uint32_t what = 0u; what < WF_VEC_COUNT && type == B2X_LOOP_V128; what += 1u)
        {
            if ((what < WF_VEC_SHLW || wf_ir_vec_sse[what] != 0u) && wf_ir_vec_ties(what, 16u))
            {
                snprintf(row, sizeof(row), "  %%$c:v128 = vec.bin %s $a, $b imm %u\n", wf_ir_vec_names[what], what == WF_VEC_PALIGNR ? 5u : 0u);
                b2x_loop_updates(g, type, wf_ir_vec_names[what], "", row, t->b, 11u);
            }
        }
    }
    // Conversions of the variable's own low bits.
    for (uint32_t t = 0u; t < 3u; t += 1u)
    {
        for (uint32_t sign = 0u; sign < 2u; sign += 1u)
        {
            char name[16];
            snprintf(name, sizeof(name), "%s_%s", sign != 0u ? "sext" : "zext", b2x_ints[t]);
            snprintf(row, sizeof(row), "  %%1$c:%s = trunc $a\n  %%$c:i64 = %s %%1$c\n", b2x_ints[t], sign != 0u ? "sext" : "zext");
            b2x_loop_updates(g, B2X_LOOP_F32 - 1u, name, "", row, 1u, 9u);
        }
    }
    // An index and an address that the memory they lead to replaces.
    b2x_loop_updates(g, B2X_LOOP_F32 - 1u, "chase_index", "  %44:i64 = iconst 255\n  %46:ptr = symaddr @buf\n",
                     "  %1$c:i64 = and $a, %44\n  %2$c:ptr = ptradd %46, %1$c\n  %3$c:i8 = load %2$c align 1 alias 0\n  %$c:i64 = zext %3$c\n", 1u, 9u);
}

// Copies an address form's rows with values PTR and INDEX for its %0 and %1.
static void b2x_loop_address(B2xGen* g, const char* rows, uint32_t ptr, uint32_t index)
{
    for (const char* p = rows; *p != '\0'; p += 1)
    {
        if (p[0] == '%' && (p[1] == '0' || p[1] == '1') && (p[2] < '0' || p[2] > '9'))
        {
            b2x_put(g, "%%%u", p[1] == '0' ? ptr : index);
            p += 1;
        }
        else
        {
            b2x_char(g, *p);
        }
    }
}

// Loops that go on while memory isn't 0, compared by the last branch, through a pointer or an index that the loop moves.
static void b2x_gen_loop_loads(B2xGen* g)
{
    enum
    {
        FORMS = 11, // the forms of b2x_addresses with a pointer
    };
    for (uint32_t n = 0u; n < FORMS * 4u * 2u * 2u * 2u; n += 1u)
    {
        const B2xAddress* const ad = &b2x_addresses[n / 32u];
        const char* const ty = b2x_ints[n / 8u % 4u];
        const bool index = (n & 4u) != 0u;
        const bool first = (n & 2u) != 0u;
        const enum B2xCrowd crowd = (n & 1u) != 0u ? B2X_CROWD_INTS : B2X_CROWD_NONE;
        const bool indexed = strncmp(ad->name, "index", 5u) == 0;
        if ((!index || indexed) && (crowd == B2X_CROWD_NONE || n / 8u % 4u == 3u))
        {
            char name[48];
            snprintf(name, sizeof(name), "while_%s_%s_%s%s", ty, ad->name, index ? "index" : "pointer", first ? "_first" : "");
            // 320 bytes that aren't 0, and 320 that are. A step is 64 bytes, or 16 of the index.
            b2x_loop_open(g, name, "i64, i64, i64",
                          "  %20:ptr = symaddr @big\n  %21:i64 = iconst 320\n  %22:i8 = iconst 1\n  memset %20, %22, %21\n  %23:ptr = ptradd %20, %21\n  %24:i8 = iconst 0\n  memset %23, %24, %21\n"
                          "  %25:i64 = iconst 64\n  %26:ptr = ptradd %20, %25\n  %27:i64 = iconst 3\n  %28:i64 = and %1, %27\n  %29:i64 = iconst 16\n",
                          crowd);
            b2x_put(g, "  %%30:%s = trunc %%0\n  %%31:%s = xor %%30, %%30\n", n / 8u % 4u == 3u ? "i32" : ty, n / 8u % 4u == 3u ? "i32" : ty);
            b2x_put(g, n / 8u % 4u == 3u ? "  %%32:i64 = zext %%31\n" : "  %%32:%s = bitcast %%31\n", ty);
            b2x_loop_phis(g, crowd);
            b2x_put(g, index ? "  %%61:i64 = phi2 %%28, %%62\n" : "  %%61:ptr = phi2 %%26, %%62\n");
            b2x_loop_address(g, ad->rows, index ? 26u : 61u, index ? 61u : 28u);
            b2x_loop_step(g, crowd);
            b2x_put(g, "  %%70:%s = load %%90 align 1 alias 0\n  %%60:i1 = icmp ne %%%u, %%%u\n  %%62:%s %%61, %%%u\n  cond_br %%60, bb1, bb2\nbb2:\n", ty, first ? 70u : 32u, first ? 32u : 70u,
                    index ? "i64 = add" : "ptr = ptradd", index ? 29u : 25u);
            b2x_put(g, "  %%71:i64 = %s\n", index ? "not %61" : "ptrtoint %61");
            b2x_loop_close(g, 71u, 40u, crowd);
        }
    }
}

// Loops that compute the next value of a variable, a pointer and an index and then store with the old ones: the variable where
// the pointer points, and the counter at the index.
static void b2x_gen_loop_stores(B2xGen* g)
{
    for (uint32_t n = 0u; n < BUSTER_B2X_COUNT(b2x_loop_types) * 2u; n += 1u)
    {
        const uint32_t type = n / 2u;
        const B2xLoopType* const t = &b2x_loop_types[type];
        const enum B2xCrowd crowd = n % 2u != 0u ? t->crowd : B2X_CROWD_NONE;
        const bool real = type >= B2X_LOOP_F32 && type != B2X_LOOP_I128;
        char name[48];
        snprintf(name, sizeof(name), "store_old_%s", t->name);
        b2x_loop_open(g, name, t->params, t->rows, crowd);
        b2x_put(g, "  %%44:ptr = symaddr @big\n  %%45:i64 = iconst 256\n  %%46:ptr = ptradd %%44, %%45\n  %%47:i64 = iconst 16\n");
        b2x_loop_phis(g, crowd);
        b2x_put(g, "  %%61:%s = phi2 %%%u, %%62\n  %%71:ptr = phi2 %%44, %%72\n  %%81:i64 = phi2 %%41, %%82\n", t->name, t->a);
        if (type == B2X_LOOP_V128)
        {
            b2x_put(g, "  %%62:v128 = vec.bin paddb %%61, %%%u imm 0\n", t->b);
        }
        else
        {
            b2x_put(g, "  %%62:%s = %s %%61, %%%u\n", t->name, real ? "fadd" : "add", t->b);
        }
        b2x_put(g, "  %%72:ptr = ptradd %%71, %%47\n  %%82:i64 = add %%81, %%42\n  store %%71, %%61 align 1 alias 0\n");
        b2x_put(g, "  %%83:i64 = shl %%81, %%42\n  %%84:ptr = ptradd %%46, %%83\n  store %%84, %%63 align 1 alias 0\n");
        b2x_loop_step(g, crowd);
        b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
        b2x_loop_close(g, b2x_loop_result(g, type, 61u, 100u), 81u, crowd);
    }
}

// Loops that read a variable's next value again in the block that computes it: on the left, on the right and in a store.
static void b2x_gen_loop_news(B2xGen* g)
{
    for (uint32_t n = 0u; n < B2X_LOOP_I128 * 2u; n += 1u)
    {
        const uint32_t type = n / 2u;
        const B2xLoopType* const t = &b2x_loop_types[type];
        const enum B2xCrowd crowd = n % 2u != 0u ? t->crowd : B2X_CROWD_NONE;
        const char* const add = type >= B2X_LOOP_F32 ? "fadd" : "add";
        const char* const mix = type >= B2X_LOOP_F32 ? "fsub" : "xor";
        char name[48];
        snprintf(name, sizeof(name), "read_new_%s", t->name);
        b2x_loop_open(g, name, t->params, t->rows, crowd);
        b2x_put(g, "  %%44:ptr = symaddr @big\n  %%45:i64 = iconst 16\n");
        b2x_loop_phis(g, crowd);
        b2x_put(g, "  %%61:%s = phi2 %%%u, %%62\n  %%71:%s = phi2 %%%u, %%72\n  %%81:ptr = phi2 %%44, %%82\n", t->name, t->a, t->name, t->b);
        b2x_put(g, "  %%62:%s = %s %%61, %%%u\n  %%73:%s = %s %%71, %%62\n  %%74:%s = %s %%62, %%73\n  %%72:%s = %s %%73, %%74\n", t->name, add, t->b, t->name, mix, t->name, add, t->name, mix);
        b2x_put(g, "  %%82:ptr = ptradd %%81, %%45\n  store %%81, %%62 align 1 alias 0\n  store %%82, %%74 align 1 alias 0\n");
        b2x_loop_step(g, crowd);
        b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
        b2x_loop_close(g, b2x_loop_result(g, type, 61u, 100u), b2x_loop_result(g, type, 71u, 116u), crowd);
    }
}

// Loops in which a variable's next value %62 is alive over an operation that clobbers registers: what a call does, or fixed ones.
static void b2x_gen_loop_clobbers(B2xGen* g)
{
    static const char* const rows[9][2] = {
        { "call", "  %73:i64 = call @h_ints(%71, %63, %0, %1, %2, %71, %63, %0, %1)\n" },
        { "wide", "  %74:i128 = i128.make %71, %0\n  %75:i128 = mul %74, %74\n  %73:i64 = i128.hi %75\n" },
        { "memcpy", "  memcpy %46, %44, %79\n  %73:i64 = load %46 align 1 alias 0\n" },
        { "memmove", "  memmove %44, %46, %79\n  %73:i64 = load %44 align 1 alias 0\n" },
        { "memset", "  %74:i8 = trunc %71\n  memset %46, %74, %79\n  %73:i64 = load %46 align 1 alias 0\n" },
        { "atomic_xor", "  %73:i64 = atomic.rmw.seq_cst xor %44, %71 align 8 alias 0\n" },
        { "atomic_cas", "  %73:i64 = atomic.cas.seq_cst %44, %0, %71 align 8 alias 0\n" },
        { "udiv", "  %74:i64 = or %0, %41\n  %73:i64 = udiv %71, %74\n" },
        { "urem", "  %74:i64 = or %0, %41\n  %73:i64 = urem %71, %74\n" },
    };
    for (uint32_t n = 0u; n < 2u * BUSTER_B2X_COUNT(rows); n += 1u)
    {
        const enum B2xCrowd crowd = n % 2u != 0u ? B2X_CROWD_INTS : B2X_CROWD_NONE;
        char name[48];
        snprintf(name, sizeof(name), "over_%s", rows[n / 2u][0]);
        b2x_loop_open(g, name, "i64, i64, i64", "", crowd);
        b2x_put(g, "  %%44:ptr = symaddr @big\n  %%45:i64 = iconst 256\n  %%46:ptr = ptradd %%44, %%45\n  %%47:i64 = iconst 127\n  %%79:i64 = and %%1, %%47\n");
        b2x_loop_phis(g, crowd);
        b2x_put(g, "  %%61:i64 = phi2 %%0, %%62\n  %%71:i64 = phi2 %%1, %%72\n  %%62:i64 = add %%61, %%71\n%s  %%72:i64 = xor %%71, %%73\n", rows[n / 2u][1]);
        b2x_loop_step(g, crowd);
        b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n");
        b2x_loop_close(g, 62u, 72u, crowd);
    }
}

// Three loops one after the other, each of whose last branches reads the home that its block writes. A block that nothing leads to
// jumps into the first.
static void b2x_gen_old_conditions(B2xGen* g)
{
    B2xCase* const c = &g->cases[g->count];
    g->count += 1u;
    snprintf(c->name, sizeof(c->name), "old_conditions");
    c->inputs = B2X_ANY;
    b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [i1, i64, i64]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name);
    b2x_put(g, "  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n  %%7:i1 = iconst 1\n  home_write %%h2 = %%0\n  br bb1\n");
    for (uint32_t k = 0u; k < 3u; k += 1u)
    {
        const uint32_t row = 10u + 10u * k;
        b2x_put(g, "bb%u:\n  home_write %%h0 = %%7\n  home_write %%h1 = %%3\n  br bb%u\nbb%u:\n", 1u + 2u * k, 2u + 2u * k, 2u + 2u * k);
        b2x_put(g, "  %%%u:i64 = %s %%h2, %%1\n  %%%u:i64 = add %%h1, %%4\n  %%%u:i1 = icmp ult %%h1, %%6\n", row, k == 0u ? "add" : k == 1u ? "xor" : "mul", row + 1u, row + 2u);
        b2x_put(g, "  home_write %%h0 = %%%u\n  home_write %%h1 = %%%u\n  home_write %%h2 = %%%u\n  cond_br %%h0, bb%u, bb%u\n", row + 2u, row + 1u, row, 2u + 2u * k, 3u + 2u * k);
    }
    b2x_put(g, "bb7:\n  %%8:i64 = not %%h2\n  ret %%8\nbb8:\n  home_write %%h1 = %%h2\n  br bb2\n}\n");
}

// Loops over 24 variables whose eight or thirty ifs choose between two of them: each side block has nothing but one move. With
// thirty there are more than 64 blocks.
static void b2x_gen_choices(B2xGen* g)
{
    enum
    {
        VARIABLES = 24,
    };
    static const char* const types[3] = { "i64", "f64", "i32" };
    for (uint32_t n = 0u; n < 2u * BUSTER_B2X_COUNT(types); n += 1u)
    {
        const uint32_t t = n / 2u;
        const uint32_t choices = n % 2u != 0u ? 30u : 8u;
        const char* const ty = types[t];
        const bool real = t == 1u;
        const uint32_t type = t == 0u ? B2X_LOOP_I32 + 1u : t == 1u ? B2X_LOOP_F32 + 1u : B2X_LOOP_I32;
        const char* const make = real ? "sitofp" : t == 0u ? "bitcast" : "trunc";
        const char* const add = real ? "fadd" : "add";
        const char* const mix = real ? "fsub" : "xor";
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "loop_choices_%s_%u", ty, choices);
        c->inputs = B2X_LOOP;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n", c->name);
        b2x_put(g, "  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n  %%7:%s = %s %%0\n  %%8:%s = %s %%1\n", ty, make, ty, make);
        for (uint32_t k = 0u; k < VARIABLES; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 100u + k, ty, k % 2u != 0u ? add : mix, k < 2u ? 7u : 98u + k, k < 2u ? 8u - k : 99u + k);
        }
        b2x_put(g, "  br bb1\nbb1:\n  %%10:i64 = phi2 %%3, %%11\n");
        for (uint32_t k = 0u; k < VARIABLES; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi2 %%%u, %%%u\n", 200u + k, ty, 100u + k, 400u + k);
        }
        for (uint32_t k = 0u; k < choices; k += 1u)
        {
            const uint32_t bb = 2u + 3u * k;
            const uint32_t row = 1000u + 4u * k;
            b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = lshr %%%u, %%10\n  %%%u:i64 = and %%%u, %%%u\n", row, 1u << (k % 8u), row + 1u, k % 2u, row + 2u, row, row + 1u);
            b2x_put(g, "  %%%u:i1 = icmp ne %%%u, %%3\n  cond_br %%%u, bb%u, bb%u\n", row + 3u, row + 2u, row + 3u, bb, bb + 1u);
            b2x_put(g, "bb%u:\n  br bb%u\nbb%u:\n  br bb%u\nbb%u:\n  %%%u:%s = phi2 %%%u, %%%u\n", bb, bb + 2u, bb + 1u, bb + 2u, bb + 2u, 300u + k, ty, 200u + 3u * k % VARIABLES, 200u + (3u * k + 11u) % VARIABLES);
        }
        for (uint32_t k = 0u; k < VARIABLES; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 400u + k, ty, k % 2u != 0u ? add : mix, 200u + k, k < choices ? 300u + k : 200u + (k + 5u) % VARIABLES);
        }
        const uint32_t end = 2u + 3u * choices;
        b2x_put(g, "  %%11:i64 = add %%10, %%4\n  %%12:i1 = icmp ult %%10, %%6\n  cond_br %%12, bb1, bb%u\nbb%u:\n", end, end);
        for (uint32_t k = 1u; k < VARIABLES; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 1500u + k, ty, k % 3u != 0u ? add : mix, k == 1u ? 400u : 1499u + k, 400u + k);
        }
        b2x_put(g, "  ret %%%u\n}\n", b2x_loop_result(g, type, 1499u + VARIABLES, 1700u));
    }
}

// Loops whose last branch reads the old value of what the block changes.
static void b2x_gen_loop_ends(B2xGen* g)
{
    for (uint32_t n = 0u; n < 2u; n += 1u)
    {
        const enum B2xCrowd crowd = n != 0u ? B2X_CROWD_INTS : B2X_CROWD_NONE;
        // The condition itself.
        b2x_loop_open(g, "old_condition", "i64, i64, i64", "  %44:i1 = iconst 1\n", crowd);
        b2x_loop_phis(g, crowd);
        b2x_put(g, "  %%61:i1 = phi2 %%44, %%62\n  %%62:i1 = icmp ult %%63, %%43\n");
        b2x_loop_step(g, crowd);
        b2x_put(g, "  cond_br %%61, bb1, bb2\nbb2:\n");
        b2x_loop_close(g, 0u, 1u, crowd);
        // The address of the next block.
        b2x_loop_open(g, "old_goto", "i64, i64, i64", "  %44:ptr = blockaddr bb1\n  %45:ptr = blockaddr bb2\n", crowd);
        b2x_loop_phis(g, crowd);
        b2x_put(g, "  %%61:ptr = phi2 %%44, %%62\n  %%65:i1 = icmp ult %%63, %%43\n  %%62:ptr = select %%65, %%44, %%45\n");
        b2x_loop_step(g, crowd);
        b2x_put(g, "  indirect_br %%61 [bb1, bb2]\nbb2:\n");
        b2x_loop_close(g, 0u, 1u, crowd);
        for (uint32_t t = 0u; t < 4u; t += 1u)
        {
            const char* const ty = b2x_ints[t];
            char name[48];
            // A switch's index, but for the two that K-Emit refuses.
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                static const char* const ends[3] = { "switch", "until_zero", "counts" };
                snprintf(name, sizeof(name), "old_%s_%s", ends[k], ty);
                if (k != 0u || t >= 2u)
                {
                    b2x_loop_open(g, name, "i64, i64, i64", "", crowd);
                    b2x_put(g, t == 3u ? "  %%44:%s = bitcast %%43\n" : "  %%44:%s = trunc %%43\n", ty);
                    b2x_put(g, "  %%45:%s = iconst 1\n  %%46:%s = iconst 0\n", ty, ty);
                    b2x_loop_phis(g, crowd);
                    b2x_put(g, "  %%61:%s = phi2 %%%u, %%62\n  %%62:%s = %s %%61, %%45\n", ty, k == 2u ? 46u : 44u, ty, k == 2u ? "add" : "sub");
                    b2x_loop_step(g, crowd);
                    b2x_put(g, k == 0u   ? "  br_table %%61, default bb1 [0 => bb2]\n"
                               : k == 1u ? "  %%60:i1 = icmp ne %%61, %%46\n  cond_br %%60, bb1, bb2\n"
                                         : "  %%60:i1 = icmp ult %%61, %%44\n  cond_br %%60, bb1, bb2\n");
                    b2x_put(g, "bb2:\n");
                    b2x_loop_close(g, b2x_loop_result(g, t, 61u, 100u), 1u, crowd);
                }
            }
            // The low bits, compared with another value than 0.
            if (t >= 2u)
            {
                snprintf(name, sizeof(name), "old_low_bits_%s", ty);
                b2x_loop_open(g, name, "i64, i64, i64", "", crowd);
                b2x_put(g, t == 3u ? "  %%44:%s = bitcast %%43\n" : "  %%44:%s = trunc %%43\n", ty);
                b2x_put(g, "  %%45:%s = iconst 1\n  %%46:%s = iconst 2\n  %%47:%s = iconst 7\n  %%48:%s = add %%44, %%46\n", ty, ty, ty, ty);
                b2x_loop_phis(g, crowd);
                b2x_put(g, "  %%61:%s = phi2 %%48, %%62\n  %%62:%s = sub %%61, %%45\n", ty, ty);
                b2x_loop_step(g, crowd);
                b2x_put(g, "  %%65:%s = and %%61, %%47\n  %%60:i1 = icmp ne %%65, %%46\n  cond_br %%60, bb1, bb2\nbb2:\n", ty);
                b2x_loop_close(g, b2x_loop_result(g, t, 61u, 100u), 1u, crowd);
            }
            // Bits in common, of a value that moves down and one that fills up, compared with 0 from either side.
            for (uint32_t side = 0u; side < 2u && t >= 2u; side += 1u)
            {
                snprintf(name, sizeof(name), "old_bits_%s%s", ty, side != 0u ? "_right" : "");
                b2x_loop_open(g, name, b2x_loop_types[t].params, "", crowd);
                b2x_put(g, "  %%45:%s = iconst 1\n  %%46:%s = iconst 0\n", ty, ty);
                b2x_loop_phis(g, crowd);
                b2x_put(g, "  %%61:%s = phi2 %%0, %%62\n  %%71:%s = phi2 %%1, %%72\n  %%62:%s = lshr %%61, %%45\n  %%72:%s = or %%71, %%45\n", ty, ty, ty, ty);
                b2x_loop_step(g, crowd);
                b2x_put(g, "  %%65:%s = and %%61, %%71\n  %%60:i1 = icmp ne %%%u, %%%u\n  cond_br %%60, bb1, bb2\nbb2:\n", ty, side == 0u ? 65u : 46u, side == 0u ? 46u : 65u);
                const uint32_t first = b2x_loop_result(g, t, 61u, 100u);
                b2x_loop_close(g, first, b2x_loop_result(g, t, 71u, 116u), crowd);
            }
        }
        // A floating comparison, with the old value on either side.
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            const char* const ty = k < 2u ? "f32" : "f64";
            const bool right = k % 2u != 0u;
            char name[48];
            snprintf(name, sizeof(name), "old_%s_%s", right ? "greater" : "less", ty);
            b2x_loop_open(g, name, "i64, i64, i64", "", crowd != B2X_CROWD_NONE ? B2X_CROWD_REALS : B2X_CROWD_NONE);
            b2x_put(g, "  %%44:%s = sitofp %%43\n  %%45:%s = sitofp %%41\n  %%46:%s = sitofp %%40\n", ty, ty, ty);
            b2x_loop_phis(g, crowd != B2X_CROWD_NONE ? B2X_CROWD_REALS : B2X_CROWD_NONE);
            b2x_put(g, "  %%61:%s = phi2 %%46, %%62\n  %%62:%s = fadd %%61, %%45\n", ty, ty);
            b2x_loop_step(g, crowd != B2X_CROWD_NONE ? B2X_CROWD_REALS : B2X_CROWD_NONE);
            b2x_put(g, "  %%60:i1 = fcmp %s %%%u, %%%u\n  cond_br %%60, bb1, bb2\nbb2:\n", right ? "ogt" : "olt", right ? 44u : 61u, right ? 61u : 44u);
            b2x_loop_close(g, b2x_loop_result(g, k < 2u ? B2X_LOOP_F32 : B2X_LOOP_F32 + 1u, 61u, 100u), 1u, crowd != B2X_CROWD_NONE ? B2X_CROWD_REALS : B2X_CROWD_NONE);
        }
        // Behind the loop a jump on a constant, for which the crowd leaves no register.
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            b2x_loop_open(g, k == 0u ? "constant_switch" : "constant_goto", "i64, i64, i64", "", crowd);
            b2x_loop_phis(g, crowd);
            b2x_loop_step(g, crowd);
            b2x_put(g, "  %%65:i1 = icmp ult %%63, %%43\n  cond_br %%65, bb1, bb2\nbb2:\n");
            b2x_put(g, k == 0u ? "  %%66:i32 = iconst 5\n  br_table %%66, default bb3 [2 => bb3, 5 => bb4, 6 => bb3]\n"
                               : "  %%66:ptr = blockaddr bb4\n  %%70:ptr = blockaddr bb3\n  indirect_br %%66 [bb3, bb4]\n");
            b2x_put(g, "bb3:\n  %%67:i64 = not %%0\n  br bb5\nbb4:\n  %%68:i64 = add %%0, %%1\n  br bb5\nbb5:\n  %%69:i64 = phi2 %%67, %%68\n");
            b2x_loop_close(g, 69u, 1u, crowd);
        }
    }
}

// Phis that take homes, which they read behind the writes of each edge's block: what bb1 writes there, and what bb2 leaves.
// What they give is used at once, or behind another block through two homes more.
static void b2x_gen_home_phis(B2xGen* g)
{
    static const char* const types[6] = { "i8", "i32", "i64", "f32", "f64", "ptr" };
    for (uint32_t n = 0u; n < 4u * BUSTER_B2X_COUNT(types); n += 1u)
    {
        const char* const ty = types[n / 4u];
        const bool through = n / 2u % 2u != 0u;
        const bool real = ty[0] == 'f';
        const bool more = n % 2u != 0u; // a third edge, so that the phi has its arguments in a list
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "phi_%s_homes_%s%s", more ? "three" : "two", ty, through ? "_through" : "");
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i1, i64, i64) -> i64 [auto] {\n  homes [%s, %s, %s, %s]\nbb0:\n  %%0:i1 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty, ty, ty);
        const char* const make = real ? "sitofp" : strcmp(ty, "ptr") == 0 ? "inttoptr" : strcmp(ty, "i64") == 0 ? "bitcast" : "trunc";
        b2x_put(g, "  %%3:%s = %s %%1\n  %%4:%s = %s %%2\n  home_write %%h0 = %%3\n  home_write %%h1 = %%4\n  cond_br %%0, bb1, bb2\n", ty, make, ty, make);
        // Each takes the other's old value and the phis the new ones.
        b2x_put(g, "bb1:\n  home_write %%h0 = %%h1\n  home_write %%h1 = %%h0\n  br %s\nbb2:\n", more ? "bb4" : "bb3");
        b2x_put(g, more ? "  %%5:i1 = icmp slt %%1, %%2\n  cond_br %%5, bb4, bb3\nbb3:\n  home_write %%h0 = %%h1\n  home_write %%h1 = %%3\n  br bb4\nbb4:\n" : "  br bb3\nbb3:\n");
        b2x_put(g, more ? "  %%6:%s = phi %%h0, %%h0, %%h1\n  %%7:%s = phi %%h1, %%h0, %%h0\n" : "  %%6:%s = phi2 %%h0, %%h0\n  %%7:%s = phi2 %%h1, %%h1\n", ty, ty);
        if (through)
        {
            b2x_put(g, "  home_write %%h2 = %%7\n  home_write %%h3 = %%6\n  br %s\n%s:\n  %%16:%s = bitcast %%h2\n  %%17:%s = bitcast %%h3\n", more ? "bb5" : "bb4", more ? "bb5" : "bb4", ty, ty);
        }
        const uint32_t x = through ? 16u : 6u;
        const uint32_t type = strcmp(ty, "i8") == 0 ? 0u : strcmp(ty, "i32") == 0 ? 2u : strcmp(ty, "f32") == 0 ? 4u : strcmp(ty, "f64") == 0 ? 5u : 3u;
        if (strcmp(ty, "ptr") == 0)
        {
            b2x_put(g, "  %%8:i64 = ptrtoint %%%u\n  %%9:i64 = ptrtoint %%%u\n", x, x + 1u);
        }
        const uint32_t first = b2x_loop_result(g, type, strcmp(ty, "ptr") == 0 ? 8u : x, 100u);
        const uint32_t second = b2x_loop_result(g, type, strcmp(ty, "ptr") == 0 ? 9u : x + 1u, 116u);
        b2x_put(g, "  %%200:i64 = iconst 31\n  %%201:i64 = mul %%%u, %%200\n  %%202:i64 = add %%201, %%%u\n  ret %%202\n}\n", first, second);
    }
}

// Loops whose phi only a home takes, %h0. A walk from the function's end finds the phi alive when it has passed the block where
// its next value reads %h1, so the write of %h1 is alive too, and no home is alive into the loop.
// In the long ones 70 blocks stand in between.
static void b2x_gen_phi_reads(B2xGen* g)
{
    for (uint32_t n = 0u; n < 2u * (B2X_LOOP_I128 - B2X_LOOP_I32); n += 1u)
    {
        const uint32_t type = B2X_LOOP_I32 + n / 2u;
        const uint32_t between = n % 2u != 0u ? 70u : 0u;
        const char* const ty = b2x_loop_types[type].name;
        const bool real = type >= B2X_LOOP_F32;
        const char* const make = real ? "sitofp" : type == B2X_LOOP_I32 ? "trunc" : "bitcast";
        const char* const add = real ? "fadd" : "add";
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "phi_reads_home_%s%s", ty, between != 0u ? "_long" : "");
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [%s, %s]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty);
        b2x_put(g, "  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n  %%7:%s = %s %%0\n  %%8:%s = %s %%1\n  br bb1\n", ty, make, ty, make);
        b2x_put(g, "bb1:\n  %%10:i64 = phi2 %%3, %%12\n  %%11:%s = phi2 %%7, %%13\n  %%14:i1 = icmp ult %%10, %%6\n  home_write %%h0 = %%11\n  cond_br %%14, bb2, bb%u\n", ty, 4u + between);
        b2x_put(g, "bb2:\n  %%15:%s = %s %%8, %%7\n  home_write %%h1 = %%15\n  br bb3\n", ty, add);
        for (uint32_t k = 0u; k < between; k += 1u)
        {
            b2x_put(g, "bb%u:\n  br bb%u\n", 3u + k, 4u + k);
        }
        b2x_put(g, "bb%u:\n  %%12:i64 = add %%10, %%4\n  %%13:%s = %s %%h1, %%8\n  br bb1\nbb%u:\n  %%16:%s = bitcast %%h0\n", 3u + between, ty, add, 4u + between, ty);
        b2x_put(g, "  ret %%%u\n}\n", b2x_loop_result(g, type, 16u, 100u));
    }
}

// Loops with a home that one of the first blocks reads and an if behind it writes. The rest of the loop only carries it round, in the
// long ones over 70 blocks.
static void b2x_gen_carried_homes(B2xGen* g)
{
    for (uint32_t n = 0u; n < 2u * (B2X_LOOP_I128 - B2X_LOOP_I32); n += 1u)
    {
        const uint32_t type = B2X_LOOP_I32 + n / 2u;
        const uint32_t between = n % 2u != 0u ? 70u : 1u;
        const char* const ty = b2x_loop_types[type].name;
        const bool real = type >= B2X_LOOP_F32;
        const char* const make = real ? "sitofp" : type == B2X_LOOP_I32 ? "trunc" : "bitcast";
        const char* const add = real ? "fadd" : "add";
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "carried_home_%s%s", ty, between != 1u ? "_long" : "");
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [%s, i64, %s]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty);
        b2x_put(g, "  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n  %%7:%s = %s %%0\n  %%8:%s = %s %%1\n", ty, make, ty, make);
        b2x_put(g, "  home_write %%h0 = %%7\n  home_write %%h1 = %%3\n  home_write %%h2 = %%8\n  br bb1\nbb1:\n  %%10:%s = %s %%h2, %%h0\n  %%11:i64 = and %%h1, %%4\n  %%12:i1 = icmp eq %%11, %%3\n", ty, add);
        b2x_put(g, "  home_write %%h2 = %%10\n  cond_br %%12, bb2, bb3\nbb2:\n  %%13:%s = %s %%h0, %%8\n  home_write %%h0 = %%13\n  br bb3\n", ty, add);
        for (uint32_t k = 0u; k < between; k += 1u)
        {
            b2x_put(g, "bb%u:\n  br bb%u\n", 3u + k, 4u + k);
        }
        b2x_put(g, "bb%u:\n  %%14:i64 = add %%h1, %%4\n  %%15:i1 = icmp ult %%h1, %%6\n  home_write %%h1 = %%14\n  cond_br %%15, bb1, bb%u\nbb%u:\n  %%16:%s = bitcast %%h2\n", 3u + between, 4u + between, 4u + between, ty);
        b2x_put(g, "  ret %%%u\n}\n", b2x_loop_result(g, type, 16u, 100u));
    }
}

// The same loop with 600 more homes, which the first block sets and only the last one reads, so that a row of homes takes more than one
// vector and %h0 alone changes when the loop's head is known. The block behind the if needs every register.
static void b2x_gen_carried_beside(B2xGen* g)
{
    enum
    {
        BESIDE = 600,
        CROWD = 20,
    };
    B2xCase* const c = &g->cases[g->count];
    g->count += 1u;
    snprintf(c->name, sizeof(c->name), "carried_home_beside_%u", (uint32_t)BESIDE);
    c->inputs = B2X_ANY;
    b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [i64, i64, i64", c->name);
    for (uint32_t k = 0u; k < BESIDE; k += 1u)
    {
        b2x_put(g, ", i64");
    }
    b2x_put(g, "]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n");
    for (uint32_t k = 0u; k < BESIDE; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = add %%0, %%%u\n", 1000u + k, 1000u * k + 7u, 2000u + k, 1000u + k);
    }
    b2x_put(g, "  home_write %%h0 = %%0\n  home_write %%h1 = %%3\n  home_write %%h2 = %%1\n");
    for (uint32_t k = 0u; k < BESIDE; k += 1u)
    {
        b2x_put(g, "  home_write %%h%u = %%%u\n", 3u + k, 2000u + k);
    }
    b2x_put(g, "  br bb1\nbb1:\n  %%10:i64 = add %%h2, %%h0\n  %%11:i64 = and %%h1, %%4\n  %%12:i1 = icmp eq %%11, %%3\n  home_write %%h2 = %%10\n  cond_br %%12, bb2, bb3\n");
    b2x_put(g, "bb2:\n  %%13:i64 = add %%h0, %%1\n  home_write %%h0 = %%13\n  br bb3\nbb3:\n");
    for (uint32_t k = 0u; k < CROWD; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = iconst %u\n  %%%u:i64 = add %%h1, %%%u\n", 100u + k, 77u * k + 5u, 200u + k, 100u + k);
    }
    for (uint32_t k = 0u; k < CROWD; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%u, %%%u\n  %%%u:i64 = xor %%%s%u, %%%u\n", 300u + k, 200u + k, 200u + (k + 7u) % CROWD, 400u + k, k != 0u ? "" : "h", k != 0u ? 399u + k : 2u, 300u + k);
    }
    b2x_put(g, "  home_write %%h2 = %%%u\n  br bb4\nbb4:\n  %%14:i64 = add %%h1, %%4\n  %%15:i1 = icmp ult %%h1, %%6\n  home_write %%h1 = %%14\n  cond_br %%15, bb1, bb5\nbb5:\n  %%16:i64 = iconst 31\n", 399u + CROWD);
    for (uint32_t k = 0u; k < BESIDE; k += 1u)
    {
        b2x_put(g, "  %%%u:i64 = mul %%%s%u, %%16\n  %%%u:i64 = add %%%u, %%h%u\n", 3000u + k, k != 0u ? "" : "h", k != 0u ? 3999u + k : 2u, 4000u + k, 3000u + k, 3u + k);
    }
    b2x_put(g, "  ret %%%u\n}\n", 3999u + BESIDE);
}

// Homes that no result depends on: %h0 only goes round the loop into itself, and %h2 is written behind its last read.
static void b2x_gen_unread_homes(B2xGen* g)
{
    static const char* const types[6] = { "i8", "i16", "i32", "i64", "f32", "f64" };
    for (uint32_t type = 0u; type < BUSTER_B2X_COUNT(types); type += 1u)
    {
        const char* const ty = types[type];
        const bool real = type >= 4u;
        const char* const make = real ? "sitofp" : type == 3u ? "bitcast" : "trunc";
        const char* const add = real ? "fadd" : "add";
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "unread_home_%s", ty);
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [%s, %s, %s, i64]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty, ty);
        b2x_put(g, "  %%3:i64 = iconst 3\n  %%4:i64 = iconst 1\n  %%5:i64 = and %%2, %%3\n  %%6:%s = %s %%0\n  %%7:%s = %s %%1\n  %%8:%s = %s %%6, %%7\n", ty, make, ty, make, ty, add);
        b2x_put(g, "  home_write %%h0 = %%8\n  home_write %%h1 = %%6\n  home_write %%h2 = %%7\n  home_write %%h3 = %%5\n  br bb1\nbb1:\n");
        b2x_put(g, "  %%9:%s = %s %%h0, %%h1\n  %%10:%s = %s %%h1, %%h2\n  %%11:i64 = sub %%h3, %%4\n  %%12:i1 = icmp sgt %%h3, %%4\n", ty, add, ty, add);
        b2x_put(g, "  home_write %%h0 = %%9\n  home_write %%h1 = %%10\n  home_write %%h3 = %%11\n  cond_br %%12, bb1, bb2\nbb2:\n  %%13:%s = bitcast %%h1\n  home_write %%h2 = %%13\n", ty);
        b2x_put(g, "  ret %%%u\n}\n", b2x_loop_result(g, type, 13u, 100u));
    }
}

// Homes that a loop reads above their only write, in each turn but the first: %h0 is alive into blocks in front of that write,
// where one to ten other values are too: they may take its register if its interval starts too late. Every second one is written an
// undefined value first.
static void b2x_gen_late_homes(B2xGen* g)
{
    enum
    {
        MOST = 10,
    };
    for (uint32_t n = 0u; n < (B2X_LOOP_I128 - B2X_LOOP_I32) * MOST; n += 1u)
    {
        const uint32_t type = B2X_LOOP_I32 + n / MOST;
        const uint32_t others = n % MOST + 1u;
        const char* const ty = b2x_loop_types[type].name;
        const bool real = type >= B2X_LOOP_F32;
        const char* const make = real ? "sitofp" : type == B2X_LOOP_I32 ? "trunc" : "bitcast";
        const char* const add = real ? "fadd" : "add";
        const char* const mix = real ? "fsub" : "xor";
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "late_home_%s_%u", ty, others);
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [%s, i64, %s]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty);
        b2x_put(g, "  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n  %%7:%s = %s %%0\n  %%8:%s = %s %%1\n", ty, make, ty, make);
        if (others % 2u == 0u)
        {
            b2x_put(g, "  %%14:%s = undef\n  home_write %%h0 = %%14\n", ty);
        }
        b2x_put(g, "  home_write %%h1 = %%3\n  home_write %%h2 = %%7\n  br bb1\nbb1:\n  %%19:%s = %s %%h2, %%7\n  %%20:%s = %s %%h2, %%8\n", ty, add, ty, mix);
        for (uint32_t k = 1u; k < others; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 20u + k, ty, k % 2u != 0u ? add : mix, 19u + k, 18u + k);
        }
        b2x_put(g, "  %%9:i1 = icmp ne %%h1, %%3\n  cond_br %%9, bb2, bb3\nbb2:\n  %%10:%s = %s %%h2, %%h0\n  home_write %%h2 = %%10\n  br bb3\nbb3:\n  %%40:%s = %s %%h2, %%20\n", ty, mix, ty, add);
        for (uint32_t k = 1u; k < others; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 40u + k, ty, k % 2u != 0u ? mix : add, 39u + k, 20u + k);
        }
        b2x_put(g, "  %%11:i64 = add %%h1, %%4\n  %%12:i1 = icmp ult %%h1, %%6\n  home_write %%h0 = %%20\n  home_write %%h1 = %%11\n  home_write %%h2 = %%%u\n  cond_br %%12, bb1, bb4\nbb4:\n  %%13:%s = bitcast %%h2\n",
                39u + others, ty);
        b2x_put(g, "  ret %%%u\n}\n", b2x_loop_result(g, type, 13u, 100u));
    }
}

// Loops over a few variables and over more than a word of a set has bits, without a call, with one in one of two blocks, or with one
// in the block that leads back, behind which only the loop's phis take the new values. The last one's homes fill one vector of
// eight words.
static void b2x_gen_many_variables(B2xGen* g)
{
    static const uint32_t counts[4] = { 6u, 70u, 150u, 480u };
    static const char* const kinds[3] = { "", "_call", "_call_back" };
    for (uint32_t n = 0u; n < 10u; n += 1u)
    {
        const uint32_t count = counts[n / 3u];
        const bool calls = n % 3u == 1u;
        const bool back = n % 3u == 2u;
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "loop_over_%u%s", count, kinds[n % 3u]);
        c->inputs = B2X_LOOP;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name);
        b2x_put(g, "  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n  %%6:i64 = and %%2, %%5\n");
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, k % 2u != 0u ? "  %%%u:i64 = iconst %u\n" : "  %%%u:i64 = add %%%u, %%%u\n", 3000u + k, k % 2u != 0u ? 1000u * k : k < 4u ? k / 2u : 2998u + k, 1u);
        }
        b2x_put(g, "  br bb1\nbb1:\n  %%7:i64 = phi2 %%3, %%8\n");
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = phi2 %%%u, %%%u\n", 3500u + k, 3000u + k, 4500u + k);
        }
        b2x_put(g, "  %%9:i64 = and %%7, %%4\n  %%10:i1 = icmp ne %%9, %%3\n  cond_br %%10, bb2, bb3\nbb2:\n");
        b2x_put(g, calls ? "  %%11:i64 = call @h_ints(%%7, %%3500, %%%u, %%0, %%3504, %%1, %%3501, %%2, %%3502)\n" : "  %%11:i64 = sub %%3504, %%%u\n", 3499u + count);
        b2x_put(g, "  br bb4\nbb3:\n  %%12:i64 = xor %%3505, %%0\n  br bb4\nbb4:\n  %%13:i64 = phi2 %%11, %%12\n");
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = add %%%u, %%%u\n", 4000u + k, 3500u + k, 3500u + (k + 7u) % count);
            b2x_put(g, "  %%%u:i64 = xor %%%u, %%%u\n", 4500u + k, 4000u + k, k == 3u ? 13u : 3500u + (k + 3u) % count);
        }
        b2x_put(g, "  %%8:i64 = add %%7, %%4\n  %%14:i1 = icmp ult %%7, %%6\n  cond_br %%14, %s, bb5\nbb5:\n  %%15:i64 = iconst 31\n  %%5000:i64 = not %%13\n", back ? "bb6" : "bb1");
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, "  %%%u:i64 = mul %%%u, %%15\n  %%%u:i64 = add %%%u, %%%u\n", 5500u + k, 5000u + k, 5001u + k, 5500u + k, 4500u + k);
        }
        b2x_put(g, "  ret %%%u\n", 5000u + count);
        b2x_put(g, back ? "bb6:\n  %%16:i64 = call @h_ints(%%8, %%0, %%1, %%2, %%8, %%13, %%0, %%1, %%2)\n  br bb1\n}\n" : "}\n");
    }
}

// Loops with variables that all start from the same parameter, beside the crowd that starts from constants. So one block fills
// registers with copies and spill slots with constants, which need a register of their own.
static void b2x_gen_loop_starts(B2xGen* g)
{
    for (uint32_t n = 0u; n < 16u; n += 1u)
    {
        const uint32_t type = n < 8u ? B2X_LOOP_F32 - 1u : B2X_LOOP_F32 + 1u;
        const uint32_t count = n % 8u + 1u;
        const B2xLoopType* const t = &b2x_loop_types[type];
        char name[32];
        snprintf(name, sizeof(name), "same_start_%s_%u", t->name, count);
        b2x_loop_open(g, name, t->params, "", t->crowd);
        b2x_loop_phis(g, t->crowd);
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = phi2 %%0, %%%u\n", 800u + k, t->name, 820u + k);
        }
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, "  %%%u:%s = %s %%%u, %%%u\n", 820u + k, t->name, type < B2X_LOOP_F32 ? "add" : "fsub", 800u + k, k + 1u < count ? 801u + k : 1u);
        }
        b2x_loop_step(g, t->crowd);
        b2x_put(g, "  %%60:i1 = icmp ule %%64, %%43\n  cond_br %%60, bb1, bb2\nbb2:\n  %%840:i64 = iconst 0\n  %%841:i64 = iconst 31\n");
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            const uint32_t one = b2x_loop_result(g, type, 820u + k, 900u + 8u * k);
            b2x_put(g, "  %%%u:i64 = mul %%%u, %%841\n  %%%u:i64 = add %%%u, %%%u\n", 860u + k, k == 0u ? 840u : 879u + k, 880u + k, 860u + k, one);
        }
        b2x_loop_close(g, 879u + count, 40u, t->crowd);
    }
}

// Shapes of loops that B2's search takes apart (#6298), each with a counter of its own that lives in one home: 3 of a kind in a
// row, or enough for more than 64 blocks, alone and inside another loop.
static void b2x_gen_loop_rows(B2xGen* g)
{
    enum Kind
    {
        PLAIN,       // the exit is tested first
        TWO_BACK,    // it jumps back before its exit and after it
        FOREVER,     // only a `break` leaves it
        TWO_ENTRIES, // a cycle that is entered in two places, which is no loop
        KINDS,
    };
    static const char* const names[KINDS] = { "plain", "two_back", "forever", "two_entries" };
    for (uint32_t n = 0u; n < 4u * KINDS; n += 1u)
    {
        const uint32_t kind = n / 4u;
        const uint32_t count = n % 2u != 0u ? 24u : 3u;
        const bool inside = n % 4u >= 2u;
        const uint32_t end = 2u + 5u * count;
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "loop_row_%s_%u%s", names[kind], count, inside ? "_inside" : "");
        c->inputs = B2X_LOOP;
        b2x_put(g, "fn @%s(i64, i64, i64) -> i64 [auto] {\n  homes [i64, i64", c->name);
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            b2x_put(g, ", i64");
        }
        b2x_put(g, "]\nbb0:\n  %%0:i64 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n  %%3:i64 = iconst 0\n  %%4:i64 = iconst 1\n  %%5:i64 = iconst 3\n");
        b2x_put(g, "  %%6:i64 = and %%2, %%5\n  %%7:i64 = iconst 2\n  home_write %%h0 = %%0\n  home_write %%h1 = %%3\n  br bb1\n");
        // bb1 is the loop around the others, or runs once.
        b2x_put(g, "bb1:\n  %%8:i1 = icmp ult %%h1, %s\n  cond_br %%8, bb2, bb%u\n", inside ? "%7" : "%4", end + 1u);
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            const uint32_t b = 2u + 5u * k; // the block in front, and four more
            const uint32_t v = 20u + 12u * k;
            const uint32_t i = 2u + k;
            b2x_put(g, "bb%u:\n  %%%u:i64 = add %%h0, %%%u\n  home_write %%h0 = %%%u\n  home_write %%h%u = %%3\n", b, v, k % 2u, v, i);
            if (kind == PLAIN || kind == TWO_BACK)
            {
                b2x_put(g, "  br bb%u\nbb%u:\n  %%%u:i64 = and %%h%u, %%4\n  %%%u:i1 = icmp ne %%%u, %%3\n", b + 1u, b + 1u, v + 1u, i, v + 2u, v + 1u);
                // A plain loop has its test here, and the other one a way that jumps back without it.
                if (kind == PLAIN)
                {
                    b2x_put(g, "  %%%u:i1 = icmp ult %%h%u, %%6\n  cond_br %%%u, bb%u, bb%u\n", v + 3u, i, v + 3u, b + 2u, b + 5u);
                }
                else
                {
                    b2x_put(g, "  cond_br %%%u, bb%u, bb%u\n", v + 2u, b + 2u, b + 4u);
                }
                b2x_put(g, "bb%u:\n  %%%u:i64 = xor %%h0, %%h%u\n  %%%u:i1 = icmp ult %%h%u, %%6\n  home_write %%h0 = %%%u\n", b + 2u, v + 4u, i, v + 5u, i, v + 4u);
                if (kind == PLAIN)
                {
                    b2x_put(g, "  cond_br %%%u, bb%u, bb%u\n", v + 2u, b + 3u, b + 4u);
                }
                else
                {
                    b2x_put(g, "  cond_br %%%u, bb%u, bb%u\n", v + 5u, b + 3u, b + 5u);
                }
                for (uint32_t s = 0u; s < 2u; s += 1u)
                {
                    b2x_put(g, "bb%u:\n  %%%u:i64 = %s %%h0, %%1\n  %%%u:i64 = add %%h%u, %%4\n  home_write %%h0 = %%%u\n  home_write %%h%u = %%%u\n  br bb%u\n",
                            b + 3u + s, v + 6u + 2u * s, s == 0u ? "add" : "mul", v + 7u + 2u * s, i, v + 6u + 2u * s, i, v + 7u + 2u * s, b + 1u);
                }
            }
            else if (kind == FOREVER)
            {
                b2x_put(g, "  br bb%u\nbb%u:\n  %%%u:i1 = icmp uge %%h%u, %%6\n  cond_br %%%u, bb%u, bb%u\n", b + 1u, b + 1u, v + 1u, i, v + 1u, b + 2u, b + 3u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = xor %%h0, %%2\n  home_write %%h0 = %%%u\n  br bb%u\n", b + 2u, v + 2u, v + 2u, b + 5u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = add %%h0, %%1\n  home_write %%h0 = %%%u\n  br bb%u\n", b + 3u, v + 3u, v + 3u, b + 4u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = add %%h%u, %%4\n  home_write %%h%u = %%%u\n  br bb%u\n", b + 4u, v + 4u, i, i, v + 4u, b + 1u);
            }
            else
            {
                b2x_put(g, "  %%%u:i64 = and %%h0, %%4\n  %%%u:i1 = icmp ne %%%u, %%3\n  cond_br %%%u, bb%u, bb%u\n", v + 1u, v + 2u, v + 1u, v + 2u, b + 1u, b + 2u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = xor %%h0, %%1\n  home_write %%h0 = %%%u\n  br bb%u\n", b + 1u, v + 3u, v + 3u, b + 2u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = add %%h0, %%h%u\n  %%%u:i64 = add %%h%u, %%4\n  %%%u:i1 = icmp ult %%h%u, %%6\n", b + 2u, v + 4u, i, v + 5u, i, v + 6u, i);
                b2x_put(g, "  home_write %%h0 = %%%u\n  home_write %%h%u = %%%u\n  cond_br %%%u, bb%u, bb%u\n", v + 4u, i, v + 5u, v + 6u, b + 1u, b + 3u);
                b2x_put(g, "bb%u:\n  %%%u:i64 = not %%h0\n  home_write %%h0 = %%%u\n  br bb%u\nbb%u:\n  br bb%u\n", b + 3u, v + 7u, v + 7u, b + 4u, b + 4u, b + 5u);
            }
        }
        b2x_put(g, "bb%u:\n  %%9:i64 = add %%h1, %%4\n  home_write %%h1 = %%9\n  br bb1\nbb%u:\n  %%10:i64 = not %%h0\n  ret %%10\n}\n", end, end + 1u);
    }
}

static void b2x_gen_loops(B2xGen* g)
{
    b2x_gen_loop_starts(g);
    b2x_gen_home_phis(g);
    b2x_gen_phi_reads(g);
    b2x_gen_carried_homes(g);
    b2x_gen_carried_beside(g);
    b2x_gen_unread_homes(g);
    b2x_gen_late_homes(g);
    b2x_gen_many_variables(g);
    b2x_gen_loop_updates(g);
    b2x_gen_loop_loads(g);
    b2x_gen_loop_stores(g);
    b2x_gen_loop_news(g);
    b2x_gen_loop_clobbers(g);
    b2x_gen_old_conditions(g);
    b2x_gen_choices(g);
    b2x_gen_loop_ends(g);
    b2x_gen_loop_rows(g);
}
