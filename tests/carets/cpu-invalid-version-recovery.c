#ifndef VALID_CPU_VERSIONS
#define UNKNOWN_PROCESSOR invented_processor
void bad_version(void) __attribute__((cpu_specific(UNKNOWN_PROCESSOR)));
void bad_dispatcher(void) __attribute__((cpu_dispatch(another_processor)));

int retained(int value) __attribute__((cpu_dispatch(unknown_dispatcher)))
{
    int suppressed_unused;
    return value;
}

int caller(void)
{
    return retained(1) + missing_value;
}

void malformed(void) __attribute__((cpu_specific(0)));
void duplicate(void) __attribute__((cpu_specific(generic, generic)));

__attribute__((cpu_specific(unknown_prefix)))
void first(void) __attribute__((cold)), second(void) __attribute__((cold));

int version(void) __attribute__((cpu_specific(generic)))
{
    return 3;
}

int version(void) __attribute__((cpu_dispatch(unknown_redeclaration)));
#endif

int selected(void) __attribute__((cpu_specific(generic)))
{
    return 2;
}

int selected(void) __attribute__((cpu_dispatch(generic)));

int call_selected(void)
{
    return selected();
}
