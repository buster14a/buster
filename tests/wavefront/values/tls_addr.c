// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Thread-local objects initialized with address constants (#5850): each relocation belongs to .rela.tdata, an object
// whose bytes are all zero before its relocation stays in .tdata, and the .data objects at the same offsets, declared
// first, keep their values. tls_addr_main.c prints everything, in the main thread and in a second one.
typedef void (*TaEmit)(const char* name, long value);
typedef int (*TaFn)(int);

struct TaPair
{
    int a;
    int b[3];
};

struct TaRow
{
    const char* name;
    TaFn fn;
    int* p;
    long n;
};

long ta_guard[16] = { 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116 };
int ta_x = 5;
int ta_arr[4] = { 10, 11, 12, 13 };
struct TaPair ta_pair = { 20, { 21, 22, 23 } };
static int ta_hidden = 30;
extern int ta_extern;
int* ta_data_p = &ta_arr[1];

static int ta_twice(int v)
{
    return v * 2;
}

int ta_plus(int v)
{
    return v + 1;
}

// File scope: scalars.
_Thread_local int* ta_p = &ta_x;
_Thread_local long ta_zero = 0;
static _Thread_local int* ta_static_p = &ta_hidden;
_Thread_local int* ta_mid = &ta_arr[2];
_Thread_local int* ta_neg = ta_arr + 4 - 1;
_Thread_local int* ta_member = &ta_pair.b[1];
_Thread_local int* ta_ext = &ta_extern;
_Thread_local const char* ta_str = "hello";
_Thread_local const char* ta_str_off = "hello" + 2;
_Thread_local TaFn ta_fn = ta_twice;
_Thread_local TaFn ta_fn_amp = &ta_plus;
_Thread_local TaFn ta_fn_star = *ta_plus;
_Thread_local unsigned long ta_int = (unsigned long)&ta_x;
_Thread_local int* ta_null = 0;
_Thread_local _Alignas(64) int* ta_aligned = &ta_x;

// Arrays, open ones too, and one with a null element first and last.
_Thread_local int* ta_tab[] = { &ta_x, &ta_arr[1], 0, &ta_hidden };
_Thread_local const char* ta_strs[3] = { 0, "one", 0 };
_Thread_local const char* const ta_open_strs[] = { "ab", "cd", "ef" };
_Thread_local int* ta_range[4] = { [1 ... 2] = &ta_x, [0] = &ta_hidden };
_Thread_local int* ta_replaced[2] = { &ta_x, &ta_x, [0] = &ta_hidden, [1] = 0 };

// More relocations than .rela.tdata's first table holds.
_Thread_local int* ta_long[1200] = { [0 ... 1198] = &ta_arr[1], [600] = &ta_hidden };

// Structures, alone and in arrays.
_Thread_local struct TaRow ta_row = { "row", ta_twice, &ta_arr[3], 7 };
_Thread_local struct TaRow ta_rows[] = {
    { "r0", ta_twice, &ta_x, 1 },
    { "r1", ta_plus, 0, 2 },
    { .p = &ta_hidden, .n = 3 },
};

// Compound literals at file scope have static storage duration: one object for all threads, in .data.
_Thread_local int* ta_lit = &(int){ 41 };
_Thread_local int* ta_lit_arr = (int[]){ 42, 43, 44 };
_Thread_local struct TaRow* ta_lit_row = &(struct TaRow){ "lit", ta_plus, &(int){ 45 }, 46 };
_Thread_local int** ta_lit_tab[2] = { (int*[]){ &ta_x, &(int){ 47 } }, &(int*){ &ta_hidden } };

// After them: a relocation in .data, and thread-local values without one.
int* ta_data_q = &ta_arr[2];
_Thread_local int ta_plain = 51;

long ta_guard2[4] = { 201, 202, 203, 204 };

static int* ta_local(int i)
{
    static long guard[4] = { 301, 302, 303, 304 };
    static _Thread_local int* t[] = { &ta_x, &ta_arr[3] };
    static _Thread_local int* one = &ta_hidden;
    static _Thread_local int calls = 0;
    static int* shared = &ta_arr[1];
    calls += 1;
    return i < 2 ? t[i] : i == 2 ? one : i == 3 ? shared : guard[i - 4] == 297 + i ? &calls : (int*)0;
}

static const char* ta_local_str(int i)
{
    static _Thread_local const char* s = "local";
    static _Thread_local struct TaRow row = { "lrow", ta_plus, &ta_x, 0 };
    static _Thread_local TaFn fn = **ta_twice;
    return i == 0 ? s : i == 1 ? row.name : row.fn(1) + fn(2) + *row.p == 11 ? "ok" : "bad";
}

// GNU label addresses, in a thread-local table and in a shared one of the same function.
static long ta_labels(const unsigned char* ops)
{
    static _Thread_local void* const t[] = { &&add, &&twice, &&done };
    static _Thread_local void* first = &&add;
    static void* const shared[] = { &&done, &&twice, &&add };
    long v = 1;
    if (first != shared[2] || t[0] != first || t[1] != shared[1] || t[2] != shared[0])
    {
        return -1;
    }
    goto *t[*ops++];
add:
    v += 3;
    goto *t[*ops++];
twice:
    v *= 2;
    goto *shared[2 - *ops++];
done:
    return v;
}

void ta_check(TaEmit e)
{
    for (int i = 0; i < 16; i += 1)
    {
        e("guard", ta_guard[i]);
    }
    for (int i = 0; i < 4; i += 1)
    {
        e("guard2", ta_guard2[i]);
        e("arr", ta_arr[i]);
    }
    e("data_p", ta_data_p - ta_arr);
    e("data_q", ta_data_q - ta_arr);
    e("p", *ta_p);
    e("zero", ta_zero);
    e("static_p", *ta_static_p);
    e("mid", *ta_mid);
    e("neg", *ta_neg);
    e("member", *ta_member);
    e("ext", *ta_ext);
    e("str", ta_str[4]);
    e("str_off", ta_str_off[0]);
    e("fn", ta_fn(21));
    e("fn_amp", ta_fn_amp(21));
    e("fn_star", ta_fn_star(21));
    e("int", ta_int == (unsigned long)&ta_x);
    e("null", ta_null == 0);
    e("aligned", *ta_aligned + (long)((unsigned long)&ta_aligned % 64));
    e("tab_n", sizeof(ta_tab) / sizeof(ta_tab[0]));
    e("tab", *ta_tab[0] + *ta_tab[1] + *ta_tab[3] + (ta_tab[2] == 0));
    e("strs", ta_strs[1][0] + (ta_strs[0] == 0) + (ta_strs[2] == 0));
    e("open_strs", ta_open_strs[0][1] + ta_open_strs[1][1] * 2 + ta_open_strs[2][1] * 3);
    e("range", *ta_range[0] + *ta_range[1] + *ta_range[2] + (ta_range[3] == 0));
    e("replaced", *ta_replaced[0] + (ta_replaced[1] == 0));
    long sum = 0;
    for (int i = 0; i < 1199; i += 1)
    {
        sum += *ta_long[i];
    }
    e("long", sum + (ta_long[1199] == 0));
    e("row", ta_row.name[1] + ta_row.fn(3) + *ta_row.p + ta_row.n);
    for (int i = 0; i < 3; i += 1)
    {
        e("rows", (ta_rows[i].name ? ta_rows[i].name[1] : 0) + (ta_rows[i].fn ? ta_rows[i].fn(5) : 0) +
                      (ta_rows[i].p ? *ta_rows[i].p : 0) + ta_rows[i].n);
    }
    e("lit", *ta_lit);
    e("lit_arr", ta_lit_arr[0] + ta_lit_arr[1] * 2 + ta_lit_arr[2] * 3);
    e("lit_row", ta_lit_row->name[2] + ta_lit_row->fn(1) + *ta_lit_row->p + ta_lit_row->n);
    e("lit_tab", *ta_lit_tab[0][0] + *ta_lit_tab[0][1] * 2 + **ta_lit_tab[1] * 3);
    e("plain", ta_plain);
    for (int i = 0; i < 8; i += 1)
    {
        e("local", *ta_local(i));
    }
    for (int i = 0; i < 3; i += 1)
    {
        e("local_str", ta_local_str(i)[1]);
    }
    e("labels", ta_labels((const unsigned char[]){ 0, 1, 1, 0, 2 }));
}

// Moves this thread's pointers, and one shared literal: only the literal's change is seen by the other thread.
void ta_change(void)
{
    ta_p = &ta_arr[0];
    ta_str = "changed";
    ta_rows[0].p = &ta_hidden;
    *ta_local(4) = 100;
    *ta_lit += 1;
}
