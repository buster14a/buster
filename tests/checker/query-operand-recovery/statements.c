int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void direct(struct Item item, int value)
{
    (void)sizeof(({ print("%s", value); value = value; item.missing; }));
}

void binary(struct Item item, int value)
{
    (void)sizeof(({ print("%s", value); value = value; item.missing; }) + 1);
}

void unary(struct Item item, int value)
{
    (void)sizeof(-({ print("%s", value); value = value; item.missing; }));
}

void cast(struct Item item, int value)
{
    (void)sizeof((long)({ print("%s", value); value = value; item.missing; }));
}
