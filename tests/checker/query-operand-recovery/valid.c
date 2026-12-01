int touched;

int valid(int value)
{
    int size = sizeof(({ touched += 1; value += 1; value; }));
    int selected = __builtin_choose_expr(1, value + 1, ({ touched += 7; value; }));
    return size + selected + touched;
}
