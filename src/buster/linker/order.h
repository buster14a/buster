// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The order of names that doesn't depend on lanes.
#pragma once

#include <buster/base.h>
#include <buster/isa.h>

__m512i foreign_order_digits(const uint64_t* keys, uint32_t count, uint32_t shift);

__m512i foreign_order_values(const uint64_t* keys, uint32_t count, const uint32_t* values);

void foreign_order_histogram_direct(const uint64_t* keys, uint32_t count, uint32_t shift, uint32_t mask, uint32_t* out_histogram);

void foreign_order_scatter_direct(const uint64_t* input, uint64_t* output, uint32_t count, uint32_t shift, uint32_t mask, uint32_t* histogram);

uint64_t* foreign_order_sort(uint64_t* keys, uint64_t* temporary, uint32_t count, uint32_t varying);
