// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
// Synthetic signatures carry the printer's written regparm metadata in both emission orders. Only three's
// signatures are arranged before the attribute; absence, written zero and two remain distinct, even on x86-64.
union U { struct { float x, y; } p; struct { int a, b; } q; };
struct S { int value; };
int three(union U, const char*, ...) __asm__("external_late_dump_plain") __attribute__((regparm(3)));
void seed(union U u)
{
    struct S s = { u.q.a };
    __builtin_dump_struct(&s, three, u);
}
typedef union U T __attribute__((transparent_union));
int plain(union U, const char*, ...) __asm__("external_late_dump_new");
int zero(union U, const char*, ...) __asm__("external_late_dump_new") __attribute__((regparm(0)));
int two(union U, const char*, ...) __asm__("external_late_dump_new") __attribute__((regparm(2)));
typedef int Two(union U, const char*, ...) __attribute__((regparm(2)));
void external_late_dump_reset(void);
unsigned external_late_dump_result(void);
int tested(int n)
{
    union U u = { .q = { n, n + 1 } };
    struct S s = { n + 2 };
    Two* saved = two;
    external_late_dump_reset();
    seed(u);
    three(u.p, "%s", "tag");
    three(u, "%s%s%s%d", "", "int", "value", n);
    __builtin_dump_struct(&s, three, u.p);
    __builtin_dump_struct(&s, plain, u);
    __builtin_dump_struct(&s, zero, u.p);
    __builtin_dump_struct(&s, saved, u);
    return (int)(external_late_dump_result() & 0x7fffffff);
}
