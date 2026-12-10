// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4738: what clang's object has and the path's didn't: the source's STT_FILE symbol, internal symbols of DEFAULT
// visibility whatever their declarations ask, and constant pointers with addresses in .data.rel.ro (records with
// pointers were there already).

int value;
const int* const constant_pointer = &value;
const char* const constant_names[] = { "a", "b" };
static int hidden_static __attribute__((visibility("hidden"))) = 3;
static int hidden_function(void) __attribute__((visibility("hidden")));
static int hidden_function(void)
{
    return hidden_static;
}
int (*const constant_function)(void) = hidden_function;
const void* const constant_self = &constant_self;
const int* mutable_pointer = &value;

int details(void)
{
    static int* const local_constant = &value;
    return *local_constant + *constant_pointer + constant_names[0][0] + constant_function() + (constant_self != 0) + (mutable_pointer != 0);
}
