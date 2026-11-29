// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin.
// Reverse the seed: only regparm(3) is ordinary. Typedefs, an alias and bare redeclarations keep that identity;
// the first bare, zero and deferred regparm(2) signatures are arranged after the union becomes transparent.
union U { struct { float x, y; } p; struct { int a, b; } q; };
typedef unsigned long Three(union U) __attribute__((regparm(3)));
typedef unsigned long Two(union U) __attribute__((regparm(2)));
unsigned long ordinary(union U) __asm__("external_late_plain") __attribute__((regparm(3)));
Three early;
unsigned long early(union U u) { return ordinary(u); }
Three target;
// Expand the oracle's global-renaming macros before stringifying the alias target.
#define ALIAS_TARGET_RAW(name) #name
#define ALIAS_TARGET(name) ALIAS_TARGET_RAW(name)
Three forwarded __attribute__((alias(ALIAS_TARGET(target))));
unsigned long delayed_external(union U) __asm__("external_late_zero") __attribute__((regparm(2)));
static Two delayed;
static unsigned long delayed(union U u) { return delayed_external(u); }
typedef union U T __attribute__((transparent_union));
unsigned long target(union U u) { return ordinary(u); }
unsigned long plain(union U) __asm__("external_late_zero");
unsigned long zero(union U) __asm__("external_late_zero") __attribute__((regparm(0)));
_Static_assert(__builtin_types_compatible_p(__typeof__(target), Three), "alias target inherits regparm");
_Static_assert(__builtin_types_compatible_p(__typeof__(delayed), Two), "deferred body inherits regparm");
int tested(int n)
{
    union U u = { .q = { n, n + 3 } };
    Three* saved = forwarded;
    return (int)(early(u.p) + target(u.p) + forwarded(u.p) + saved(u.p) + ordinary(u.p) + plain(u.p) + zero(u.p) + delayed(u.p));
}
