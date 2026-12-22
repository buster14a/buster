// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A goto out of a statement expression while other values of the expression around it are live (#6051). They are pushed, by
// the statement expression itself or by a call or a compound literal that it is an operand of, and the jump left them on
// the stack: a loop that takes it lost 16 bytes a turn. Each function here jumps in a loop and calls sg_turn at the label,
// which notes how far the stack has moved since the function's first turn. The jumps go forward and backward, out of one and of
// several statement expressions, to labels inside an outer one, and through computed gotos. stmt_expr_goto_main.c prints
// the results and the distances.

typedef struct
{
    int a;
    int b;
} P;

int sg_id(int x);
int sg_add(int x, int y);
int sg_eight(int a, int b, int c, int d, int e, int f, int g, int h);
int sg_turn(int x);
void sg_note(int* x);
extern int sg_data[4];
extern long double sg_long_double;

#define LOOP(name, ...) \
    int name(int n) \
    { \
        int sum = 0; \
        for (int i = 0; i < n; i += 1) \
        { \
            sum += __VA_ARGS__; \
            sum += 1; \
        next: \
            sum = sg_turn(sum % 10000); \
        } \
        return sum; \
    }
#define SKIP ({ if (i % 3 == 1) goto next; i; })

LOOP(sg_operand, sg_id(1) + SKIP)
LOOP(sg_argument, sg_id(1) + sg_id(SKIP))
LOOP(sg_second_argument, sg_id(1) + sg_add(sg_id(2), SKIP))
LOOP(sg_stack_argument, sg_id(1) + sg_eight(1, 2, 3, 4, 5, 6, SKIP, 8))
LOOP(sg_literal, sg_id(1) + ((P){sg_id(2), SKIP}).b)
LOOP(sg_conditional, sg_id(1) + (i & 1 ? SKIP : SKIP))
LOOP(sg_subscript, sg_data[sg_id(1)] + sg_data[SKIP & 3])
LOOP(sg_assigned, (sg_data[sg_id(1)] = SKIP))
LOOP(sg_long_operand, (int)(sg_id(1) + sg_long_double * SKIP))
LOOP(sg_nested, sg_id(1) + ({ int v = sg_id(2) * ({ int w = sg_id(3) + SKIP; w; }); v; }))
LOOP(sg_several, (sg_id(1) * 2 + sg_id(2)) * (sg_id(3) + (sg_id(4) + (sg_id(5) + SKIP))))
LOOP(sg_switch, sg_id(1) + ({ switch (i % 4) { case 1: goto next; case 2: if (i & 2) goto next; } i; }))
LOOP(sg_loop, sg_id(1) + ({ for (int k = 0; k < 3; k += 1) if (k == i) goto next; i; }))
LOOP(sg_computed, sg_id(1) + ({ void* to = &&next; if (i % 3 == 1) goto *to; i; }))

// To labels in the statement expressions themselves, where what is pushed around each one stays.
int sg_inside(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({
                   int k = 0;
               again:
                   k += 1;
                   if (k < 3) goto again;
                   int v = sg_id(k) + ({ if (i & 1) goto outer; if (i & 2) goto inner; k += 5; inner: k; });
                   k += v;
               outer:
                   k;
               });
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

// A computed goto among labels of the statement expression only.
int sg_computed_inside(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({ int k = 1; goto *(i & 1 ? &&odd : &&even); odd: k = 7; even: k; });
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

int sg_backward(int n)
{
    int i = 0;
    int sum = 0;
again:
    sum = sg_turn((sum + i) % 10000);
    i += 1;
    sum += sg_id(1) + sg_add(sg_id(2), ({ if (i < n) goto again; 3; }));
    return sum;
}

// The names of labels are their own: a variable called `next`, cast before a `:`, is no label.
int sg_names(int n)
{
    int sum = 0;
    int next = 5;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({ int v = i & 1 ? (int)next : 2; if (i % 3 == 1) goto next; i & 2 ? (char)next : v; });
        if (sum > 5000) next: sum -= 100;
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

int sg_cleanup(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int noted __attribute__((cleanup(sg_note))) = i;
        sum += sg_id(1) + SKIP + noted;
    next:
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

int sg_returns(int n)
{
    int sum = sg_turn(0);
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + sg_id(({ if (i == 40) return sum + 7; if (i % 3 == 1) goto next; i; }));
    next:
        sum = sg_turn(sum % 10000);
    }
    return sum;
}
