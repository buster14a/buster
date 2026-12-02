int fewer(int);
int extra(int);
int printf(const char *, ...);

int independent_call(void)
{
    __typeof__(fewer()) invalid;
    int value = invalid + extra(1, 2, 3);
    return unknown + value;
}

int retained_initializer(void)
{
    __typeof__((fewer)()) invalid = extra(1, 2), discarded;
    return invalid + discarded;
}

int linkage_initializer(void)
{
    extern __typeof__(fewer()) invalid_extern = extra(1, 2);
    return invalid_extern;
}

#ifdef ARITY_WARNING_CONTROL
int independent_warning(void)
{
    __typeof__(fewer()) invalid;
    return invalid + printf("%d", 1.5);
}
#endif

int file_scope(void);
__typeof__(fewer()) invalid_at_file_scope;

int file_scope(void)
{
    return extra(1, 2) + invalid_at_file_scope;
}

int valid_control(void)
{
    __typeof__(fewer(1)) valid = 2;
    return valid + extra(1);
}
