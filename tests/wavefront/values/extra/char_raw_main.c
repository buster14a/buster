#include <stdio.h>
int cr_raw(int);
int cr_raw_case(int);
unsigned cr_raw_pp(void);
extern const long cr_raw_long[3];
extern const int cr_raw_int[2];
extern const signed char cr_raw_schar;
int main(void)
{
    for (int i = 0; i < 6; i += 1)
    {
        printf("raw %d %d\n", i, cr_raw(i));
    }
    printf("case %d %d %d %d\n", cr_raw_case(-23), cr_raw_case(233), cr_raw_case(-128), cr_raw_case(128));
    printf("long %ld %ld %ld int %d %d schar %d pp 0x%x\n", cr_raw_long[0], cr_raw_long[1], cr_raw_long[2], cr_raw_int[0], cr_raw_int[1], cr_raw_schar, cr_raw_pp());
    return 0;
}
