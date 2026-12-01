int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void bindings(struct Item item, int value)
{
    (void)__builtin_choose_expr(1, 0, ({
        typedef int Local;
        Local copy = value;
        print("%s", copy);
        copy = copy;
        item.missing;
    }));
}
