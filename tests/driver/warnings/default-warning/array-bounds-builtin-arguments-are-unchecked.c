// -Warray-bounds of a constant subscript in a builtin's argument (#4346). Clang type-checks these builtins itself, so
// CheckArrayAccess never reaches their arguments: nothing warns, though the arguments read a[5] or take its address.
// A prototyped builtin, an operator above the subscript and a comma's operand are checked as usual, in the other file.
int a[4];
float f4[4];
double d4[4];
unsigned u[4];
int r;
void* vp[4];
_Atomic int x;
int constant_p_element(void) { return __builtin_constant_p(a[5]); }
int constant_p_negative(void) { return __builtin_constant_p(a[-1]); }
int constant_p_in_bounds_end(void) { return __builtin_constant_p(a[4]); }
int constant_p_parens(void) { return __builtin_constant_p((a[5])); }
int constant_p_address(void) { return __builtin_constant_p(&a[5]); }
int constant_p_deref_address(void) { return __builtin_constant_p(*&a[5]); }
int constant_p_ternary_arm(void) { return __builtin_constant_p(1 ? a[5] : 0); }
int constant_p_ternary_address(void) { return __builtin_constant_p(1 ? &a[5] : &a[0]); }
int constant_p_cast(void) { return __builtin_constant_p((int)a[5]); }
int constant_p_nested_in_constant_p(void) { return __builtin_constant_p(__builtin_constant_p(a[5])); }
int constant_p_reversed(void) { return __builtin_constant_p(4[a]); }
int constant_p_sizeof(void) { return __builtin_constant_p(sizeof(a[5])); }
int classify(void) { return __builtin_classify_type(a[5]); }
int classify_address(void) { return __builtin_classify_type(&a[5]); }
int isnan_element(void) { return __builtin_isnan(f4[5]); }
int isinf_element(void) { return __builtin_isinf(d4[5]); }
int isnormal_element(void) { return __builtin_isnormal(f4[5]); }
int signbit_element(void) { return __builtin_signbit(d4[5]); }
int fpclassify_element(void) { return __builtin_fpclassify(0, 1, 2, 3, 4, d4[5]); }
int isgreater_element(void) { return __builtin_isgreater(1.0, d4[5]); }
int isunordered_element(void) { return __builtin_isunordered(d4[5], 1.0); }
int add_overflow_element(void) { return __builtin_add_overflow(a[5], 1, &r); }
int add_overflow_result(void) { return __builtin_add_overflow(1, 1, &a[5]); }
int sub_overflow_element(void) { return __builtin_sub_overflow(a[5], 1, &r); }
int mul_overflow_element(void) { return __builtin_mul_overflow(1, a[5], &r); }
unsigned popcountg_element(void) { return __builtin_popcountg(u[5]); }
unsigned clzg_element(void) { return __builtin_clzg(u[5]); }
unsigned ctzg_element(void) { return __builtin_ctzg(u[5]); }
int bit_cast_element(void) { return __builtin_bit_cast(int, a[5]); }
void* assume_aligned_element(void) { return __builtin_assume_aligned(vp[5], 8); }
int atomic_load_address(void) { return __atomic_load_n(&a[5], 0); }
void atomic_store_element(void) { __atomic_store_n(&r, a[5], 0); }
int atomic_exchange_element(void) { return __atomic_exchange_n(&r, a[5], 0); }
int atomic_fetch_and_element(void) { return __atomic_fetch_and(&r, a[5], 0); }
int c11_atomic_fetch_add_element(void) { return __c11_atomic_fetch_add(&x, a[5], 0); }
int sync_fetch_add_address(void) { return __sync_fetch_and_add(&a[5], 1); }
int sync_compare_element(void) { return __sync_bool_compare_and_swap(&r, a[5], 1); }
int sync_val_compare_element(void) { return __sync_val_compare_and_swap(&r, 0, a[5]); }
int ternary_condition_builtin(void) { return __atomic_load_n(a[5] ? &r : &r, 0); }
int in_static_initializer = __builtin_constant_p(a[5]);
int sizeof_builtin_argument(void) { return sizeof(__builtin_constant_p(a[5])); }
