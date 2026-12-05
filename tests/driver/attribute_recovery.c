// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #2332 case 3. Each malformed list must retain the independent error after it.
// Select a case at runtime through the real driver's -D option; this program is never included by a unity unit.

#if BUSTER_CASE == 48
int section_value __attribute__((section(L"wide" +)));
int* pointer_after = 1;
#elif BUSTER_CASE == 49
int section_value __attribute__((section("a\x" +)));
int* pointer_after = 1;
#elif BUSTER_CASE == 50
int section_value __attribute__((section("a\0" +)));
int* pointer_after = 1;
#endif

int attribute_recovery(int value, int* pointer)
{
#if BUSTER_CASE == 0
    __attribute__((suppress("first",))) value++;
#elif BUSTER_CASE == 1
    __attribute__((suppress(("first") value))) value++;
#elif BUSTER_CASE == 2
    __attribute__((suppress("first" value))) value++;
#elif BUSTER_CASE == 3
    [[clang::suppress("first",)]] value++;
#elif BUSTER_CASE == 4
    [[clang::suppress(("first") value)]] value++;
#elif BUSTER_CASE == 5
    [[clang::suppress("first" value)]] value++;
#elif BUSTER_CASE == 6
    __attribute__((suppress((("first" value) value)))) value++;
#elif BUSTER_CASE == 7
    __attribute__((suppress(()))) value++;
#elif BUSTER_CASE == 8
    __attribute__((suppress((())))) value++;
#elif BUSTER_CASE == 9
    __attribute__((suppress("first"))) (value)++;
    __attribute__((suppress(("second")))) *pointer = 1;
    return value;
#elif BUSTER_CASE == 10
    __attribute__((suppress("first" value), suppress("second"))) value++;
#elif BUSTER_CASE == 11
    __attribute__((suppress("first",), suppress((1)))) value++;
#elif BUSTER_CASE == 12
    __attribute__((suppress("first",))) label: value++;
#elif BUSTER_CASE == 13
label: __attribute__((suppress("first" value))) value++;
#elif BUSTER_CASE == 14
    __attribute__((suppress("first" value))) int discarded;
    (void)discarded;
#elif BUSTER_CASE == 15
    [[clang::suppress("first" value)]] int retained = 0;
    (void)retained;
#elif BUSTER_CASE == 16
    __attribute__((suppress("first" value))) int discarded = (1 + 2);
    {
        int retained = undeclared_block;
        (void)retained;
    }
#elif BUSTER_CASE == 17
    __attribute__((suppress("first"[0]))) value++;
#elif BUSTER_CASE == 18
    [[clang::suppress("first"[0])]] value++;
#elif BUSTER_CASE == 19
    __attribute__((suppress(("first"[0])))) value++;
#elif BUSTER_CASE == 20
    [[clang::suppress(("first"[0]))]] value++;
#elif BUSTER_CASE == 21
    __attribute__((suppress(("first")[0]))) value++;
#elif BUSTER_CASE == 22
    [[clang::suppress(("first")[0])]] value++;
#elif BUSTER_CASE == 23
    __attribute__((suppress("first"[0][1]))) value++;
#elif BUSTER_CASE == 24
    [[clang::suppress("first"[0][1])]] value++;
#elif BUSTER_CASE == 25
    __attribute__((suppress(("first"[undeclared_index(0)])))) value++;
#elif BUSTER_CASE == 26
#define BUSTER_SUPPRESS_ARG ("first"[0])
    __attribute__((suppress(BUSTER_SUPPRESS_ARG))) value++;
#elif BUSTER_CASE == 27
    __attribute__((suppress("first"[0]), suppress("second"))) value++;
#elif BUSTER_CASE == 28
    __attribute__((suppress(("first"[0])))) __attribute__((suppress("second"))) value++;
#elif BUSTER_CASE == 29
    __attribute__((suppress("first"[0]))) label: value++;
#elif BUSTER_CASE == 30
label: __attribute__((suppress("first"[0]))) value++;
#elif BUSTER_CASE == 31
    if (value) __attribute__((suppress("first"[0]))) value++;
#elif BUSTER_CASE == 32
    __attribute__((suppress("first"[0]))) int discarded;
    (void)discarded;
#elif BUSTER_CASE == 33
    [[clang::suppress("first"[0])]] int retained = 0;
    (void)retained;
#elif BUSTER_CASE == 34
    __attribute__((suppress((("first"[0]))), suppress(("second"[1])))) value++;
#elif BUSTER_CASE == 35
    __attribute__((suppress(("first" "second"), (("third"))))) value++;
    [[clang::suppress(("fourth" "fifth"))]] *pointer = 1;
    __attribute__((assume(pointer[0] == value))) ;
    return value;
#elif BUSTER_CASE == 36
    [[clang::suppress("first" value), gnu::unused]] value++;
#elif BUSTER_CASE == 37
    [[clang::suppress("first"[0]), clang::suppress((1))]] value++;
#elif BUSTER_CASE == 38
    [[clang::suppress("first" value), missing_attribute]] value++;
#elif BUSTER_CASE == 39
    [[clang::suppress("retained"), clang::suppress("first" value)]] value++;
#elif BUSTER_CASE == 40
    [[clang::suppress("first" value), clang::suppress((1))]] [[clang::suppress((1))]] value++;
#elif BUSTER_CASE == 41
    [[clang::suppress(("first"[0])), gnu::unused]] value++;
#elif BUSTER_CASE == 42
    [[clang::suppress("first",), gnu::unused]] value++;
#elif BUSTER_CASE == 43
    [[clang::suppress("first" value), gnu::deprecated("discarded")]] int retained = 1;
    value += retained;
#elif BUSTER_CASE == 44
    [[gnu::deprecated("retained"), clang::suppress("first" value)]] int retained = 1;
    value += retained;
#elif BUSTER_CASE == 45
#define BUSTER_SUPPRESS_NAME clang::suppress
    [[BUSTER_SUPPRESS_NAME("first"[value]), BUSTER_SUPPRESS_NAME((1))]] value++;
#elif BUSTER_CASE == 46
    [[clang::suppress("first" value), gnu::unused]] label: value++;
#elif BUSTER_CASE == 47
    [[clang::suppress("first"[undeclared_index]), gnu::aligned(1, 2)]] int retained = 0;
    (void)retained;
#endif
#if BUSTER_CASE != 9 && BUSTER_CASE != 35
    return undeclared_after;
#endif
}
