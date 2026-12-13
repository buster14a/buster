// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4744's expression shapes both paths silently accepted: each section is one
// shape under its own macro, so no shape's diagnostic suppresses another's.

#ifdef FLAGS
int printf(const char *, ...);
void sharp_int(int v) { printf("%#d", v); }
void zero_string(char *s) { printf("%0s", s); }
void plus_string(char *s) { printf("%+s", s); }
void width_number(int *n) { printf("%5n", n); }
void precision_number(int *n) { printf("%.5n", n); }
void precision_char(int v) { printf("%.3c", v); }
#endif

#ifdef FORMAT_OBJECT
int printf(const char *, ...);
static const char format_object[] = "%d";
void object_call(void) { printf(format_object, 1L); }
void address_call(void) { printf(&"%d"[0], 1L); }
#endif

#ifdef PRINTF_NULL
int printf(const char *, ...);
void null_format(int v) { printf((char *)0, v); }
#endif

#ifdef ADDR_CALL
void counted(const char *, ...) __attribute__((format(printf, 1, 2)));
void address_call(int v) { (&counted)("%d", (long)v); }
#endif

#ifdef FOR_COMPARISON
void init_compare(int c) { for (c == 1;;) break; }
void incr_compare(int c) { for (;;c == 1) break; }
#endif

#ifdef POINTER_COMPARE
void live_compare(char *p) { if (p == (char)0) {} }
void dead_compare(char *p) { if (0) { if (p == (char)0) {} } }
#endif

#ifdef BUILTIN_CONVERSIONS
void bit_count(void) { int n = __builtin_popcount(0x100000000); (void)n; }
void first_bit(void) { int n = __builtin_clz(4294967296); (void)n; }
void expected(int x) { int n = __builtin_expect(x, 1.5); (void)n; }
void atomic_order(int *p) { int n = __atomic_load_n(p, 1.5); (void)n; }
#endif

#ifdef MEMSET_SHAPES
typedef __SIZE_TYPE__ size_t;
void *memset(void *, int, size_t);
void *memcpy(void *, const void *, size_t);
struct sized { int values[4]; };
void transposed(char *p) { memset(p, sizeof(struct sized), 1); }
void pointer_size(struct sized *s) { memset(s, 0, sizeof(struct sized *)); }
void char_pointer_size(char *p) { memset(p, 0, sizeof(char *)); }
void record_product_size(struct sized *s, int n) { memset(s, 0, sizeof(struct sized *) * (size_t)n); }
void char_product_size(char *d, const char **s, int n) { memcpy(d, s, sizeof(char *) * (size_t)n); }
void record_source_size(void *d, struct sized *s) { memcpy(d, s, sizeof(struct sized *)); }
#endif

#ifdef RETURN_LABEL
void *label_address(void) { here: return &&here; }
#endif

#ifdef SIZEOF_DIV
struct holder { char *text; };
void member_division(struct holder *h) { int n = sizeof(h->text) / sizeof(h->text[0]); (void)n; }
#endif
