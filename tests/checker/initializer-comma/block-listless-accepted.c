int test(void)
{
    int y[] = { 5, 6 };
    char string[] = "a";
    int compound[] = (int[2]){ 1, 2 };
    return y[1] + sizeof string + sizeof compound;
}
