int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void suppression(struct Item item, int value)
{
    (void)__builtin_choose_expr(1, 0, ({
        print("%s", value);
        value = value;
        value / 0;
        value << 99;
        item.missing;
    }));
}
