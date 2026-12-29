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

// A name before a `:` is a label only where a statement starts: not as an operand of `?:`, there or in a case label, as a
// member in an initializer, or as the type of an unnamed bit-field or of an association.
enum { SG_ONE = 1, SG_TWO = 2 };
typedef int SG_T;

int sg_case_name(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int noted __attribute__((cleanup(sg_note))) = i;
        sum += sg_id(1) + ({ switch (i % 4) { case 1 ? SG_ONE : SG_TWO: goto SG_TWO; case 1 ? 1 ? 3 : SG_ONE : SG_TWO: goto SG_ONE; } i; });
    SG_ONE:
        sum += 1;
    SG_TWO:
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

int sg_case_computed(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({ void* to = &&next; switch (i % 4) { case 1 ? SG_ONE : SG_TWO: goto *to; default:; } i; });
    next:
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

int sg_member_names(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({
                   void* to = &&a;
                   P p = {a: i, b: 2};
                   struct { int c; SG_T : 3; int d; } q = {i, 4};
                   int v = _Generic(i, SG_T: 5, default: 6) + ((P){a: 1, b: i}).b;
                   if (i % 3 == 1) goto *to;
                   if (i % 3 == 2) goto SG_T;
                   p.a + q.d + v;
               });
    a:
        sum += 1;
    SG_T:
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

// Labels after `do`, `if`, `else`, `for`, a case label, a block, an attribute and another label.
int sg_label_places(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int k = i % 5;
        sum += sg_id(1) + ({
                   do in_do: k += 1; while (k < 2);
                   if (k == 3) goto in_do;
                   if (k & 1) in_if: k += 1; else in_else: k += 2;
                   if (k < 5) goto in_if;
                   if (k < 7) goto in_else;
                   for (int m = 0; m < 2; m += 1) in_for: k += 3;
                   if (k < 16) goto in_for;
                   switch (k) { case 1: in_case: default: also: k += 1; }
                   if (k < 19) goto in_case;
                   if (k < 21) goto also;
                   { k += 1; } after: __attribute__((unused)); second: k += 1;
                   if (k < 25) goto after;
                   if (k < 27) goto second;
                   if (i % 3 == 1) goto next;
                   k;
               });
    next: __attribute__((unused));
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

// The cleanups that a goto runs depend on where its label is, found by the same walk.
int sg_cleanup_names(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int k = 0;
        {
            int noted __attribute__((cleanup(sg_note))) = i;
            switch (i % 4) { case 1 ? SG_ONE : SG_TWO: goto SG_TWO; case 3: goto in_do; }
            sum += noted;
        }
        do in_do: k += 1; while (k < 3);
    SG_TWO:
        sum = sg_turn((sum + k) % 10000);
    }
    return sum;
}

// A variable called `next`, cast before a `:`, is no label either.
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

// GNU block-local labels (__label__, #6779): statement-expression computed goto, nested shadowing, disjoint blocks,
// repeated direct-goto macros, and static local label-address tables across sibling blocks.
int sg_local_dispatch(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sg_id(1) + ({
            __label__ zero, one, done;
            int res;
            void* targets[2] = { &&zero, &&one };
            goto *targets[i & 1];
        zero:
            res = 11;
            goto done;
        one:
            res = 29;
            goto done;
        done:
            res;
        });
        sum = sg_turn(sum % 10000);
    }
    return sum;
}

#define SG_LOCAL_STEP(x) ({ \
    __label__ out; \
    int v = (x); \
    if ((v & 1) != 0) goto out; \
    v += 7; \
out: \
    v; \
})

int sg_local_shadow(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int acc = SG_LOCAL_STEP(i) + SG_LOCAL_STEP(i + 1);
        if (i % 5 == 0) goto here;
        {
            __label__ here;
            acc += 1;
            if (i % 5 == 1) goto here;
            {
                __label__ here;
                acc += 10;
                if (i % 5 == 2) goto here;
                acc += 100;
            here:
                acc += 2;
            }
        here:
            acc += 3;
        }
        {
            __label__ here;
            goto here;
            acc += 999;
        here:
            acc += 4;
        }
    here:
        sum = sg_turn((sum + acc) % 10000);
    }
    return sum;
}

int sg_local_static_addr(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int acc = 0;
        {
            __label__ L;
            static void* t1[] = { &&L };
            if ((i & 1) == 0) goto *t1[0];
            acc += 1;
        L:
            acc += 10;
        }
        {
            __label__ L;
            static void* t2[] = { &&L };
            if ((i & 2) == 0) goto *t2[0];
            acc += 100;
        L:
            acc += 1000;
        }
        sum = sg_turn((sum + acc) % 10000);
    }
    return sum;
}
