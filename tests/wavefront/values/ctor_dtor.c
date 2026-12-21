#include <stdio.h>

static int ready;
static int same_count;

__attribute__((constructor(150))) void ctor_150(void)
{
    puts("ctor 150");
}

__attribute__((constructor(101))) static void ctor_101a(void)
{
    puts("ctor 101 a");
}

__attribute__((constructor(65534))) static void ctor_65534(void)
{
    puts("ctor 65534");
}

__attribute__((constructor(65535))) static void ctor_65535(void)
{
    puts("ctor 65535");
}

__attribute__((constructor)) static void ctor_default(void)
{
    ready = 1;
    puts("ctor default");
}

__attribute__((constructor(101))) static void ctor_101b(void)
{
    puts("ctor 101 b");
}

__attribute__((constructor(0))) static void ctor_0(void)
{
    puts("ctor 0");
}

__attribute__((constructor(200))) void ctor_declared(void);

__attribute__((constructor(120))) void ctor_declared(void)
{
    puts("ctor declared 120");
}

__attribute__((constructor)) static inline void ctor_inline(void)
{
    puts("ctor inline");
}

__attribute__((constructor)) void ctor_and_dtor(void);

__attribute__((destructor(200))) static void dtor_200(void)
{
    puts("dtor 200");
}

__attribute__((destructor(65534))) static void dtor_65534(void)
{
    puts("dtor 65534");
}

__attribute__((destructor(65535))) static void dtor_65535(void)
{
    puts("dtor 65535");
}

__attribute__((destructor)) static void dtor_default(void)
{
    puts("dtor default");
}

__attribute__((destructor(101))) static void dtor_101(void)
{
    puts("dtor 101");
}

__attribute__((destructor)) void ctor_and_dtor(void)
{
    same_count += 1;
    printf("same %d\n", same_count);
}

int ctor_ready(void)
{
    return ready;
}
