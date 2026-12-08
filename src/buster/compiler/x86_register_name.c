// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// x86-64's register names as clang reads them in inline assembly, the checker's (c_check_input.c) and the tape path's
// (c_tape_asm.c, #4332). Included by both.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Whether `text` is a register's name clang's x86-64 target knows (TargetInfo::isValidGCCRegisterName, #1846): past one
// '%' or '#', a name of GCCRegNames or AddlRegNames (but none of sil, dil, spl and bpl, or the segment registers), or
// an index into GCCRegNames' 181 names, as getAsInteger reads it (0x, 0b and 0 prefixes).
static bool x86_register_name_valid(const char* text, uint64_t length)
{
    static const char* const names[] = {
        "ax", "dx", "cx", "bx", "si", "di", "bp", "sp", "st", "argp", "flags", "fpcr", "fpsr", "dirflag", "frame",
        "al", "ah", "eax", "rax", "bl", "bh", "ebx", "rbx", "cl", "ch", "ecx", "rcx", "dl", "dh", "edx", "rdx",
        "esi", "rsi", "edi", "rdi", "esp", "rsp", "ebp", "rbp", "cr0", "cr2", "cr3", "cr4", "cr8",
        "dr0", "dr1", "dr2", "dr3", "dr6", "dr7",
    };
    if (length != 0 && (text[0] == '%' || text[0] == '#'))
    {
        text += 1;
        length -= 1;
    }
    bool valid = false;
    for (uint32_t i = 0; !valid && i < (sizeof(names) / sizeof(names[0])); i += 1)
    {
        valid = length == strlen(names[i]) && memcmp(text, names[i], length) == 0;
    }
    valid |= length == 5 && memcmp(text, "st(", 3) == 0 && text[3] >= '1' && text[3] <= '7' && text[4] == ')';
    // A prefix and a number of no leading zero up to its limit: r8 to r31 (with a d, w or b suffix), xmm, ymm and zmm 0 to
    // 31, mm, k and tmm 0 to 7, and bnd 0 to 3.
    static const struct
    {
        const char* prefix;
        uint32_t minimum;
        uint32_t limit;
        bool suffix;
    } numbered[] = {
        { "r", 8, 31, true }, { "xmm", 0, 31, false }, { "ymm", 0, 31, false }, { "zmm", 0, 31, false },
        { "mm", 0, 7, false }, { "k", 0, 7, false }, { "tmm", 0, 7, false }, { "bnd", 0, 3, false },
    };
    for (uint32_t p = 0; !valid && p < (sizeof(numbered) / sizeof(numbered[0])); p += 1)
    {
        const uint64_t prefix = strlen(numbered[p].prefix);
        uint64_t end = length;
        if (numbered[p].suffix && end > prefix + 1 && (text[end - 1] == 'd' || text[end - 1] == 'w' || text[end - 1] == 'b'))
        {
            end -= 1;
        }
        bool digits = end > prefix && end - prefix <= 2 && memcmp(text, numbered[p].prefix, prefix) == 0 && (end - prefix == 1 || text[prefix] != '0');
        uint32_t number = 0;
        for (uint64_t at = prefix; digits && at < end; at += 1)
        {
            digits = text[at] >= '0' && text[at] <= '9';
            number = number * 10 + (uint32_t)(text[at] - '0');
        }
        valid = digits && number >= numbered[p].minimum && number <= numbered[p].limit;
    }
    // An index, in getAsInteger's radix: 0x hexadecimal, 0b binary, 0 octal, else decimal.
    if (!valid && length != 0 && text[0] >= '0' && text[0] <= '9')
    {
        const bool prefixed = length > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X' || text[1] == 'b' || text[1] == 'B');
        const uint32_t radix = prefixed ? (text[1] == 'x' || text[1] == 'X' ? 16 : 2) : text[0] == '0' && length > 1 ? 8 : 10;
        uint64_t number = 0;
        bool digits = true;
        for (uint64_t at = prefixed ? 2 : 0; digits && at < length; at += 1)
        {
            const char c = text[at];
            const uint32_t digit = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10) : c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10) : 99;
            digits = digit < radix && number <= 181;
            number = number * radix + digit;
        }
        valid = digits && number <= 180;
    }
    return valid;
}
