// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the GNU variadic comma elision and spacing fixture's strings and checksum; built with clang.

#include <stdio.h>

extern const char* const gvc_oracle_wrapped[];
extern const int gvc_oracle_wrapped_count;
extern const char* const gvc_oracle_direct[];
extern const int gvc_oracle_direct_count;
extern const char* const gvc_variants[];
extern const int gvc_variants_count;
extern const char* const gvc_prescan[];
extern const int gvc_prescan_count;
extern const char* const gvc_counter_dup_sp;
extern const char* const gvc_counter_dup_no;
extern const char* const gvc_counter_mix1;
extern const char* const gvc_counter_mix2;
extern const char* const gvc_counter_vo;
extern const int gvc_counter_after;
unsigned long gvc_checksum(void);
int gvc_emitted_commas(void);

static void print_group(const char* name, const char* const* items, int count)
{
    for (int i = 0; i < count; i += 1)
    {
        printf("%s %d %s\n", name, i, items[i]);
    }
}

int main(void)
{
    print_group("oracle_wrapped", gvc_oracle_wrapped, gvc_oracle_wrapped_count);
    print_group("oracle_direct", gvc_oracle_direct, gvc_oracle_direct_count);
    print_group("variants", gvc_variants, gvc_variants_count);
    print_group("prescan", gvc_prescan, gvc_prescan_count);
    printf("counter %s %s %s %s %s %d\n", gvc_counter_dup_sp, gvc_counter_dup_no, gvc_counter_mix1, gvc_counter_mix2, gvc_counter_vo, gvc_counter_after);
    printf("checksum %lu\n", gvc_checksum());
    return !gvc_emitted_commas();
}
