// A designator after a braced string literal that fills a char array is an excess element (#4365): clang warns with
// -Wexcess-initializers, skips the designated value and keeps the string's bytes, for globals, locals and nested lists.
char g[8] = { "abcdef", [2] = 81 };
char g2[8] = { "ab", [1] = 81, 82 };
struct S { char s[8]; } gs = { { "abcdef", [2] = 81 } };
int tested(int n)
{
    char l[8] = { "abcdef", [2] = 81 };
    char m[8] = { "ab", [1] = 81, 82 };
    unsigned r = 0;
    for (int i = 0; i < 8; i += 1)
    {
        r = r * 131u + (unsigned char)g[i] + 3u * (unsigned char)gs.s[i] + 5u * (unsigned char)g2[i] + 7u * (unsigned char)l[i] + 11u * (unsigned char)m[i];
    }
    return (int)(r ^ (unsigned)n);
}
