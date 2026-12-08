// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2554: compile this original fixture's SUBJECTs by Buster's Tier 1, its ORACLE by Clang, link and run them. The default
// mode is the process supervisor. Both Tier 1 host paths must compile strictly, verify and pass the oracle's checks,
// and GNU objdump's disassembly of each named function must have the shape the issue's four patterns leave:
// - truth values across blocks (`&&`, `||`, `!` and a loop's found flag): no setcc, the comparisons are the branches;
// - constants stored: each store an immediate's, no constant made in a register first;
// - shifts by zero and multiplications by one: none;
// - a computed goto's dispatch: an indirect jump at each handler's end, no jump to the shared one;
// - #2592's fetch, `i = *pc++` at each handler's end: the load before the increment, which adds in pc's register, so
//   that no move precedes the handlers' indirect jumps (the function's first fetch, of its parameter, may still move);
// - #2768's handler that calls in one arm, as Lua's OP_GETTABUP does: the loop's values it spills around the call
//   wait in their slots for their next use, so that the join after the call reloads none of them into a register the
//   loop keeps another value in, and every handler's indirect jump follows its table's load at once;
// - #2676's selects of comparisons (a maximum, a clamp, a loop's conditional sum, a comparison of a load with an
//   immediate and with a register, a doubleword's comparison choosing quadwords, an unsigned one): a cmov of the
//   comparison's flags for each, no setcc;
// - #2791's selects of floating comparisons (<, a negated >, a loop's conditional count by >=, and a sign's nested `?:`,
//   whose outer test stays a branch): comis (#4233) and a cmov or jump of its flags for each, no setcc;
// - #2922's selects of floating == and != (a select of each, a loop's sum of selects of two invariant values, and a
//   running last match by !=, whose recurrence is its own earlier results alone): a cmov of the parity flag too, no
//   setcc; and where the loop's accumulator recurs through a select's values by an operation (a conditional scale by
//   ==, `c = p[i] == t ? c * 3 : c + 1`, whose two arms #2932's fold can't make one operation), its truth value
//   instead, no cmov of the parity flag; the oracle checks all of them on unordered operands too;
// - #2932's integer and floating equality loops, `if (p[i] == t) c += 5; else c += 1`: exactly one arithmetic
//   operation on the returned accumulator's loop-carried dependency, with no select on that dependency;
// - #2745's objects a vector's value initializes whole, as the intrinsics' wrappers are (a struct's, a union's, a
//   compound literal's, a volatile object's, whose one access the vector's store is since #4283): no store of zeros
//   before the vector's, while a union whose designator moves to another member after the vector's (whose rest clang
//   leaves zeros) keeps its eight;
// - #3641's vectors constructed from runtime lanes and constants: no memory construction, with the lane bytes checked
//   independently on zero, high-bit and unequal inputs, including required zero tails and observable effects;
// - #2553's substrFunc loops, SQLite's SQLITE_SKIP_UTF8 `if (*(z++) >= 0xc0)`, whose comparison folds the load of z after
//   z + 1: the comparison reads z + 1 less one, z + 1 takes z's register, and no register is copied into another right
//   before a jump back;
// - #2553's Lua `startfunc` and OP_JMP, a dispatch whose first fetch reads pc loaded from the call's frame and whose
//   jump moves pc by its instruction's offset, behind a hook's test, before its fetch: no move precedes any indirect
//   jump, and no increment of 4 comes right before a load through the pointer it increments;
// - #2553's SQLite sqlite3CreateIndex list walk, which moves its replace-on-conflict entry to the list's end, its header
//   laid out after its latch: no register is copied into another right before a jump back;
// - #2784's str_gsub loop, whose body precedes its header: no value stored back where the instruction before loaded
//   it from, as a range that waits in its slot (#2768) and is evicted after its reload did;
// - #2843's conditional sums whose arm is a load's extension to 64 bits while the comparison reads the load (#2838's
//   arms: an int's sign extension, an unsigned int's and an unsigned short's zero extension): the select reads the
//   load's register, which holds the extension, so no register is copied into another;
// - and #2870's pager, SQLite's pagerWriteLargeSector cut down: a loop's bound reloaded from its slot at the loop's head
//   and evicted again two blocks later, in that run of single-predecessor blocks, whose store the emitter leaves out as
//   the slot already holds the value; the code's certificate must prove the slot from the run's entries (checked by
//   --verify, and natively against the oracle);
// - #1344's same-width masks carried through C integers from a vector comparison to a masked consumer: no GPR-to-k
//   or k-to-GPR move unless the integer has an observable use. A shared mask can still return its integer bits, and
//   changed or narrowed masks must keep their distinct semantics;
// - #4232's conversions of integer constants under FENV_ACCESS: one the format can't hold exactly (2^24 + 1, its
//   negation, INT_MAX and UINT_MAX to float, 2^53 + 1, LLONG_MAX and ULLONG_MAX to double, ULLONG_MAX to float) stays a
//   conversion (cvtsi2s*, or an unsigned long long's sequence), whose result and flags under each of MXCSR's four
//   rounding modes are C's run-time conversion's; an exact one (2^24 and -1 to float, LLONG_MIN, 2^53, 0 and UINT_MAX to
//   double) is its constant, with no conversion;
// - #4235's truncations of a double or a float to an unsigned long long: at x86-64-v4, AVX512F's vcvttsd2usi or
//   vcvttss2usi alone and the return (the plan folding a single-use load into its memory form, from the output target's
//   bits); at x86-64, the software sequence: one signed truncation of the value's bits or its half's, which a cmov
//   chooses, and a cmov of the doubled result. Each gives C's result on values in range.

#if defined(BUSTER_TIER1_PATTERNS_SUBJECT)

// The observable arms keep the truth fixtures branches under #1382's if-conversion.
volatile unsigned long patterns_taken;

__attribute__((noinline)) long patterns_and(long a, long b, long c)
{
    long result = c + 11;
    if (a < b && b < c)
    {
        result = a + 7;
        patterns_taken += 1;
    }
    return result;
}

__attribute__((noinline)) long patterns_or(long a, long b, long c)
{
    long result = c + 11;
    if (a < b || b == c)
    {
        result = a + 7;
        patterns_taken += 1;
    }
    return result;
}

__attribute__((noinline)) long patterns_not_and(const long* p, long n)
{
    long result = -1;
    if (!(p != 0 && n > 0))
    {
        patterns_taken += 1;
    }
    else
    {
        result = p[n - 1];
    }
    return result;
}

__attribute__((noinline)) long patterns_chain(long a, long b, long c, long d)
{
    long result = d + 11;
    if (a < b && b < c && c < d)
    {
        result = a + 7;
        patterns_taken += 1;
    }
    return result;
}

__attribute__((noinline)) long patterns_flag(const long* p, long n, long k)
{
    int found = 0;
    for (long i = 0; i < n; i += 1)
    {
        if (p[i] == k)
        {
            found = 1;
            break;
        }
    }
    long result = 3;
    if (found)
    {
        result = 5;
        patterns_taken += 1;
    }
    return result;
}

struct patterns_record
{
    signed char byte;
    short word;
    int dword;
    long qword;
    long negative;
    void* pointer;
};

__attribute__((noinline)) void patterns_store(struct patterns_record* r)
{
    r->byte = -7;
    r->word = 300;
    r->dword = 0x12345678;
    r->qword = 0x7fffffff;
    r->negative = -1;
    r->pointer = 0;
}

typedef unsigned int patterns_instruction;
#define BUSTER_PATTERNS_MASK1(n, p) ((~((~(patterns_instruction)0) << (n))) << (p))
#define BUSTER_PATTERNS_OPCODE(i) ((int)(((i) >> 0) & BUSTER_PATTERNS_MASK1(7, 0)))

__attribute__((noinline)) int patterns_field(const patterns_instruction* code, const int* table)
{
    return table[BUSTER_PATTERNS_OPCODE(code[0])] + BUSTER_PATTERNS_OPCODE(code[1]);
}

__attribute__((noinline)) char* patterns_scale(char* p, unsigned long n)
{
    return p + n * sizeof(char) + n / sizeof(char);
}

__attribute__((noinline)) long patterns_dispatch(const unsigned char* code, long* stack)
{
    static void* const table[] = { &&operation_add, &&operation_sub, &&operation_halt, &&operation_push };
    long sp = 0;
    long pc = 0;
    goto* table[code[pc]];
operation_add:
    stack[sp - 2] += stack[sp - 1];
    sp -= 1;
    pc += 1;
    goto* table[code[pc]];
operation_sub:
    stack[sp - 2] -= stack[sp - 1];
    sp -= 1;
    pc += 1;
    goto* table[code[pc]];
operation_push:
    stack[sp] = code[pc + 1];
    sp += 1;
    pc += 2;
    goto* table[code[pc]];
operation_halt:
    return stack[sp - 1];
}

// #2592: Lua's vmfetch, `i = *(pc++)` and a dispatch on its low bits; a push's operand is the rest of its word.
__attribute__((noinline)) long patterns_fetch(const unsigned int* pc, long* stack)
{
    static void* const table[] = { &&fetch_add, &&fetch_push, &&fetch_halt, &&fetch_dup };
    long sp = 0;
    unsigned int i = *pc++;
    goto* table[i & 3];
fetch_add:
    stack[sp - 2] += stack[sp - 1];
    sp -= 1;
    i = *pc++;
    goto* table[i & 3];
fetch_push:
    stack[sp] = (long)(i >> 2);
    sp += 1;
    i = *pc++;
    goto* table[i & 3];
fetch_dup:
    stack[sp] = stack[sp - 1];
    sp += 1;
    i = *pc++;
    goto* table[i & 3];
fetch_halt:
    return stack[sp - 1];
}

// #2553: SQLite's substrFunc, which skips `skipped` UTF-8 characters and then takes `counted`, each by SQLITE_SKIP_UTF8,
// `if (*(z++) >= 0xc0)`: where the comparison has folded the load of z, z + 1 is defined before it reads z. Returns both
// lengths, in bytes.
__attribute__((noinline)) long patterns_skip(const unsigned char* text, long skipped, long counted)
{
    const unsigned char* z = text;
    while (*z != 0 && skipped != 0)
    {
        if (*(z++) >= 0xc0)
        {
            while ((*z & 0xc0) == 0x80)
            {
                z++;
            }
        }
        skipped -= 1;
    }
    const unsigned char* start = z;
    for (; *z != 0 && counted != 0; counted -= 1)
    {
        if (*(z++) >= 0xc0)
        {
            while ((*z & 0xc0) == 0x80)
            {
                z++;
            }
        }
    }
    return (start - text) * 1000 + (z - start);
}

// #2553: Lua's `startfunc`, which loads pc and the stack's base from the call's frame before its first fetch, and
// OP_JMP, which moves pc by its instruction's offset, tests the hook, and fetches. A push's operand is the rest of its
// word, a jump's offset its rest as a signed number.
struct patterns_frame
{
    const unsigned int* savedpc;
    long* base;
    long hook;
};

void patterns_frame_hook(const struct patterns_frame* frame, const unsigned int* pc);

__attribute__((noinline)) long patterns_frame(const struct patterns_frame* frame)
{
    static void* const table[] = { &&frame_add, &&frame_push, &&frame_halt, &&frame_jump };
    const unsigned int* pc = frame->savedpc;
    long* base = frame->base;
    long sp = 0;
    unsigned int i = *pc++;
    goto* table[i & 3];
frame_add:
    base[sp - 2] += base[sp - 1];
    sp -= 1;
    i = *pc++;
    goto* table[i & 3];
frame_push:
    base[sp] = (long)(i >> 2);
    sp += 1;
    i = *pc++;
    goto* table[i & 3];
frame_jump:
    pc += (int)i >> 2;
    if (frame->hook != 0)
    {
        patterns_frame_hook(frame, pc);
    }
    i = *pc++;
    goto* table[i & 3];
frame_halt:
    return base[sp - 1];
}

// #2553: SQLite's sqlite3CreateIndex, which moves the first entry that replaces on conflict past the entries after it
// that don't. The walk's header, which loads the next entry, is laid out after its latch, which takes the entry's link.
struct patterns_index
{
    int on_error;
    struct patterns_index* next;
};

__attribute__((noinline)) void patterns_relink(struct patterns_index** list)
{
    struct patterns_index** from;
    struct patterns_index* this;
    for (from = list; (this = *from) != 0; from = &this->next)
    {
        struct patterns_index* next;
        if (this->on_error != 5)
        {
            continue;
        }
        while ((next = this->next) != 0 && next->on_error != 5)
        {
            *from = next;
            this->next = next->next;
            next->next = this;
            from = &next->next;
        }
        break;
    }
}

// #2768: Lua's OP_GETTABUP, a lookup that calls in one arm and a miss that calls in the other, and two handlers that use
// the loop's values more than the fetch uses pc. More values live across the calls than there are callee-saved
// registers.
struct patterns_state
{
    long* base;
    const long* constants;
    long** upvalues;
    long trap;
};
long* patterns_lookup(long* table, long key);
long patterns_miss(struct patterns_state* s, long* table, long key, long* ra);
long patterns_hook(struct patterns_state* s, const unsigned int* pc);

#define BUSTER_PATTERNS_A(i) (((i) >> 2) & 7)
#define BUSTER_PATTERNS_B(i) (((i) >> 5) & 7)
#define BUSTER_PATTERNS_K(i) (((i) >> 8) & 7)

__attribute__((noinline)) long patterns_spilled(struct patterns_state* s, const unsigned int* pc)
{
    static void* const table[] = { &&spilled_get, &&spilled_add, &&spilled_halt, &&spilled_push };
    long* base = s->base;
    const long* constants = s->constants;
    long** upvalues = s->upvalues;
    long trap = s->trap;
    unsigned int i = *pc++;
    goto* table[i & 3];
spilled_get:
    {
        long* ra = base + BUSTER_PATTERNS_A(i);
        long* upvalue = upvalues[BUSTER_PATTERNS_B(i) & 3];
        long key = constants[BUSTER_PATTERNS_K(i)];
        long* slot = 0;
        if (upvalue[0] == 0x45)
        {
            slot = patterns_lookup(upvalue, key);
        }
        if (slot != 0)
        {
            *ra = *slot;
        }
        else
        {
            trap = patterns_miss(s, upvalue, key, ra);
        }
        if (trap != 0)
        {
            trap = patterns_hook(s, pc);
            base = s->base;
        }
        i = *pc++;
        goto* table[i & 3];
    }
spilled_add:
    base[BUSTER_PATTERNS_A(i)] += base[BUSTER_PATTERNS_B(i)] + constants[0] + upvalues[0][1] + constants[6] * upvalues[2][1] + (constants[7] ^ upvalues[3][1]) + trap;
    i = *pc++;
    goto* table[i & 3];
spilled_push:
    base[BUSTER_PATTERNS_A(i)] = constants[BUSTER_PATTERNS_B(i)] + constants[2] + upvalues[1][1] + constants[5] * upvalues[2][2] + (constants[4] ^ upvalues[3][2]) + trap;
    i = *pc++;
    goto* table[i & 3];
spilled_halt:
    return base[BUSTER_PATTERNS_A(i)];
}

// #2784: Lua's str_gsub, a loop that replaces a match through a call or copies a plain character and advances the
// source. Its body precedes its header in layout. The pattern waits in its slot until the call reads it, and its
// eviction after the reload stored it back into the same slot. #2834: the latch that joins n and lastmatch is laid out
// between the body and the header, and the body's ranges of the two took registers crossed against the header's, which
// each iteration swapped through r11; they now take their registers where the loop is entered.
struct patterns_buffer
{
    char* data;
    unsigned long size;
    unsigned long capacity;
};
const char* patterns_match(void* state, const char* s, const char* p);
void patterns_add_value(void* state, struct patterns_buffer* b, const char* s, const char* e, int tr);
void patterns_grow(struct patterns_buffer* b);

__attribute__((noinline)) long patterns_gsub(void* state, struct patterns_buffer* b, const char* src, unsigned long length, const char* p, long max_s, int tr)
{
    const char* end = src + length;
    const char* lastmatch = 0;
    const int anchor = *p == '^';
    long n = 0;
    if (anchor)
    {
        p += 1;
    }
    while (n < max_s)
    {
        const char* e = patterns_match(state, src, p);
        if (e != 0 && e != lastmatch)
        {
            n += 1;
            patterns_add_value(state, b, src, e, tr);
            src = lastmatch = e;
        }
        else if (src < end)
        {
            if (b->size >= b->capacity)
            {
                patterns_grow(b);
            }
            b->data[b->size++] = *src++;
        }
        else
        {
            break;
        }
        if (anchor)
        {
            break;
        }
    }
    while (src < end)
    {
        if (b->size >= b->capacity)
        {
            patterns_grow(b);
        }
        b->data[b->size++] = *src++;
    }
    return n;
}

struct patterns_pager
{
    int sector;
    long long page;
    unsigned pages;
    void* journal;
};
struct patterns_page
{
    struct patterns_pager* pager;
    unsigned number;
    unsigned short flags;
};
int patterns_journaled(void* journal, unsigned number);
int patterns_fetch_page(struct patterns_pager* pager, unsigned number, struct patterns_page** page);
struct patterns_page* patterns_find(struct patterns_pager* pager, unsigned number);

__attribute__((noinline)) long patterns_sector(struct patterns_page* page)
{
    struct patterns_pager* pager = page->pager;
    const unsigned per_sector = (unsigned)(pager->sector / pager->page);
    const unsigned first = ((page->number - 1) & ~(per_sector - 1)) + 1;
    int count = 0;
    int rc = 0;
    int sync = 0;
    if (page->number > pager->pages)
    {
        count = (int)(page->number - first) + 1;
    }
    for (int i = 0; i < count && rc == 0; i += 1)
    {
        const unsigned number = first + (unsigned)i;
        struct patterns_page* other;
        if (number == page->number || !patterns_journaled(pager->journal, number))
        {
            rc = patterns_fetch_page(pager, number, &other);
        }
        else if ((other = patterns_find(pager, number)) != 0)
        {
            if ((other->flags & 8) != 0)
            {
                sync = 1;
            }
        }
    }
    long touched = 0;
    if (sync)
    {
        for (int i = 0; i < count; i += 1)
        {
            touched += 1;
        }
    }
    return rc * 1000 + touched;
}

__attribute__((noinline)) long patterns_max(long a, long b)
{
    return a > b ? a : b;
}

__attribute__((noinline)) int patterns_clamp(int x)
{
    return x < 0 ? 0 : x > 255 ? 255 : x;
}

__attribute__((noinline)) long patterns_sum(const int* a, int n)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        if (a[i] > 128)
        {
            s += a[i];
        }
    }
    return s;
}

__attribute__((noinline)) int patterns_loaded(const int* p, int x, int y)
{
    return *p == 7 ? x : y;
}

__attribute__((noinline)) int patterns_loaded_other(const int* p, int q, int x, int y)
{
    return *p < q ? x : y;
}

__attribute__((noinline)) long patterns_mixed(int a, int b, long x, long y)
{
    return a < b ? x : y;
}

__attribute__((noinline)) long patterns_arms_signed(const int* p, long n)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        s += p[i] > 0 ? p[i] : 1;
    }
    return s;
}

__attribute__((noinline)) unsigned long patterns_arms_unsigned(const unsigned* p, long n)
{
    unsigned long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        s += p[i] > 7u ? p[i] : 1u;
    }
    return s;
}

__attribute__((noinline)) long patterns_arms_half(const unsigned short* p, long n)
{
    long s = 0;
    for (long i = 0; i < n; i += 1)
    {
        s += p[i] > 300 ? p[i] : 2;
    }
    return s;
}

__attribute__((noinline)) unsigned patterns_unsigned(unsigned a, unsigned b, unsigned x)
{
    return a >= b ? x : 0;
}

__attribute__((noinline)) int patterns_float_less(double a, double b, int x, int y)
{
    return a < b ? x : y;
}

__attribute__((noinline)) long patterns_float_not_greater(float a, float b, long x, long y)
{
    return !(a > b) ? x : y;
}

__attribute__((noinline)) long patterns_float_count(const double* p, int n, double t)
{
    long c = 0;
    for (int i = 0; i < n; i += 1)
    {
        if (p[i] >= t)
        {
            c += 3;
        }
        else
        {
            c -= 1;
        }
    }
    return c;
}

__attribute__((noinline)) int patterns_float_sign(double x)
{
    return x < 0 ? -1 : x > 0 ? 1 : 0;
}

__attribute__((noinline)) int patterns_float_equal(double a, double b, int x, int y)
{
    return a == b ? x : y;
}

__attribute__((noinline)) long patterns_float_unequal(float a, float b, long x)
{
    return a != b ? x : 0;
}

__attribute__((noinline)) long patterns_float_equal_sum(const double* p, int n, double t, long x, long y)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        s += p[i] == t ? x : y;
    }
    return s;
}

__attribute__((noinline)) long patterns_float_equal_count(const double* p, int n, double t)
{
    long c = 1;
    for (int i = 0; i < n; i += 1)
    {
        if (p[i] == t)
        {
            c = c * 3;
        }
        else
        {
            c = c + 1;
        }
    }
    return c;
}

__attribute__((noinline)) unsigned patterns_pair_integer(const int* p, int n, int t, unsigned initial)
{
    unsigned c = initial;
    for (int i = 0; i < n; i += 1)
    {
        if (p[i] == t)
        {
            c += 5;
        }
        else
        {
            c += 1;
        }
    }
    return c;
}

__attribute__((noinline)) unsigned long patterns_pair_float(const double* p, int n, double t, unsigned long initial)
{
    unsigned long c = initial;
    for (int i = 0; i < n; i += 1)
    {
        if (p[i] == t)
        {
            c += 5;
        }
        else
        {
            c += 1;
        }
    }
    return c;
}

__attribute__((noinline)) int patterns_float_last_unequal(const float* p, int n, float t)
{
    int last = -1;
    for (int i = 0; i < n; i += 1)
    {
        last = p[i] != t ? i : last;
    }
    return last;
}

typedef long long patterns_vector __attribute__((vector_size(64)));
typedef struct
{
    patterns_vector v;
} patterns_wrapper;
typedef union
{
    patterns_vector v;
    unsigned long long q[8];
} patterns_lanes;

__attribute__((noinline)) void patterns_whole_literal(patterns_wrapper* out, const patterns_vector* p)
{
    *out = (patterns_wrapper){ .v = *p };
}

__attribute__((noinline)) void patterns_whole_declaration(patterns_wrapper* out, const patterns_vector* p)
{
    patterns_wrapper r = { *p };
    *out = r;
}

__attribute__((noinline)) void patterns_whole_union(patterns_lanes* out, const patterns_vector* p)
{
    patterns_lanes r = { .v = *p };
    *out = r;
}

__attribute__((noinline)) unsigned long long patterns_whole_member(const patterns_vector* p)
{
    patterns_lanes r = { .v = *p };
    return r.q[3] ^ r.q[6];
}

// The override is the point: clang's -Winitializer-overrides would say so.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winitializer-overrides"
__attribute__((noinline)) void patterns_whole_override(patterns_lanes* out, const patterns_vector* p)
{
    patterns_lanes r = { .v = *p, .q[1] = 5 };
    *out = r;
}
#pragma clang diagnostic pop

__attribute__((noinline)) void patterns_whole_volatile(patterns_wrapper* out, const patterns_vector* p)
{
    volatile patterns_wrapper r = { *p };
    *out = r;
}

// #4232's conversions of constants, under FENV_ACCESS: an inexact one's rounding and inexact flag are the mode's at run
// time, so it stays a conversion; an exact one is its constant, which every mode gives.
#pragma STDC FENV_ACCESS ON
#define PATTERNS_CONVERT(name, from, to, value) \
    __attribute__((noinline)) to name(void) \
    { \
        from v = value; \
        return (to)v; \
    }
PATTERNS_CONVERT(patterns_convert_int, int, float, 16777217)
PATTERNS_CONVERT(patterns_convert_negative, int, float, -16777217)
PATTERNS_CONVERT(patterns_convert_int_max, int, float, 2147483647)
PATTERNS_CONVERT(patterns_convert_unsigned, unsigned, float, 4294967295u)
PATTERNS_CONVERT(patterns_convert_long, long long, double, 9007199254740993ll)
PATTERNS_CONVERT(patterns_convert_long_max, long long, double, 9223372036854775807ll)
PATTERNS_CONVERT(patterns_convert_unsigned_long, unsigned long long, double, 18446744073709551615ull)
PATTERNS_CONVERT(patterns_convert_unsigned_long_float, unsigned long long, float, 18446744073709551615ull)
PATTERNS_CONVERT(patterns_convert_exact, int, float, 16777216)
PATTERNS_CONVERT(patterns_convert_exact_minus_one, int, float, -1)
PATTERNS_CONVERT(patterns_convert_exact_minimum, long long, double, -9223372036854775807ll - 1)
PATTERNS_CONVERT(patterns_convert_exact_long, long long, double, 9007199254740992ll)
PATTERNS_CONVERT(patterns_convert_exact_zero, long long, double, 0)
PATTERNS_CONVERT(patterns_convert_exact_unsigned, unsigned, double, 4294967295u)
#undef PATTERNS_CONVERT
#pragma STDC FENV_ACCESS OFF

// #4235's truncations at this unit's x86-64, which has no unsigned truncation: the software sequence.
__attribute__((noinline)) unsigned long long patterns_truncate_double_baseline(double v)
{
    return (unsigned long long)v;
}

__attribute__((noinline)) unsigned long long patterns_truncate_float_baseline(float v)
{
    return (unsigned long long)v;
}

#elif defined(BUSTER_TIER1_PATTERNS_MASK_SUBJECT)

#include <immintrin.h>

// Each comparison's result is a C integer before the blend converts it back to the same mask type. Pointer arguments
// keep vector ABI transport out of the fixture. These features are part of the compiler's required host ISA.
#define BUSTER_PATTERNS_MASK_TARGET __attribute__((noinline, target("avx512f,avx512bw,avx512dq,avx512vl,avx512vbmi2")))

BUSTER_PATTERNS_MASK_TARGET void patterns_mask8_blend(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask8 mask = _mm512_cmpeq_epi64_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi64(mask, x, y));
}

BUSTER_PATTERNS_MASK_TARGET void patterns_mask16_blend(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask16 mask = _mm512_cmpeq_epi32_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi32(mask, x, y));
}

BUSTER_PATTERNS_MASK_TARGET void patterns_mask32_blend(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask32 mask = _mm512_cmpeq_epi16_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi16(mask, x, y));
}

BUSTER_PATTERNS_MASK_TARGET void patterns_mask64_blend(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask64 mask = _mm512_cmpeq_epi8_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi8(mask, x, y));
}

BUSTER_PATTERNS_MASK_TARGET void patterns_mask64_compress(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask64 mask = _mm512_cmpeq_epi8_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_maskz_compress_epi8(mask, y));
}

// The integer result remains live alongside two masked consumers. Removing its conversion would change the return.
BUSTER_PATTERNS_MASK_TARGET unsigned long long patterns_mask64_shared(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask64 mask = _mm512_cmpeq_epi8_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi8(mask, x, y));
    _mm512_storeu_si512((unsigned char*)out + 64, _mm512_maskz_compress_epi8(mask, y));
    return mask;
}

BUSTER_PATTERNS_MASK_TARGET void patterns_mask64_xor(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask64 mask = _mm512_cmpeq_epi8_mask(x, _mm512_setzero_si512()) ^ 0x8101000080008001ull;
    _mm512_storeu_si512(out, _mm512_mask_blend_epi8(mask, x, y));
}

// The high 56 comparison bits must not survive a C truncation followed by zero extension.
BUSTER_PATTERNS_MASK_TARGET void patterns_mask64_narrow(void* out, const void* a, const void* b)
{
    const __m512i x = _mm512_loadu_si512(a);
    const __m512i y = _mm512_loadu_si512(b);
    const __mmask8 mask = (__mmask8)_mm512_cmpeq_epi8_mask(x, _mm512_setzero_si512());
    _mm512_storeu_si512(out, _mm512_mask_blend_epi8((__mmask64)mask, x, y));
}

// #4235's truncations at this unit's x86-64-v4: AVX512F's vcvttsd2usi or vcvttss2usi alone, from a register or, the load
// folded, from memory, then the return (clang's 7 bytes, where the software sequence takes 61).
__attribute__((noinline)) unsigned long long patterns_truncate_double(double v)
{
    return (unsigned long long)v;
}

__attribute__((noinline)) unsigned long long patterns_truncate_float(float v)
{
    return (unsigned long long)v;
}

__attribute__((noinline)) unsigned long long patterns_truncate_double_load(const double* p)
{
    return (unsigned long long)*p;
}

__attribute__((noinline)) unsigned long long patterns_truncate_float_load(const float* p)
{
    return (unsigned long long)*p;
}

#elif defined(BUSTER_TIER1_CONSTRUCT_SUBJECT)

typedef unsigned long long patterns_u64x8 __attribute__((vector_size(64)));
typedef unsigned int patterns_u32x16 __attribute__((vector_size(64)));
typedef unsigned short patterns_u16x32 __attribute__((vector_size(64)));
typedef unsigned char patterns_u8x64 __attribute__((vector_size(64)));

__attribute__((noinline)) void patterns_construct_lane0(patterns_u64x8* out, unsigned long long x)
{
    *out = (patterns_u64x8){ x };
}

__attribute__((noinline)) void patterns_construct_pair(patterns_u64x8* out, unsigned long long x, unsigned long long y)
{
    *out = (patterns_u64x8){ x, y, x, y, x, y, x, y };
}

// Intrinsic-style wrappers introduce their construction through inline expansion instead of the caller's own IR.
static __attribute__((always_inline)) inline patterns_u64x8 patterns_construct_inline_value(unsigned long long x, unsigned long long y)
{
    return (patterns_u64x8){ x, y };
}

__attribute__((noinline)) void patterns_construct_inlined(patterns_u64x8* out, unsigned long long x, unsigned long long y)
{
    *out = patterns_construct_inline_value(x, y);
}

__attribute__((noinline)) void patterns_construct_mixed(patterns_u64x8* out, unsigned long long x, unsigned long long y)
{
    *out = (patterns_u64x8){ 0x0123456789abcdefull, x, 0, ~0ull, y, 0x8000000000000000ull, x, 0 };
}

// A pointer keeps the ABI's stack arguments out of the construction's stack-memory shape check. Permuting its lanes
// prevents a whole-vector load of the source from satisfying the fixture in place of distinct scalar construction.
__attribute__((noinline)) void patterns_construct_all(patterns_u64x8* out, const unsigned long long* p)
{
    *out = (patterns_u64x8){ p[0], p[2], p[4], p[6], p[1], p[3], p[5], p[7] };
}

__attribute__((noinline)) void patterns_construct_ends(patterns_u64x8* out, unsigned long long x, unsigned long long y)
{
    *out = (patterns_u64x8){ x, 0, 0, 0, 0, 0, 0, y };
}

__attribute__((noinline)) void patterns_construct_splat(patterns_u64x8* out, unsigned long long x)
{
    *out = (patterns_u64x8){ x, x, x, x, x, x, x, x };
}

__attribute__((noinline)) void patterns_construct_constant(patterns_u64x8* out)
{
    *out = (patterns_u64x8){ 0, 1, ~0ull, 0x8000000000000000ull, 0x0123456789abcdefull, 0, 1, 9 };
}

__attribute__((noinline)) void patterns_construct_u32(patterns_u32x16* out, unsigned int x, unsigned int y)
{
    *out = (patterns_u32x16){ x, 0, y, 0x80000000u };
}

__attribute__((noinline)) void patterns_construct_u16(patterns_u16x32* out, unsigned short x, unsigned short y)
{
    *out = (patterns_u16x32){ x, 0, y, 0x8000u };
}

__attribute__((noinline)) void patterns_construct_u8(patterns_u8x64* out, unsigned char x, unsigned char y)
{
    *out = (patterns_u8x64){ x, 0, y, 0x80u };
}

// Eight separate volatile reads must remain even though all read the same address. Their count is checked in the
// disassembly as well as their bytes being checked natively.
__attribute__((noinline)) void patterns_construct_volatile(patterns_u64x8* out, const volatile unsigned long long* p)
{
    *out = (patterns_u64x8){ *p, *p, *p, *p, *p, *p, *p, *p };
}

__attribute__((noinline)) void patterns_construct_effects(patterns_u64x8* out, volatile unsigned long long* p, unsigned long long x)
{
    const unsigned long long a = *p;
    *p = a + 1;
    const unsigned long long b = *p;
    *p = b + 1;
    *out = (patterns_u64x8){ a, x, b, x, 0, 0, 0, 0 };
}

void patterns_construct_mutate(patterns_u64x8* p, unsigned long long x);
unsigned long long patterns_construct_step(volatile unsigned long long* p);

__attribute__((noinline)) void patterns_construct_call(patterns_u64x8* out, volatile unsigned long long* p, unsigned long long x, unsigned long long y)
{
    *out = (patterns_u64x8){ x, patterns_construct_step(p), y };
}

__attribute__((noinline)) void patterns_construct_escape(patterns_u64x8* out, unsigned long long x, unsigned long long y)
{
    patterns_u64x8 value = { x };
    patterns_construct_mutate(&value, y);
    *out = value;
}

// #3479: a vectorized loop over an int index, called with few elements. The prefix puts it in this Zen 5 unit. The
// scalar loop that its short calls run must keep its index unextended and its values in registers, as it does without
// the vector loop, and the masked tail's mask must take no shift by cl.
__attribute__((noinline)) void patterns_construct_short_clamp(int* d, const int* a, int lo, int hi, int n)
{
    for (int i = 0; i < n; i += 1)
    {
        const int v = a[i];
        d[i] = v < lo ? lo : v > hi ? hi : v;
    }
}

#elif defined(BUSTER_TIER1_PATTERNS_ORACLE)

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <xmmintrin.h>

extern volatile unsigned long patterns_taken;
long patterns_and(long a, long b, long c);
long patterns_or(long a, long b, long c);
long patterns_not_and(const long* p, long n);
long patterns_chain(long a, long b, long c, long d);
long patterns_flag(const long* p, long n, long k);
struct patterns_record
{
    signed char byte;
    short word;
    int dword;
    long qword;
    long negative;
    void* pointer;
};
void patterns_store(struct patterns_record* r);
int patterns_field(const unsigned int* code, const int* table);
char* patterns_scale(char* p, unsigned long n);
long patterns_dispatch(const unsigned char* code, long* stack);
long patterns_fetch(const unsigned int* pc, long* stack);
long patterns_skip(const unsigned char* text, long skipped, long counted);
struct patterns_frame
{
    const unsigned int* savedpc;
    long* base;
    long hook;
};
long patterns_frame(const struct patterns_frame* frame);
struct patterns_index
{
    int on_error;
    struct patterns_index* next;
};
void patterns_relink(struct patterns_index** list);
long patterns_max(long a, long b);
int patterns_clamp(int x);
long patterns_sum(const int* a, int n);
int patterns_loaded(const int* p, int x, int y);
int patterns_loaded_other(const int* p, int q, int x, int y);
long patterns_mixed(int a, int b, long x, long y);
unsigned patterns_unsigned(unsigned a, unsigned b, unsigned x);
long patterns_arms_signed(const int* p, long n);
unsigned long patterns_arms_unsigned(const unsigned* p, long n);
long patterns_arms_half(const unsigned short* p, long n);
int patterns_float_less(double a, double b, int x, int y);
long patterns_float_not_greater(float a, float b, long x, long y);
long patterns_float_count(const double* p, int n, double t);
int patterns_float_sign(double x);
int patterns_float_equal(double a, double b, int x, int y);
long patterns_float_unequal(float a, float b, long x);
long patterns_float_equal_sum(const double* p, int n, double t, long x, long y);
long patterns_float_equal_count(const double* p, int n, double t);
unsigned patterns_pair_integer(const int* p, int n, int t, unsigned initial);
unsigned long patterns_pair_float(const double* p, int n, double t, unsigned long initial);
int patterns_float_last_unequal(const float* p, int n, float t);
struct patterns_state
{
    long* base;
    const long* constants;
    long** upvalues;
    long trap;
};
long patterns_spilled(struct patterns_state* s, const unsigned int* pc);
struct patterns_buffer
{
    char* data;
    unsigned long size;
    unsigned long capacity;
};
long patterns_gsub(void* state, struct patterns_buffer* b, const char* src, unsigned long length, const char* p, long max_s, int tr);
struct patterns_pager
{
    int sector;
    long long page;
    unsigned pages;
    void* journal;
};
struct patterns_page
{
    struct patterns_pager* pager;
    unsigned number;
    unsigned short flags;
};
long patterns_sector(struct patterns_page* page);
typedef long long patterns_vector __attribute__((vector_size(64)));
typedef struct
{
    patterns_vector v;
} patterns_wrapper;
typedef union
{
    patterns_vector v;
    unsigned long long q[8];
} patterns_lanes;
void patterns_whole_literal(patterns_wrapper* out, const patterns_vector* p);
void patterns_whole_declaration(patterns_wrapper* out, const patterns_vector* p);
void patterns_whole_union(patterns_lanes* out, const patterns_vector* p);
unsigned long long patterns_whole_member(const patterns_vector* p);
void patterns_whole_override(patterns_lanes* out, const patterns_vector* p);
void patterns_whole_volatile(patterns_wrapper* out, const patterns_vector* p);
void patterns_mask8_blend(void* out, const void* a, const void* b);
void patterns_mask16_blend(void* out, const void* a, const void* b);
void patterns_mask32_blend(void* out, const void* a, const void* b);
void patterns_mask64_blend(void* out, const void* a, const void* b);
void patterns_mask64_compress(void* out, const void* a, const void* b);
unsigned long long patterns_mask64_shared(void* out, const void* a, const void* b);
void patterns_mask64_xor(void* out, const void* a, const void* b);
void patterns_mask64_narrow(void* out, const void* a, const void* b);
typedef unsigned long long patterns_u64x8 __attribute__((vector_size(64)));
typedef unsigned int patterns_u32x16 __attribute__((vector_size(64)));
typedef unsigned short patterns_u16x32 __attribute__((vector_size(64)));
typedef unsigned char patterns_u8x64 __attribute__((vector_size(64)));
void patterns_construct_lane0(patterns_u64x8* out, unsigned long long x);
void patterns_construct_pair(patterns_u64x8* out, unsigned long long x, unsigned long long y);
void patterns_construct_inlined(patterns_u64x8* out, unsigned long long x, unsigned long long y);
void patterns_construct_mixed(patterns_u64x8* out, unsigned long long x, unsigned long long y);
void patterns_construct_all(patterns_u64x8* out, const unsigned long long* p);
void patterns_construct_ends(patterns_u64x8* out, unsigned long long x, unsigned long long y);
void patterns_construct_splat(patterns_u64x8* out, unsigned long long x);
void patterns_construct_constant(patterns_u64x8* out);
void patterns_construct_u32(patterns_u32x16* out, unsigned int x, unsigned int y);
void patterns_construct_u16(patterns_u16x32* out, unsigned short x, unsigned short y);
void patterns_construct_u8(patterns_u8x64* out, unsigned char x, unsigned char y);
void patterns_construct_volatile(patterns_u64x8* out, const volatile unsigned long long* p);
void patterns_construct_effects(patterns_u64x8* out, volatile unsigned long long* p, unsigned long long x);
void patterns_construct_call(patterns_u64x8* out, volatile unsigned long long* p, unsigned long long x, unsigned long long y);
void patterns_construct_escape(patterns_u64x8* out, unsigned long long x, unsigned long long y);
void patterns_construct_short_clamp(int* d, const int* a, int lo, int hi, int n);

unsigned long long patterns_construct_step(volatile unsigned long long* p)
{
    const unsigned long long before = *p;
    *p = before + 0x100000001ull;
    return before ^ 0xfedcba9876543210ull;
}

void patterns_construct_mutate(patterns_u64x8* p, unsigned long long x)
{
    (*p)[0] ^= 0x8000000000000000ull;
    (*p)[7] = x;
}

// Specify the expected little-endian lane bytes without a vector initializer or a vector load/store in the oracle.
static bool patterns_construct_bytes(const char* name, const void* actual, const unsigned long long* lanes, unsigned width)
{
    unsigned char expected[64];
    for (unsigned b = 0; b < sizeof(expected); b += 1)
    {
        expected[b] = (unsigned char)(lanes[b / width] >> ((b % width) * 8));
    }
    const bool valid = memcmp(actual, expected, sizeof(expected)) == 0;
    if (!valid)
    {
        const unsigned char* bytes = actual;
        unsigned first = 0;
        while (first < sizeof(expected) && bytes[first] == expected[first])
        {
            first += 1;
        }
        if (first < sizeof(expected))
        {
            fprintf(stderr, "vector construction %s byte %u: expected=%02x actual=%02x\n", name, first, expected[first], bytes[first]);
        }
    }
    return valid;
}

// #3479's short clamp at lengths around its vector's 16 lanes and its masked tail, and negative ones: the elements past
// the length stay as they were.
static bool patterns_short_runs(void)
{
    static const int lengths[] = { INT_MIN, -17, -1, 0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 32, 33, 47, 64, 100 };
    int source[128];
    int result[128];
    bool valid = true;
    for (unsigned i = 0; i < sizeof(source) / sizeof(source[0]); i += 1)
    {
        source[i] = (int)((i * 2654435761u) >> 4) - 0x4000000;
    }
    for (unsigned l = 0; l < sizeof(lengths) / sizeof(lengths[0]); l += 1)
    {
        const int n = lengths[l];
        const int lo = -0x1000000;
        const int hi = 0x2000000;
        memset(result, 0x5a, sizeof(result));
        patterns_construct_short_clamp(result, source, lo, hi, n);
        for (int i = 0; i < 128; i += 1)
        {
            const int v = source[i];
            const int expected = i < n ? (v < lo ? lo : v > hi ? hi : v) : 0x5a5a5a5a;
            valid = result[i] == expected && valid;
        }
    }
    puts(valid ? "Tier 1 short vectorized calls: pass" : "Tier 1 short vectorized calls: FAIL");
    return valid;
}

static bool patterns_construct_runs(void)
{
    static const unsigned long long inputs[] = {
        0,
        1,
        ~0ull,
        0x8000000000000000ull,
        0x0123456789abcdefull,
        0xfedcba9876543210ull,
        0x80ff800080008000ull,
        0x7f007fff7fffffffull,
    };
    bool valid = true;
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i += 1)
    {
        const unsigned long long x = inputs[i];
        for (unsigned j = 0; j < sizeof(inputs) / sizeof(inputs[0]); j += 1)
        {
            const unsigned long long y = inputs[j];
            patterns_u64x8 result;
            unsigned long long lanes[64] = { x };
            memset(&result, 0x5a, sizeof(result));
            patterns_construct_lane0(&result, x);
            valid = patterns_construct_bytes("lane0", &result, lanes, 8) && valid;

            lanes[1] = y;
            patterns_construct_inlined(&result, x, y);
            valid = patterns_construct_bytes("inlined", &result, lanes, 8) && valid;

            for (unsigned l = 0; l < 8; l += 1)
            {
                lanes[l] = (l & 1) != 0 ? y : x;
            }
            patterns_construct_pair(&result, x, y);
            valid = patterns_construct_bytes("pair", &result, lanes, 8) && valid;

            lanes[0] = 0x0123456789abcdefull;
            lanes[1] = x;
            lanes[2] = 0;
            lanes[3] = ~0ull;
            lanes[4] = y;
            lanes[5] = 0x8000000000000000ull;
            lanes[6] = x;
            lanes[7] = 0;
            patterns_construct_mixed(&result, x, y);
            valid = patterns_construct_bytes("mixed", &result, lanes, 8) && valid;

            unsigned long long source[8];
            for (unsigned l = 0; l < 8; l += 1)
            {
                source[l] = inputs[(i + l) % 8] ^ y;
            }
            for (unsigned l = 0; l < 8; l += 1)
            {
                lanes[l] = source[(l % 4) * 2 + l / 4];
            }
            patterns_construct_all(&result, source);
            valid = patterns_construct_bytes("all", &result, lanes, 8) && valid;

            memset(lanes, 0, sizeof(lanes));
            lanes[0] = x;
            lanes[7] = y;
            patterns_construct_ends(&result, x, y);
            valid = patterns_construct_bytes("ends", &result, lanes, 8) && valid;

            for (unsigned l = 0; l < 8; l += 1)
            {
                lanes[l] = x;
            }
            patterns_construct_splat(&result, x);
            valid = patterns_construct_bytes("splat", &result, lanes, 8) && valid;
            volatile unsigned long long observed = x;
            patterns_construct_volatile(&result, &observed);
            valid = patterns_construct_bytes("volatile", &result, lanes, 8) && observed == x && valid;

            memset(lanes, 0, sizeof(lanes));
            lanes[0] = x;
            lanes[1] = y;
            lanes[2] = x + 1;
            lanes[3] = y;
            patterns_construct_effects(&result, &observed, y);
            valid = patterns_construct_bytes("effects", &result, lanes, 8) && observed == x + 2 && valid;

            memset(lanes, 0, sizeof(lanes));
            observed = x;
            lanes[0] = x;
            lanes[1] = x ^ 0xfedcba9876543210ull;
            lanes[2] = y;
            patterns_construct_call(&result, &observed, x, y);
            valid = patterns_construct_bytes("call", &result, lanes, 8) && observed == x + 0x100000001ull && valid;

            memset(lanes, 0, sizeof(lanes));
            lanes[0] = x ^ 0x8000000000000000ull;
            lanes[7] = y;
            patterns_construct_escape(&result, x, y);
            valid = patterns_construct_bytes("escape", &result, lanes, 8) && valid;

            memset(lanes, 0, sizeof(lanes));
            lanes[0] = x;
            lanes[2] = y;
            patterns_u32x16 dwords;
            lanes[3] = 0x80000000u;
            patterns_construct_u32(&dwords, (unsigned int)x, (unsigned int)y);
            valid = patterns_construct_bytes("u32", &dwords, lanes, 4) && valid;
            patterns_u16x32 words;
            lanes[3] = 0x8000u;
            patterns_construct_u16(&words, (unsigned short)x, (unsigned short)y);
            valid = patterns_construct_bytes("u16", &words, lanes, 2) && valid;
            patterns_u8x64 bytes;
            lanes[3] = 0x80u;
            patterns_construct_u8(&bytes, (unsigned char)x, (unsigned char)y);
            valid = patterns_construct_bytes("u8", &bytes, lanes, 1) && valid;
        }
    }
    patterns_u64x8 constant;
    const unsigned long long lanes[8] = { 0, 1, ~0ull, 0x8000000000000000ull, 0x0123456789abcdefull, 0, 1, 9 };
    patterns_construct_constant(&constant);
    valid = patterns_construct_bytes("constant", &constant, lanes, 8) && valid;
    puts(valid ? "Tier 1 vector construction bytes/effects: pass" : "Tier 1 vector construction bytes/effects: FAIL");
    return valid;
}

#define BUSTER_PATTERNS_A(i) (((i) >> 2) & 7)
#define BUSTER_PATTERNS_B(i) (((i) >> 5) & 7)
#define BUSTER_PATTERNS_K(i) (((i) >> 8) & 7)
#define BUSTER_PATTERNS_WORD(operation, a, b, k) ((unsigned int)(operation) | (unsigned int)(a) << 2 | (unsigned int)(b) << 5 | (unsigned int)(k) << 8)

// patterns_spilled's callees: a hit for a key that isn't negative, a miss that stores its own result and asks for the
// hook where the key is odd, and a hook that counts its calls and the instructions they come after.
static unsigned long spilled_calls;
static long spilled_positions;
static const unsigned int* spilled_program;

long* patterns_lookup(long* table, long key)
{
    spilled_calls += 1;
    return key >= 0 ? &table[1 + (key & 1)] : 0;
}

long patterns_miss(struct patterns_state* s, long* table, long key, long* ra)
{
    spilled_calls += 1;
    *ra = key * 3 + table[0] + (s->base == ra);
    return key & 1;
}

long patterns_hook(struct patterns_state* s, const unsigned int* pc)
{
    spilled_calls += 1;
    spilled_positions += pc - spilled_program;
    return s->trap;
}

// patterns_spilled's semantics by a switch, for Clang to compile.
static long spilled_reference(struct patterns_state* s, const unsigned int* pc)
{
    long* base = s->base;
    const long* constants = s->constants;
    long** upvalues = s->upvalues;
    long trap = s->trap;
    long result = 0;
    bool running = true;
    while (running)
    {
        const unsigned int i = *pc++;
        switch (i & 3)
        {
        case 0:
        {
            long* ra = base + BUSTER_PATTERNS_A(i);
            long* upvalue = upvalues[BUSTER_PATTERNS_B(i) & 3];
            const long key = constants[BUSTER_PATTERNS_K(i)];
            long* slot = upvalue[0] == 0x45 ? patterns_lookup(upvalue, key) : 0;
            if (slot != 0)
            {
                *ra = *slot;
            }
            else
            {
                trap = patterns_miss(s, upvalue, key, ra);
            }
            if (trap != 0)
            {
                trap = patterns_hook(s, pc);
                base = s->base;
            }
            break;
        }
        case 1:
            base[BUSTER_PATTERNS_A(i)] += base[BUSTER_PATTERNS_B(i)] + constants[0] + upvalues[0][1] + constants[6] * upvalues[2][1] + (constants[7] ^ upvalues[3][1]) + trap;
            break;
        case 3:
            base[BUSTER_PATTERNS_A(i)] = constants[BUSTER_PATTERNS_B(i)] + constants[2] + upvalues[1][1] + constants[5] * upvalues[2][2] + (constants[4] ^ upvalues[3][2]) + trap;
            break;
        default:
            result = base[BUSTER_PATTERNS_A(i)];
            running = false;
            break;
        }
    }
    return result;
}

// One run of patterns_spilled or its reference over fresh state: the result, the registers' final values and the calls.
static bool spilled_run(bool reference, long* result, long* registers, unsigned long* calls, long* positions)
{
    static const unsigned int program[] = {
        BUSTER_PATTERNS_WORD(0, 1, 0, 2),
        BUSTER_PATTERNS_WORD(0, 2, 1, 3),
        BUSTER_PATTERNS_WORD(3, 3, 4, 0),
        BUSTER_PATTERNS_WORD(1, 1, 3, 0),
        BUSTER_PATTERNS_WORD(0, 4, 2, 1),
        BUSTER_PATTERNS_WORD(1, 4, 1, 0),
        BUSTER_PATTERNS_WORD(0, 5, 3, 3),
        BUSTER_PATTERNS_WORD(1, 5, 4, 0),
        BUSTER_PATTERNS_WORD(2, 4, 0, 0),
    };
    static const long constants[8] = { 2, -7, 5, 8, 11, -3, 4, 6 };
    long tables[4][4] = {
        { 0x45, 10, 20, 30 },
        { 3, 40, 50, 60 },
        { 0x45, 70, 80, 90 },
        { 0x45, 100, 110, 120 },
    };
    long* upvalues[4] = { tables[0], tables[1], tables[2], tables[3] };
    for (unsigned r = 0; r < 8; r += 1)
    {
        registers[r] = (long)r * 1000 + 1;
    }
    struct patterns_state state = {
        .base = registers,
        .constants = constants,
        .upvalues = upvalues,
        .trap = 0,
    };
    spilled_program = program;
    spilled_calls = 0;
    spilled_positions = 0;
    *result = reference ? spilled_reference(&state, program) : patterns_spilled(&state, program);
    *calls = spilled_calls;
    *positions = spilled_positions;
    return state.base == registers;
}

// patterns_gsub's callees: a match of a run of the pattern's character, a replacement that appends `<`, the run's length
// and the replacement's digit, `>`, and a buffer that grows in steps up to its storage. Each counts its calls, twice
// with a state.
#define BUSTER_PATTERNS_GSUB_STORAGE 256
static unsigned long gsub_calls;
void patterns_grow(struct patterns_buffer* b);

const char* patterns_match(void* state, const char* s, const char* p)
{
    gsub_calls += 1 + (state != 0);
    const char* e = s;
    while (*p != 0 && *e == *p)
    {
        e += 1;
    }
    return e != s ? e : 0;
}

void patterns_add_value(void* state, struct patterns_buffer* b, const char* s, const char* e, int tr)
{
    gsub_calls += 1 + (state != 0);
    const char text[] = { '<', (char)('0' + (e - s)), (char)('0' + tr), '>' };
    for (unsigned i = 0; i < sizeof(text); i += 1)
    {
        if (b->size >= b->capacity)
        {
            patterns_grow(b);
        }
        b->data[b->size++] = text[i];
    }
}

void patterns_grow(struct patterns_buffer* b)
{
    gsub_calls += 1;
    b->capacity = b->capacity * 2 < BUSTER_PATTERNS_GSUB_STORAGE ? b->capacity * 2 : BUSTER_PATTERNS_GSUB_STORAGE;
}

// patterns_gsub's semantics, for Clang to compile.
static long gsub_reference(void* state, struct patterns_buffer* b, const char* src, unsigned long length, const char* p, long max_s, int tr)
{
    const char* end = src + length;
    const char* lastmatch = 0;
    const bool anchor = *p == '^';
    p += anchor;
    long n = 0;
    bool running = true;
    while (running && n < max_s)
    {
        const char* e = patterns_match(state, src, p);
        if (e != 0 && e != lastmatch)
        {
            n += 1;
            patterns_add_value(state, b, src, e, tr);
            src = lastmatch = e;
        }
        else if (src < end)
        {
            if (b->size >= b->capacity)
            {
                patterns_grow(b);
            }
            b->data[b->size++] = *src++;
        }
        else
        {
            running = false;
        }
        running = running && !anchor;
    }
    while (src < end)
    {
        if (b->size >= b->capacity)
        {
            patterns_grow(b);
        }
        b->data[b->size++] = *src++;
    }
    return n;
}

// patterns_skip's semantics, for Clang to compile.
static long skip_reference(const unsigned char* text, long skipped, long counted)
{
    const unsigned char* z = text;
    while (*z != 0 && skipped != 0)
    {
        const unsigned char lead = *z;
        z += 1;
        while (lead >= 0xc0 && (*z & 0xc0) == 0x80)
        {
            z += 1;
        }
        skipped -= 1;
    }
    const unsigned char* start = z;
    for (; *z != 0 && counted != 0; counted -= 1)
    {
        const unsigned char lead = *z;
        z += 1;
        while (lead >= 0xc0 && (*z & 0xc0) == 0x80)
        {
            z += 1;
        }
    }
    return (start - text) * 1000 + (z - start);
}

// patterns_skip against its reference on ASCII, two-, three- and four-byte characters, stray continuation bytes and an
// empty text, at counts that stop before, at and past the text's end, and negative ones, which stop at its end.
static bool skip_runs(void)
{
    static const char* const texts[] = { "", "abc", "\xc3\xa9t\xc3\xa9", "\xe2\x82\xac" "1" "\xf0\x9f\x98\x80x", "\x80\x80" "a" "\xc3", "a\xc3\xa9\x80\x80" "b" };
    static const long counts[] = { 0, 1, 2, 3, 5, 100, -1 };
    bool valid = true;
    for (unsigned i = 0; i < sizeof(texts) / sizeof(texts[0]); i += 1)
    {
        for (unsigned j = 0; j < sizeof(counts) / sizeof(counts[0]); j += 1)
        {
            for (unsigned k = 0; k < sizeof(counts) / sizeof(counts[0]); k += 1)
            {
                const unsigned char* text = (const unsigned char*)texts[i];
                valid = patterns_skip(text, counts[j], counts[k]) == skip_reference(text, counts[j], counts[k]) && valid;
            }
        }
    }
    return valid;
}

// patterns_frame's hook, which counts its calls and sums the offsets of the pcs it sees from the program's start.
static unsigned long frame_hooks;
static long frame_hooked;
static const unsigned int* frame_program;

void patterns_frame_hook(const struct patterns_frame* frame, const unsigned int* pc)
{
    frame_hooks += frame->hook != 0;
    frame_hooked += pc - frame_program;
}

// patterns_frame's semantics, for Clang to compile.
static long frame_reference(const struct patterns_frame* frame)
{
    const unsigned int* pc = frame->savedpc;
    long* base = frame->base;
    long sp = 0;
    for (;;)
    {
        const unsigned int i = *pc++;
        switch (i & 3)
        {
        case 0:
            base[sp - 2] += base[sp - 1];
            sp -= 1;
            break;
        case 1:
            base[sp] = (long)(i >> 2);
            sp += 1;
            break;
        case 2:
            return base[sp - 1];
        default:
            pc += (int)i >> 2;
            if (frame->hook != 0)
            {
                patterns_frame_hook(frame, pc);
            }
            break;
        }
    }
}

// patterns_frame against its reference, with and without the hook, from the program's start and from its sixth word:
// push 6, jump forward to push 7, jump back to push 4, add, halt. Pc moves forward and backward.
static bool frame_runs(void)
{
    static const unsigned int program[] = {
        6u << 2 | 1,
        3u << 2 | 3,
        4u << 2 | 1,
        0,
        2,
        7u << 2 | 1,
        (unsigned int)(-5 * 4) | 3,
    };
    bool valid = true;
    frame_program = program;
    for (long hook = 0; hook < 2; hook += 1)
    {
        for (unsigned start = 0; start < 2; start += 1)
        {
            long results[2];
            unsigned long hooks[2];
            long hooked[2];
            for (unsigned reference = 0; reference < 2; reference += 1)
            {
                long stack[8] = { 0 };
                const struct patterns_frame frame = { .savedpc = program + start * 5, .base = stack, .hook = hook };
                frame_hooks = 0;
                frame_hooked = 0;
                results[reference] = reference != 0 ? frame_reference(&frame) : patterns_frame(&frame);
                hooks[reference] = frame_hooks;
                hooked[reference] = frame_hooked;
            }
            valid = results[0] == results[1] && hooks[0] == hooks[1] && hooked[0] == hooked[1] && valid;
        }
    }
    return valid;
}

// patterns_relink against its reference on lists of up to six entries, every subset of which replaces on conflict: the
// same order of entries afterwards.
static void relink_reference(struct patterns_index** list)
{
    struct patterns_index** from = list;
    while (*from != 0 && (*from)->on_error != 5)
    {
        from = &(*from)->next;
    }
    struct patterns_index* moved = *from;
    if (moved != 0)
    {
        while (moved->next != 0 && moved->next->on_error != 5)
        {
            struct patterns_index* next = moved->next;
            *from = next;
            moved->next = next->next;
            next->next = moved;
            from = &next->next;
        }
    }
}

static bool relink_runs(void)
{
    bool valid = true;
    for (unsigned length = 0; length <= 6; length += 1)
    {
        for (unsigned replacing = 0; replacing < 1u << length; replacing += 1)
        {
            struct patterns_index entries[2][6];
            struct patterns_index* lists[2];
            for (unsigned reference = 0; reference < 2; reference += 1)
            {
                for (unsigned e = 0; e < length; e += 1)
                {
                    entries[reference][e].on_error = (replacing >> e) & 1 ? 5 : (int)e;
                    entries[reference][e].next = e + 1 < length ? &entries[reference][e + 1] : 0;
                }
                lists[reference] = length != 0 ? &entries[reference][0] : 0;
                if (reference != 0)
                {
                    relink_reference(&lists[reference]);
                }
                else
                {
                    patterns_relink(&lists[reference]);
                }
            }
            const struct patterns_index* walks[2] = { lists[0], lists[1] };
            while (walks[0] != 0 && walks[1] != 0)
            {
                valid = walks[0] - entries[0] == walks[1] - entries[1] && valid;
                walks[0] = walks[0]->next;
                walks[1] = walks[1]->next;
            }
            valid = walks[0] == 0 && walks[1] == 0 && valid;
        }
    }
    return valid;
}

// patterns_gsub against its reference on each source, pattern and limit: the same count, text, buffer and calls.
static bool gsub_runs(void)
{
    static const char* const sources[] = { "", "aab-ab--b", "bbbb", "a-b-a-b-aaa", "--ab" };
    static const char* const patterns[] = { "a", "^a", "b", "-", "^-", "z" };
    static const long limits[] = { 0, 1, 2, 100 };
    bool valid = true;
    for (unsigned i = 0; i < sizeof(sources) / sizeof(sources[0]); i += 1)
    {
        for (unsigned j = 0; j < sizeof(patterns) / sizeof(patterns[0]); j += 1)
        {
            for (unsigned k = 0; k < sizeof(limits) / sizeof(limits[0]); k += 1)
            {
                char storage[2][BUSTER_PATTERNS_GSUB_STORAGE];
                struct patterns_buffer buffers[2];
                long counts[2];
                unsigned long calls[2];
                for (unsigned reference = 0; reference < 2; reference += 1)
                {
                    memset(storage[reference], 0, sizeof(storage[reference]));
                    buffers[reference] = (struct patterns_buffer){ .data = storage[reference], .size = 0, .capacity = 4 };
                    gsub_calls = 0;
                    void* state = k == 2 ? &buffers[reference] : 0;
                    const unsigned long length = strlen(sources[i]);
                    const int tr = (int)(i + j) % 10;
                    counts[reference] = reference != 0 ? gsub_reference(state, &buffers[reference], sources[i], length, patterns[j], limits[k], tr) :
                                                         patterns_gsub(state, &buffers[reference], sources[i], length, patterns[j], limits[k], tr);
                    calls[reference] = gsub_calls;
                }
                valid = counts[0] == counts[1] && calls[0] == calls[1] && buffers[0].size == buffers[1].size && buffers[0].capacity == buffers[1].capacity &&
                        memcmp(storage[0], storage[1], sizeof(storage[0])) == 0 && valid;
            }
        }
    }
    return valid;
}

// patterns_sector's callees: a journal that holds every third page, a fetch that fails on the journal's own number,
// and a lookup that finds the odd pages, every fourth one needing a sync. Each counts its calls, and the fetch sums the
// numbers it took.
#define BUSTER_PATTERNS_SECTOR_PAGES 64
static struct patterns_page sector_pages[BUSTER_PATTERNS_SECTOR_PAGES];
static unsigned long sector_calls;
static unsigned long sector_fetched;

int patterns_journaled(void* journal, unsigned number)
{
    sector_calls += 1;
    return journal != 0 && number % 3 == 0;
}

int patterns_fetch_page(struct patterns_pager* pager, unsigned number, struct patterns_page** page)
{
    sector_calls += 1;
    sector_fetched += number;
    *page = &sector_pages[number % BUSTER_PATTERNS_SECTOR_PAGES];
    return pager->journal != 0 && number == *(const unsigned*)pager->journal ? 7 : 0;
}

struct patterns_page* patterns_find(struct patterns_pager* pager, unsigned number)
{
    sector_calls += 1 + (pager->journal != 0);
    struct patterns_page* page = &sector_pages[number % BUSTER_PATTERNS_SECTOR_PAGES];
    page->flags = (unsigned short)(number % 4 == 1 ? 8 : 0);
    return number % 2 != 0 ? page : 0;
}

// patterns_sector's semantics, for Clang to compile.
static long sector_reference(struct patterns_page* page)
{
    struct patterns_pager* pager = page->pager;
    const unsigned per_sector = (unsigned)(pager->sector / pager->page);
    const unsigned first = ((page->number - 1) & ~(per_sector - 1)) + 1;
    const int count = page->number > pager->pages ? (int)(page->number - first) + 1 : 0;
    int rc = 0;
    bool sync = false;
    for (int i = 0; i < count && rc == 0; i += 1)
    {
        const unsigned number = first + (unsigned)i;
        struct patterns_page* other = 0;
        if (number == page->number || !patterns_journaled(pager->journal, number))
        {
            rc = patterns_fetch_page(pager, number, &other);
        }
        else
        {
            other = patterns_find(pager, number);
            sync = sync || (other != 0 && (other->flags & 8) != 0);
        }
    }
    return rc * 1000 + (sync ? count : 0);
}

// patterns_sector against its reference on each sector size, page and journal: the same result, calls and fetches.
static bool sector_runs(void)
{
    static const int sectors[] = { 512, 4096, 8192 };
    static const unsigned numbers[] = { 1, 5, 9, 17, 23, 32 };
    static const unsigned failing[] = { 0, 3, 21, 31 };
    bool valid = true;
    for (unsigned i = 0; i < sizeof(sectors) / sizeof(sectors[0]); i += 1)
    {
        for (unsigned j = 0; j < sizeof(numbers) / sizeof(numbers[0]); j += 1)
        {
            for (unsigned k = 0; k <= sizeof(failing) / sizeof(failing[0]); k += 1)
            {
                long results[2];
                unsigned long calls[2];
                unsigned long fetched[2];
                for (unsigned reference = 0; reference < 2; reference += 1)
                {
                    struct patterns_pager pager = { .sector = sectors[i], .page = 512, .pages = j % 3 == 0 ? 0 : j % 3 == 1 ? numbers[j] - 1 : 1000, .journal = k == 0 ? 0 : (void*)&failing[k - 1] };
                    struct patterns_page page = { .pager = &pager, .number = numbers[j], .flags = 0 };
                    sector_calls = 0;
                    sector_fetched = 0;
                    results[reference] = reference != 0 ? sector_reference(&page) : patterns_sector(&page);
                    calls[reference] = sector_calls;
                    fetched[reference] = sector_fetched;
                }
                valid = results[0] == results[1] && calls[0] == calls[1] && fetched[0] == fetched[1] && valid;
            }
        }
    }
    return valid;
}

// Clang builds this independent byte-level model. For each mask width, exercise zero, all-ones, alternating, every
// one-hot and every one-clear mask, including the top bit. Inputs and outputs are deliberately unaligned.
static bool mask_runs(void)
{
    bool valid = true;
    for (unsigned width = 1; width <= 8; width *= 2)
    {
        const unsigned lanes = 64 / width;
        const unsigned long long limit = lanes == 64 ? ULLONG_MAX : (1ull << lanes) - 1;
        for (unsigned c = 0; c < 4 + 2 * lanes; c += 1)
        {
            const unsigned long long pattern = c == 0 ? 0 : c == 1 ? ULLONG_MAX : c == 2 ? 0xaaaaaaaaaaaaaaaaull : c == 3 ? 0x5555555555555555ull : c < 4 + lanes ? 1ull << (c - 4) : ~(1ull << (c - 4 - lanes));
            const unsigned long long mask = pattern & limit;
            unsigned char input[66];
            unsigned char other[66];
            unsigned char output[130];
            unsigned char expected[128];
            unsigned char* const a = input + 1;
            unsigned char* const b = other + 1;
            unsigned char* const result = output + 1;
            for (unsigned i = 0; i < 64; i += 1)
            {
                const bool selected = ((mask >> (i / width)) & 1) != 0;
                a[i] = selected ? 0 : (unsigned char)((i * 13 + c * 37) % 255 + 1);
                b[i] = (unsigned char)((i * 7 + c * 11 + 3) | 1);
                expected[i] = selected ? b[i] : a[i];
            }
            memset(output, 0xa5, sizeof(output));
            if (width == 8)
            {
                patterns_mask8_blend(result, a, b);
            }
            else if (width == 4)
            {
                patterns_mask16_blend(result, a, b);
            }
            else if (width == 2)
            {
                patterns_mask32_blend(result, a, b);
            }
            else
            {
                patterns_mask64_blend(result, a, b);
            }
            valid = memcmp(result, expected, 64) == 0 && output[0] == 0xa5 && output[65] == 0xa5 && valid;
            if (width == 1)
            {
                memset(expected + 64, 0, 64);
                unsigned packed = 0;
                for (unsigned i = 0; i < 64; i += 1)
                {
                    if (((mask >> i) & 1) != 0)
                    {
                        expected[64 + packed] = b[i];
                        packed += 1;
                    }
                }
                memset(output, 0xa5, sizeof(output));
                patterns_mask64_compress(result, a, b);
                valid = memcmp(result, expected + 64, 64) == 0 && output[0] == 0xa5 && output[65] == 0xa5 && valid;
                memset(output, 0xa5, sizeof(output));
                const unsigned long long returned = patterns_mask64_shared(result, a, b);
                valid = returned == mask && memcmp(result, expected, 128) == 0 && output[0] == 0xa5 && output[129] == 0xa5 && valid;
                for (unsigned boundary = 0; boundary < 2; boundary += 1)
                {
                    const unsigned long long changed = boundary == 0 ? mask ^ 0x8101000080008001ull : mask & 255;
                    for (unsigned i = 0; i < 64; i += 1)
                    {
                        expected[i] = ((changed >> i) & 1) != 0 ? b[i] : a[i];
                    }
                    memset(output, 0xa5, sizeof(output));
                    if (boundary == 0)
                    {
                        patterns_mask64_xor(result, a, b);
                    }
                    else
                    {
                        patterns_mask64_narrow(result, a, b);
                    }
                    valid = memcmp(result, expected, 64) == 0 && output[0] == 0xa5 && output[65] == 0xa5 && valid;
                }
            }
        }
    }
    return valid;
}

unsigned long long patterns_truncate_double_baseline(double v);
unsigned long long patterns_truncate_float_baseline(float v);
unsigned long long patterns_truncate_double(double v);
unsigned long long patterns_truncate_float(float v);
unsigned long long patterns_truncate_double_load(const double* p);
unsigned long long patterns_truncate_float_load(const float* p);

// #4235's truncations on values in range (C leaves the others' results unspecified): zero, fractions, the significands'
// edges, 2^63 and past it, and the largest values below 2^64, each function's result C's conversion's here.
static bool truncate_runs(void)
{
    static const double doubles[] = { 0.0, -0.0, 0.5, 0.999, 1.5, 3.0, 0x1p52 + 0.5, 0x1p53, 0x1p63 - 1024.0, 0x1p63, 0x1p63 + 2048.0, 1e19, 0x1.fffffffffffffp63 };
    static const float floats[] = { 0.0f, -0.0f, 0.5f, 0.999f, 1.5f, 3.0f, 0x1p23f + 0.5f, 0x1p24f, 0x1p63f, 0x1.000002p63f, 1e19f, 0x1.fffffep63f };
    bool valid = true;
    for (unsigned i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i += 1)
    {
        volatile double value = doubles[i];
        const double loaded = value;
        const unsigned long long expected = (unsigned long long)value;
        valid = patterns_truncate_double(value) == expected && patterns_truncate_double_load(&loaded) == expected && patterns_truncate_double_baseline(value) == expected && valid;
    }
    for (unsigned i = 0; i < sizeof(floats) / sizeof(floats[0]); i += 1)
    {
        volatile float value = floats[i];
        const float loaded = value;
        const unsigned long long expected = (unsigned long long)value;
        valid = patterns_truncate_float(value) == expected && patterns_truncate_float_load(&loaded) == expected && patterns_truncate_float_baseline(value) == expected && valid;
    }
    return valid;
}

float patterns_convert_int(void);
float patterns_convert_negative(void);
float patterns_convert_int_max(void);
float patterns_convert_unsigned(void);
double patterns_convert_long(void);
double patterns_convert_long_max(void);
double patterns_convert_unsigned_long(void);
float patterns_convert_unsigned_long_float(void);
float patterns_convert_exact(void);
float patterns_convert_exact_minus_one(void);
double patterns_convert_exact_minimum(void);
double patterns_convert_exact_long(void);
double patterns_convert_exact_zero(void);
double patterns_convert_exact_unsigned(void);

// One of #4232's conversions: the subject's function, of a float or a double, and the constant it converts.
struct patterns_conversion
{
    float (*single)(void);
    double (*twice)(void);
    long long value;
    bool is_unsigned;
};

// #4232's conversions under each of MXCSR's rounding modes: each result's bits and its flags C's conversion's of the same
// value at run time, as this unit compiles it under FENV_ACCESS (the mode honored, the flags kept).
#pragma STDC FENV_ACCESS ON
static bool convert_runs(void)
{
    static const struct patterns_conversion conversions[] = {
        { patterns_convert_int, NULL, 16777217, false },
        { patterns_convert_negative, NULL, -16777217, false },
        { patterns_convert_int_max, NULL, 2147483647, false },
        { patterns_convert_unsigned, NULL, 4294967295ll, true },
        { NULL, patterns_convert_long, 9007199254740993ll, false },
        { NULL, patterns_convert_long_max, 9223372036854775807ll, false },
        { NULL, patterns_convert_unsigned_long, -1, true },
        { patterns_convert_unsigned_long_float, NULL, -1, true },
        { patterns_convert_exact, NULL, 16777216, false },
        { patterns_convert_exact_minus_one, NULL, -1, false },
        { NULL, patterns_convert_exact_minimum, -9223372036854775807ll - 1, false },
        { NULL, patterns_convert_exact_long, 9007199254740992ll, false },
        { NULL, patterns_convert_exact_zero, 0, false },
        { NULL, patterns_convert_exact_unsigned, 4294967295ll, true },
    };
    const unsigned saved = _mm_getcsr();
    bool valid = true;
    for (unsigned mode = 0; mode < 4; mode += 1)
    {
        for (unsigned i = 0; i < sizeof(conversions) / sizeof(conversions[0]); i += 1)
        {
            const struct patterns_conversion* c = &conversions[i];
            volatile long long signed_value = c->value;
            volatile unsigned long long unsigned_value = (unsigned long long)c->value;
            unsigned long long got = 0;
            unsigned long long expected = 0;
            _mm_setcsr(0x1f80u | mode << 13);
            if (c->single != NULL)
            {
                const float result = c->single();
                memcpy(&got, &result, sizeof(result));
            }
            else
            {
                const double result = c->twice();
                memcpy(&got, &result, sizeof(result));
            }
            const unsigned flags = _mm_getcsr() & 0x3fu;
            _mm_setcsr(0x1f80u | mode << 13);
            if (c->single != NULL)
            {
                const float result = c->is_unsigned ? (float)unsigned_value : (float)signed_value;
                memcpy(&expected, &result, sizeof(result));
            }
            else
            {
                const double result = c->is_unsigned ? (double)unsigned_value : (double)signed_value;
                memcpy(&expected, &result, sizeof(result));
            }
            const unsigned expected_flags = _mm_getcsr() & 0x3fu;
            _mm_setcsr(saved);
            if (got != expected || flags != expected_flags)
            {
                fprintf(stderr, "conversion %u, rounding mode %u: %#llx flags %#x, C's %#llx flags %#x\n", i, mode, got, flags, expected, expected_flags);
            }
            valid = got == expected && flags == expected_flags && valid;
        }
    }
    return valid;
}
#pragma STDC FENV_ACCESS OFF

int main(void)
{
    const long inputs[] = { LONG_MIN, -2, -1, 0, 1, 2, 3, LONG_MAX };
    const unsigned count = sizeof(inputs) / sizeof(inputs[0]);
    bool valid = true;
    for (unsigned i = 0; i < count; i += 1)
    {
        for (unsigned j = 0; j < count; j += 1)
        {
            for (unsigned k = 0; k < count; k += 1)
            {
                const long a = inputs[i];
                const long b = inputs[j];
                const long c = inputs[k];
                const long yes = (long)((unsigned long)a + 7);
                const long no = (long)((unsigned long)c + 11);
                unsigned long taken = patterns_taken;
                bool condition = a < b && b < c;
                valid = patterns_and(a, b, c) == (condition ? yes : no) && patterns_taken == taken + condition && valid;
                taken = patterns_taken;
                condition = a < b || b == c;
                valid = patterns_or(a, b, c) == (condition ? yes : no) && patterns_taken == taken + condition && valid;
                for (unsigned m = 0; m < count; m += 1)
                {
                    const long d = inputs[m];
                    taken = patterns_taken;
                    condition = a < b && b < c && c < d;
                    valid = patterns_chain(a, b, c, d) == (condition ? yes : (long)((unsigned long)d + 11)) && patterns_taken == taken + condition && valid;
                }
                // #2676's selects, on the inputs and their truncations.
                const int x = (int)a;
                const int y = (int)b;
                const int z = (int)c;
                valid = patterns_mixed(x, y, b, c) == (x < y ? b : c) && valid;
                valid = patterns_unsigned((unsigned)x, (unsigned)y, (unsigned)z) == ((unsigned)x >= (unsigned)y ? (unsigned)z : 0u) && valid;
                valid = patterns_loaded_other(&x, y, z, (int)c ^ 5) == (x < y ? z : ((int)c ^ 5)) && valid;
                valid = patterns_max(a, b) == (a > b ? a : b) && valid;
            }
        }
    }
    for (int x = -300; x <= 300; x += 1)
    {
        valid = patterns_clamp(x) == (x < 0 ? 0 : x > 255 ? 255 : x) && valid;
        valid = patterns_loaded(&x, x * 3, x - 1) == (x == 7 ? x * 3 : x - 1) && valid;
    }
    // #2843's arms, on every prefix of words around each comparison's bound and each type's sign.
    const int armed[] = { 0, 1, -1, 7, 8, 300, 301, -2147483647 - 1, 2147483647, -300, 65535, 65536 };
    for (long n = 0; n <= (long)(sizeof(armed) / sizeof(armed[0])); n += 1)
    {
        long signed_sum = 0;
        unsigned long unsigned_sum = 0;
        long half_sum = 0;
        unsigned unsigned_words[sizeof(armed) / sizeof(armed[0])];
        unsigned short half_words[sizeof(armed) / sizeof(armed[0])];
        for (long i = 0; i < (long)(sizeof(armed) / sizeof(armed[0])); i += 1)
        {
            unsigned_words[i] = (unsigned)armed[i];
            half_words[i] = (unsigned short)armed[i];
        }
        for (long i = 0; i < n; i += 1)
        {
            signed_sum += armed[i] > 0 ? armed[i] : 1;
            unsigned_sum += unsigned_words[i] > 7u ? unsigned_words[i] : 1u;
            half_sum += half_words[i] > 300 ? half_words[i] : 2;
        }
        valid = patterns_arms_signed(armed, n) == signed_sum && patterns_arms_unsigned(unsigned_words, n) == unsigned_sum && patterns_arms_half(half_words, n) == half_sum && valid;
    }
    const int summed[] = { 0, 128, 129, 255, -129, 300, 7, 129 };
    long sum = 0;
    for (int n = 0; n <= 8; n += 1)
    {
        valid = patterns_sum(summed, n) == sum && valid;
        sum += n < 8 && summed[n] > 128 ? summed[n] : 0;
    }
    const unsigned long initial[] = { 0, 1, ~7ul, ~0ul };
    for (unsigned seed = 0; seed < sizeof(initial) / sizeof(initial[0]); seed += 1)
    {
        for (unsigned target = 0; target < sizeof(summed) / sizeof(summed[0]); target += 1)
        {
            unsigned expected = (unsigned)initial[seed];
            for (int n = -1; n <= 8; n += 1)
            {
                valid = patterns_pair_integer(n > 0 ? summed : NULL, n, summed[target], (unsigned)initial[seed]) == expected && valid;
                expected += n >= 0 && n < 8 ? (summed[n] == summed[target] ? 5u : 1u) : 0;
            }
        }
    }
    // #2791's floating selects, on NaN, zeros of both signs and infinities among the operands.
    const double reals[] = { -__builtin_inf(), -2.5, -0.0, 0.0, 1.0, 2.5, __builtin_inf(), __builtin_nan(""), -__builtin_nan("") };
    const int real_count = (int)(sizeof(reals) / sizeof(reals[0]));
    for (unsigned seed = 0; seed < sizeof(initial) / sizeof(initial[0]); seed += 1)
    {
        for (int target = 0; target < real_count; target += 1)
        {
            unsigned long expected = initial[seed];
            for (int n = -1; n <= real_count; n += 1)
            {
                valid = patterns_pair_float(n > 0 ? reals : NULL, n, reals[target], initial[seed]) == expected && valid;
                expected += n >= 0 && n < real_count ? (reals[n] == reals[target] ? 5ul : 1ul) : 0;
            }
        }
    }
    for (int i = 0; i < real_count; i += 1)
    {
        for (int j = 0; j < real_count; j += 1)
        {
            const double a = reals[i];
            const double b = reals[j];
            const float f = (float)a;
            const float g = (float)b;
            valid = patterns_float_less(a, b, i, j + 100) == (a < b ? i : j + 100) && valid;
            valid = patterns_float_not_greater(f, g, (long)i << 40, -(long)j) == (!(f > g) ? (long)i << 40 : -(long)j) && valid;
            valid = patterns_float_equal(a, b, i + 7, j - 9) == (a == b ? i + 7 : j - 9) && valid;
            valid = patterns_float_unequal(f, g, (long)i * 3 + 1) == (f != g ? (long)i * 3 + 1 : 0) && valid;
        }
        valid = patterns_float_sign(reals[i]) == (reals[i] < 0 ? -1 : reals[i] > 0 ? 1 : 0) && valid;
        long counted = 0;
        long summed_equal = 0;
        long counted_equal = 1;
        int last = -1;
        float narrowed[sizeof(reals) / sizeof(reals[0])];
        for (int n = 0; n < real_count; n += 1)
        {
            narrowed[n] = (float)reals[n];
        }
        for (int n = 0; n < real_count; n += 1)
        {
            valid = patterns_float_count(reals, n, reals[i]) == counted && valid;
            valid = patterns_float_equal_sum(reals, n, reals[i], 11, -(long)i) == summed_equal && valid;
            valid = patterns_float_equal_count(reals, n, reals[i]) == counted_equal && valid;
            valid = patterns_float_last_unequal(narrowed, n, narrowed[i]) == last && valid;
            counted += reals[n] >= reals[i] ? 3 : -1;
            summed_equal += reals[n] == reals[i] ? 11 : -(long)i;
            counted_equal = reals[n] == reals[i] ? counted_equal * 3 : counted_equal + 1;
            last = narrowed[n] != narrowed[i] ? n : last;
        }
    }
    const long values[] = { 4, 9, -3, 9, 12 };
    for (long n = -1; n <= 5; n += 1)
    {
        unsigned long taken = patterns_taken;
        const bool missing = n <= 0;
        valid = patterns_not_and(values, n) == (missing ? -1 : values[n - 1]) && patterns_taken == taken + missing && valid;
        taken = patterns_taken;
        valid = patterns_not_and(0, n) == -1 && patterns_taken == taken + 1 && valid;
        for (long k = -4; k <= 13; k += 1)
        {
            bool found = false;
            for (long i = 0; i < n; i += 1)
            {
                found = found || values[i] == k;
            }
            taken = patterns_taken;
            valid = patterns_flag(values, n, k) == (found ? 5 : 3) && patterns_taken == taken + found && valid;
        }
    }
    struct patterns_record record;
    memset(&record, 0x5a, sizeof(record));
    patterns_store(&record);
    valid = record.byte == -7 && record.word == 300 && record.dword == 0x12345678 && record.qword == 0x7fffffff && record.negative == -1 && record.pointer == 0 && valid;
    int table[128];
    for (int t = 0; t < 128; t += 1)
    {
        table[t] = t * 3 + 1;
    }
    const unsigned int code[] = { 0xffffff85u, 0x00000107u };
    valid = patterns_field(code, table) == table[0x05] + 0x07 && valid;
    char bytes[64];
    valid = patterns_scale(bytes, 5) == bytes + 10 && valid;
    // push 6, push 4, sub, push 9, add, halt: 6 - 4 + 9.
    const unsigned char program[] = { 3, 6, 3, 4, 1, 3, 9, 0, 2 };
    long stack[8] = { 0 };
    valid = patterns_dispatch(program, stack) == 11 && valid;
    // push 6, push 4, dup, add, add, halt: 6 + 4 + 4.
    const unsigned int words[] = { 6 << 2 | 1, 4 << 2 | 1, 3, 0, 0, 2 };
    long fetched[8] = { 0 };
    valid = patterns_fetch(words, fetched) == 14 && valid;
    long spilled_results[2];
    long spilled_registers[2][8];
    unsigned long spilled_counts[2];
    long spilled_hooks[2];
    for (unsigned reference = 0; reference < 2; reference += 1)
    {
        valid = spilled_run(reference != 0, &spilled_results[reference], spilled_registers[reference], &spilled_counts[reference], &spilled_hooks[reference]) && valid;
    }
    // Three lookups, two of which hit, and two misses, one of which asks for the hook: six calls.
    valid = spilled_results[0] == spilled_results[1] && memcmp(spilled_registers[0], spilled_registers[1], sizeof(spilled_registers[0])) == 0 && spilled_counts[0] == spilled_counts[1] && spilled_counts[0] == 6 && spilled_hooks[0] == spilled_hooks[1] && spilled_hooks[0] != 0 && valid;
    valid = skip_runs() && valid;
    valid = frame_runs() && valid;
    valid = relink_runs() && valid;
    valid = gsub_runs() && valid;
    valid = sector_runs() && valid;
    patterns_vector vector;
    unsigned long long lanes[8];
    for (int l = 0; l < 8; l += 1)
    {
        lanes[l] = 0x0101010101010101ull * (unsigned long long)(l + 1) + (unsigned long long)l;
        vector[l] = (long long)lanes[l];
    }
    patterns_wrapper wrapper;
    memset(&wrapper, 0x5a, sizeof(wrapper));
    patterns_whole_literal(&wrapper, &vector);
    valid = memcmp(&wrapper, lanes, sizeof(lanes)) == 0 && valid;
    memset(&wrapper, 0x5a, sizeof(wrapper));
    patterns_whole_declaration(&wrapper, &vector);
    valid = memcmp(&wrapper, lanes, sizeof(lanes)) == 0 && valid;
    memset(&wrapper, 0x5a, sizeof(wrapper));
    patterns_whole_volatile(&wrapper, &vector);
    valid = memcmp(&wrapper, lanes, sizeof(lanes)) == 0 && valid;
    patterns_lanes united;
    memset(&united, 0x5a, sizeof(united));
    patterns_whole_union(&united, &vector);
    valid = memcmp(united.q, lanes, sizeof(lanes)) == 0 && valid;
    valid = patterns_whole_member(&vector) == (lanes[3] ^ lanes[6]) && valid;
    const unsigned long long overridden[8] = { 0, 5, 0, 0, 0, 0, 0, 0 };
    memset(&united, 0x5a, sizeof(united));
    patterns_whole_override(&united, &vector);
    valid = memcmp(united.q, overridden, sizeof(overridden)) == 0 && valid;
    valid = mask_runs() && valid;
    valid = patterns_construct_runs() && valid;
    valid = patterns_short_runs() && valid;
    valid = convert_runs() && valid;
    valid = truncate_runs() && valid;
    puts(valid ? "Tier 1 patterns native oracle: pass" : "Tier 1 patterns native oracle: FAIL");
    return valid ? 0 : 1;
}

#else

#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static bool patterns_run(char* const arguments[], const char* output, const char* diagnostics)
{
    const pid_t child = fork();
    bool valid = child >= 0;
    if (child == 0)
    {
        if (output != NULL)
        {
            const int descriptor = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (descriptor < 0 || dup2(descriptor, STDOUT_FILENO) < 0)
            {
                perror("patterns output");
                _exit(126);
            }
            close(descriptor);
        }
        if (diagnostics != NULL)
        {
            const int descriptor = open(diagnostics, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (descriptor < 0 || dup2(descriptor, STDERR_FILENO) < 0)
            {
                perror("patterns diagnostics");
                _exit(126);
            }
            close(descriptor);
        }
        alarm(120);
        execvp(arguments[0], arguments);
        perror(arguments[0]);
        _exit(127);
    }
    if (child > 0)
    {
        int status = 0;
        pid_t waited;
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        valid = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (!valid)
    {
        fprintf(stderr, "patterns command failed: %s\n", arguments[0]);
    }
    return valid;
}

typedef enum PatternsKind
{
    PATTERNS_TRUTH,
    PATTERNS_STORE,
    PATTERNS_SHIFT,
    PATTERNS_DISPATCH,
    PATTERNS_FETCH,
    PATTERNS_FRAME,
    PATTERNS_SPILLED,
    PATTERNS_SELECT,
    PATTERNS_FLOAT_EQUAL,
    PATTERNS_FLOAT_RECURRENT,
    PATTERNS_PAIR,
    PATTERNS_WHOLE,
    PATTERNS_CLEARED,
    PATTERNS_GSUB,
    PATTERNS_SKIP,
    PATTERNS_ARMS,
    PATTERNS_MASK,
    PATTERNS_MASK_SHARED,
    PATTERNS_MASK_CHANGED,
    PATTERNS_CONSTRUCT,
    PATTERNS_CONSTRUCT_ALL,
    PATTERNS_CONSTRUCT_INLINED,
    PATTERNS_CONSTRUCT_VOLATILE,
    PATTERNS_SEMANTIC,
    PATTERNS_SHORT_LOOP,
    PATTERNS_CONVERT_RUNTIME,
    PATTERNS_CONVERT_CONSTANT,
    PATTERNS_TRUNCATE,
    PATTERNS_TRUNCATE_LOAD,
    PATTERNS_TRUNCATE_SOFTWARE,
} PatternsKind;

typedef struct PatternsFunction PatternsFunction;
struct PatternsFunction
{
    const char* name;
    PatternsKind kind;
};

static const PatternsFunction patterns_functions[] = {
    { "patterns_and", PATTERNS_TRUTH },
    { "patterns_or", PATTERNS_TRUTH },
    { "patterns_not_and", PATTERNS_TRUTH },
    { "patterns_chain", PATTERNS_TRUTH },
    { "patterns_flag", PATTERNS_TRUTH },
    { "patterns_store", PATTERNS_STORE },
    { "patterns_field", PATTERNS_SHIFT },
    { "patterns_scale", PATTERNS_SHIFT },
    { "patterns_dispatch", PATTERNS_DISPATCH },
    { "patterns_fetch", PATTERNS_FETCH },
    { "patterns_skip", PATTERNS_SKIP },
    { "patterns_frame", PATTERNS_FRAME },
    { "patterns_relink", PATTERNS_SKIP },
    { "patterns_spilled", PATTERNS_SPILLED },
    { "patterns_max", PATTERNS_SELECT },
    { "patterns_clamp", PATTERNS_SELECT },
    { "patterns_sum", PATTERNS_SELECT },
    { "patterns_loaded", PATTERNS_SELECT },
    { "patterns_loaded_other", PATTERNS_SELECT },
    { "patterns_mixed", PATTERNS_SELECT },
    { "patterns_unsigned", PATTERNS_SELECT },
    { "patterns_float_less", PATTERNS_SELECT },
    { "patterns_float_not_greater", PATTERNS_SELECT },
    { "patterns_float_count", PATTERNS_SELECT },
    { "patterns_float_sign", PATTERNS_SELECT },
    { "patterns_float_equal", PATTERNS_FLOAT_EQUAL },
    { "patterns_float_unequal", PATTERNS_FLOAT_EQUAL },
    { "patterns_float_equal_sum", PATTERNS_FLOAT_EQUAL },
    { "patterns_float_equal_count", PATTERNS_FLOAT_RECURRENT },
    { "patterns_pair_integer", PATTERNS_PAIR },
    { "patterns_pair_float", PATTERNS_PAIR },
    { "patterns_float_last_unequal", PATTERNS_FLOAT_EQUAL },
    { "patterns_whole_literal", PATTERNS_WHOLE },
    { "patterns_whole_declaration", PATTERNS_WHOLE },
    { "patterns_whole_union", PATTERNS_WHOLE },
    { "patterns_whole_member", PATTERNS_WHOLE },
    { "patterns_whole_override", PATTERNS_CLEARED },
    { "patterns_whole_volatile", PATTERNS_WHOLE },
    { "patterns_gsub", PATTERNS_GSUB },
    { "patterns_arms_signed", PATTERNS_ARMS },
    { "patterns_arms_unsigned", PATTERNS_ARMS },
    { "patterns_arms_half", PATTERNS_ARMS },
    { "patterns_mask8_blend", PATTERNS_MASK },
    { "patterns_mask16_blend", PATTERNS_MASK },
    { "patterns_mask32_blend", PATTERNS_MASK },
    { "patterns_mask64_blend", PATTERNS_MASK },
    { "patterns_mask64_compress", PATTERNS_MASK },
    { "patterns_mask64_shared", PATTERNS_MASK_SHARED },
    { "patterns_mask64_xor", PATTERNS_MASK_CHANGED },
    { "patterns_mask64_narrow", PATTERNS_MASK_CHANGED },
    { "patterns_construct_lane0", PATTERNS_CONSTRUCT },
    { "patterns_construct_pair", PATTERNS_CONSTRUCT },
    { "patterns_construct_inlined", PATTERNS_CONSTRUCT_INLINED },
    { "patterns_construct_mixed", PATTERNS_CONSTRUCT },
    { "patterns_construct_all", PATTERNS_CONSTRUCT_ALL },
    { "patterns_construct_ends", PATTERNS_CONSTRUCT },
    { "patterns_construct_splat", PATTERNS_CONSTRUCT },
    { "patterns_construct_constant", PATTERNS_SEMANTIC },
    { "patterns_construct_u32", PATTERNS_CONSTRUCT },
    { "patterns_construct_u16", PATTERNS_CONSTRUCT },
    { "patterns_construct_u8", PATTERNS_CONSTRUCT },
    { "patterns_construct_volatile", PATTERNS_CONSTRUCT_VOLATILE },
    { "patterns_construct_short_clamp", PATTERNS_SHORT_LOOP },
    { "patterns_construct_effects", PATTERNS_SEMANTIC },
    { "patterns_construct_call", PATTERNS_SEMANTIC },
    { "patterns_construct_escape", PATTERNS_SEMANTIC },
    { "patterns_convert_int", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_negative", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_int_max", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_unsigned", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_long", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_long_max", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_unsigned_long", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_unsigned_long_float", PATTERNS_CONVERT_RUNTIME },
    { "patterns_convert_exact", PATTERNS_CONVERT_CONSTANT },
    { "patterns_convert_exact_minus_one", PATTERNS_CONVERT_CONSTANT },
    { "patterns_convert_exact_minimum", PATTERNS_CONVERT_CONSTANT },
    { "patterns_convert_exact_long", PATTERNS_CONVERT_CONSTANT },
    { "patterns_convert_exact_zero", PATTERNS_CONVERT_CONSTANT },
    { "patterns_convert_exact_unsigned", PATTERNS_CONVERT_CONSTANT },
    { "patterns_truncate_double", PATTERNS_TRUNCATE },
    { "patterns_truncate_float", PATTERNS_TRUNCATE },
    { "patterns_truncate_double_load", PATTERNS_TRUNCATE_LOAD },
    { "patterns_truncate_float_load", PATTERNS_TRUNCATE_LOAD },
    { "patterns_truncate_double_baseline", PATTERNS_TRUNCATE_SOFTWARE },
    { "patterns_truncate_float_baseline", PATTERNS_TRUNCATE_SOFTWARE },
};

#define BUSTER_PATTERNS_COUNT (sizeof(patterns_functions) / sizeof(patterns_functions[0]))
// A function's instructions that the disassembly keeps, at most.
#define BUSTER_PATTERNS_INSTRUCTIONS 512

typedef struct PatternsInstruction PatternsInstruction;
struct PatternsInstruction
{
    unsigned long long address;
    char operation[32];
    char operands[96];
};

typedef struct PatternsBody PatternsBody;
struct PatternsBody
{
    PatternsInstruction instructions[BUSTER_PATTERNS_INSTRUCTIONS];
    unsigned count;
    unsigned definitions;
};

// Whether the operands are `$IMMEDIATE,MEMORY` (a store of an immediate), `REGISTER,MEMORY` (a store of a register) or
// `$IMMEDIATE,REGISTER`/`%r,%r` with an xor (a constant made in a register).
static bool patterns_memory(const char* operand)
{
    return strchr(operand, '(') != NULL;
}

static bool patterns_mentions_output_pointer(const char* operands)
{
    return strstr(operands, "%rdi") != NULL || strstr(operands, "%edi") != NULL || strstr(operands, "%di") != NULL;
}

// Eight distinct input values occupy every available caller-saved general register. The output pointer may spill
// while the independent 128-bit pairs are built. Admit precisely that pointer's save/restore, never a scalar lane's
// store or a vector reload: it must still be the incoming rdi when saved, be restored from the identical slot, and
// feed the sole vector output store without being changed again. Every other constructor must use no stack memory.
static bool patterns_output_pointer_spill(const PatternsBody* body)
{
    unsigned stack_indices[2] = { 0, 0 };
    unsigned stack_count = 0;
    unsigned vector_stores = 0;
    unsigned vector_store = 0;
    for (unsigned i = 0; i < body->count; i += 1)
    {
        const PatternsInstruction* instruction = &body->instructions[i];
        const char* operands = instruction->operands;
        const bool stack = strstr(operands, "(%rsp") != NULL || strstr(operands, "(%rbp") != NULL;
        if (stack)
        {
            if (stack_count < 2)
            {
                stack_indices[stack_count] = i;
            }
            stack_count += 1;
        }
        const char* comma = strrchr(operands, ',');
        if (strncmp(instruction->operation, "vmov", 4) == 0 && operands[0] == '%' && comma != NULL && patterns_memory(comma + 1))
        {
            vector_store = i;
            vector_stores += 1;
        }
    }
    bool valid = stack_count == 2 && vector_stores == 1 && stack_indices[0] < stack_indices[1] && stack_indices[1] < vector_store;
    if (valid)
    {
        const PatternsInstruction* save = &body->instructions[stack_indices[0]];
        const PatternsInstruction* restore = &body->instructions[stack_indices[1]];
        const char* store_destination = strrchr(body->instructions[vector_store].operands, ',');
        valid = strcmp(save->operation, "mov") == 0 && strcmp(restore->operation, "mov") == 0 &&
                strncmp(save->operands, "%rdi,", 5) == 0 && store_destination != NULL && strcmp(store_destination + 1, "(%rdi)") == 0;
        if (valid)
        {
            const char* slot = save->operands + 5;
            const size_t length = strlen(slot);
            valid = strlen(restore->operands) == length + 5 && strncmp(restore->operands, slot, length) == 0 && strcmp(restore->operands + length, ",%rdi") == 0;
        }
        for (unsigned i = 0; valid && i < stack_indices[0]; i += 1)
        {
            valid = !patterns_mentions_output_pointer(body->instructions[i].operands);
        }
        for (unsigned i = stack_indices[1] + 1; valid && i < vector_store; i += 1)
        {
            valid = !patterns_mentions_output_pointer(body->instructions[i].operands);
        }
    }
    return valid;
}

#define BUSTER_PATTERNS_REGISTERS 16u

// Register aliases name one carried value: a zeroing mov to eax and an add to rax belong to the same chain.
static unsigned patterns_register(const char* text, size_t length)
{
    static const char* const names[BUSTER_PATTERNS_REGISTERS][5] = {
        { "rax", "eax", "ax", "al", "ah" },
        { "rcx", "ecx", "cx", "cl", "ch" },
        { "rdx", "edx", "dx", "dl", "dh" },
        { "rbx", "ebx", "bx", "bl", "bh" },
        { "rsp", "esp", "sp", "spl", "" },
        { "rbp", "ebp", "bp", "bpl", "" },
        { "rsi", "esi", "si", "sil", "" },
        { "rdi", "edi", "di", "dil", "" },
        { "r8", "r8d", "r8w", "r8b", "" },
        { "r9", "r9d", "r9w", "r9b", "" },
        { "r10", "r10d", "r10w", "r10b", "" },
        { "r11", "r11d", "r11w", "r11b", "" },
        { "r12", "r12d", "r12w", "r12b", "" },
        { "r13", "r13d", "r13w", "r13b", "" },
        { "r14", "r14d", "r14w", "r14b", "" },
        { "r15", "r15d", "r15w", "r15b", "" },
    };
    unsigned result = BUSTER_PATTERNS_REGISTERS;
    for (unsigned r = 0; length > 1 && text[0] == '%' && r < BUSTER_PATTERNS_REGISTERS; r += 1)
    {
        for (unsigned alias = 0; alias < 5; alias += 1)
        {
            if (strlen(names[r][alias]) == length - 1 && memcmp(text + 1, names[r][alias], length - 1) == 0)
            {
                result = r;
            }
        }
    }
    return result;
}

typedef struct PatternsDependency PatternsDependency;
struct PatternsDependency
{
    // Zero means independent; one is the accumulator at the loop's entry, before any operation.
    unsigned depth;
    bool selected;
};

static PatternsDependency patterns_dependency_merge(PatternsDependency a, PatternsDependency b)
{
    return (PatternsDependency){ .depth = a.depth > b.depth ? a.depth : b.depth, .selected = a.selected || b.selected };
}

static PatternsDependency patterns_dependency_sources(const char* text, size_t length, const PatternsDependency* registers)
{
    PatternsDependency value = { 0 };
    for (size_t i = 0; i < length; i += 1)
    {
        if (text[i] == '%')
        {
            size_t end = i + 1;
            while (end < length && ((text[end] >= 'a' && text[end] <= 'z') || (text[end] >= '0' && text[end] <= '9')))
            {
                end += 1;
            }
            const unsigned r = patterns_register(text + i, end - i);
            if (r < BUSTER_PATTERNS_REGISTERS)
            {
                value = patterns_dependency_merge(value, registers[r]);
            }
            i = end - 1;
        }
    }
    return value;
}

// The two fixtures have one small scalar loop. Track its accumulator through register copies, lea, integer
// arithmetic and selections, independently of the compiler's IR and selector. Loads produce unrelated inputs;
// spilling the accumulator or an unrecognized GPR operation refuses the shape instead of losing its dependency.
static bool patterns_dependency_step(const PatternsInstruction* instruction, PatternsDependency* registers, PatternsDependency* flags)
{
    const char* operation = instruction->operation;
    const char* operands = instruction->operands;
    const char* comma = strrchr(operands, ',');
    const char* destination = comma != NULL ? comma + 1 : operands;
    const unsigned target = patterns_register(destination, strlen(destination));
    const size_t source_length = comma != NULL ? (size_t)(comma - operands) : 0;
    PatternsDependency value = patterns_dependency_sources(operands, source_length, registers);
    bool valid = true;
    if ((strncmp(operation, "cmp", 3) == 0 && strlen(operation) <= 4) ||
        (strncmp(operation, "test", 4) == 0 && strlen(operation) <= 5) || strstr(operation, "comis") != NULL)
    {
        *flags = patterns_dependency_sources(operands, strlen(operands), registers);
    }
    else if (target < BUSTER_PATTERNS_REGISTERS)
    {
        bool arithmetic = false;
        bool sets_flags = false;
        if (strncmp(operation, "mov", 3) == 0)
        {
            if (patterns_memory(operands))
            {
                valid = value.depth == 0;
                value = (PatternsDependency){ 0 };
            }
            arithmetic = strncmp(operation, "movz", 4) == 0 || strncmp(operation, "movs", 4) == 0;
        }
        else if (strncmp(operation, "lea", 3) == 0)
        {
            arithmetic = true;
        }
        else if (strncmp(operation, "cmov", 4) == 0 || strncmp(operation, "set", 3) == 0)
        {
            value = patterns_dependency_merge(patterns_dependency_merge(value, registers[target]), *flags);
            value.selected = value.selected || value.depth != 0;
            arithmetic = true;
        }
        else if (strncmp(operation, "add", 3) == 0 || strncmp(operation, "sub", 3) == 0 || strncmp(operation, "xor", 3) == 0 ||
                 strncmp(operation, "and", 3) == 0 || strncmp(operation, "or", 2) == 0 || strncmp(operation, "inc", 3) == 0 ||
                 strncmp(operation, "dec", 3) == 0 || strncmp(operation, "neg", 3) == 0 || strncmp(operation, "not", 3) == 0 ||
                 strncmp(operation, "shl", 3) == 0 || strncmp(operation, "sal", 3) == 0 || strncmp(operation, "shr", 3) == 0 ||
                 strncmp(operation, "sar", 3) == 0 || (strncmp(operation, "imul", 4) == 0 && comma != NULL))
        {
            const bool zero = (strncmp(operation, "xor", 3) == 0 || strncmp(operation, "sub", 3) == 0) && patterns_register(operands, source_length) == target;
            const bool three = strncmp(operation, "imul", 4) == 0 && strchr(operands, ',') != comma && !patterns_memory(operands);
            value = zero ? (PatternsDependency){ 0 } : three ? value : patterns_dependency_merge(value, registers[target]);
            arithmetic = true;
            sets_flags = strncmp(operation, "not", 3) != 0;
        }
        else
        {
            valid = false;
        }
        value.depth += arithmetic && value.depth != 0;
        registers[target] = value;
        if (sets_flags)
        {
            *flags = value;
        }
    }
    else
    {
        const bool vector = strncmp(destination, "%xmm", 4) == 0 || strncmp(destination, "%ymm", 4) == 0 || strncmp(destination, "%zmm", 4) == 0;
        valid = operation[0] == 'j' || strncmp(operation, "nop", 3) == 0 || strcmp(operation, "vzeroupper") == 0 ||
                (vector && value.depth == 0 && (strncmp(operation, "mov", 3) == 0 || strncmp(operation, "vmov", 4) == 0));
    }
    return valid;
}

static unsigned patterns_branch_target(const PatternsBody* body, const PatternsInstruction* instruction)
{
    unsigned target = body->count;
    if (instruction->operation[0] == 'j' && instruction->operands[0] != '*')
    {
        const unsigned long long address = strtoull(instruction->operands, NULL, 16);
        for (unsigned i = 0; i < body->count; i += 1)
        {
            target = body->instructions[i].address == address ? i : target;
        }
    }
    return target;
}

static bool patterns_pair_chain(const PatternsBody* body)
{
    unsigned first = body->count;
    unsigned last = body->count;
    unsigned backedges = 0;
    for (unsigned i = 0; i < body->count; i += 1)
    {
        const unsigned target = patterns_branch_target(body, &body->instructions[i]);
        if (target <= i)
        {
            first = target;
            last = i;
            backedges += 1;
        }
    }
    bool valid = backedges == 1 && first < last;
    unsigned exit = last + 1;
    unsigned exits = 0;
    for (unsigned i = first; valid && i < last; i += 1)
    {
        const PatternsInstruction* instruction = &body->instructions[i];
        if (instruction->operation[0] == 'j')
        {
            const unsigned target = patterns_branch_target(body, instruction);
            valid = strcmp(instruction->operation, "jmp") != 0 && target > last && target < body->count;
            exit = target;
            exits += 1;
        }
    }
    valid = valid && exits == (unsigned)(strcmp(body->instructions[last].operation, "jmp") == 0);
    // Follow the exit to its return, then trace its register copies backward. Only the ABI's result register is
    // fixed; the accumulator may live in any GPR, with copies at the loop edge or in the epilogue.
    unsigned epilogue[BUSTER_PATTERNS_INSTRUCTIONS];
    unsigned count = 0;
    unsigned at = exit;
    while (valid && at < body->count && count < BUSTER_PATTERNS_INSTRUCTIONS && strcmp(body->instructions[at].operation, "ret") != 0)
    {
        const PatternsInstruction* instruction = &body->instructions[at];
        epilogue[count++] = at;
        if (instruction->operation[0] == 'j')
        {
            at = patterns_branch_target(body, instruction);
            valid = strcmp(instruction->operation, "jmp") == 0 && at > last;
        }
        else
        {
            at += 1;
        }
    }
    valid = valid && at < body->count && strcmp(body->instructions[at].operation, "ret") == 0;
    unsigned accumulator = 0;
    for (unsigned i = count; valid && i > 0; i -= 1)
    {
        const PatternsInstruction* instruction = &body->instructions[epilogue[i - 1]];
        const char* comma = strrchr(instruction->operands, ',');
        const char* destination = comma != NULL ? comma + 1 : instruction->operands;
        const unsigned target = patterns_register(destination, strlen(destination));
        const char* operation = instruction->operation;
        valid = strcmp(operation, "mov") == 0 || strncmp(operation, "nop", 3) == 0 || strcmp(operation, "jmp") == 0 ||
                strcmp(operation, "pop") == 0 ||
                (target == 4 && instruction->operands[0] == '$' && (strcmp(operation, "add") == 0 || strcmp(operation, "sub") == 0));
        if (valid && target == accumulator)
        {
            accumulator = comma != NULL && strcmp(instruction->operation, "mov") == 0 ?
                          patterns_register(instruction->operands, (size_t)(comma - instruction->operands)) : BUSTER_PATTERNS_REGISTERS;
            valid = accumulator < BUSTER_PATTERNS_REGISTERS;
        }
    }
    PatternsDependency registers[BUSTER_PATTERNS_REGISTERS] = { 0 };
    PatternsDependency flags = { 0 };
    if (valid)
    {
        registers[accumulator].depth = 1;
        for (unsigned i = first; valid && i <= last; i += 1)
        {
            valid = patterns_dependency_step(&body->instructions[i], registers, &flags);
        }
        valid = valid && registers[accumulator].depth == 2 && !registers[accumulator].selected;
    }
    return valid;
}

// The historical add/lea followed by cmov must fail even though it computes the right values. The passing shape
// carries r10 through a copied temporary and returns it through rax, so the check cannot assume accumulator = rax.
static bool patterns_pair_self_test(void)
{
    PatternsBody body = {
        .instructions = {
            { .address = 0, .operation = "cmp", .operands = "%edx,(%rdi)" },
            { .address = 1, .operation = "mov", .operands = "$0x1,%r8d" },
            { .address = 2, .operation = "mov", .operands = "$0x5,%r9d" },
            { .address = 3, .operation = "cmove", .operands = "%r9,%r8" },
            { .address = 4, .operation = "mov", .operands = "%r10,%rax" },
            { .address = 5, .operation = "add", .operands = "%r8,%rax" },
            { .address = 6, .operation = "mov", .operands = "%rax,%r10" },
            { .address = 7, .operation = "add", .operands = "$0x4,%rdi" },
            { .address = 8, .operation = "sub", .operands = "$0x1,%esi" },
            { .address = 9, .operation = "jne", .operands = "0" },
            { .address = 10, .operation = "mov", .operands = "%r10,%rax" },
            { .address = 11, .operation = "ret" },
        },
        .count = 12,
    };
    bool valid = patterns_pair_chain(&body);
    const PatternsInstruction constant = body.instructions[1];
    body.instructions[1] = (PatternsInstruction){ .address = 1, .operation = "mov", .operands = "(%r10),%r8d" };
    valid = !patterns_pair_chain(&body) && valid;
    body.instructions[1] = constant;
    const PatternsInstruction advance = body.instructions[7];
    body.instructions[7] = (PatternsInstruction){ .address = 7, .operation = "cqto" };
    valid = !patterns_pair_chain(&body) && valid;
    body.instructions[7] = advance;
    body.instructions[11] = (PatternsInstruction){ .address = 11, .operation = "xchg", .operands = "%rax,%r10" };
    body.instructions[12] = (PatternsInstruction){ .address = 12, .operation = "ret" };
    body.count = 13;
    valid = !patterns_pair_chain(&body) && valid;
    body.instructions[11] = (PatternsInstruction){ .address = 11, .operation = "ret" };
    body.count = 12;
    body.instructions[1] = (PatternsInstruction){ .address = 1, .operation = "lea", .operands = "0x5(%r10),%r9" };
    body.instructions[2] = (PatternsInstruction){ .address = 2, .operation = "add", .operands = "$0x1,%r10" };
    body.instructions[3] = (PatternsInstruction){ .address = 3, .operation = "cmp", .operands = "%edx,(%rdi)" };
    body.instructions[4] = (PatternsInstruction){ .address = 4, .operation = "cmove", .operands = "%r9,%r10" };
    body.instructions[5] = (PatternsInstruction){ .address = 5, .operation = "nop" };
    body.instructions[6] = (PatternsInstruction){ .address = 6, .operation = "nop" };
    valid = !patterns_pair_chain(&body) && valid;
    if (!valid)
    {
        fprintf(stderr, "patterns two-arm dependency checker self-test failed\n");
    }
    return valid;
}

// #3479: a vectorized function's scalar loop, the one whose body holds a cmov (a backward conditional jump to an address
// at or before it), extends no index and touches no stack slot; and no shift in the function takes its count in cl.
static bool patterns_short_loop(const PatternsBody* body)
{
    unsigned wide = 0;
    unsigned cl_shifts = 0;
    unsigned loops = 0;
    unsigned extensions = 0;
    unsigned slots = 0;
    for (unsigned i = 0; i < body->count; i += 1)
    {
        const PatternsInstruction* instruction = &body->instructions[i];
        const char* operation = instruction->operation;
        wide += strstr(instruction->operands, "%zmm") != NULL;
        cl_shifts += (strncmp(operation, "shl", 3) == 0 || strncmp(operation, "shr", 3) == 0 || strncmp(operation, "sar", 3) == 0) && strncmp(instruction->operands, "%cl,", 4) == 0;
        const unsigned long long target = operation[0] == 'j' && strcmp(operation, "jmp") != 0 ? strtoull(instruction->operands, NULL, 16) : ~0ull;
        bool selects = false;
        unsigned first = i;
        while (target <= instruction->address && first > 0 && body->instructions[first].address > target)
        {
            first -= 1;
        }
        for (unsigned k = first; target <= instruction->address && k < i; k += 1)
        {
            selects |= strncmp(body->instructions[k].operation, "cmov", 4) == 0;
        }
        for (unsigned k = first; selects && k < i; k += 1)
        {
            extensions += strncmp(body->instructions[k].operation, "movslq", 6) == 0 || strcmp(body->instructions[k].operation, "cltq") == 0;
            slots += strstr(body->instructions[k].operands, "(%rsp") != NULL;
        }
        loops += selects;
    }
    const bool valid = wide != 0 && cl_shifts == 0 && loops == 1 && extensions == 0 && slots == 0;
    if (!valid)
    {
        fprintf(stderr, "patterns short loop: zmm=%u cl-shifts=%u scalar-loops=%u extensions=%u stack-slots=%u\n", wide, cl_shifts, loops, extensions, slots);
    }
    return valid;
}

static bool patterns_shape(const PatternsFunction* function, const PatternsBody* body, bool expanded)
{
    unsigned sets = 0;
    unsigned moves = 0;
    // cmovs of the parity flag, a select's of a floating == or != (#2922).
    unsigned parity = 0;
    unsigned shifts = 0;
    unsigned immediates = 0;
    unsigned registers = 0;
    unsigned constants = 0;
    unsigned indirect = 0;
    unsigned to_indirect = 0;
    // Indirect jumps with no register-to-register move right before them, where an edge's moves go, and increments of 4
    // in place (an add, where a lea into another register would leave the edge a move back).
    unsigned clean = 0;
    unsigned increments = 0;
    // Increments of 4 into another register right before a load through the pointer they increment (#2553): the load
    // could have come first and the increment added in place.
    unsigned early = 0;
    // Indirect jumps right after the load of their target, with nothing between them (#2768).
    unsigned loaded = 0;
    // Stores of a register into the memory the instruction before loaded it from (#2784).
    unsigned stored_back = 0;
    // Instructions that name r11, the scratch register through which edges' moves break their cycles (#2834).
    unsigned scratch = 0;
    // Stores of a zero immediate to memory: an object's clear's (#2745).
    unsigned zeros = 0;
    // Moves of a register into another (#2843), and those right before a jump back, a loop's edge's (#2553).
    unsigned copies = 0;
    unsigned back_copies = 0;
    // #1344: count only GPR/opmask transport, not k-to-k moves or mask saves to memory.
    unsigned mask_to_integer = 0;
    unsigned integer_to_mask = 0;
    unsigned mask_definitions = 0;
    unsigned masked_consumers = 0;
    // The constructors have no stack arguments: stack memory can only be temporary construction or a spill. The
    // frame pointer's push/pop and register-only frame setup remain permitted.
    unsigned stack_accesses = 0;
    unsigned source_loads = 0;
    unsigned vector_stores = 0;
    unsigned calls = 0;
    // Conversions of an integer to a floating value, signed or unsigned, legacy or VEX (#4232).
    unsigned conversions = 0;
    // Truncations of a floating value to an integer (#4235): unsigned ones (AVX512F's), signed ones, and the instructions
    // before the first return, the first of them an unsigned one from a register or from memory.
    unsigned unsigned_truncations = 0;
    unsigned signed_truncations = 0;
    unsigned before_return = body->count;
    bool truncation_first = false;
    bool truncation_memory = false;
    for (unsigned i = 0; i < body->count; i += 1)
    {
        const PatternsInstruction* instruction = &body->instructions[i];
        const char* operation = instruction->operation;
        const char* operands = instruction->operands;
        const char* comma = strrchr(operands, ',');
        const char* destination = comma != NULL ? comma + 1 : operands;
        const bool mask_source = strncmp(operands, "%k", 2) == 0;
        const bool mask_destination = strncmp(destination, "%k", 2) == 0;
        const bool mask_move = strncmp(operation, "kmov", 4) == 0 && !patterns_memory(operands);
        mask_to_integer += mask_move && mask_source && destination[0] == '%' && !mask_destination;
        integer_to_mask += mask_move && operands[0] == '%' && !mask_source && mask_destination;
        mask_definitions += operation[0] == 'v' && mask_destination;
        masked_consumers += strstr(operands, "{%k") != NULL;
        sets += strncmp(operation, "set", 3) == 0;
        moves += strncmp(operation, "cmov", 4) == 0;
        parity += strncmp(operation, "cmovp", 5) == 0 || strncmp(operation, "cmovnp", 6) == 0;
        shifts += (strncmp(operation, "shl", 3) == 0 || strncmp(operation, "shr", 3) == 0 || strncmp(operation, "sar", 3) == 0) && strncmp(operands, "$0x0,", 5) == 0;
        const bool move = strncmp(operation, "mov", 3) == 0 && strncmp(operation, "movz", 4) != 0 && strncmp(operation, "movs", 4) != 0;
        const bool stack_memory = strstr(operands, "(%rsp") != NULL || strstr(operands, "(%rbp") != NULL;
        stack_accesses += stack_memory;
        source_loads += strncmp(operation, "lea", 3) != 0 && comma != NULL && patterns_memory(operands) && !patterns_memory(destination) && !stack_memory && strstr(operands, "%rip") == NULL;
        vector_stores += strncmp(operation, "vmov", 4) == 0 && operands[0] == '%' && patterns_memory(destination);
        calls += strncmp(operation, "call", 4) == 0;
        conversions += strstr(operation, "cvtsi2s") != NULL || strstr(operation, "cvtusi2s") != NULL;
        const bool unsigned_truncation = strstr(operation, "cvttsd2usi") != NULL || strstr(operation, "cvttss2usi") != NULL;
        unsigned_truncations += unsigned_truncation;
        signed_truncations += strstr(operation, "cvttsd2si") != NULL || strstr(operation, "cvttss2si") != NULL;
        truncation_first = i == 0 ? unsigned_truncation : truncation_first;
        truncation_memory = i == 0 ? unsigned_truncation && patterns_memory(operands) : truncation_memory;
        before_return = before_return == body->count && strncmp(operation, "ret", 3) == 0 ? i : before_return;
        immediates += move && operands[0] == '$' && patterns_memory(destination);
        zeros += move && strncmp(operands, "$0x0,", 5) == 0 && patterns_memory(destination);
        registers += move && operands[0] == '%' && patterns_memory(destination);
        constants += (move && operands[0] == '$' && !patterns_memory(destination)) || (strncmp(operation, "xor", 3) == 0 && comma != NULL && strncmp(operands, destination, (size_t)(comma - operands)) == 0);
        const bool jump = strcmp(operation, "jmp") == 0;
        indirect += jump && operands[0] == '*';
        increments += strncmp(operation, "add", 3) == 0 && strncmp(operands, "$0x4,%", 6) == 0;
        if (strcmp(operation, "lea") == 0 && strncmp(operands, "0x4(%", 5) == 0 && i + 1 < body->count)
        {
            // `lea 0x4(%BASE),%OTHER` and then a load through `(%BASE)` with no displacement, or one of 0x0.
            const char* close = strchr(operands, ')');
            char through[48];
            const int length = close != NULL ? (int)(close - (operands + 3)) + 1 : 0;
            snprintf(through, sizeof(through), "(%.*s", length, operands + 4);
            const char* next = body->instructions[i + 1].operands;
            early += length > 0 && (strncmp(next, through, strlen(through)) == 0 || (strncmp(next, "0x0", 3) == 0 && strncmp(next + 3, through, strlen(through)) == 0));
        }
        scratch += strstr(operands, "%r11") != NULL;
        const PatternsInstruction* before = i != 0 ? &body->instructions[i - 1] : NULL;
        const bool moved = before != NULL && strcmp(before->operation, "mov") == 0 && before->operands[0] == '%' && !patterns_memory(before->operands);
        copies += strcmp(operation, "mov") == 0 && operands[0] == '%' && !patterns_memory(operands);
        clean += jump && operands[0] == '*' && !moved;
        const char* loaded_comma = before != NULL ? strrchr(before->operands, ',') : NULL;
        loaded += jump && operands[0] == '*' && loaded_comma != NULL && strcmp(before->operation, "mov") == 0 && patterns_memory(before->operands) && strcmp(loaded_comma + 1, operands + 1) == 0;
        if (move && comma != NULL && loaded_comma != NULL && strcmp(before->operation, "mov") == 0 && loaded_comma[1] == '%')
        {
            // `mov MEMORY,%REGISTER` and then `mov %REGISTER,MEMORY`.
            char reversed[sizeof(before->operands) + 2];
            snprintf(reversed, sizeof(reversed), "%s,%.*s", loaded_comma + 1, (int)(loaded_comma - before->operands), before->operands);
            stored_back += patterns_memory(destination) && strcmp(operands, reversed) == 0;
        }
        if (jump && operands[0] != '*')
        {
            const unsigned long long target = strtoull(operands, NULL, 16);
            back_copies += moved && target < instruction->address;
            for (unsigned k = 0; k < body->count; k += 1)
            {
                to_indirect += body->instructions[k].address == target && strcmp(body->instructions[k].operation, "jmp") == 0 && body->instructions[k].operands[0] == '*';
            }
        }
    }
    bool valid = body->definitions == 1;
    switch (function->kind)
    {
    case PATTERNS_TRUTH:
        valid = valid && sets == 0;
        break;
    case PATTERNS_STORE:
        valid = valid && immediates == 6 && registers == 0 && constants == 0;
        break;
    case PATTERNS_SHIFT:
        valid = valid && shifts == 0;
        break;
    case PATTERNS_DISPATCH:
        valid = valid && indirect >= 4 && to_indirect == 0;
        break;
    case PATTERNS_FETCH:
        valid = valid && indirect >= 4 && clean >= 3 && increments >= 3;
        break;
    case PATTERNS_FRAME:
        valid = valid && indirect >= 4 && clean == indirect && early == 0;
        break;
    case PATTERNS_SPILLED:
        valid = valid && indirect >= 4 && loaded + 1 >= indirect;
        break;
    case PATTERNS_SELECT:
        valid = valid && sets == 0 && moves >= 1;
        break;
    case PATTERNS_FLOAT_EQUAL:
        valid = valid && sets == 0 && moves >= 2 && parity >= 1;
        break;
    case PATTERNS_FLOAT_RECURRENT:
        valid = valid && sets >= 2 && moves >= 1 && parity == 0;
        break;
    case PATTERNS_PAIR:
        valid = valid && patterns_pair_chain(body);
        break;
    case PATTERNS_WHOLE:
        valid = valid && zeros == 0;
        break;
    case PATTERNS_CLEARED:
        valid = valid && zeros == 8;
        break;
    case PATTERNS_GSUB:
        valid = valid && stored_back == 0 && scratch == 0;
        break;
    case PATTERNS_SKIP:
        valid = valid && back_copies == 0;
        break;
    case PATTERNS_ARMS:
        valid = valid && moves >= 1 && copies == 0;
        break;
    case PATTERNS_MASK:
        valid = valid && mask_definitions >= 1 && masked_consumers >= 1 && mask_to_integer == 0 && integer_to_mask == 0;
        break;
    case PATTERNS_MASK_SHARED:
        valid = valid && mask_definitions >= 1 && masked_consumers >= 2 && mask_to_integer == 1 && integer_to_mask == 0;
        break;
    case PATTERNS_MASK_CHANGED:
        valid = valid && mask_definitions >= 1 && masked_consumers >= 1;
        break;
    case PATTERNS_CONSTRUCT:
        valid = valid && stack_accesses == 0 && vector_stores == 1 && calls == 0;
        break;
    case PATTERNS_CONSTRUCT_ALL:
        valid = valid && (stack_accesses == 0 || patterns_output_pointer_spill(body)) && vector_stores == 1 && calls == 0;
        break;
    case PATTERNS_CONSTRUCT_INLINED:
        valid = valid && (!expanded || (stack_accesses == 0 && vector_stores == 1 && calls == 0));
        break;
    case PATTERNS_CONSTRUCT_VOLATILE:
        valid = valid && source_loads == 8;
        break;
    case PATTERNS_SEMANTIC:
        break;
    case PATTERNS_SHORT_LOOP:
        valid = valid && patterns_short_loop(body);
        break;
    case PATTERNS_CONVERT_RUNTIME:
        valid = valid && conversions >= 1;
        break;
    case PATTERNS_CONVERT_CONSTANT:
        valid = valid && conversions == 0;
        break;
    case PATTERNS_TRUNCATE:
        valid = valid && before_return == 1 && truncation_first && !truncation_memory;
        break;
    case PATTERNS_TRUNCATE_LOAD:
        valid = valid && before_return == 1 && truncation_first && truncation_memory;
        break;
    case PATTERNS_TRUNCATE_SOFTWARE:
        valid = valid && unsigned_truncations == 0 && signed_truncations == 1 && moves == 2;
        break;
    }
    if (!valid)
    {
        fprintf(stderr, "patterns shape %s: definitions=%u setcc=%u cmov=%u parity-cmov=%u shifts-by-zero=%u immediate-stores=%u register-stores=%u register-constants=%u indirect-jumps=%u jumps-to-them=%u clean-jumps=%u increments=%u early-increments=%u loaded-jumps=%u zero-stores=%u stored-back=%u register-copies=%u back-copies=%u r11=%u stack-accesses=%u source-loads=%u vector-stores=%u calls=%u mask-to-integer=%u integer-to-mask=%u mask-definitions=%u masked-consumers=%u conversions=%u unsigned-truncations=%u signed-truncations=%u before-return=%u\n",
                function->name, body->definitions, sets, moves, parity, shifts, immediates, registers, constants, indirect, to_indirect, clean, increments, early, loaded, zeros, stored_back, copies, back_copies, scratch, stack_accesses, source_loads, vector_stores, calls, mask_to_integer, integer_to_mask, mask_definitions, masked_consumers, conversions, unsigned_truncations, signed_truncations, before_return);

    }
    return valid;
}

static bool patterns_shapes(const char* path, bool expanded)
{
    static PatternsBody bodies[BUSTER_PATTERNS_COUNT];
    memset(bodies, 0, sizeof(bodies));
    unsigned current = BUSTER_PATTERNS_COUNT;
    FILE* stream = fopen(path, "r");
    bool valid = stream != NULL;
    char line[4096];
    while (valid && fgets(line, sizeof(line), stream) != NULL)
    {
        const char* open = strchr(line, '<');
        const char* close = open != NULL ? strstr(open, ">:") : NULL;
        if (close != NULL)
        {
            current = BUSTER_PATTERNS_COUNT;
            const size_t length = (size_t)(close - open - 1);
            for (unsigned i = 0; i < BUSTER_PATTERNS_COUNT; i += 1)
            {
                if (strlen(patterns_functions[i].name) == length && memcmp(open + 1, patterns_functions[i].name, length) == 0)
                {
                    current = i;
                    bodies[i].definitions += 1;
                }
            }
        }
        else if (current < BUSTER_PATTERNS_COUNT)
        {
            PatternsInstruction instruction = { 0 };
            int consumed = 0;
            const int fields = sscanf(line, " %llx:%n", &instruction.address, &consumed);
            if (fields == 1 && consumed > 0)
            {
                const char* cursor = line + consumed;
                cursor += strspn(cursor, " \t");
                // GNU objdump annotates some encodings, e.g. `{evex} vpinsrq ...`. Those prefixes are not mnemonics;
                // skipping them must not discard the real operands, including any forbidden stack-memory operand.
                while (valid && *cursor == '{')
                {
                    const char* close = strchr(cursor, '}');
                    valid = close != NULL && (close[1] == ' ' || close[1] == '\t');
                    if (valid)
                    {
                        cursor = close + 1;
                        cursor += strspn(cursor, " \t");
                    }
                }
                const size_t operation_length = strcspn(cursor, " \t\r\n");
                valid = valid && operation_length != 0 && operation_length < sizeof(instruction.operation);
                if (valid)
                {
                    memcpy(instruction.operation, cursor, operation_length);
                    cursor += operation_length;
                    cursor += strspn(cursor, " \t");
                    const size_t operands_length = strcspn(cursor, " \t\r\n");
                    valid = operands_length < sizeof(instruction.operands) && bodies[current].count < BUSTER_PATTERNS_INSTRUCTIONS;
                    if (valid)
                    {
                        memcpy(instruction.operands, cursor, operands_length);
                        bodies[current].instructions[bodies[current].count] = instruction;
                        bodies[current].count += 1;
                    }
                }
            }
        }
    }
    if (stream != NULL)
    {
        valid = !ferror(stream) && valid;
        valid = fclose(stream) == 0 && valid;
    }
    for (unsigned i = 0; i < BUSTER_PATTERNS_COUNT; i += 1)
    {
        valid = patterns_shape(&patterns_functions[i], &bodies[i], expanded) && valid;
    }
    return valid;
}

static bool patterns_report_value(const char* line, const char* name, unsigned long long* value)
{
    const char* field = strstr(line, name);
    char* end = NULL;
    errno = 0;
    const unsigned long long parsed = field != NULL ? strtoull(field + strlen(name), &end, 10) : 0;
    const bool valid = field != NULL && end != field + strlen(name) && errno != ERANGE && (*end == '\t' || *end == '\n');
    if (valid)
    {
        *value = parsed;
    }
    return valid;
}

static bool patterns_report(const char* path, bool constructors, bool expanded)
{
    unsigned minimum_functions = 0;
    for (unsigned i = 0; i < BUSTER_PATTERNS_COUNT; i += 1)
    {
        const bool constructor = strncmp(patterns_functions[i].name, "patterns_construct_", strlen("patterns_construct_")) == 0;
        // The x86-64-v4 unit's: its masks' and #4235's native truncations (the x86-64 unit's are the baselines).
        const bool truncation = strncmp(patterns_functions[i].name, "patterns_truncate_", strlen("patterns_truncate_")) == 0;
        const bool mask = strncmp(patterns_functions[i].name, "patterns_mask", strlen("patterns_mask")) == 0 || (truncation && strstr(patterns_functions[i].name, "_baseline") == NULL);
        minimum_functions += !mask && constructor == constructors;
    }
    FILE* stream = fopen(path, "r");
    bool valid = stream != NULL;
    unsigned reports = 0;
    char line[16384];
    while (valid && fgets(line, sizeof(line), stream) != NULL)
    {
        fputs(line, stderr);
        if (strncmp(line, "tier1\tfunctions=", strlen("tier1\tfunctions=")) == 0)
        {
            unsigned long long functions = 0;
            unsigned long long requested = 0;
            unsigned long long compiled = 0;
            unsigned long long fallbacks = 0;
            unsigned long long inlined = 0;
            valid = patterns_report_value(line, "\tfunctions=", &functions) &&
                    patterns_report_value(line, "\trequested=", &requested) &&
                    patterns_report_value(line, "\tcompiled=", &compiled) &&
                    patterns_report_value(line, "\tfallbacks=", &fallbacks) &&
                    patterns_report_value(line, "\tinlined=", &inlined) &&
                    functions >= minimum_functions && requested == functions && compiled == functions && fallbacks == 0 && (!constructors || (expanded ? inlined != 0 : inlined == 0));
            reports += 1;
        }
    }
    if (stream != NULL)
    {
        valid = !ferror(stream) && valid;
        valid = fclose(stream) == 0 && valid;
    }
    return valid && reports == 1;
}

int main(int argc, char** argv)
{
    bool valid = argc == 3;
    if (!valid)
    {
        fprintf(stderr, "usage: %s BUSTER_COMPILER CLANG (from the repository root)\n", argv[0]);
    }
    valid = patterns_pair_self_test() && valid;
    char directory[] = "/tmp/buster-patterns-XXXXXX";
    const bool created = valid && mkdtemp(directory) != NULL;
    valid = valid && created;
    char subject[128];
    char masks[128];
    char constructors[128];
    char oracle[128];
    char program[128];
    char assembly[128];
    char report[128];
    char constructor_report[128];
    // All paths have a fixed, bounded prefix and fixed suffixes, smaller than their buffers.
    snprintf(subject, sizeof(subject), "%s/subject.o", directory);
    snprintf(masks, sizeof(masks), "%s/masks.o", directory);
    snprintf(constructors, sizeof(constructors), "%s/constructors.o", directory);
    snprintf(oracle, sizeof(oracle), "%s/oracle.o", directory);
    snprintf(program, sizeof(program), "%s/program", directory);
    snprintf(assembly, sizeof(assembly), "%s/assembly.txt", directory);
    snprintf(report, sizeof(report), "%s/report.txt", directory);
    snprintf(constructor_report, sizeof(constructor_report), "%s/constructor-report.txt", directory);
    char source[] = "tests/driver/tier1_patterns.c";
    if (valid)
    {
        char* arguments[] = { argv[2], "-std=gnu17", "-O2", "-DBUSTER_TIER1_PATTERNS_ORACLE", "-c", source, "-o", oracle, NULL };
        char* reference[] = { argv[2], "-std=gnu17", "-O2", "-DBUSTER_TIER1_PATTERNS_SUBJECT", "-c", source, "-o", subject, NULL };
        char* mask_reference[] = { argv[2], "-std=gnu17", "-O2", "-march=x86-64-v4", "-mavx512vbmi2", "-DBUSTER_TIER1_PATTERNS_MASK_SUBJECT", "-c", source, "-o", masks, NULL };
        char* construct_reference[] = { argv[2], "-std=gnu17", "-O2", "-march=znver5", "-DBUSTER_TIER1_CONSTRUCT_SUBJECT", "-c", source, "-o", constructors, NULL };
        char* link[] = { argv[2], oracle, subject, masks, constructors, "-o", program, NULL };
        char* execute[] = { program, NULL };
        valid = patterns_run(arguments, NULL, NULL) && patterns_run(reference, NULL, NULL) && patterns_run(mask_reference, NULL, NULL) && patterns_run(construct_reference, NULL, NULL) && patterns_run(link, NULL, NULL) && patterns_run(execute, NULL, NULL);
        printf("Tier 1 patterns Clang subject: %s\n", valid ? "pass" : "FAIL");
    }
    for (unsigned scalar = 0; valid && scalar < 2; scalar += 1)
    {
        // Fresh outputs: an unsuccessful command must never reuse the preceding path's files.
        // Pin the existing baseline output target: #2932's check is of a scalar recurrence, before vectorization.
        unlink(subject);
        unlink(masks);
        unlink(report);
        // The existing scalar-pattern fixtures retain their original output target. Only the vector-construction
        // unit targets Zen 5; enabling that ISA globally would vectorize the older scalar-loop shape fixtures.
        char* compile[] = { argv[1], "--tier1", "--tier1-strict", "--verify", "--lanes", "1", "--tier1-report", "-march=x86-64", "-std=gnu17", "-DBUSTER_TIER1_PATTERNS_SUBJECT", "-c", source, "-o", subject, scalar ? "--scalar" : NULL, NULL };
        // The intrinsic headers' inline helpers inherit the unit's features. Keep this target on a separate object
        // so that the original scalar and whole-vector fixtures retain their baseline target and instruction shapes.
        char* compile_masks[] = { argv[1], "--tier1", "--tier1-strict", "--verify", "--lanes", "1", "--tier1-report", "-std=gnu17", "-march=x86-64-v4", "-mavx512vbmi2", "-DBUSTER_TIER1_PATTERNS_MASK_SUBJECT", "-c", source, "-o", masks, scalar ? "--scalar" : NULL, NULL };
        valid = patterns_run(compile, NULL, report) && patterns_report(report, false, false) && patterns_run(compile_masks, NULL, NULL);
        for (unsigned disabled = 0; valid && disabled < 2; disabled += 1)
        {
            unlink(constructors);
            unlink(program);
            unlink(assembly);
            unlink(constructor_report);
            const bool expanded = disabled == 0;
            char* construct[] = { argv[1], "--tier1", "--tier1-strict", "--verify", "--lanes", "1", "--tier1-report", "-march=znver5", "-std=gnu17", "-DBUSTER_TIER1_CONSTRUCT_SUBJECT", "-c", source, "-o", constructors, NULL, NULL, NULL };
            unsigned argument = sizeof(construct) / sizeof(construct[0]) - 3;
            if (scalar)
            {
                construct[argument++] = "--scalar";
            }
            if (!expanded)
            {
                construct[argument++] = "--tier1-passes=-inline";
            }
            char* link[] = { argv[2], oracle, subject, masks, constructors, "-o", program, NULL };
            char* execute[] = { program, NULL };
            char* disassemble[] = { "objdump", "-d", "--no-show-raw-insn", subject, masks, constructors, NULL };
            valid = patterns_run(construct, NULL, constructor_report) && patterns_report(constructor_report, true, expanded) &&
                    patterns_run(link, NULL, NULL) && patterns_run(execute, NULL, NULL) &&
                    patterns_run(disassemble, assembly, NULL) && patterns_shapes(assembly, expanded);
            printf("Tier 1 construction %s inline-%s: %s\n", scalar ? "scalar" : "default", expanded ? "on" : "off", valid ? "pass" : "FAIL");
        }
        printf("Tier 1 patterns %s: %s\n", scalar ? "scalar" : "default", valid ? "pass" : "FAIL");
    }
    if (valid)
    {
        unlink(subject);
        unlink(masks);
        unlink(constructors);
        unlink(oracle);
        unlink(program);
        unlink(assembly);
        unlink(report);
        unlink(constructor_report);
        valid = rmdir(directory) == 0;
    }
    if (!valid && created)
    {
        fprintf(stderr, "patterns regression artifacts retained in %s\n", directory);
    }
    return valid ? 0 : 1;
}

#endif
