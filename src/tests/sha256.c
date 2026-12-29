// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `sha256`: FIPS 180-4's examples in one piece and in every two, and lengths around a block's end against digests of another implementation.

#include <buster/sha256.h>
#include <tests/test.h>
#include <string.h>

typedef struct Sha256TestCase Sha256TestCase;
struct Sha256TestCase
{
    const char* text;
    const char* digest;
};

static const Sha256TestCase sha256_test_cases[] = {
    { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
    { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
    { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
};

BUSTER_TEST(sha256_examples)
{
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sha256_test_cases); i += 1)
    {
        const PerfBytes whole = perf_literal(sha256_test_cases[i].text);
        char digest[65];
        BUSTER_CHECK(perf_sha256(whole, digest) && strcmp(digest, sha256_test_cases[i].digest) == 0);
        for (size_t split = 0; split <= whole.size; split += 1)
        {
            PerfSha256 hash = perf_sha256_start();
            const bool added = perf_sha256_add(&hash, (PerfBytes){ .data = whole.data, .size = split }) &&
                               perf_sha256_add(&hash, (PerfBytes){ .data = whole.data + split, .size = whole.size - split });
            perf_sha256_finish(&hash, digest);
            BUSTER_CHECK(added && strcmp(digest, sha256_test_cases[i].digest) == 0);
        }
    }
}

typedef struct Sha256TestLength Sha256TestLength;
struct Sha256TestLength
{
    uint32_t bytes;
    const char* digest;
};

// So many bytes `a`, by Python's hashlib.
static const Sha256TestLength sha256_test_lengths[] = {
    { 1, "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb" },
    { 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
    { 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
    { 57, "f13b2d724659eb3bf47f2dd6af1accc87b81f09f59f2b75e5c0bed6589dfe8c6" },
    { 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
    { 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
    { 65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0" },
    { 119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb" },
    { 120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c" },
    { 127, "c57e9278af78fa3cab38667bef4ce29d783787a2f731d4e12200270f0c32320a" },
    { 128, "6836cf13bac400e9105071cd6af47084dfacad4e5e302c94bfed24e013afb73e" },
    { 1000, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3" },
};

BUSTER_TEST(sha256_block_ends)
{
    static unsigned char bytes[1000];
    memset(bytes, 'a', sizeof(bytes));
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sha256_test_lengths); i += 1)
    {
        char digest[65];
        BUSTER_CHECK(perf_sha256((PerfBytes){ .data = bytes, .size = sha256_test_lengths[i].bytes }, digest) && strcmp(digest, sha256_test_lengths[i].digest) == 0);
        // One byte at a time.
        PerfSha256 hash = perf_sha256_start();
        bool added = true;
        for (uint32_t at = 0; at < sha256_test_lengths[i].bytes; at += 1)
        {
            added = perf_sha256_add(&hash, (PerfBytes){ .data = bytes + at, .size = 1 }) && added;
        }
        perf_sha256_finish(&hash, digest);
        BUSTER_CHECK(added && strcmp(digest, sha256_test_lengths[i].digest) == 0);
    }
}
