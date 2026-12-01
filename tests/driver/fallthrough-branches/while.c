void die(void) __attribute__((noreturn));

int loop(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                while (1)
                {
                    case 1:
                        if (x)
                            break;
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
