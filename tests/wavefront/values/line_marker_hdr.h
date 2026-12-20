// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU line markers in an included header (#5613).
static int lm_hdr_before(void) { return __LINE__; }
# 40 "virt_header.h"
static int lm_hdr_line(void) { return __LINE__; }
static const char* lm_hdr_file(void) { return __FILE__; }
