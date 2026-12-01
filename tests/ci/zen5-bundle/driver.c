// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

typedef struct BundlePair BundlePair;
struct BundlePair
{
    uint32_t first;
    uint64_t second;
};

static uint64_t bundle_sum(unsigned count, ...)
{
    va_list arguments;
    va_start(arguments, count);
    uint64_t sum = 0;
    for (unsigned index = 0; index < count; ++index)
    {
        sum += va_arg(arguments, unsigned);
    }
    va_end(arguments);
    return sum;
}

int main(void)
{
    BundlePair pair = { 7, 29 };
    uint64_t value = bundle_sum(3, pair.first, 11u, 18u);
    return value != pair.first + pair.second || offsetof(BundlePair, second) != 8 || sizeof(pair) != 16;
}
