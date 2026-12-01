int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void selected(struct Item item, int value)
{
    (void)__builtin_choose_expr(1, ({ print("%s", value); value = value; item.missing; }), 0);
}

void unselected(struct Item item, int value)
{
    (void)__builtin_choose_expr(0, ({ print("%s", value); value = value; item.missing; }), 0);
}

void last(struct Item item, int value)
{
    (void)__builtin_choose_expr(0, 0, ({ print("%s", value); value = value; item.missing; }));
}
