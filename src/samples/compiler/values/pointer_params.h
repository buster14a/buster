// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
typedef _Bool PpTest(void);
typedef PpTest* PpTests;
typedef PpTests* PpTestTable;
typedef PpTestTable* PpTestTables;
typedef short PpRow[3];
typedef PpRow* PpRows;
typedef PpRows* PpRowTable;
typedef unsigned char (*PpByte)(int, char);
typedef PpByte* PpBytes;

long pp_one(PpTestTable a);
long pp_sum(long a, PpTestTable b, PpRowTable c, PpTestTables d, PpBytes e, PpTests f);
long pp_mixed(PpBytes a, int b, PpTestTable c, char d, long e, PpTestTable f, PpTestTable on_the_stack);
long pointer_params(int which, int n, const int* p);
