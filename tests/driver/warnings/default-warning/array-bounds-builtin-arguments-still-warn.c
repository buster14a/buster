// -Warray-bounds of a constant subscript that stays checked beside #4346's builtins: a prototyped builtin's argument,
// an operator or a call above the subscript, and a comma's operand (on either side) inside a self-typed builtin. The
// file's other lines, with no builtin above them, are clang's, and its diagnostics are
// compared in full.
int a[4];
float f4[4];
double d4[4];
unsigned u[4];
int r;
void* vp[4];
int m[2][4];
int g(int);
int prototyped_expect(void) { return __builtin_expect(a[5], 0); }
int prototyped_object_size(void) { return __builtin_object_size(&a[5], 0); }
unsigned prototyped_popcount(void) { return __builtin_popcount(u[5]); }
int prototyped_abs(void) { return __builtin_abs(a[5]); }
int prototyped_memcpy(void) { return __builtin_memcpy(&r, &a[5], 4) != 0; }
int constant_p_sum(void) { return __builtin_constant_p(a[5] + 1); }
int constant_p_negation(void) { return __builtin_constant_p(-a[5]); }
int constant_p_call(void) { return __builtin_constant_p(g(a[5])); }
int constant_p_increment(void) { return __builtin_constant_p(a[5]++); }
int constant_p_comma_right(void) { return __builtin_constant_p((0, a[5])); }
int constant_p_comma_left(void) { return __builtin_constant_p((a[5], 0)); }
int constant_p_ternary_comma(void) { return __builtin_constant_p(0 ? 1 : (0, a[5])); }
int isnan_comma(void) { return __builtin_isnan((0, d4[5])); }
int isnan_sum(void) { return __builtin_isnan(d4[5] + 0.5); }
int atomic_argument_sum(void) { return __atomic_load_n(&r, a[5] + 0); }
int call_argument(void) { return g(a[5]); }
int plain_subscript(void) { return a[5]; }
int plain_address_past_end_is_fine(void) { return &a[4] != 0; }
int plain_address_past_end_is_bad(void) { return &a[5] != 0; }
