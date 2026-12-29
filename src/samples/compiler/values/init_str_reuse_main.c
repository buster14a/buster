// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver for init_str_reuse.c; the values suite builds this with clang.

#include <stdio.h>

int sr_check_named_identity(void);
int sr_check_bounds(void);
int sr_check_nuls_and_rows(void);
int sr_check_wide(void);
int sr_check_relocs_rollback_and_locals(void);
int sr_check_c2_images_and_rollbacks(void);

int main(void)
{
    printf("named=%d bounds=%d nuls_rows=%d wide=%d relocs_rb_loc=%d c2=%d\n",
           sr_check_named_identity(),
           sr_check_bounds(),
           sr_check_nuls_and_rows(),
           sr_check_wide(),
           sr_check_relocs_rollback_and_locals(),
           sr_check_c2_images_and_rollbacks());
    return 0;
}
