int print(const char *, ...) __attribute__((format(printf, 1, 2)));
struct Item { int member; };

void bindings(struct Item item, int value)
{
    (void)sizeof(({
        typedef int Local;
        Local copy = value;
        print("%s", copy);
        copy = copy;
        item.missing;
    }));
}
