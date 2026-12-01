int print(const char *, ...) __attribute__((format(printf, 1, 2)));

void operands(int value)
{
    (void)sizeof(print("%s", value) + missing_left);
    (void)sizeof(missing_right + print("%s", value));
}
