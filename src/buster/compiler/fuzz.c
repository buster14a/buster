// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Default in-process libFuzzer entry: the input as an ELF file through the import's bounded header reader, as a
// relocatable object and as a shared library, which is where link-foreign first reads a file it doesn't control.
// A malformed file is normal (an ImportResult), while a crash or a sanitizer report is a failure. Nothing is read from
// or written to files, and nothing is allocated. (Until #5383 deleted the assembler, the default entry assembled its
// input.) BUSTER_FUZZ_ENTRY can replace this entire callback at build time.

#define BUSTER_FUZZ_MAX_BYTES (64u << 10)

int buster_fuzz_test_input(const uint8_t* data, size_t size)
{
    int result = -1;
    if (size <= BUSTER_FUZZ_MAX_BYTES && (data != 0 || size == 0))
    {
        ImportElf elf = { 0 };
        const String8 bytes = { .pointer = (char*)data, .length = size };
        (void)import_elf(&elf, bytes, ET_REL, NULL);
        (void)import_elf(&elf, bytes, ET_DYN, NULL);
        result = 0;
    }
    return result;
}
