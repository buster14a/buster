#include <stdio.h>

__attribute__((constructor(150))) static void peer_ctor_150(void)
{
    puts("peer ctor 150");
}

__attribute__((constructor(200))) static void peer_ctor_200(void)
{
    puts("peer ctor 200");
}

__attribute__((constructor(101))) static void peer_ctor_101(void)
{
    puts("peer ctor 101");
}

__attribute__((constructor)) static void peer_ctor_default(void)
{
    puts("peer ctor default");
}

__attribute__((destructor(150))) static void peer_dtor_150(void)
{
    puts("peer dtor 150");
}

__attribute__((destructor(200))) static void peer_dtor_200(void)
{
    puts("peer dtor 200");
}

__attribute__((destructor)) static void peer_dtor_default(void)
{
    puts("peer dtor default");
}
