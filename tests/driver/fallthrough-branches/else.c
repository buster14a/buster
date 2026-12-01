void die(void) __attribute__((noreturn));

int otherwise(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    if (x)
                        return 1;
                    else
                    {
                        break;
                    }
                    return 0;
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
