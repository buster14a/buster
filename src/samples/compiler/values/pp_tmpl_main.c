// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int pp_redef_before(int v);
int pp_redef_after(int v);
int pp_pdep_dedup(void);
int pp_dyn_paste(void);
int pp_tag8_cases(int x);
int pp_tag7_burst(void);
int pp_xlist_obj(void);
int pp_xlist_func(void);
int pp_hidesets(int x);
int pp_str_va_counter(void);
int pp_pdep_overflow(void);
int pp_param_call(int v);
int pp_name_groups(int v);
int pp_va_spec(int v);
int pp_cm3_wrappers(int v);
int pp_compose_soa(int v);
int pp_joined_before(void);
int pp_joined_after(void);
int pp_plan_sum(void);
int pp_hidden_paste(int v);
int pp_name_before_paste(int v);
int pp_counted_paste(void);
int pp_grouped(void);
int pp_paste_str_prefix(void);
extern const int pp_spelled[], pp_handed[], pp_rescanned[];
extern const unsigned pp_spelled_count, pp_handed_count, pp_rescanned_count;
extern const char pp_plan_before[], pp_plan_after[], pp_plan_next[], pp_plan_blanks[], pp_plan_blanks_again[];

int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           pp_redef_before(5),
           pp_redef_after(5),
           pp_pdep_dedup(),
           pp_dyn_paste(),
           pp_tag8_cases(0x37),
           pp_tag7_burst(),
           pp_xlist_obj(),
           pp_xlist_func(),
           pp_hidesets(4),
           pp_str_va_counter(),
           pp_pdep_overflow(),
           pp_param_call(6),
           pp_name_groups(4),
           pp_va_spec(5),
           pp_cm3_wrappers(6),
           pp_compose_soa(7));
    printf("%d %d %d\n%s\n%s\n%s\n%s\n%s\n", pp_joined_before(), pp_joined_after(), pp_plan_sum(), pp_plan_before, pp_plan_after,
           pp_plan_next, pp_plan_blanks, pp_plan_blanks_again);
    for (unsigned i = 0u; i < pp_spelled_count; i += 1u)
    {
        printf("%d ", pp_spelled[i]);
    }
    printf("%d ", pp_grouped());
    for (unsigned i = 0u; i < pp_handed_count; i += 1u)
    {
        printf("%d ", pp_handed[i]);
    }
    for (unsigned i = 0u; i < pp_rescanned_count; i += 1u)
    {
        printf("%d ", pp_rescanned[i]);
    }
    printf("%d %d %d %d\n", pp_counted_paste(), pp_hidden_paste(2), pp_name_before_paste(3), pp_paste_str_prefix());
    return 0;
}
