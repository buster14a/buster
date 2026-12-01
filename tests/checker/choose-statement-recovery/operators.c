int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void binary(struct Item item, int value)
{
    (void)__builtin_choose_expr(1, ({ print("%s", value); value = value; item.missing; }) + 1, 0);
}

void unary(struct Item item, int value)
{
    (void)__builtin_choose_expr(0, 0, -({ print("%s", value); value = value; item.missing; }));
}

void cast(struct Item item, int value)
{
    (void)__builtin_choose_expr(1, (long)({ print("%s", value); value = value; item.missing; }), 0);
}
