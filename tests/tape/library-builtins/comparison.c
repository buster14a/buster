// __builtin_strcmp leaves (#4253): clang folds it where it reads both strings, to -1, 0 or 1, where the library's
// result is any value of its sign.
int f(const char* p)
{
    return __builtin_strcmp(p, "tape");
}
