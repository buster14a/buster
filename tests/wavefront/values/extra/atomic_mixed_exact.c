#include <stdio.h>
void ar_mixed_exact(long out[4]);
int main(void)
{
    long v[4] = { 0, 0, 0, 0 };
    ar_mixed_exact(v);
    printf("%ld %ld %ld %ld\n", v[0], v[1], v[2], v[3]);
    return 0;
}
