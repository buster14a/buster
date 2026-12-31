// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>
#include <unwind.h>

int uw_marker(void);
int uw_statement_modes(void);
int uw_ptr_compat(unsigned long* up, long* sp);
_Unwind_Word uw_unsigned_step(_Unwind_Word a, _Unwind_Word b);
_Unwind_Sword uw_signed_step(_Unwind_Sword a, _Unwind_Sword b);
_Unwind_Reason_Code uw_inspect_exception(struct _Unwind_Exception* ex, _Unwind_Action actions, _Unwind_Word tag);
_Unwind_Reason_Code uw_call_stop(_Unwind_Stop_Fn fn, _Unwind_Action actions, struct _Unwind_Exception* ex, void* arg);

static _Unwind_Reason_Code uw_test_stop(int version, _Unwind_Action actions, _Unwind_Exception_Class cls,
                                        struct _Unwind_Exception* ex, struct _Unwind_Context* ctx, void* arg)
{
    (void)ctx;
    _Unwind_Word* const out = (_Unwind_Word*)arg;
    *out = (_Unwind_Word)version + (_Unwind_Word)actions + (_Unwind_Word)cls + ex->private_1;
    return _URC_NORMAL_STOP;
}

int main(void)
{
    unsigned long u = 100UL;
    long s = -50L;
    const int compat = uw_ptr_compat(&u, &s);
    const _Unwind_Word ures = uw_unsigned_step(0xf000000000000001UL, 0x0000000000000012UL);
    const _Unwind_Sword sres = uw_signed_step(-1024L, -99L);
    struct _Unwind_Exception ex = {
        .exception_class = 0x4255535445520001ULL,
        .exception_cleanup = NULL,
        .private_1 = 0UL,
        .private_2 = 0UL,
    };
    const _Unwind_Reason_Code rc1 = uw_inspect_exception(&ex, _UA_SEARCH_PHASE, 0x8000000000000007UL);
    const _Unwind_Reason_Code rc2 = uw_inspect_exception(&ex, _UA_CLEANUP_PHASE, 0xdeadbeef00000003UL);
    _Unwind_Word stop_sum = 0UL;
    const _Unwind_Reason_Code rc3 = uw_call_stop(uw_test_stop, _UA_FORCE_UNWIND, &ex, &stop_sum);
    printf("statement modes=%d\n", uw_statement_modes());
    printf("marker=%d compat=%d u=%lu s=%ld\n", uw_marker(), compat, u, s);
    printf("ures=%lx sres=%ld\n", ures, sres);
    printf("ex=%lx %lx rc=%d %d %d stop=%lx align=%zu size=%zu\n", ex.private_1, ex.private_2, (int)rc1, (int)rc2, (int)rc3,
           stop_sum, _Alignof(struct _Unwind_Exception), sizeof(struct _Unwind_Exception));
    fflush(stdout);
    return 0;
}
