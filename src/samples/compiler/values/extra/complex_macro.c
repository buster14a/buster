#ifdef __STDC_NO_COMPLEX__
#error __STDC_NO_COMPLEX__ must stay undefined
#endif
#include <complex.h>
double complex complex_header_value(double complex z) { return z * I + conj(z); }
