int fallback __attribute__((deprecated("use the next\nfunction")));
_Static_assert(1, "first " "\nsecond");
struct tag
{
    _Static_assert(1, "member");
    char member;
};

const char evaluated[] = "\x61\141\e";
int function(void)
{
    _Static_assert(sizeof(evaluated) == 4, "evaluated bytes");
    return evaluated[0];
}
