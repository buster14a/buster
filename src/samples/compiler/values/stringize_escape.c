// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Backslashes outside of literals in the operand of # (#5917): each stays alone (C17 6.10.3.2p2), so with what follows it is an
// escape of the string. clang and gcc drop one that would take the closing quote. stringize_escape_main.c prints each
// string's bytes, and the values suite compares them with clang's.

#define S(...) #__VA_ARGS__
#define X(...) S(__VA_ARGS__)
#define B \n
#define TWO(a, b) #a "|" #b
#define PUT(s) (n = stringize_escape_put(out, n, s, sizeof s))

static int stringize_escape_put(long* out, int n, const char* s, unsigned long size)
{
    out[n] = -(long)size;
    n += 1;
    for (unsigned long i = 0; i < size; i += 1)
    {
        out[n] = s[i];
        n += 1;
    }
    return n;
}

int stringize_escape_values(long* out)
{
    int n = 0;
    PUT(S(\n));
    PUT(S(\u00e9));
    PUT(S(a\tb));
    PUT(S(\));
    PUT(S(a \ b));
    PUT(S(\\));
    PUT(S(\\\));
    PUT(S(\'a'));
    PUT(S("\\" \n));
    PUT(X(B));
    PUT(X(B B));
    PUT(S(\x41));
    PUT(S(\101));
    PUT(S(\\n));
    PUT(S(\,));
    PUT(S(\ ));
    PUT(S('\n'));
    PUT(S(\'\n'));
    PUT(S(\"x"));
    PUT(S(\\"x"));
    PUT(S(\L"x"));
    PUT(S(\ "x"));
    PUT(S(\, "\n"));
    PUT(S("a"\));
    PUT(S("a" \));
    PUT(X(\"x"\"y"));
    PUT(S(\U0001F600\n));
    PUT(TWO(\t, a\\b));
    PUT(TWO(\, \));
    return n;
}
