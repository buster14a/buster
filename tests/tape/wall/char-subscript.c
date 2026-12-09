// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wchar-subscripts (#4250): a subscript of plain char's type.
int char_subscript(const int* t, char c) { return t[c]; }
