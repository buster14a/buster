// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: 4,090 declarations with format_arg, each a record of rarer attributes (TapeRareAttributes), six short of a
// unit's table (BUSTER_TAPE_RARE_MAX). In one lane with placed.c, whose records outnumber six, each unit starts its
// own table (tape_cc_reset_cached): test-tape's lane of the two, in both orders, gives each the object it has alone.
#define F(n) const char* rare_##n(const char* s) __attribute__((format_arg(1)));
#define F4(n) F(n##0) F(n##1) F(n##2) F(n##3)
#define F16(n) F4(n##0) F4(n##1) F4(n##2) F4(n##3)
#define F64(n) F16(n##0) F16(n##1) F16(n##2) F16(n##3)
#define F256(n) F64(n##0) F64(n##1) F64(n##2) F64(n##3)
#define F1024(n) F256(n##0) F256(n##1) F256(n##2) F256(n##3)
F1024(a) F1024(b) F1024(c)
F256(d) F256(e) F256(f)
F64(g) F64(h) F64(i)
F16(j) F16(k) F16(l)
F4(m) F4(n)
F(o) F(p)

const char* rare_pick(const char* s)
{
    return rare_a00000(rare_p(s));
}
