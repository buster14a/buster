// Strings that a macro of this header gives a prefix, or takes as an operand of #. A recording keeps their text for the later units.
#ifndef WIDE_H
#define WIDE_H
#define WIDE1(x) L##x
#define WIDE(x) WIDE1(x)
#define UTF8(x) u8##x
#define UTF16(x) u##x
#define UTF32(x) U##x
#define SPELL1(x) #x
#define SPELL(x) SPELL1(x)
#define NAMED(name) __asm__("" #name)
static inline unsigned long wide_size(void) { return sizeof(WIDE("abc")); }
static inline int wide_second(void) { return WIDE("abc")[1]; }
static inline unsigned long mixed_size(void) { return sizeof("x" WIDE("abc")); }
static inline unsigned long utf8_size(void) { return sizeof(UTF8("abc")); }
static inline unsigned long utf16_size(void) { return sizeof(UTF16("abc")); }
static inline unsigned long utf32_size(void) { return sizeof(UTF32("abc")); }
static inline const char* wide_spelled(void) { return SPELL(WIDE("abc")); }
static inline int narrow_char(void) { return SPELL(L)[0] + "L" "abc"[1]; }
extern int wide_named(int) NAMED(wide_other_name);
_Static_assert(sizeof(WIDE("abc")) == 4 * sizeof(int) && sizeof(UTF16("abc")) == 8 && sizeof(UTF8("abc")) == 4, "the prefix makes the type");
#endif
