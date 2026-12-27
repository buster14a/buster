// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A return in a statement expression leaves the function wherever it stands (#6035). As the last thing before the value,
// `({ if (r < 0) return r; r; })`, it was compiled without its jump, as the last statement of a function's body is, and
// the value and the expression around it were computed over the returned one. The functions here return every kind of type
// from under every kind of statement, at the end of the block and of nested ones, past a variable with a cleanup, from a
// frame realigned for its variables, and from main, which is here for its implicit `return 0`. stmt_expr_return_main.c
// prints the results and checks the callee-saved registers. stmt_expr_live.c has the returns with values live around them.

typedef struct
{
    int a;
    int b;
} P;
typedef struct
{
    long a[4];
} B;

extern int sr_trace;
void sr_note(int* x);
int sr_run(int (*function)(int, char**));

#define TRY(e) \
    ({ \
        int r_ = (e); \
        if (r_ < 0) \
            return r_; \
        r_; \
    })

int sr_try(int x)
{
    int v = TRY(x);
    return v + 100;
}

int sr_try_nested(int x)
{
    return TRY(TRY(x) + TRY(x - 2) - 4) + 1000;
}

int sr_statement(int x)
{
    TRY(x);
    ({ if (x == 3) return 33; });
    (void)({ if (x == 4) return 44; x; });
    return 55;
}

int sr_always(int x)
{
    int v = ({ return x + 1; 3; });
    return v + 100;
}

int sr_kinds(int x)
{
    int v = 0;
    v += ({ if (x != 1) ; else return 1; 1; });
    v += ({ for (int k = 0; k < 9; k += 1) if (k == x - 10) return k + 20; 1; });
    v += ({ while (x == 2) return 2; 1; });
    v += ({ do if (x == 3) return 3; while (0); 1; });
    v += ({ switch (x) { case 4: return 4; } 1; });
    v += ({ if (x > 4) if (x == 5) return 5; 1; });
    v += ({ if (x == 6) { return 6; } 1; });
    v += ({ { if (x == 7) return 7; } 1; });
    v += ({ ({ if (x == 8) return 8; 1; }); });
    v += ({ l: if (x == 9) return 9; 1; });
    return v + 100;
}

void sr_void(int x)
{
    sr_trace = 1;
    int v = ({ if (x == 1) return; 5; });
    int w = ({ if (x == 2) return; 6; });
    sr_trace = v + w;
}

_Bool sr_bool(int x)
{
    return ({ if (x) return x; 0; });
}

signed char sr_char(int x)
{
    return ({ if (x > 100) return x; 5; }) + 1;
}

long sr_long(int x)
{
    return ({ if (x < 0) return x; 1L << 40; }) + 1;
}

float sr_float(int x)
{
    return ({ if (x) return x; 2.5f; }) * 2;
}

double sr_double(int x)
{
    return ({ if (x) return 0.25; 2.5; }) * 2;
}

long double sr_long_double(int x)
{
    return ({ if (x) return 0.25L; 2.5L; }) * 2;
}

const char* sr_pointer(int x)
{
    return ({ if (x) return "early"; "late"; }) + 1;
}

P sr_pair(int x)
{
    P p = {7, 8};
    int v = ({ if (x == 1) return p; 1; });
    return ({ if (x == 2) return (P){v, 2}; (P){3, 4}; });
}

B sr_big(int x)
{
    B b = {{1, 2, 3, 4}};
    b.a[1] += ({ if (x) return b; 10; });
    return b;
}

// The cleanup runs on each way out, after the value is there.
int sr_cleanup(int x)
{
    int a __attribute__((cleanup(sr_note))) = x + 1;
    int v = ({ if (x == 1) return a * 10; 3; });
    a += ({ if (x == 2) { return a * 20; } 4; });
    return a + v;
}

int sr_realigned(int x)
{
    _Alignas(64) int wide[16];
    wide[x & 15] = x;
    int v = ({ if (x == 1) return (int)((unsigned long)wide & 63) + wide[1] + 40; 3; });
    int w = ({ if (x > 20) return wide[x & 15]; v + wide[x & 15]; });
    return w * 2;
}

int main(int argc, char** argv)
{
    int v = ({ if (argc > 100) return argc * 2; 1; });
    if (argc == 60)
    {
        return v + 5;
    }
    if (argc == 1)
    {
        ({ if (sr_run(main) != 0) return 1; });
    }
}
