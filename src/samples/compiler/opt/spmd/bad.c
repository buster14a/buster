// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// One invalid _Foreach example per -DBUSTER_CASE=N (0..69), compiled by buster-opt at
// -O0 and -O2. Case 0 is the valid control; each other case is a source error under
// docs/spmd.md at S2, not undefined behaviour. No SPMD header is included. The runner
// expects success for 0 and the same diagnostic at both levels for the others.
#ifndef BUSTER_CASE
#error "define BUSTER_CASE=N (0..69)"
#elif BUSTER_CASE < 0 || BUSTER_CASE > 69
#error "BUSTER_CASE must be in 0..69"
#endif

#define BUSTER_BAD_LOOP(header, body) \
    _Foreach header \
    { \
        body \
    }

#define BUSTER_BAD_CLAUSE(header, clause, body) \
    _Foreach header clause \
    { \
        body \
    }

extern int unqualified(int);

int main(void)
{
    int n = 8;
    int out[8] = { 0 };
    const int in[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const float fin[8] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f };
    int s = 0;
    int last = 0;
    float fs = 0.0f;
    int bound = n;
    int a[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };

#if BUSTER_CASE == 0
    // 0: valid control
    _Foreach (int i = 0; i < n; ++i) _Gang(8)
    {
        out[i] = in[i];
        s += in[i];
        last = in[i];
    }
    _Foreach (int i = 0; i < n; ++i) _Reduce(+ : fs)
    {
        fs += fin[i];
    }
#elif BUSTER_CASE == 1 // loop form: init declares two indices
    BUSTER_BAD_LOOP((int i = 0, j = 0; i < n; ++i), out[i] = in[i] + j;)
#elif BUSTER_CASE == 2 // loop form: index is not integer
    BUSTER_BAD_LOOP((double i = 0.0; i < n; ++i), out[(int)i] = in[(int)i];)
#elif BUSTER_CASE == 3 // loop form: condition is not < <= > >=
    BUSTER_BAD_LOOP((int i = 0; i != n; ++i), out[i] = in[i];)
#elif BUSTER_CASE == 4 // loop form: bound uses an object the body assigns
    BUSTER_BAD_LOOP((int i = 0; i < bound; ++i), bound += 0; out[i] = in[i];)
#elif BUSTER_CASE == 5 // loop form: step is not ++ -- +=c -=c
    BUSTER_BAD_LOOP((int i = 0; i < n; i = i + 1), out[i] = in[i];)
#elif BUSTER_CASE == 6 // loop form: step c is not constant
    BUSTER_BAD_LOOP((int i = 0; i < n; i += n - 7), out[i] = in[i];)
#elif BUSTER_CASE == 7 // loop form: step c is 0
    BUSTER_BAD_LOOP((int i = 0; i < n; i += 0), out[i] = in[i];)
#elif BUSTER_CASE == 8 // loop form: step does not lead to the bound
    BUSTER_BAD_LOOP((int i = 0; i < n; --i), out[i] = in[i];)
#elif BUSTER_CASE == 9 // loop form: body assigns the index
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), i = 2; out[i] = in[i];)
#elif BUSTER_CASE == 10 // loop form: body takes the index address
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), int* const p = &i; out[i] = *p;)
#elif BUSTER_CASE == 11 // clause: _Gang width is not 4, 8, 16, 32 or 64
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Gang(3), out[i] = in[i];)
#elif BUSTER_CASE == 12 // clause: _Reduce operator is not + or *
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(- : fs), fs -= fin[i];)
#elif BUSTER_CASE == 13 // clause: _Reduce(*) with +=
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(* : fs), fs += fin[i];)
#elif BUSTER_CASE == 14 // body limit: break
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), break;)
#elif BUSTER_CASE == 15 // body limit: return
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), return 0;)
#elif BUSTER_CASE == 16 // body limit: goto out of the loop
    _Foreach (int i = 0; i < n; ++i)
    {
        goto label_out;
    }
label_out:
    s += 1;
#elif BUSTER_CASE == 17 // body limit: goto into the loop
    goto label_in;
    _Foreach (s = 0; s < n; ++s)
    {
    label_in:
        out[s] = in[s];
    }
#elif BUSTER_CASE == 18 // body limit: volatile
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), volatile int v = in[i]; out[i] = v;)
#elif BUSTER_CASE == 19 // body limit: atomic
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), _Atomic int v = in[i]; out[i] = (int)v;)
#elif BUSTER_CASE == 20 // body limit: inline asm
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), __asm__("" ::: "memory"); out[i] = in[i];)
#elif BUSTER_CASE == 21 // body limit: static local
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), static int k = 0; out[i] = k + in[i];)
#elif BUSTER_CASE == 22 // body limit: variable length array
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), int vla[n]; vla[0] = in[i]; out[i] = vla[0];)
#elif BUSTER_CASE == 23 // body limit: alloca
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), int* const p = (int*)__builtin_alloca(sizeof(int)); *p = in[i]; out[i] = *p;)
#elif BUSTER_CASE == 24 // carried variable: last is read in the body
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), last = in[i]; out[i] = last;)
#elif BUSTER_CASE == 25 // carried variable: sum address escapes to a pointer
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), int* const p = &s; s += in[i]; out[i] = p != 0;)
#elif BUSTER_CASE == 26 // carried variable: mixed += and *=
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), s += in[i]; s *= 2;)
#elif BUSTER_CASE == 27 // FP: float sum without _Reduce
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), fs += fin[i];)
#elif BUSTER_CASE == 28 // FP: _Reduce(+) with *=
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(+ : fs), fs *= fin[i];)
#elif BUSTER_CASE == 29 // FENV_ACCESS ON at a region
    _Foreach (int i = 0; i < n; ++i)
    {
#pragma STDC FENV_ACCESS ON
        out[i] = in[i];
    }
#elif BUSTER_CASE == 30 // unconditional conflict: every iteration writes one address
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[0] = in[i];)
#elif BUSTER_CASE == 31 // unconditional conflict: a[i] with a[i + 1], one a write
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), a[i] = a[i + 1];)
#elif BUSTER_CASE == 32
    volatile int* v = a;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = v[i];)
#elif BUSTER_CASE == 33
    _Atomic int* v = 0;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = v[i];)
#elif BUSTER_CASE == 34
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(+ : fs), fs++;)
#elif BUSTER_CASE == 35
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(+ : fs) _Reduce(+ : fs), fs += fin[i];)
#elif BUSTER_CASE == 36
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Strict, out[i] = a[in[i] - 1];)
#elif BUSTER_CASE == 37
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Strict, out[in[i] - 1] = a[i];)
#elif BUSTER_CASE == 38
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Gang(n), out[i] = a[i];)
#elif BUSTER_CASE == 39
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[n - 1] = i;)
#elif BUSTER_CASE == 40
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = s++;)
#elif BUSTER_CASE == 41
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Reduce(+ : s), s += in[i];)
#elif BUSTER_CASE == 42
    BUSTER_BAD_CLAUSE((int i = 0; i < n; ++i), _Gang(16) _Gang(8), out[i] = a[i];)
#elif BUSTER_CASE == 43
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), (i) = 2;)
#elif BUSTER_CASE == 44
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), int* p = &((i)); out[i] = *p;)
#elif BUSTER_CASE == 45
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = (s += in[i]);)
#elif BUSTER_CASE == 46
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = (s++);)
#elif BUSTER_CASE == 47
    BUSTER_BAD_LOOP((int i = 0; i < n && s == 0; ++i), out[i] = in[i];)
#elif BUSTER_CASE == 48
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), (n)--;)
#elif BUSTER_CASE == 49
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), (fs) += fin[i];)
#elif BUSTER_CASE == 50
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), (a[i]) = a[i + 1];)
#elif BUSTER_CASE == 51
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = unqualified(in[i]);)
#elif BUSTER_CASE == 52
    BUSTER_BAD_LOOP((int i = 0; i < unqualified(n); ++i), out[i] = in[i];)
#elif BUSTER_CASE == 53
    int (*call)(int) = unqualified;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = (*call)(in[i]);)
#elif BUSTER_CASE == 54
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = *(int*)&i;)
#elif BUSTER_CASE == 55
    void* address = (void*)&s;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), s += in[i];)
    (void)address;
#elif BUSTER_CASE == 56
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), a[(i)] = a[(i) + 1];)
#elif BUSTER_CASE == 57
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), a[i] = a[1 + i];)
#elif BUSTER_CASE == 58
    BUSTER_BAD_LOOP((int i = 0; i < a[0]; ++i), if (i == 0) a[0] = 2;)
#elif BUSTER_CASE == 59
    static int outside;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), outside = in[i];)
#elif BUSTER_CASE == 60
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = (i, ++s);)
#elif BUSTER_CASE == 61
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), out[i] = i ? 0 : (s += in[i]);)
#elif BUSTER_CASE == 62
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), (*out) = i;)
#elif BUSTER_CASE == 63
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), *(out + 2) = i;)
#elif BUSTER_CASE == 64
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), (a)[i] = a[i + 1];)
#elif BUSTER_CASE == 65
    BUSTER_BAD_LOOP((int i = 0; i < 7; ++i), a[i] = *(a + i + 1);)
#elif BUSTER_CASE == 66
    BUSTER_BAD_LOOP((int i = 0; i < *a; ++i), if (i == 0) a[0] = 2;)
#elif BUSTER_CASE == 67
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), if ((out[0] = i)) s += i;)
#elif BUSTER_CASE == 68
    struct Box { int value; } box;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), box.value = in[i];)
#elif BUSTER_CASE == 69
    struct Box { int value; } box;
    struct Box* p = &box;
    BUSTER_BAD_LOOP((int i = 0; i < n; ++i), p->value = in[i];)
#endif
    (void)(s + last + fs + bound + a[0] + out[0] + in[0] + fin[0]);
    return 0;
}
