// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Default in-process libFuzzer entry: the input as assembly source, through the assembler's lexer, parser, matcher,
// layout and encoder into the link representation, and from there into an ELF object in memory. Every input owns and
// releases its state; malformed assembly is normal (a diagnostic), while a crash or a sanitizer report is a failure.
// Nothing is read from or written to files, and no generated code is executed.
// BUSTER_FUZZ_ENTRY can replace this entire callback at build time.

#define BUSTER_FUZZ_MAX_BYTES (64u << 10)

int buster_fuzz_test_input(const uint8_t* data, size_t size)
{
    int result = -1;
    if (size <= BUSTER_FUZZ_MAX_BYTES && (data != 0 || size == 0))
    {
        // The index stays out of libFuzzer's callback stack, built once for every feature: an input may use any form.
        static X86MatchIndex index;
        static bool indexed;
        if (!indexed)
        {
            const X86Target everything = { .features = (UINT64_C(1) << X86_FEATURE_COUNT) - 1, .architecture = X86_ARCH_OTHER };
            indexed = x86_encoder_initialize() && x86_semantics_initialize();
            if (indexed)
            {
                x86_match_initialize(&index, &everything);
            }
        }
        Arena arena = arena_reserve(UINT64_C(1) << 32);
        // The source ends in a NUL past its bytes, as asm_read_file leaves it.
        char* bytes = indexed && arena.base != 0 ? arena_push(&arena, size + 1, 1) : 0;
        if (bytes != 0)
        {
            if (size != 0)
            {
                memcpy(bytes, data, size);
            }
            bytes[size] = 0;
            const String8 source = { .pointer = bytes, .length = size };
            AsmResult assembled = asm_assemble(source, &index, (AsmOptions){ 0 }, &arena);
            (void)asm_object(&assembled, BUSTER_S8("fuzz.s"), &arena);
            result = 0;
        }
        arena_release(&arena);
    }
    return result;
}
