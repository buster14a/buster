void sized(int *const __attribute__((pass_object_size(0))) argument);
void enabled(int argument) __attribute__((enable_if(argument != 0, "argument")));
int result(void) __attribute__((warn_unused_result));
void pair(int, void (*)(int *));

void comma_value(int n)
{
    (n, sized);
}

void comma_group(int n)
{
    (n, (sized));
}

void comma_chain(int n)
{
    (n, n + 1, sized);
}

void comma_nested(int n)
{
    (n, (n + 1, sized));
}

void comma_left_address(int n)
{
    (sized, n);
}

void comma_explicit_address(int n)
{
    (void)(n, &sized);
}

void comma_argument(int n)
{
    pair(n, sized);
}

void comma_enabled(int n)
{
    (n, enabled);
}

void comma_comparison(int n)
{
    (n == 0, sized);
}

void comma_result(void)
{
    (result(), sized);
}

void comma_condition(int n)
{
    if ((n, sized))
    {
        return;
    }
}

void comma_increment(int n)
{
    for (; n; (n, sized))
    {
        break;
    }
}

void comma_initializer(int n)
{
    void (*pointer)(int *) = (n, sized);
    (void)pointer;
}
