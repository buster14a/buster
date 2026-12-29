// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// break and continue inside statement expressions (#6253): loops, switches, nested expressions with live pushed values,
// closed sibling frames, always_inline bodies, cleanup variables, and variable-length arrays that the jump leaves.
// stmt_expr_jump_main.c prints each function's result, stack-pointer movement between turns, and cleanup hash.

typedef struct
{
    int a;
    int b;
} SjPair;

int sj_id(int x);
int sj_add(int x, int y);
int sj_eight(int a, int b, int c, int d, int e, int f, int g, int h);
int sj_turn(int x);
void sj_note(int* x);
extern int sj_data[4];
extern long double sj_long_double;

int sj_while(int n)
{
    int sum = 0;
    int i = -1;
    while (++i < n)
    {
        sum += sj_id(1) + ({ if (i % 3 == 1) continue; if (i == 47) break; i; });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_for_places(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sj_id(1) + sj_id(({ if (i % 7 == 1) continue; i; }));
        sum += sj_id(1) + sj_add(sj_id(2), ({ if (i % 7 == 2) continue; i; }));
        sum += sj_id(1) + sj_eight(1, 2, 3, 4, 5, 6, ({ if (i % 7 == 3) continue; i; }), 8);
        sum += sj_id(1) + ((SjPair){sj_id(2), ({ if (i % 7 == 4) continue; i; })}).b;
        sum += sj_id(1) + (i & 1 ? ({ if (i == 50) break; i; }) : ({ if (i == 51) break; i + 2; }));
        sum += (sj_id(1), ({ if (i % 7 == 5) continue; (void)i; }), sj_id(2));
        sum += (int)(sj_id(1) + sj_long_double * ({ if (i % 7 == 6) continue; i; }));
        sum += sj_id(1) + ({ int a = sj_id(2) * ({ int b = sj_id(3) + ({ if (i == 61) break; i; }); b; }); a; });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_do(int n)
{
    int sum = 0;
    int i = 0;
    do
    {
        i += 1;
        sum += sj_id(1) + ({ if (i % 3 == 1) continue; if (i == 41) break; i; });
        sum = sj_turn(sum % 10000);
    }
    while (i < n);
    int k = 0;
    do
    {
        ({ if (++k < 4) continue; });
        sum += 100;
    }
    while (k < 4);
    return sum;
}

int sj_switch(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        switch (i % 4)
        {
            case 0:
                sum += sj_id(1) + ({ if (i % 8 == 0) break; i; });
                sum += 10;
                break;
            case 1:
                sum += sj_id(1) + ({ if (i % 8 == 1) continue; i; });
                sum += 20;
                break;
            case 2:
                switch (1)
                {
                    case 0: sum += 999; break;
                    case 1: sum += sj_id(1) + ({ if (i == 10) break; if (i == 14) continue; i; }); sum += 30; break;
                }
                break;
            default:
            {
                __int128 w = (__int128)(i % 3);
                switch (w)
                {
                    case 0: sum += sj_id(1) + ({ if (i == 15) break; i; }); sum += 40; break;
                    case 1: sum += sj_id(1) + ({ if (i == 19) continue; i; }); sum += 50; break;
                    default: sum += 5; break;
                }
                break;
            }
        }
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_endless(int n)
{
    int sum = 0;
    int i = 0;
    for (;;)
    {
        i += 1;
        sum += sj_id(1) + ({ if (i % 3 == 1) continue; if (i >= n / 2) break; i; });
        sum = sj_turn(sum % 10000);
    }
    int j = 0;
    while (1)
    {
        j += 1;
        sum += sj_id(1) + ({ if (j % 4 == 1) continue; if (j >= n / 2) break; j * 2; });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_unbraced(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
        sum += sj_id(1) + ({ if (i % 3 == 1) continue; if (i == 40) break; i; });
    int j = 0;
    while (j++ < n)
        sum += sj_id(1) + ({ if (j % 4 == 1) continue; if (j == 35) break; j; });
    int k = 0;
    do
        sum += sj_id(1) + ({ k += 1; if (k % 3 == 1) continue; if (k == 30) break; k; });
    while (k < n);
    for (int i = 0; i < n; i += 1)
    {
        if (i == 25) ({ break; }); else sum += 1;
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_stale_frames(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        switch (i & 1) { case 0: sum += 1; break; default: sum += 2; break; }
        for (int a = 0; a < 2; a += 1) sum += a;
        int b = 0;
        while (b < 2) { sum += b; b += 1; }
        int c = 0;
        do { sum += c; c += 1; } while (c < 2);
        sum += sj_id(1) + ({ if (i % 3 == 1) continue; if (i == 43) break; i * 3; });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_nested_ctrl(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sj_id(1) + ({
            int t = 0;
            for (int j = 0; j < 6; j += 1)
            {
                t += sj_id(2) + ({ if (j == 2) continue; if (j == 5) break; j; });
            }
            switch (i % 3)
            {
                case 0:
                    t += sj_id(3) + ({ if (i == 9) continue; i; });
                    break;
                case 1:
                    t += sj_id(3) + ({ if (i == 10) break; i; });
                    t += 50;
                    break;
                default:
                    t += 7;
                    break;
            }
            if (i == 40) break;
            t;
        });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_void_and_dead(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += (0 && ({ break; 1; })) + (1 || ({ continue; 1; })) + (0 ? ({ break; 1; }) : i);
        i == 33 ? ({ break; }) : (void)(sum += 2);
        if (i == 17)
        {
            sum += sj_id(1) + ({ continue; 99; });
        }
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

static inline __attribute__((always_inline)) int sj_ai_helper(int x)
{
    int s = 0;
    for (int k = 0; k < x; k += 1)
    {
        s += sj_id(1) + ({ if (k == 2) continue; if (k == 5) break; k; });
    }
    return s;
}

int sj_always_inline(int n)
{
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sj_id(1) + ({
            int v = sj_ai_helper(i % 8);
            if (i % 4 == 1) continue;
            if (i == 38) break;
            v;
        });
        sum = sj_turn(sum % 10000);
    }
    return sum;
}

int sj_cleanup_loop(int n)
{
    int outer_c __attribute__((cleanup(sj_note))) = 901;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int loop_c __attribute__((cleanup(sj_note))) = 100 + i;
        {
            int blk_c __attribute__((cleanup(sj_note))) = 200 + i;
            sum += sj_id(1) + sj_add(sj_id(2), ({
                if (i % 3 == 1) continue;
                if (i == 35) break;
                i + blk_c + loop_c;
            }));
        }
        sum = sj_turn(sum % 10000);
    }
    return (sum + outer_c) % 10000;
}

int sj_cleanup_switch(int n)
{
    int outer_c __attribute__((cleanup(sj_note))) = 902;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int for_c __attribute__((cleanup(sj_note))) = 100 + i;
        switch (i % 3)
        {
            case 0:
            {
                int sw_c __attribute__((cleanup(sj_note))) = 300 + i;
                sum += sj_id(1) + ({ if (i % 6 == 0) break; sw_c; });
                sum += 10;
                break;
            }
            case 1:
            {
                int sw_c __attribute__((cleanup(sj_note))) = 400 + i;
                sum += sj_id(1) + ({ if (i % 6 == 1) continue; sw_c; });
                sum += 20;
                break;
            }
            default:
                sum += for_c;
                break;
        }
        sum = sj_turn(sum % 10000);
    }
    return (sum + outer_c) % 10000;
}

int sj_vla_loop(int n)
{
    const int m = (n & 15) + 8;
    int outer_v[m];
    outer_v[0] = 42;
    outer_v[m - 1] = 17;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int loop_v[m];
        loop_v[0] = i;
        sum += sj_id(1) + sj_add(sj_id(2), ({
            int se_v[m];
            se_v[0] = i + 1;
            int r = sj_id(3) + ({
                int se2_v[m];
                se2_v[0] = i + 2;
                if (i % 3 == 1) continue;
                if (i == 60) break;
                se2_v[0];
            });
            r + se_v[0] + loop_v[0];
        }));
        sum = sj_turn(sum % 10000);
    }
    return (sum + outer_v[0] + outer_v[m - 1]) % 10000;
}

int sj_vla_se_only(int n)
{
    const int m = (n & 15) + 8;
    int outer_v[m];
    outer_v[0] = 55;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += sj_id(1) + sj_add(sj_id(2), ({
            int se_v[m];
            se_v[0] = i;
            if (i % 2 == 1) continue;
            if (i == 60) break;
            se_v[0];
        }));
        sum = sj_turn(sum % 10000);
    }
    return (sum + outer_v[0]) % 10000;
}

int sj_vla_unbraced(int n)
{
    const int m = (n & 15) + 8;
    int outer_v[m];
    outer_v[0] = 77;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
        sum = sj_turn((sum + sj_id(1) + ({ int uv[m]; uv[0] = i; if (i % 3 == 1) continue; if (i == 50) break; uv[0]; })) % 10000);
    return (sum + outer_v[0]) % 10000;
}

int sj_vla_for_init(int n)
{
    const int m = (n & 15) + 8;
    int sum = 0;
    for (int a[m], i = 0; i < n; i += 1)
    {
        if (i == 0)
        {
            a[0] = 5;
        }
        int b[m];
        b[0] = i;
        sum += sj_id(1) + ({
            int c[m];
            c[0] = a[0] + b[0];
            if (i % 3 == 1)
            {
                a[0] += 1;
                continue;
            }
            if (i == 50)
            {
                break;
            }
            c[0];
        });
        a[0] += 2;
        sum = sj_turn(sum % 10000);
    }
    return sum % 10000;
}

int sj_vla_cleanup(int n)
{
    const int m = (n & 15) + 8;
    int outer_c __attribute__((cleanup(sj_note))) = 1;
    int outer_v[m];
    outer_v[0] = 3;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int c1 __attribute__((cleanup(sj_note))) = 10 + i;
        int v1[m];
        v1[0] = i;
        int c2 __attribute__((cleanup(sj_note))) = 20 + i;
        sum += sj_id(1) + sj_eight(1, 2, 3, 4, 5, 6, ({
            int v2[m];
            v2[0] = i + 5;
            if (i % 4 == 1) continue;
            if (i == 45) break;
            v2[0] + v1[0];
        }), 8);
        {
            int c3 __attribute__((cleanup(sj_note))) = 30 + i;
            int v3[m];
            v3[0] = i + 2;
            sum += sj_id(1) + ({
                int v4[m];
                v4[0] = i + 3;
                if (i % 5 == 2) goto skip_turn;
                v3[0] + v4[0] + c3;
            });
        }
    skip_turn:
        sum = sj_turn((sum + c1 + c2) % 10000);
    }
    return (sum + outer_v[0] + outer_c) % 10000;
}

int sj_vla_dim(int n)
{
    const int m = (n & 15) + 8;
    int sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        int c __attribute__((cleanup(sj_note))) = 50 + i;
        int a[({ if (i % 3 == 1) continue; if (i == 40) break; m; })];
        a[0] = i + c;
        sum = sj_turn((sum + a[0]) % 10000);
    }
    return sum % 10000;
}
