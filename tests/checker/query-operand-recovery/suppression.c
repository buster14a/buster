int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void suppression(struct Item item, int value)
{
    (void)sizeof(value / 0 + missing_division);
    (void)sizeof((1, 2) + missing_comma);
    (void)sizeof((value << 99) + missing_shift);
    (void)sizeof(({
        print("%s", value);
        value = value;
        value / 0;
        value << 99;
        item.missing;
    }));
}
