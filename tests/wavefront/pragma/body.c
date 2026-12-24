// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #pragma GCC visibility and #pragma weak inside function bodies (#6124): each holds from its place in the file on, past the
// function's end too, and ends where its pop is, in a body or not. Symbols and the linked run must match clang's.
int pb_before = 1;
int pb_push(void)
{
#pragma GCC visibility push(hidden)
    return 2;
}
int pb_hidden_data = 3;
int pb_hidden_fn(void) { return pb_hidden_data + 1; }
extern int pb_hidden_ext;
#pragma GCC visibility pop
int pb_after_pop = 5;
int pb_after_pop_fn(void) { return pb_hidden_ext; }

// A push in one body, and its pop in another, with one of its own inside.
int pb_opens(int n)
{
    if (n)
    {
        _Pragma("GCC visibility push(protected)")
        n += 6;
    }
    return n;
}
int pb_protected_fn(void) { return 7; }
int pb_closes(void)
{
#pragma GCC visibility push(hidden)
#pragma GCC visibility pop
#pragma GCC visibility pop
    return 8;
}
int pb_between = 9;
int pb_ordinary_fn(void) { return 10; }

// A static function, which is compiled after the rest of the file, and one that the optimizer leaves to -O0's code.
static int late(int x)
{
#pragma GCC visibility push(hidden)
    return x + 11;
}
int pb_after_late = 12;
#pragma GCC visibility pop
int pb_complex(void)
{
    _Complex double z = 13.0;
#pragma GCC visibility push(hidden)
    return (int)__real__ z + late(1);
}
int pb_after_complex = 14;
#pragma GCC visibility pop
int pb_last = 15;

// weak, before its names are declared: a function, an object, one that nothing defines, and one after them that is ordinary.
int pb_makes_weak(void)
{
#pragma weak pb_weak_fn
#pragma weak pb_weak_data
    _Pragma("weak pb_missing") return 16;
}
int pb_weak_fn(void) { return 17; }
int pb_weak_data = 18;
int pb_missing(void);
int pb_strong_fn(void) { return pb_missing ? pb_missing() : 19; }

// Bodies that are never compiled (#6139): static inline ones, and an inline definition that isn't external.
static inline int unused(void)
{
#pragma GCC visibility push(hidden)
    return 20;
}
int pb_after_unused(void) { return 21; }
static inline int unused_parameter(int x)
{
#pragma GCC visibility push(protected)
#pragma weak pb_weak_later
    return x;
}
int pb_after_parameter = 22;
inline int pb_inline_only(int x)
{
#pragma GCC visibility pop
    return x;
}
int pb_after_inline = 23;

// A pop alone, whose push is at file scope, and an old-style definition; the function itself has the visibility of its own place.
int pb_pops(void)
{
#pragma GCC visibility pop
    return 24;
}
int pb_after_pops(void) { return 25; }
int pb_old_style(a) int a;
{
#pragma GCC visibility push(hidden)
    return a;
}
int pb_after_old_style = 26;
#pragma GCC visibility pop
int pb_weak_later = 27;

// Expanded twice, with a push and a pop that must count once.
static inline __attribute__((always_inline)) int twice(int x)
{
#pragma GCC visibility push(hidden)
    return x + 1;
}
int pb_expands(void) { return twice(1) + twice(2); }
#pragma GCC visibility pop
int pb_end = 28;
