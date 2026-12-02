// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#if defined(STANDARD_ATTRIBUTES)
[[gnu::visibility("hidden")]] extern int value;
[[gnu::visibility("protected")]] extern int value;
#elif defined(MACRO_ATTRIBUTES)
#define HIDDEN __attribute__((visibility("hidden")))
#define PROTECTED __attribute__((visibility("protected")))
int access(void) HIDDEN;
int access(void) PROTECTED;
#elif defined(PRAGMA_VISIBILITY)
#pragma GCC visibility push(hidden)
#pragma GCC visibility push(default)
#pragma GCC visibility pop
extern int value;
#pragma GCC visibility pop
extern int value __attribute__((visibility("protected")));
#elif defined(MACRO_PRAGMA)
#define HIDE _Pragma("GCC visibility push(hidden)")
HIDE
extern int value;
#pragma GCC visibility pop
extern int value __attribute__((visibility("protected")));
#elif defined(ATTRIBUTE_ORDER)
extern int value __attribute__((visibility("hidden")));
[[gnu::visibility("protected"), gnu::not_a_real_attribute]] extern int value;
#elif defined(COMPATIBLE_VISIBILITY)
#pragma GCC visibility push(hidden)
extern int value;
#pragma GCC visibility pop
extern int value __attribute__((visibility("hidden")));
extern int value;
int access(void) { return value; }
#else
extern int value;
extern int value __attribute__((visibility("hidden")));
extern int value __attribute__((visibility("hidden")));
extern int value;
extern int value __attribute__((visibility("protected")));
#endif
