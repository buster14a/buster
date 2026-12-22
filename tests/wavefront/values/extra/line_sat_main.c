#include <stdio.h>
int line_sat_huge_first(void);
int line_sat_huge_next(void);
int line_sat_max_first(void);
int line_sat_max_next(void);
int main(void)
{
    printf("%d %d %d %d\n", line_sat_huge_first(), line_sat_huge_next(), line_sat_max_first(), line_sat_max_next());
    return 0;
}
