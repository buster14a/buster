#include "wide.h"
unsigned long wide_sizes_1(void) { return wide_size() + 100 * mixed_size() + 10000 * utf8_size() + 1000000 * utf16_size() + 100000000 * utf32_size(); }
int wide_values_1(void) { return wide_second() + narrow_char() + wide_named(1); }
const char* wide_text_1(void) { return wide_spelled(); }
