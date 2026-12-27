// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// T3.1 (#4969) recognizer fixture: wf_opt_b1_test --file src/samples/compiler/opt/t3/scans.c --t3-expect checks that
// every natural loop below gets the verdict and predicate form its `t3:` line names (function, loop ordinal, verdict,
// form; `-` where the loop is no scan), and that no loop lacks a line.
#include <stddef.h>

extern const unsigned char class_table[256];
extern int consume(int c);

// t3: find_u8 0 scan eq
size_t find_u8(const unsigned char* p, size_t n, unsigned char c)
{
    size_t i = 0;
    while (i < n && p[i] != c)
    {
        i += 1;
    }
    return i;
}

// t3: string_length 0 scan eq
size_t string_length(const char* s)
{
    size_t n = 0;
    while (s[n])
    {
        n++;
    }
    return n;
}

// t3: skip_blanks 0 scan eq_set
const char* skip_blanks(const char* s)
{
    while (*s == ' ' || *s == '\t')
    {
        s++;
    }
    return s;
}

// t3: find_i32 0 scan eq
int find_i32(const int* a, int n, int v)
{
    int i;
    for (i = 0; i < n; i++)
    {
        if (a[i] == v)
        {
            break;
        }
    }
    return i;
}

// t3: line_end 0 scan eq
const unsigned char* line_end(const unsigned char* p, const unsigned char* e)
{
    while (p < e && *p != '\n')
    {
        p++;
    }
    return p;
}

// t3: class_run 0 scan table
const unsigned char* class_run(const unsigned char* s)
{
    while (class_table[*s] & 1)
    {
        s++;
    }
    return s;
}

// t3: digits_run 0 scan range
const char* digits_run(const char* s)
{
    while (*s >= '0' && *s <= '9')
    {
        s++;
    }
    return s;
}

// t3: u16_length 0 scan eq
size_t u16_length(const unsigned short* s)
{
    size_t n = 0;
    while (s[n] != 0)
    {
        ++n;
    }
    return n;
}

// t3: digit_count 0 scan range
int digit_count(const char* z)
{
    int d = 0;
    while (z[0] >= '0' && z[0] <= '9')
    {
        z++;
        d++;
    }
    return d;
}

// t3: early_return 0 scan eq
int early_return(const char* s, int n)
{
    for (int i = 0; i < n; i++)
    {
        if (s[i] == 'x')
        {
            return i;
        }
    }
    return -1;
}

// t3: carried_result 0 phi -
int carried_result(const char* s, int n)
{
    int result = -1;
    for (int i = 0; i < n && result < 0; i++)
    {
        if (s[i] == 'x')
        {
            result = i;
        }
    }
    return result;
}

// t3: sum 0 phi -
int sum(const int* a, int n)
{
    int s = 0;
    for (int i = 0; i < n; i++)
    {
        s += a[i];
    }
    return s;
}

// t3: copy_string 0 effect -
void copy_string(char* d, const char* s)
{
    while ((*d++ = *s++))
    {
    }
}

// t3: volatile_scan 0 effect -
size_t volatile_scan(const volatile char* s)
{
    size_t n = 0;
    while (s[n] != 0)
    {
        n++;
    }
    return n;
}

// t3: calling_scan 0 call -
size_t calling_scan(const char* s)
{
    size_t n = 0;
    while (consume(s[n]))
    {
        n++;
    }
    return n;
}

// t3: backward 0 stream -
const char* backward(const char* s, const char* begin)
{
    while (s > begin && s[-1] == ' ')
    {
        s--;
    }
    return s;
}

// t3: two_streams 0 stream -
size_t two_streams(const char* a, const char* b, size_t n)
{
    size_t i = 0;
    while (i < n && a[i] == b[i])
    {
        i++;
    }
    return i;
}

// t3: strided 0 elem -
size_t strided(const char* s)
{
    size_t i = 0;
    while (s[i] != 0)
    {
        i += 2;
    }
    return i;
}

// t3: counted 0 counted -
int counted(int n)
{
    int i = 0;
    while (i < n)
    {
        i++;
    }
    return i;
}

// t3: live_element 0 live_out -
int live_element(const char* s)
{
    int i = 0;
    for (;;)
    {
        const int e = s[i];
        if (e == ':' || e == 0)
        {
            return e + i;
        }
        i++;
    }
}
