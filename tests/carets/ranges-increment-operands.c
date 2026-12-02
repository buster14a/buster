// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int Vector __attribute__((vector_size(16)));
typedef int ExtVector __attribute__((ext_vector_type(4)));

struct Record { Vector vector; };

#ifndef VALID_UPDATES_ONLY
#define INCREMENT(x) ((x)++)
#define DECREMENT --value
#define VALUE value

int scalar_result(void);

void rejected_updates(Vector value, ExtVector values[2], struct Record *record)
{
    value++;
    --value;
    (values[1])--;
    ++((record->vector));
    (record->vector++);
    (++record->vector);
    (record
        ->vector)--;
    ++(record
        ->vector);
    INCREMENT(value);
    DECREMENT;
    VALUE--;
    (*record)++;
    scalar_result()++;
}
#endif

void accepted_updates(Vector value, int scalar, int *pointer)
{
    value[0]++;
    --scalar;
    pointer++;
}
