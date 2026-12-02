void die(void) __attribute__((noreturn));

int pruned(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    if (0)
                        break;
                    if (1)
                        return 1;
                    else
                        break;
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}

int stopped(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                {
                    die();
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

int inner_owner(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    while (1)
                    {
                        if (x)
                            break;
                        return 0;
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

int outer_owner(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            {
                case 1:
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

int condition_stops(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    if ((die(), x))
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

int expression_stops(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    return (die(), ({ if (x) break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}

int expression_pruned(int x, int c)
{
    switch (x)
    {
        case 0:
            die();
            switch (c)
            {
                case 1:
                    return 0 && ({ break; 0; });
                case 2:
                    return 0 ? ({ break; 0; }) : 0;
                case 3:
                    return sizeof(({ break; 0; }));
            }
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
