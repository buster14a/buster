// A designator after a braced string that fills a char array is an excess element (#4365): clang warns, skips the
// designated value and keeps the string, globally, in a local, and in a nested list; a shorter string's designator too.
char g[8] = { "abcdef", [2] = 81 };
char g2[8] = { "ab", [1] = 81 };
struct S { char s[8]; } gs = { { "abcdef", [2] = 81 } };
int f(void)
{
    char l[8] = { "abcdef", [2] = 81 };
    char m[8] = { "ab", [1] = 81, 82 };
    return l[2] + m[1];
}
