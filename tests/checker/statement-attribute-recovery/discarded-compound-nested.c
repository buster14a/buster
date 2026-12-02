int nested_lexical_block(int n)
{
    return ({ { missing; n; } ; });
}

int nested_repaired_group(int n)
{
    return ({ missing; ({ absent; n; ; }); ; });
}

int nested_control(int n)
{
    return ({ if (n) missing; else { n; } n + 1; ; });
}

int nested_label(int n)
{
    return ({ label: missing; n; ; });
}

int nested_invalid_tail(int n)
{
    return ({ int local = n; local; missing; ; });
}

int nested_invalid_inner(int n)
{
    return ({ missing; ({ n; absent; }); n + 1; ; });
}
