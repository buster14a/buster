struct Inner
{
    int value;
    int values[2];
};

struct Outer
{
    struct Inner nested;
    int *pointer;
    unsigned bits : 4;
};

// Run by test-direct: an outer const record qualifies its members, including a nested array, but a pointer member's
// pointee stays writable. These reads, a write through that pointer and ordinary mutable member stores sum to 63.
int direct_strictness_run(void)
{
    int pointed = 5;
    struct Outer object;
    object.nested.value = 11;
    object.nested.values[0] = 13;
    object.nested.values[1] = 17;
    object.pointer = &pointed;
    object.bits = 3;
    const struct Outer *const p = &object;
    const int *values = ((void)0, p->nested.values);
    *p->pointer = 19;
    return p->nested.value + values[0] + values[1] + *p->pointer + (int)p->bits;
}
