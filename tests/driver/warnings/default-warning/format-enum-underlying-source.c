/* An enumeration's format argument has its underlying type's class (#4743): an enumeration whose values need a long is
   a long for %ld, %lu, %lx and %zu, and an int-sized one is an int for %d, as clang matches them. A long one for %d and
   an int one for %ld still warn. */
int printf(const char *, ...);
enum Long { LONG_VALUE = 0x100000000L };
enum Int { INT_VALUE = 1 };
enum UnsignedLong { UNSIGNED_LONG_VALUE = 0xffffffffffffffffUL };
void long_classes(enum Long a, enum UnsignedLong b)
{
    printf("%ld %lu %lx %zu\n", a, a, a, a);
    printf("%lu %lx %ld\n", b, b, b);
}
void int_class(enum Int a)
{
    printf("%d %u %x\n", a, a, a);
}
void mismatches(enum Long a, enum Int b)
{
    printf("%d\n", a);
    printf("%ld\n", b);
}
