struct Item { int value; };

#ifndef VALID_ONLY
int values[] = { (struct Item){1}, 2 };
enum { Count = sizeof(values) };
int later(void) { return unavailable; }

struct Item next_item(void);
int in_block(void)
{
    int local[] = { next_item(), 2 };
    enum { LocalCount = sizeof(local) };
    return missing;
}

extern int prior[4];
int prior[] = { (struct Item){1}, 2 };
_Static_assert(sizeof(prior) == 4 * sizeof(int), "prior extent");

int repaired[] = { (struct Item){1}, 2 };
extern int repaired[4];
_Static_assert(sizeof(repaired) == 4 * sizeof(int), "subsequent extent");
#endif

struct Item records[] = { (struct Item){1}, (struct Item){2} };
_Static_assert(sizeof(records) == 2 * sizeof(struct Item), "record elements");

int valid(void)
{
    struct Item local = {3};
    int numbers[] = { local.value, (1 + 2) * 3 };
    _Static_assert(sizeof(numbers) == 2 * sizeof(int), "scalar elements");
    return numbers[0];
}
