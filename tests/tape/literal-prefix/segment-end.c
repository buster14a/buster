// A wide literal whose prefix ends a front segment (#4677): the 112 empty statements put the 128th token's 64-byte
// block's end right after the `L`, where a lexer call stops on its budget, so the next call began at the quote with an
// empty sink and took the prefix back from it (a crash). run(5) is 103, clang 23.1's at -O0 and at -O2 with -fwrapv.
long run(long x)
{;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;const int *p = (const int*)L"abc"; return p[1] + x; }
