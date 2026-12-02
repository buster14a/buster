// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int last __attribute__((mode(-1), mode(sizeof +)));
int first __attribute__((mode(sizeof +), mode(-1)));
int middle __attribute__((mode(-1), mode(sizeof +), aligned((1+)), mode(2)));
int warned __attribute__((mode(-1), mode(V2SI), mode(sizeof +)));
__attribute__((mode(-1), mode(int))) int prefix;

struct Record {
    int member __attribute__((mode(-1), mode(sizeof +)));
};
void parameter(int value __attribute__((mode(-1), mode(sizeof +))));

#define BAD sizeof +
#define LIST __attribute__((mode(-1), mode(BAD)))
int macro LIST;

int complete __attribute__((mode(-1), mode(sizeof 1)));
int separate __attribute__((mode(sizeof +)));

int keep __attribute__((mode(QI), aligned(8)));
_Static_assert(sizeof keep == 1, "mode retains the accepted type");
_Static_assert(__alignof__(keep) == 8, "alignment retains the accepted value");

int earlier __attribute__((mode(-1)));
int bad_syntax = (1 + );
