// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A `return` that is the last statement of its function, in a loop without braces (#6715). The function's end doesn't follow it: the loop's
// step and its way back do. So it needs its jump, whatever else without braces stands between the two. lr_steps counts how far a loop got.
int lr_steps;

int lr_while(int x) { while (1) return x + 7; }
int lr_while_tested(int x) { while (x < 9) return x + 7; }
int lr_for(int x) { for (;;) return x * 2; }
int lr_for_declared(int x) { for (int i = 2, j = x;; lr_steps++) return i * 10 + j; }
void lr_find(int k) { for (int i = 0; i < 9; i++, lr_steps++) if (i == k) return; }
int lr_find_value(int k) { for (int i = 0;; i++, lr_steps++) if (i * i >= k) return i; }
void lr_nested(int k) { for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++, lr_steps++) if (i * j == k) return; }
void lr_nested_while(int k) { int i = 0; while (i++ < 6) for (int j = 0; j < 3; j++, lr_steps++) if (i + j == k) return; }
int lr_switch(int k) { for (int i = 0;; i++, lr_steps++) switch (i - k) case 0: return i; }
void lr_default(int k) { while (lr_steps++ < 9) switch (k) default: return; }
int lr_labels(int k) { for (;; k--, lr_steps++) if (k < 3) here: return k; else if (k == 99) goto here; else if (k == 5) return 50; }
void lr_else(int k) { for (int i = 0; i < 9; i++, lr_steps++) if (i != k) lr_steps += 10; else return; }
int lr_known(int x) { while (1) if (1) return x; }
int lr_known_else(int x) { while (1) if (0) lr_steps++; else return x; }
double lr_double(int x) { for (;; x++, lr_steps++) if (x > 5) return x / 4.0; }
_Bool lr_bool(int x) { for (;; x++, lr_steps++) if (x > 5) return x & 2; }
struct LrPair { long a, b, c; } lr_pair(int x) { for (;; x++, lr_steps++) if (x > 5) return (struct LrPair){ x, x * 2, x * 3 }; }

static __attribute__((always_inline)) inline void lr_inner(int k) { for (int i = 0; i < 9; i++, lr_steps++) if (i == k) return; }
static __attribute__((always_inline)) inline int lr_inner_value(int k) { while (1) if (k++ > 4) return k; }
int lr_inlined(int k)
{
    int sum = 0;
    for (int i = 0; i < 3; i++) lr_inner(k + i), sum += lr_inner_value(k + i);
    return sum;
}

// buster-opt leaves this one to -O0's code.
int lr_plain(int x) { const int k = 3; static int z = k; for (int i = 0;; i++, lr_steps++) if (i == z + x) return i; }

// The function's end follows these, or a token does.
int lr_do(int x) { do return x; while (1); }
int lr_braces(int x) { while (1) { return x; } }
int lr_block(int x) { { for (;; x++) if (x > 5) return x; } }
int lr_if(int x) { if (x > 5) return x; else return -x; }
void lr_last_if(int x) { lr_steps = x; if (x > 5) return; }
void lr_after_loop(int x) { for (int i = 0; i < x; i++) lr_steps++; if (x > 5) return; }
int lr_only_switch(int x) { switch (x & 0) case 0: return x; }
