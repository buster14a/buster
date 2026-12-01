void die(void) __attribute__((noreturn));

int sequential(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                for (;;)
                {
                    case 1:
                        if (x)
                            break;
                        return 0;
                }
                if (c)
                    break;
                return 0;
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
