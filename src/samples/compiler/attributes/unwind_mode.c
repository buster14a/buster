// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Public <unwind.h> and direct mode(unwind_word) / __mode__(__unwind_word__) compatibility on x86-64 Linux (#6788):
// native 8-byte width, 8-byte alignment, signedness from the underlying integer specifier, canonical long / unsigned
// long spelling, ordinary constant uses, multi-declarator typedefs, and ABI calls across translation units.

#include <stddef.h>
#include <stdint.h>
#include <unwind.h>

typedef char uw_s_char __attribute__((mode(unwind_word)));
typedef signed char uw_s_schar __attribute__((mode(unwind_word)));
typedef unsigned char uw_u_uchar __attribute__((__mode__(__unwind_word__)));
typedef short uw_s_short __attribute__((mode(unwind_word)));
typedef unsigned short uw_u_ushort __attribute__((__mode__(__unwind_word__)));
typedef int uw_s_int __attribute__((__mode__(__unwind_word__)));
typedef unsigned int uw_u_uint __attribute__((mode(unwind_word)));
typedef long long uw_s_llong __attribute__((mode(unwind_word)));
typedef unsigned long long uw_u_ullong __attribute__((__mode__(__unwind_word__)));
typedef __attribute__((__mode__(__unwind_word__))) int uw_prefix_s;
typedef __attribute__((mode(unwind_word))) unsigned int uw_prefix_u;
typedef int __attribute__((mode(unwind_word))) uw_multi_a, uw_multi_b;
typedef int uw_first_only __attribute__((mode(unwind_word))), uw_second_plain;

_Static_assert(sizeof(_Unwind_Word) == 8u, "sizeof _Unwind_Word");
_Static_assert(sizeof(_Unwind_Sword) == 8u, "sizeof _Unwind_Sword");
_Static_assert(_Alignof(_Unwind_Word) == 8u, "alignof _Unwind_Word");
_Static_assert(_Alignof(_Unwind_Sword) == 8u, "alignof _Unwind_Sword");
_Static_assert((_Unwind_Word)-1 > (_Unwind_Word)0, "_Unwind_Word unsigned");
_Static_assert((_Unwind_Sword)-1 < (_Unwind_Sword)0, "_Unwind_Sword signed");
_Static_assert((_Unwind_Word)-1 == 0xffffffffffffffffUL, "_Unwind_Word width");
_Static_assert((uw_s_char)-1 < 0, "plain char mode(unwind_word) signed on x86-64 Linux");
_Static_assert((uw_u_uchar)-1 > 0, "unsigned char mode(unwind_word) unsigned");
_Static_assert(sizeof(uw_prefix_s) == 8u && sizeof(uw_prefix_u) == 8u, "prefix mode attribute");
_Static_assert(sizeof(uw_multi_a) == 8u && sizeof(uw_multi_b) == 8u, "multi-declarator spec mode");
_Static_assert(sizeof(uw_first_only) == 8u && sizeof(uw_second_plain) == 4u, "declarator-local mode");

_Static_assert(_Generic((_Unwind_Word)0, unsigned long: 1, unsigned long long: 2, default: 0) == 1, "_Unwind_Word is unsigned long");
_Static_assert(_Generic((_Unwind_Sword)0, long: 1, long long: 2, default: 0) == 1, "_Unwind_Sword is long");
_Static_assert(_Generic((uw_s_char)0, long: 1, long long: 2, default: 0) == 1, "uw_s_char is long");
_Static_assert(_Generic((uw_s_schar)0, long: 1, long long: 2, default: 0) == 1, "uw_s_schar is long");
_Static_assert(_Generic((uw_u_uchar)0, unsigned long: 1, unsigned long long: 2, default: 0) == 1, "uw_u_uchar is unsigned long");
_Static_assert(_Generic((uw_s_short)0, long: 1, long long: 2, default: 0) == 1, "uw_s_short is long");
_Static_assert(_Generic((uw_u_ushort)0, unsigned long: 1, unsigned long long: 2, default: 0) == 1, "uw_u_ushort is unsigned long");
_Static_assert(_Generic((uw_s_int)0, long: 1, long long: 2, default: 0) == 1, "uw_s_int is long");
_Static_assert(_Generic((uw_u_uint)0, unsigned long: 1, unsigned long long: 2, default: 0) == 1, "uw_u_uint is unsigned long");
_Static_assert(_Generic((uw_s_llong)0, long: 1, long long: 2, default: 0) == 1, "uw_s_llong is long");
_Static_assert(_Generic((uw_u_ullong)0, unsigned long: 1, unsigned long long: 2, default: 0) == 1, "uw_u_ullong is unsigned long");

_Static_assert(sizeof(struct _Unwind_Exception) == 32u, "sizeof struct _Unwind_Exception");
_Static_assert(_Alignof(struct _Unwind_Exception) == 16u, "alignof struct _Unwind_Exception");
_Static_assert(offsetof(struct _Unwind_Exception, exception_class) == 0u, "offsetof exception_class");
_Static_assert(offsetof(struct _Unwind_Exception, exception_cleanup) == 8u, "offsetof exception_cleanup");
_Static_assert(offsetof(struct _Unwind_Exception, private_1) == 16u, "offsetof private_1");
_Static_assert(offsetof(struct _Unwind_Exception, private_2) == 24u, "offsetof private_2");

enum UwConstCheck
{
    UW_CONST_SIZE = (int)sizeof(_Unwind_Word),
    UW_CONST_ALIGN = (int)_Alignof(_Unwind_Sword),
    UW_CONST_SIGN = ((_Unwind_Word)-1 > 0) && ((_Unwind_Sword)-1 < 0) ? 1 : 0,
};

static char uw_sized_buf[sizeof(_Unwind_Word) + _Alignof(_Unwind_Sword)];
static const _Unwind_Word uw_static_u = ((_Unwind_Word)1u << 63) | (_Unwind_Word)0x1234u;
static const _Unwind_Sword uw_static_s = -((_Unwind_Sword)1 << 62) - 5L;

// The declaration in sizeof is bound by the statement-expression type walk.
int uw_statement_modes(void)
{
    const int suffix = sizeof(({ typedef int T __attribute__((mode(unwind_word))); (T)0; }));
    const int lead = sizeof(({ typedef int __attribute__((__mode__(__unwind_word__))) A, B; (B)0; }));
    const int plain = sizeof(({ typedef int A __attribute__((mode(unwind_word))), B; (B)0; }));
    const int first = sizeof(({ typedef int __attribute__((mode(unwind_word))) A, B; (A)0; }));
    return suffix * 1000 + lead * 100 + plain * 10 + first;
}

int uw_marker(void)
{
    return 7;
}

int uw_ptr_compat(unsigned long* up, long* sp)
{
    _Unwind_Word* const u = up;
    _Unwind_Sword* const s = sp;
    unsigned long* const u2 = u;
    long* const s2 = s;
    const int same = (u2 == up) && (s2 == sp);
    uw_sized_buf[0] = (char)same;
    *u = *u + 11UL;
    *s = *s - 13L;
    return (int)uw_sized_buf[0] + UW_CONST_SIZE + UW_CONST_ALIGN + UW_CONST_SIGN + (int)sizeof(uw_sized_buf);
}

_Unwind_Word uw_unsigned_step(_Unwind_Word a, _Unwind_Word b)
{
    const _Unwind_Word shifted = (a >> 60) ^ (b << 3);
    const _Unwind_Word cmp = a > b ? 1UL : 0UL;
    return (shifted + uw_static_u + cmp) ^ (uw_u_uint)0x55UL;
}

_Unwind_Sword uw_signed_step(_Unwind_Sword a, _Unwind_Sword b)
{
    const _Unwind_Sword shifted = (a >> 4) + (b / 3L);
    const _Unwind_Sword cmp = a < b ? -10L : 10L;
    return shifted + uw_static_s + cmp + (uw_s_int)9L;
}

_Unwind_Reason_Code uw_inspect_exception(struct _Unwind_Exception* ex, _Unwind_Action actions, _Unwind_Word tag)
{
    ex->private_1 = tag ^ ((_Unwind_Word)actions << 32);
    ex->private_2 = (ex->private_1 >> 1) + (_Unwind_Word)ex->exception_class;
    _Unwind_Reason_Code rc = _URC_NO_REASON;
    switch (actions)
    {
        case _UA_SEARCH_PHASE:
            rc = _URC_HANDLER_FOUND;
            break;
        case _UA_CLEANUP_PHASE:
            rc = _URC_INSTALL_CONTEXT;
            break;
        default:
            rc = _URC_CONTINUE_UNWIND;
            break;
    }
    return rc;
}

_Unwind_Reason_Code uw_call_stop(_Unwind_Stop_Fn fn, _Unwind_Action actions, struct _Unwind_Exception* ex, void* arg)
{
    return fn(1, actions, ex->exception_class, ex, NULL, arg);
}
