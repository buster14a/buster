// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops of one block for wf_opt_b2_test --exec, which update variables with each operation and operand order, and whose last
// branch reads what the same block changes (#5601). Their twins (wf_opt_b2_exec_homes.c) keep each variable in one home, so
// that an operation has one register or spill slot for its result and an operand. Each loop is there alone, and with twenty
// more variables that take the registers.
// wf_opt_b2_exec_cases.c includes this file.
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
        for (uint32_t what = WF_VEC_LAST_UN + 1u; what < WF_VEC_COUNT && type == B2X_LOOP_V128; what += 1u)
        {
            snprintf(row, sizeof(row), "  %%$c:v128 = vec.bin %s $a, $b imm %u\n", wf_ir_vec_names[what], what == WF_VEC_PALIGNR ? 5u : 0u);
            b2x_loop_updates(g, type, wf_ir_vec_names[what], "", row, t->b, 11u);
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
            // Bits in common, of a value that moves down and one that fills up.
            if (t >= 2u)
            {
                snprintf(name, sizeof(name), "old_bits_%s", ty);
                b2x_loop_open(g, name, b2x_loop_types[t].params, "", crowd);
                b2x_put(g, "  %%45:%s = iconst 1\n  %%46:%s = iconst 0\n", ty, ty);
                b2x_loop_phis(g, crowd);
                b2x_put(g, "  %%61:%s = phi2 %%0, %%62\n  %%71:%s = phi2 %%1, %%72\n  %%62:%s = lshr %%61, %%45\n  %%72:%s = or %%71, %%45\n", ty, ty, ty, ty);
                b2x_loop_step(g, crowd);
                b2x_put(g, "  %%65:%s = and %%61, %%71\n  %%60:i1 = icmp ne %%65, %%46\n  cond_br %%60, bb1, bb2\nbb2:\n", ty);
                const uint32_t first = b2x_loop_result(g, t, 61u, 100u);
                b2x_loop_close(g, first, b2x_loop_result(g, t, 71u, 116u), crowd);
            }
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
static void b2x_gen_home_phis(B2xGen* g)
{
    static const char* const types[6] = { "i8", "i32", "i64", "f32", "f64", "ptr" };
    for (uint32_t n = 0u; n < 2u * BUSTER_B2X_COUNT(types); n += 1u)
    {
        const char* const ty = types[n / 2u];
        const bool real = ty[0] == 'f';
        const bool more = n % 2u != 0u; // a third edge, so that the phi has its arguments in a list
        B2xCase* const c = &g->cases[g->count];
        g->count += 1u;
        snprintf(c->name, sizeof(c->name), "phi_%s_homes_%s", more ? "three" : "two", ty);
        c->inputs = B2X_ANY;
        b2x_put(g, "fn @%s(i1, i64, i64) -> i64 [auto] {\n  homes [%s, %s]\nbb0:\n  %%0:i1 = param 0\n  %%1:i64 = param 1\n  %%2:i64 = param 2\n", c->name, ty, ty);
        const char* const make = real ? "sitofp" : strcmp(ty, "ptr") == 0 ? "inttoptr" : strcmp(ty, "i64") == 0 ? "bitcast" : "trunc";
        b2x_put(g, "  %%3:%s = %s %%1\n  %%4:%s = %s %%2\n  home_write %%h0 = %%3\n  home_write %%h1 = %%4\n  cond_br %%0, bb1, bb2\n", ty, make, ty, make);
        // Each takes the other's old value and the phis the new ones.
        b2x_put(g, "bb1:\n  home_write %%h0 = %%h1\n  home_write %%h1 = %%h0\n  br %s\nbb2:\n", more ? "bb4" : "bb3");
        b2x_put(g, more ? "  %%5:i1 = icmp slt %%1, %%2\n  cond_br %%5, bb4, bb3\nbb3:\n  home_write %%h0 = %%h1\n  home_write %%h1 = %%3\n  br bb4\nbb4:\n" : "  br bb3\nbb3:\n");
        b2x_put(g, more ? "  %%6:%s = phi %%h0, %%h0, %%h1\n  %%7:%s = phi %%h1, %%h0, %%h0\n" : "  %%6:%s = phi2 %%h0, %%h0\n  %%7:%s = phi2 %%h1, %%h1\n", ty, ty);
        const uint32_t type = strcmp(ty, "i8") == 0 ? 0u : strcmp(ty, "i32") == 0 ? 2u : strcmp(ty, "f32") == 0 ? 4u : strcmp(ty, "f64") == 0 ? 5u : 3u;
        if (strcmp(ty, "ptr") == 0)
        {
            b2x_put(g, "  %%8:i64 = ptrtoint %%6\n  %%9:i64 = ptrtoint %%7\n");
        }
        const uint32_t first = b2x_loop_result(g, type, strcmp(ty, "ptr") == 0 ? 8u : 6u, 100u);
        const uint32_t second = b2x_loop_result(g, type, strcmp(ty, "ptr") == 0 ? 9u : 7u, 116u);
        b2x_put(g, "  %%200:i64 = iconst 31\n  %%201:i64 = mul %%%u, %%200\n  %%202:i64 = add %%201, %%%u\n  ret %%202\n}\n", first, second);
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

static void b2x_gen_loops(B2xGen* g)
{
    b2x_gen_loop_starts(g);
    b2x_gen_home_phis(g);
    b2x_gen_loop_updates(g);
    b2x_gen_loop_loads(g);
    b2x_gen_loop_ends(g);
}
