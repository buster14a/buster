int touched;

int valid(int value)
{
    int left = __builtin_choose_expr(1, ({ touched += 1; value + 1; }), ({ touched += 100; value + 2; }));
    int right = __builtin_choose_expr(0, ({ touched += 1000; value + 3; }), ({ touched += 7; value + 4; }));
    return left + right + touched;
}
