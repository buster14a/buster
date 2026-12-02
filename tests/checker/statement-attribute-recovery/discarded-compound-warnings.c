int return_void_compound(int n)
{
    return ({ missing; n; ; });
}

int return_scoped_compound(int n)
{
    return ({ missing; int local = 3; n + local; ; });
}

int return_discarded_middle(int n)
{
    return ({ n; missing; n + 1; ; });
}

int return_nested_block(int n)
{
    return ({ missing; { n; } });
}

int initialize_from_void(int n)
{
    int value = ({ missing; n; ; });
    return value;
}

int condition_from_void(int n)
{
    if (({ missing; n; ; }))
    {
        return 1;
    }
    return 0;
}
