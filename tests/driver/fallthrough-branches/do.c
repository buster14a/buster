void die(void) __attribute__((noreturn));

int do_loop(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                do
                {
                    case 1:
                        if (x)
                            break;
                        return 0;
                } while (1);
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
