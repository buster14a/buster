int value;

int unknown_attribute(void)
{
    [[mystery]] return vallue;
}

int nomerge_attribute(void)
{
    [[clang::nomerge]] return vallue;
}

int invalid_attribute(void)
{
    [[deprecated("old")]] return vallue;
}
