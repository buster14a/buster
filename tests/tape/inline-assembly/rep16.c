// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// 16-bit string and port I/O instructions with REP prefixes (#4641): GNU as and Buster's encoder emit 66 before F3,
// while clang emits F3 before 66, so the tape path's -S must emit them as commented .byte directives to match -c.
void tape_rep16_insw(unsigned short port, void* addr, unsigned long count)
{
    __asm__ __volatile__("rep; insw" : "+D"(addr), "+c"(count) : "d"(port) : "memory");
}

void tape_rep16_outsw(unsigned short port, const void* addr, unsigned long count)
{
    __asm__ __volatile__("rep; outsw" : "+S"(addr), "+c"(count) : "d"(port) : "memory");
}

void tape_rep16_movsw(void* dst, const void* src, unsigned long count)
{
    __asm__ __volatile__("rep; movsw" : "+D"(dst), "+S"(src), "+c"(count) : : "memory");
}

void tape_rep16_stosw(void* dst, unsigned short val, unsigned long count)
{
    __asm__ __volatile__("rep; stosw" : "+D"(dst), "+c"(count) : "a"(val) : "memory");
}
