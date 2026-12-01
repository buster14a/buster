int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };
#define FORMAT(VALUE) print("%s", (VALUE))

void macros(struct Item item, int value)
{
    (void)sizeof(({ FORMAT(value); item.missing; }));
}
