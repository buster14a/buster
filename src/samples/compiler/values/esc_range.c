// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// In-range \x and octal escapes in narrow and u8 string literals (#5429): each is one byte of its value, up to
// "\xff" and "\377", leading zeros and all; an octal escape takes at most three digits, so "\1234" is 'S' then '4'.
// The engine refuses an escape past a byte (the values suite's refusal list); these keep clang's bytes in initializers,
// .rodata pointers, adjacent pieces, a literal with a universal character name, locals and sizeof.
// GNU's \e and \E are ESC (27) in narrow, u8 and wide string literals as in character constants (#5610).
// esc_range_main.c prints each object's bytes and each function's value.
char esc_hex[] = "\xff";
char esc_oct[] = "\377";
char esc_pair[] = "\x7f\x41";
char esc_u8[] = u8"\xff\377\x80";
char esc_zeros[] = "\x00000000ff\x0041";
char esc_octs[] = "\0\1\12\123\1234";
char esc_mix[] = "a\x41\u00e9\xff\377z";
const char* esc_ptr = "\xfe\376";
const char* esc_cat = "\x01" "\x23" u8"\377";
char esc_gnu[] = "\e[31mred\e[0m";
unsigned char esc_gnu_u8[] = u8"\e\E";
unsigned short esc_gnu_u16[] = u"\e\E";
unsigned int esc_gnu_u32[] = U"\e\E";
unsigned long esc_sizes[3] = { sizeof("\xff\377"), sizeof("\x0000ff"), sizeof("\1234") };
unsigned long esc_gnu_sizes[2] = { sizeof("\e"), sizeof("\e[31mred\e[0m") };

void esc_local(char* out)
{
    char s[] = "\xc0\300\x7e";
    for (int i = 0; i < 4; i += 1)
    {
        out[i] = s[i];
    }
}

const char* esc_ret(void)
{
    return "\x80" "\201\xff";
}

unsigned long esc_sizeof_expr(void)
{
    return sizeof("\xab\xcd" "\377");
}
