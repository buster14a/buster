// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef __SIZE_TYPE__ size_t;
void *memcpy(void *, const void *, size_t);
void *wrap(const void *, size_t, void *) __attribute__((diagnose_as_builtin(__builtin_memcpy, 3, 1, 2)));
void *wrap(const void *, size_t, void *);
#ifndef NO_LIBRARY
void *library(void *, const void *, size_t) __attribute__((diagnose_as_builtin(memcpy, 1, 2, 3)));
#endif
void *twice(void *, const void *, size_t) __attribute__((diagnose_as_builtin(__builtin_memcpy, 1, 2, 3), diagnose_as_builtin(__builtin_memmove, 1, 2, 3)));
char *text(char *, const char *) __attribute__((diagnose_as_builtin(__builtin_strcpy, 1, 2)));
void *safe(void *, const void *, size_t);
void f(int n, void *unbounded) {
    char small[1], big[16];
#ifndef VALID_ONLY
    wrap("abc", 4, small);
#ifndef NO_LIBRARY
    library(small, "xyz", 4);
#endif
    twice(small, "abc", 4);
    text(small, "abc");
    (wrap)("abc", 4, small);
#define GROUPED_WRAPPER (wrap)
    GROUPED_WRAPPER("abc", 4, small);
    (*wrap)("abc", 4, small);
    (&wrap)("abc", 4, small);
    (1 ? wrap : wrap)("abc", 4, small);
    __typeof__(wrap) *indirect = wrap;
    indirect("abc", 4, small);
#endif
    wrap("abc", 4, big);
    wrap("abc", 4, unbounded);
    wrap("abc", n, small);
    safe(small, "abc", 4);
    (void)sizeof(wrap("abc", 4, small));
}
