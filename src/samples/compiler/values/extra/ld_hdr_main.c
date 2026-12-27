#include <stdio.h>
long double ldh_a(void);
long double ldh_b(void);
long double ldh_c(void);
int main(void)
{
    printf("%La %La %La\n", ldh_a(), ldh_b(), ldh_c());
    return 0;
}
