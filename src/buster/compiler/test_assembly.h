// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef BUSTER_TEST_ASSEMBLY_H
#define BUSTER_TEST_ASSEMBLY_H

#include <stdint.h>
#include <stdio.h>

// Emit [begin, end) as GNU assembler data. A null buffer denotes a zero-fill atom.
static inline void test_assembly_bytes(FILE* file, const uint8_t* bytes, uint64_t begin, uint64_t end)
{
    if (bytes == 0 && end > begin)
    {
        fprintf(file, "    .zero %llu\n", (unsigned long long)(end - begin));
    }
    for (uint64_t line = begin; bytes != 0 && line < end; line += 16)
    {
        const uint64_t line_end = end - line > 16 ? line + 16 : end;
        fprintf(file, "    .byte 0x%02x", bytes[line]);
        for (uint64_t i = line + 1; i < line_end; i += 1)
        {
            fprintf(file, ",0x%02x", bytes[i]);
        }
        fprintf(file, "\n");
    }
}

#endif
