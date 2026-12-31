// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unguarded helper header for pragma_pack_label.c (#6809): every inclusion pushes labelled frames.
#pragma pack(push, hdr_outer, 2)
#pragma pack(push, hdr_inner, 1)
