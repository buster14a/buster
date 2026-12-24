// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What always_inline bodies with branches and loops are for (#6090): one sort for elements of any size, which gets the size and the
// comparison as arguments, as RAD's radsort does. Inlined with both known, it is a sort for one type. A compiler that keeps calls
// through the pointer or tests the size for each copy runs several times as long.
//
//   inline_sort u64|rec24 ROUNDS
//
// sorts 20,000 elements ROUNDS times and prints a checksum that depends on their order. docs/commands/wavefront-inlining.md has the
// commands that time it.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AI static inline __attribute__((always_inline))
#define COUNT 20000u
#define FEW 12u

// As RAD does, the copies and the comparisons use any object, and the bytes on the stack, through a pointer to another type.
#define ANY __attribute__((may_alias))
typedef struct { char c[16]; } ANY Bytes16;
typedef struct { char c[8]; } ANY Bytes8;
typedef struct { char c[4]; } ANY Bytes4;
typedef int Before(const void*, const void*);

AI void copy(void* to, const void* from, size_t size)
{
    char* t = to;
    const char* f = from;
    while (size >= 16u) { *(Bytes16*)t = *(const Bytes16*)f; t += 16; f += 16; size -= 16u; }
    if (size >= 8u) { *(Bytes8*)t = *(const Bytes8*)f; t += 8; f += 8; size -= 8u; }
    if (size >= 4u) { *(Bytes4*)t = *(const Bytes4*)f; t += 4; f += 4; size -= 4u; }
    while (size != 0u) { *t++ = *f++; size -= 1u; }
}

AI void swap(void* a, void* b, size_t size)
{
    _Alignas(16) char t[64];
    copy(t, a, size);
    copy(a, b, size);
    copy(b, t, size);
}

AI void insert(char* first, char* end, size_t size, Before* before)
{
    _Alignas(16) char t[64];
    for (char* p = first == end ? end : first + size; p < end; p += size)
    {
        if (before(p, p - size))
        {
            char* hole = p;
            copy(t, p, size);
            do
            {
                copy(hole, hole - size, size);
                hole -= size;
            } while (hole != first && before(t, hole - size));
            copy(hole, t, size);
        }
    }
}

AI void sort(void* base, size_t count, size_t size, Before* before)
{
    struct { char *first, *end; } ranges[64];
    size_t depth = 1u;
    ranges[0].first = base;
    ranges[0].end = (char*)base + count * size;
    while (depth != 0u)
    {
        depth -= 1u;
        char* first = ranges[depth].first;
        char* end = ranges[depth].end;
        while ((size_t)(end - first) > FEW * size)
        {
            // The median of three goes to the front, and the larger side waits.
            char* const middle = first + (size_t)(end - first) / size / 2u * size;
            char* const last = end - size;
            if (before(middle, first)) { swap(middle, first, size); }
            if (before(last, middle)) { swap(last, middle, size); if (before(middle, first)) { swap(middle, first, size); } }
            swap(first, middle, size);
            char* left = first;
            char* right = end;
            for (;;)
            {
                do { left += size; } while (left != end && before(left, first));
                do { right -= size; } while (before(first, right));
                if (left >= right) { break; }
                swap(left, right, size);
            }
            swap(first, right, size);
            const int left_waits = right - first > end - right;
            ranges[depth].first = left_waits ? first : right + size;
            ranges[depth].end = left_waits ? right : end;
            depth += 1u;
            if (left_waits) { first = right + size; } else { end = right; }
        }
        insert(first, end, size, before);
    }
}

typedef struct { uint64_t key; uint32_t second; char name[12]; } Rec24;
typedef uint64_t ANY AnyU64;
typedef Rec24 ANY AnyRec24;
AI int before_u64(const void* a, const void* b) { return *(const AnyU64*)a < *(const AnyU64*)b; }
AI int before_rec(const void* a, const void* b)
{
    const AnyRec24* const x = a;
    const AnyRec24* const y = b;
    return x->key != y->key ? x->key < y->key : x->second < y->second;
}

__attribute__((noinline)) static void sort_u64(uint64_t* v, size_t count) { sort(v, count, sizeof(*v), before_u64); }
__attribute__((noinline)) static void sort_rec(Rec24* v, size_t count) { sort(v, count, sizeof(*v), before_rec); }

static uint64_t next(uint64_t* state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

int main(int argc, char** argv)
{
    static uint64_t values[COUNT];
    static Rec24 records[COUNT];
    const int integers = argc == 3 && strcmp(argv[1], "u64") == 0;
    const int structures = argc == 3 && strcmp(argv[1], "rec24") == 0;
    const long rounds = argc == 3 ? strtol(argv[2], NULL, 10) : 0;
    uint64_t state = UINT64_C(88172645463325252);
    uint64_t sum = 0;
    int wrong = !integers && !structures;
    for (long r = 0; r < rounds && !wrong; r++)
    {
        for (size_t i = 0; i < COUNT; i++)
        {
            values[i] = integers ? next(&state) : 0u;
            if (structures) { records[i] = (Rec24){ .key = next(&state) % 5000u, .second = (uint32_t)next(&state), .name = { (char)i } }; }
        }
        if (integers) { sort_u64(values, COUNT); } else { sort_rec(records, COUNT); }
        for (size_t i = 1; i < COUNT; i++) { wrong |= integers ? values[i] < values[i - 1] : before_rec(&records[i], &records[i - 1]); }
        for (size_t i = 0; i < COUNT; i += 97) { sum = sum * 31u + (integers ? values[i] : records[i].key + records[i].second + (uint64_t)records[i].name[0]); }
    }
    printf("%016llx\n", (unsigned long long)sum);
    return wrong;
}
