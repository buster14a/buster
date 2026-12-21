int f(unsigned int x)
{
    switch (x)
    {
    case 0xffffffffu:
        return 10;
    case -1:
        return 20;
    }
    return 0;
}
