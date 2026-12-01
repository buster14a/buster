int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void query_around_choice(struct Item item, int value)
{
    (void)sizeof(__builtin_choose_expr(1, ({ print("%s", value); value = value; item.missing; }), 0));
}

void query_inside_choice(struct Item item, int value)
{
    (void)__builtin_choose_expr(0, 0, sizeof(({ print("%s", value); value = value; item.missing; })));
}
