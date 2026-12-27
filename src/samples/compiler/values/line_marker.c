// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU line markers (#5613): `# N "file" [flags]` is `#line N "file"` for the following line, in the main file and in
// an included header; flags after the file name are ignored. line_marker_main.c prints each function's result and
// The values suite compares the wavefront build with clang's.
#include "line_marker_hdr.h"
int lm_hdr_call_before(void) { return lm_hdr_before(); }
int lm_hdr_call_line(void) { return lm_hdr_line(); }
const char* lm_hdr_call_file(void) { return lm_hdr_file(); }
# 100 "gen/parser.y"
int lm_first(void) { return __LINE__; }
const char* lm_first_file(void) { return __FILE__; }
# 7 "other.c"
int lm_second(void) { return __LINE__; }
const char* lm_second_file(void) { return __FILE__; }
# 250 "flagged.h" 1
int lm_third(void) { return __LINE__; }
const char* lm_third_file(void) { return __FILE__; }
# 3 "flags.c" 1 3 4
int lm_fourth(void) { return __LINE__; }
const char* lm_fourth_file(void) { return __FILE__; }
# 30 "dir\\name.c"
const char* lm_escaped_backslash_file(void) { return __FILE__; }
# 31 "a\"b.c"
const char* lm_escaped_quote_file(void) { return __FILE__; }
#line 32 "line\\escape.c"
const char* lm_line_escaped_file(void) { return __FILE__; }
#line 300 "third.c"
int lm_fifth(void) { return __LINE__; }
const char* lm_fifth_file(void) { return __FILE__; }
