// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall, noinline))
#define CONTEXT __attribute__((swift_context))
#define ERROR_RESULT __attribute__((swift_error_result))

SWIFT long update(long delta, void *context CONTEXT, void **error ERROR_RESULT, long bias);
SWIFT void untouched(void * CONTEXT, void ** ERROR_RESULT);
SWIFT long nested(void *context CONTEXT, void **error ERROR_RESULT);

#ifdef CALLER
static volatile int entries = 8;

// This caller has a fixed frame. Its direct call also exercises Tier 1's emitted-code certificate.
static __attribute__((noinline)) long call_update(long *value, void **error)
{
    return update(3, value, error, 5);
}

int main(void)
{
    int array[entries];
    array[0] = 17;
    long value = array[0];
    void *error = (void *)7L;
    if (call_update(&value, &error) != 50 || error != (void *)10L)
    {
        return 1;
    }
    __typeof__(update) *volatile probe = update;
    if (probe(-6, &value, &error, 2) != 38 || error != (void *)4L)
    {
        return 2;
    }
    untouched(&value, &error);
    if (error != (void *)4L || probe(0, &value, &error, 3) != 30 || error != (void *)4L)
    {
        return 3;
    }
    return nested(&value, &error) != 41 || error != (void *)9L;
}
#else
SWIFT long update(long delta, void *context CONTEXT, void **error ERROR_RESULT, long bias)
{
    const long old = (long)*error;
    if (delta != 0)
    {
        *error = (void *)(old + delta);
    }
    return old + *(long *)context + bias * 5 + (delta != 0 ? 1 : -6);
}

SWIFT void untouched(void * CONTEXT, void ** ERROR_RESULT)
{
}

SWIFT long nested(void *context CONTEXT, void **error ERROR_RESULT)
{
    const long result = update(5, context, error, 2);
    return result + (long)*error;
}
#endif
