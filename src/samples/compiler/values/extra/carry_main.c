// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for carry.c (#6899). Prints deterministic hashes of all addc/subc checks for comparison against
// Clang and GCC.
#include <inttypes.h>
#include <stdio.h>

extern int carry_issue_6899_repro(void);
extern uint64_t carry_grid_addc(void);
extern uint64_t carry_grid_subc(void);
extern uint64_t carry_grid_addcl(void);
extern uint64_t carry_grid_subcl(void);
extern uint64_t carry_grid_addcll(void);
extern uint64_t carry_grid_subcll(void);
extern uint64_t carry_chain_u32(void);
extern uint64_t carry_chain_ul(void);
extern uint64_t carry_chain_ull(void);
extern uint64_t carry_single_eval_and_alias(void);
extern uint64_t carry_pointers_and_conversions(int pick);

#if defined(__clang__) || !defined(__GNUC__) || (__GNUC__ == 4 && __GNUC_MINOR__ == 2)
#define CARRY_HAS_NARROW 1
extern uint64_t carry_grid_addcb(void);
extern uint64_t carry_grid_subcb(void);
extern uint64_t carry_grid_addcs(void);
extern uint64_t carry_grid_subcs(void);
extern uint64_t carry_chain_u8(void);
extern uint64_t carry_chain_u16(void);
extern uint64_t carry_narrow_alias(void);
extern uint64_t carry_narrow_pointers(void);
#else
#define CARRY_HAS_NARROW 0
#endif

int main(void)
{
    printf("repro=%d\n", carry_issue_6899_repro());
    printf("grid_addc=%" PRIx64 "\n", carry_grid_addc());
    printf("grid_subc=%" PRIx64 "\n", carry_grid_subc());
    printf("grid_addcl=%" PRIx64 "\n", carry_grid_addcl());
    printf("grid_subcl=%" PRIx64 "\n", carry_grid_subcl());
    printf("grid_addcll=%" PRIx64 "\n", carry_grid_addcll());
    printf("grid_subcll=%" PRIx64 "\n", carry_grid_subcll());
    printf("chain_u32=%" PRIx64 "\n", carry_chain_u32());
    printf("chain_ul=%" PRIx64 "\n", carry_chain_ul());
    printf("chain_ull=%" PRIx64 "\n", carry_chain_ull());
    printf("alias=%" PRIx64 "\n", carry_single_eval_and_alias());
    printf("ptr0=%" PRIx64 "\n", carry_pointers_and_conversions(0));
    printf("ptr1=%" PRIx64 "\n", carry_pointers_and_conversions(1));
#if CARRY_HAS_NARROW
    printf("grid_addcb=%" PRIx64 "\n", carry_grid_addcb());
    printf("grid_subcb=%" PRIx64 "\n", carry_grid_subcb());
    printf("grid_addcs=%" PRIx64 "\n", carry_grid_addcs());
    printf("grid_subcs=%" PRIx64 "\n", carry_grid_subcs());
    printf("chain_u8=%" PRIx64 "\n", carry_chain_u8());
    printf("chain_u16=%" PRIx64 "\n", carry_chain_u16());
    printf("narrow_alias=%" PRIx64 "\n", carry_narrow_alias());
    printf("narrow_ptr=%" PRIx64 "\n", carry_narrow_pointers());
#endif
    return 0;
}
