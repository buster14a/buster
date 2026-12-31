// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of dynamic_image.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <elf.h>

typedef struct DynamicTestImage DynamicTestImage;
struct DynamicTestImage
{
    String8 file;
    const Elf64_Ehdr* header;
    const Elf64_Phdr* program_headers;
    const Elf64_Shdr* section_headers;
    const char* names;
    bool valid;
};

DynamicTestImage dynamic_test_image_of(String8 file, uint16_t type);

DynamicTestImage dynamic_test_image(String8 file);

const Elf64_Shdr* dynamic_test_section(const DynamicTestImage* image, const char* name);

const uint8_t* dynamic_test_bytes(const DynamicTestImage* image, const Elf64_Shdr* section);
const Elf64_Phdr* dynamic_test_segment(const DynamicTestImage* image, uint32_t type);

bool dynamic_test_tag(const DynamicTestImage* image, int64_t tag, uint64_t* value);

uint32_t dynamic_test_needed(const DynamicTestImage* image, const char** names, uint32_t capacity);

bool dynamic_test_version_needs(const DynamicTestImage* image, char* text, uint64_t capacity);

uint64_t dynamic_test_count_relocations(const DynamicTestImage* image, uint32_t type);
