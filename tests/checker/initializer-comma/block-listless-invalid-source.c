void rejected(void)
{
    goto nowhere;
}

int test(void)
{
    int y[] = missing_expression;
    return 1 / 0;
}
