#include <stdio.h>

int ctor_ready(void);

int main(void)
{
    printf("main ready=%d\n", ctor_ready());
    return 0;
}
