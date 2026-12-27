#define STR_IMAG(x) #x
#define WRAP_STR_IMAG(x) STR_IMAG(x)
#define IGNORE_IMAG(x) 0
#define IMAG_VALUE 1i
const char *complex_str_a = STR_IMAG(1i);
const char *complex_str_b = STR_IMAG(1.0iF);
const char *complex_str_c = STR_IMAG(1e+5i);
const char *complex_str_d = STR_IMAG(0x1.0p0i);
const char *complex_str_e = WRAP_STR_IMAG(IMAG_VALUE);
const char *complex_str_float = STR_IMAG(1.0f);
const char *complex_str_float_space = STR_IMAG(1.0 f);
const char *complex_str_real = STR_IMAG(__real__);
const char *complex_str_imag = STR_IMAG(__imag__);
const char *complex_str_real_short = STR_IMAG(__real);
const char *complex_str_imag_short = STR_IMAG(__imag);
const char *complex_str_kw = STR_IMAG(__complex__);
const char *complex_str_kw_short = STR_IMAG(__complex);
#define COMPLEX_REAL __real__
#define COMPLEX_IMAG __imag__
#define COMPLEX_KW __complex__
#define COMPLEX_KW_SHORT __complex
double complex_macro_real(double _Complex z);
double complex_macro_real(double _Complex z) { return COMPLEX_REAL z + COMPLEX_IMAG z; }
__complex__ double complex_macro_kw(COMPLEX_KW double z);
__complex__ double complex_macro_kw(COMPLEX_KW double z) { return z; }
_Static_assert(sizeof(__complex__ double) == 16, "GNU __complex__ double");
_Static_assert(sizeof(COMPLEX_KW_SHORT double) == 16, "GNU __complex double");
int complex_unused_arg = IGNORE_IMAG(1i);
#define i
double complex_float_space = 1.0 i;
#undef i
