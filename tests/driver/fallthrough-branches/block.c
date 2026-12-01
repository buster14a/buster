void die(void) __attribute__((noreturn));

int block(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                {
                    x++;
                    if (x)
                    {
                        x++;
                        break;
                    }
                    return 0;
                }
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
