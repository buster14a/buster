// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Try with and without -fno-inline at -O0 and -O2. Definitions on both sides of
// the region, two callers of one helper, and an unrelated effect.
extern int unknown(int);
extern int square(int) __attribute__((const));
typedef volatile int Flag;
extern Flag ready;
extern int (*callback)(int);

static int leaf(int);

static int first(int i)
{
    return (leaf)(i);
}

int outside(void)
{
    return unknown(ready);
}

int sum(int n)
{
    int s = 0;
    _Foreach (int i = 0; i < n; ++i)
    {
        s += first(i) + leaf(i);
    }
    return s;
}

static int leaf(int i)
{
#if BUSTER_CASE == 0
    return square(i) + 1;
#elif BUSTER_CASE == 1
    volatile int v = i;
    return v;
#elif BUSTER_CASE == 2
    return ready;
#elif BUSTER_CASE == 3
    return unknown(i);
#elif BUSTER_CASE == 4
    return i ? first(i - 1) : 0;
#elif BUSTER_CASE == 5
    return i ? leaf(i - 1) : 0;
#elif BUSTER_CASE == 6
    return callback(i);
#elif BUSTER_CASE == 7
    static int counter;
    return ++counter;
#elif BUSTER_CASE == 8
    int t[i + 1];
    t[i] = i;
    return t[i];
#elif BUSTER_CASE == 9
#pragma STDC FENV_ACCESS ON
    return i;
#elif BUSTER_CASE == 10
    return __atomic_load_n(&ready, __ATOMIC_RELAXED);
#elif BUSTER_CASE == 11
    return sum(i);
#elif BUSTER_CASE == 12
    return (*unknown)(i);
#else
    return i;
#endif
}

#if BUSTER_CASE == 0 || BUSTER_CASE >= 13
int location;

static int put(int* a, int j)
{
#if BUSTER_CASE == 13
    location = j;
#elif BUSTER_CASE == 14
    *a = j;
#else
    a[j] = square(j);
#endif
    return j;
}

static int through(int* a, int j)
{
    return put(a, j);
}

static void record(int x)
{
    location = x;
}

static void advance(int* p, int j)
{
    p += j;
    *p += 1;
}

int write_elements(int* a, int n)
{
    int s = 0;
    _Foreach (int i = 0; i < n; ++i)
    {
        if (i == 3)
        {
            record(i);
        }
#if BUSTER_CASE == 16
        s += through(a, 0);
#else
        s += through(a, i);
#endif
#if BUSTER_CASE == 15
        s += a[i + 1];
#endif
        advance(a, i);
    }
    return s;
}
#endif

// A file-scope array keeps its binding through functions with a
// same-named parameter. Taking an element's address need not read it.
#if BUSTER_CASE == 0 || BUSTER_CASE >= 17
int cells[80];

static int next_cell(int j)
{
    return cells[j + 1];
}

static int together(int* cells, int j)
{
    return cells[j] + next_cell(j);
}

static void ignore(int* p)
{
    (void)p;
}

static int get(int* p)
{
    return *p;
}

static void store(int* p)
{
    *p = 17;
}

static void forward(int* a, int j)
{
    store(&a[j]);
}

void assign(int* a, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
#if BUSTER_CASE == 17
        store(&a[0]);
#elif BUSTER_CASE == 18
        forward(a, 1);
#elif BUSTER_CASE == 19
        a[i] = get(a + i + 1);
#elif BUSTER_CASE == 20
        a[i] = get(&a[i + 1]);
#elif BUSTER_CASE == 21
        const int before = a[i + 1];
        store(a + i);
#elif BUSTER_CASE == 22
        cells[i] = together(a, i);
#elif BUSTER_CASE == 23
        a[i] = put(a + 1, i);
#elif BUSTER_CASE == 24
        a[i] = put(&a[i], 1);
#elif BUSTER_CASE == 25
        if (i == 0)
        {
            store(&n);
        }
#elif BUSTER_CASE == 26
        for (int a = 0; a < 1; ++a)
        {
        }
        store(a);
#elif BUSTER_CASE == 27
        *(&a[0]) = i;
#elif BUSTER_CASE == 28
        store(&*a);
#elif BUSTER_CASE == 29
        store(1 + a);
#elif BUSTER_CASE == 30
        store(i + a);
        a[i + 1] = i;
#else
        ignore(&a[i + 1]);
        forward(a, i);
        store(i + a);
        a[i] = together(a, i);
#endif
    }
}

void copy_cells(int* cells, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        cells[i] = next_cell(i);
    }
}

#if BUSTER_CASE == 31
void use_bound(int* a)
{
    _Foreach (int i = 0; i < a[1]; ++i)
    {
        if (i == 0)
        {
            forward(a, 1);
        }
    }
}
#endif

struct Record
{
    int x, y, i, j;
    int data[3];
};

static void stamp(struct Record* r, int j)
{
    r[j].j = j;
}

int labels(struct Record* r)
{
    int first = 0;
    _Foreach (int i = 0; i < r->i; ++i)
    {
#if BUSTER_CASE == 43
        stamp(r, i);
        r[i].x = r[i + 1].j;
#elif BUSTER_CASE == 44
        r[r->i].x = i;
#else
        if (i != 0)
        {
            goto first;
        }
        first += 2;
first:
        stamp(r, i);
#endif
    }
    return first;
}

static void fill(struct Record* r, int j)
{
    r->data[j] = 4 + j;
}

void fields(struct Record* r, int n)
{
#if BUSTER_CASE == 36
    _Foreach (int i = 0; i < r->data[0]; ++i)
    {
        if (i == 0)
        {
            fill(r, 0);
        }
    }
#else
    _Foreach (int i = 0; i < n; ++i)
    {
#if BUSTER_CASE == 32
        r[0].x = i;
#elif BUSTER_CASE == 33
        r[i].x = r[i + 1].x;
#elif BUSTER_CASE == 34
        store(&r->x);
#elif BUSTER_CASE == 35
        store(&r[i].x);
        r[i].y = r[i + 1].x;
#elif BUSTER_CASE == 37
        fill(r + i, 0);
        r[i].y = r[i + 1].data[0];
#elif BUSTER_CASE == 38
        fill(r + 1, i);
        r[i].y = r[1].data[i + 1];
#elif BUSTER_CASE == 39
        store(r[i].data);
        r[i].x = r[i + 1].data[0];
#elif BUSTER_CASE == 40
        store(r->data + i);
        r[i].x = r->data[i + 1];
#elif BUSTER_CASE == 41
        r[i].data[0] = r[i + 1].data[0];
#elif BUSTER_CASE == 42
        (*r).data[0] = i;
#else
        if (i != 0)
        {
            goto ordinary;
        }
        r[0].x = 0;
ordinary:
        store(&r[i].x);
        r[i].x += r[i + 1].y;
        fill(r + i, 0);
        fill(r + i, 1);
        r[i].data[0] += r[i + 1].data[2];
        r[i].data[1] += (int)sizeof(r[0].x = i);
#endif
    }
#endif
}

void stripe(int* cells, int n)
{
    _Foreach (int i = 0; i < n; ++i)
    {
        const int j = i;
        {
            const int i = 2 * j;
            cells[i] = cells[i + 1];
        }
    }
}
#endif

#if BUSTER_CASE == 0 || (BUSTER_CASE >= 45 && BUSTER_CASE <= 80)
int shared_counter;
typedef int FileTypedef;
struct HelperBox
{
    int value;
};

static int local_binding(int value)
{
    typedef int LocalInt;
#if BUSTER_CASE == 45
    extern int shared_counter;
    shared_counter = value;
    return shared_counter;
#elif BUSTER_CASE == 46
    extern LocalInt other_counter, shared_counter;
    shared_counter = value;
    return shared_counter;
#elif BUSTER_CASE == 47
    extern int* const shared_ptr;
    *shared_ptr = value;
    return value;
#elif BUSTER_CASE == 48
    extern struct HelperBox shared_box;
    shared_box.value = value;
    return shared_box.value;
#elif BUSTER_CASE == 49
    extern int (*shared_ptr);
    *shared_ptr = value;
    return value;
#elif BUSTER_CASE == 50
    enum
    {
        FileTypedef = 2
    };
    int scaled = FileTypedef * shared_counter;
    shared_counter = value;
    return scaled;
#elif BUSTER_CASE == 51
    if (sizeof(enum { shared_counter = 2 }))
    {
    }
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 52
    while (sizeof(enum { shared_counter = 2 }) == 0u)
    {
    }
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 53
    if (value >= 0)
        (void)sizeof(enum { shared_counter = 2 });
    else
        (void)sizeof(enum { shared_counter = 3 });
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 54
    if (value >= 0)
        (void)sizeof(enum { shared_counter = 2 });
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 55
    int (*fp)(int shared_counter) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 56
    int (*fp)(int) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 57
    int (*(*fp)(int a))(int shared_counter) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 58
    typedef int ProtoFn(int shared_counter);
    ProtoFn* fp = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 59
    int (*fp)(enum { shared_counter = 2 } x, int y) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 60
    int (*fp)(enum { K = 2 } x, int shared_counter) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 61
    int (*fp)(int a[sizeof(enum { shared_counter = 2 })]) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 62
    LocalInt (*fp)(int shared_counter) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 63
    FileTypedef (*fp)(int shared_counter) = 0;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 64
    (void)(value == 0 ? 1 : 0), shared_counter = 42;
    return value;
#elif BUSTER_CASE == 65
    (void)(value == 0 ? (void)0, 1 : 0), shared_counter = 42;
    return value;
#elif BUSTER_CASE == 66
    int (*q)(int) = 0, (*fp)(int shared_counter) = 0;
    (void)q;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 67
    (void)sizeof ++shared_counter;
    ++shared_counter;
    return value;
#elif BUSTER_CASE == 70
    (void)sizeof -(int)shared_counter++;
    ++shared_counter;
    return value;
#elif BUSTER_CASE == 71
    (void)sizeof -(int)unknown(value);
    return unknown(value);
#elif BUSTER_CASE == 72
    int T = 0;
    if (value <= 0)
    {
        return 0;
    }
    (void)(sizeof -(T) + local_binding(value - 1));
    return value;
#else
    typedef int T;
    if (value < 0)
    {
        return 0;
    }
    (void)(sizeof -(T) + local_binding(value - 1));
    (void)sizeof ++shared_counter;
    (void)sizeof shared_counter++;
    (void)sizeof(++shared_counter);
    (void)sizeof -(int)shared_counter++;
    (void)sizeof -(int)unknown(value);
    (void)sizeof -(LocalInt)shared_counter++;
    (void)sizeof -(FileTypedef)shared_counter++;
    (void)(value < 0 ? (void)0, shared_counter = 42 : 0);
    (void)(value < 0 ? ((void)0, shared_counter = 42) : 0);
    int (*fp)(int a[sizeof(enum { shared_counter = 2 })]) = 0;
    LocalInt (*fp2)(int shared_counter) = 0;
    FileTypedef (*fp3)(int shared_counter) = 0;
    int bound[sizeof(enum { local_bound = 2 })];
    (void)fp;
    (void)fp2;
    (void)fp3;
    (void)bound;
    LocalInt shared_counter;
    shared_counter = value + local_bound - local_bound;
    return shared_counter;
#endif
}

static int first_stmt_helper(int value)
{
#if BUSTER_CASE == 68
    int (*q)(int) = 0, (*fp)(int shared_counter) = 0;
    (void)q;
    (void)fp;
    shared_counter = value;
    return value;
#elif BUSTER_CASE == 69
    if (value < 0) {}
    int (*q)(int) = 0, (*fp)(int shared_counter) = 0;
    (void)q;
    (void)fp;
    shared_counter = value;
    return value;
#else
    int next = 0, shared_counter;
    shared_counter = value + next;
    return shared_counter;
#endif
}

static int after_block_helper(int value)
{
    if (value < 0) {}
    int next = 0, shared_counter;
    shared_counter = value + next;
    return shared_counter;
}

static int param_shadow_helper(int FileTypedef)
{
#if BUSTER_CASE == 73
    if (FileTypedef <= 0)
    {
        return 0;
    }
    (void)(sizeof -(FileTypedef) + param_shadow_helper(FileTypedef - 1));
    return FileTypedef;
#else
    return FileTypedef;
#endif
}

typedef int LazyT;
static inline int lazy_leaf(int LazyT)
{
    return LazyT;
}
static inline int lazy_outer(int v)
{
    int w = lazy_leaf(v);
    (void)(sizeof -(LazyT) + lazy_outer(v - 1));
    return w;
}
static inline int lazy_leaf_z(int z)
{
    return z;
}
static inline int lazy_outer_z(int v)
{
    int w = lazy_leaf_z(v);
    (void)(sizeof -(LazyT) + lazy_outer_z(v - 1));
    return w;
}

#if BUSTER_CASE == 74
static volatile int signal_value;
static int floor(int a)
{
    return a + signal_value;
}
#elif BUSTER_CASE == 75
static volatile int signal_value;
static int plain(int a)
{
    return a + signal_value;
}
#elif BUSTER_CASE == 76
extern void floor(int *);
#elif BUSTER_CASE == 77
extern void plain(int *);
#elif BUSTER_CASE == 78
extern double floor(double, ...);
#elif BUSTER_CASE == 79
extern double floor(int);
#elif BUSTER_CASE == 80
extern double floor();
#else
extern double floor(double);
#endif

int local_sum(int n)
{
    int sum = 0;
#if BUSTER_CASE == 76 || BUSTER_CASE == 77
    int out[16];
#endif
    _Foreach (int i = 0; i < n; ++i)
    {
#if BUSTER_CASE == 74
        sum += floor(i);
#elif BUSTER_CASE == 75
        sum += plain(i);
#elif BUSTER_CASE == 76
        floor(out + i);
#elif BUSTER_CASE == 77
        plain(out + i);
#elif BUSTER_CASE == 78
        sum += (int)floor((double)i, i);
#elif BUSTER_CASE == 79
        sum += (int)floor(i);
#elif BUSTER_CASE == 80
        sum += (int)floor((double)i);
#else
        sum += local_binding(i) + (first_stmt_helper(i) - i) + (after_block_helper(i) - i) +
               (param_shadow_helper(i) - i) + (lazy_outer(i) - i) + (lazy_outer_z(i) - i) +
               ((int)floor((double)i) - i);
#endif
    }
    return sum;
}
#endif
