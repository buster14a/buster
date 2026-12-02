// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int library __attribute__((mode(-1))) __attribute__((mode(sizeof scanf)));
int name __attribute__((mode(-1))) __attribute__((mode(sizeof missing_name)));

__attribute__((mode(-1))) __attribute__((mode(sizeof missing_prefix))) int prefix;

struct Record {
    int member __attribute__((mode(-1))) __attribute__((mode(sizeof missing_member)));
};
void parameter(int value __attribute__((mode(-1))) __attribute__((mode(sizeof missing_parameter))));

int warning_order __attribute__((mode(-1))) __attribute__((mode(V2SI)))
                  __attribute__((mode(sizeof missing_late)));

#define MODE(x) __attribute__((mode(x)))
int macro MODE(-1) MODE(sizeof missing_macro);

int prior __attribute__((mode(-1)));
int separate __attribute__((mode(sizeof missing_separate)));
int handlers __attribute__((mode(-1))) __attribute__((mode(BOGUS)));
int initializer __attribute__((mode(-1))) __attribute__((mode(sizeof missing_argument))) = missing_initializer;

int terminated __attribute__((mode(-1))) __attribute__((mode(sizeof missing_terminal)))
int resumed = missing_resumed;

int keep __attribute__((mode(QI))) __attribute__((aligned(8)));
_Static_assert(sizeof keep == 1, "mode retains the accepted type");
_Static_assert(__alignof__(keep) == 8, "alignment remains associated with the declaration");
