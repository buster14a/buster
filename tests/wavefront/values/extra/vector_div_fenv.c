#include <stdio.h>
#include <xmmintrin.h>
void vd_f2_div(const float*, const float*, float*);
void vd_d1_div(const double*, const double*, double*);
int main(void)
{
    const float fa[2] = { 10.0f, 20.0f };
    const float fb[2] = { 2.0f, 5.0f };
    const double da[1] = { 10.0 };
    const double db[1] = { 4.0 };
    float fo[2] = { 0.0f };
    double dout[1] = { 0.0 };
    const unsigned saved = _mm_getcsr();
    const unsigned armed = saved & ~0xbfu;
    _mm_setcsr(armed);
    vd_f2_div(fa, fb, fo);
    const unsigned f_flags = _mm_getcsr() & 0x3fu;
    _mm_setcsr(armed);
    vd_d1_div(da, db, dout);
    const unsigned d_flags = _mm_getcsr() & 0x3fu;
    _mm_setcsr(saved);
    printf("f2_flags=%u d1_flags=%u\n", f_flags, d_flags);
    return 0;
}
