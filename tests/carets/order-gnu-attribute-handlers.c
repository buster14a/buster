// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define ATTRIBUTES(...) __attribute__((__VA_ARGS__))

#ifndef VALID_ONLY
int vector_first ATTRIBUTES(mode(V2SI), mode(-1));
int error_first ATTRIBUTES(mode(-1), mode(V2SI));
int unknown_first ATTRIBUTES(mistyped, mode(-1));
int error_before_unknown ATTRIBUTES(mode(-1), mistyped);

void parameters(int vector_first ATTRIBUTES(mode(V2SI), mode(-1)),
                int error_first ATTRIBUTES(mode(-1), mode(V2SI)),
                int unknown_first ATTRIBUTES(mistyped, mode(-1)),
                int error_before_unknown ATTRIBUTES(mode(-1), mistyped));

ATTRIBUTES(mistyped, mode(-1)) int shared_first, shared_second;
int function(void) ATTRIBUTES(mistyped, mode(-1));

int operand_first ATTRIBUTES(mistyped, mode(-1), mode(sizeof missing_operand));
int adjacent_lists ATTRIBUTES(mistyped, mode(-1)) ATTRIBUTES(mode(sizeof another_missing));
int type_handler_after ATTRIBUTES(mode(-1), mode(BOGUS));
int mode_before_definition ATTRIBUTES(mode(1)) ATTRIBUTES(alias("x"));
int definition_before_mode ATTRIBUTES(alias("x"), mode(1));
int type_handler_before_definition ATTRIBUTES(mode(BOGUS), alias("x"));

void inferred(void)
{
    __auto_type a ATTRIBUTES(mistyped, mode(-1)) = 1;
}

int missing_semicolon ATTRIBUTES(mistyped, mode(-1))
int following;
int definition_before_semicolon ATTRIBUTES(mistyped, mode(-1), alias("x"))
int following_definition;
#endif

int retained ATTRIBUTES(mode(QI), aligned(8));
_Static_assert(sizeof retained == 1, "the valid mode still changes the type");
_Static_assert(__alignof__(retained) == 8, "the next attribute still applies");

#ifndef VALID_ONLY
void linkage(void)
{
#ifdef REVERSE_WEAK
    int v ATTRIBUTES(weak) ATTRIBUTES(mode(1));
#else
    int v ATTRIBUTES(mode(1)) ATTRIBUTES(weak);
#endif
}
#endif
