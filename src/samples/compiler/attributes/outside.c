// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Addresses of functions and weak symbols that this unit doesn't define (#6106): a shared library's functions, and weak
// functions and objects that outside_main.c defines (out_has_*), a shared library does, or nothing does (out_no_*). They come
// from the global offset table, or a PIE doesn't link; everything that this unit defines, before or after its uses, keeps
// its direct address. wf_gates compares the names that have an entry with clang's, so no other data from outside may be here.

typedef unsigned long Size;
typedef int Compare(const char*, const char*);
typedef void Emit(const char* what, long value);

void free(void*);
void* malloc(Size);
Compare strcmp, strcoll;
extern __typeof__(strcmp) strcasecmp;
int atoi();
int out_named(const char*, const char*) __asm__("strverscmp");
int out_has_plain(int);
__attribute__((visibility("hidden"))) int out_has_hidden(int);
__attribute__((visibility("protected"))) int out_has_protected(int);
inline int out_has_inline(int x)
{
    return x + 40;
}

extern int out_no_function(int) __attribute__((weak));
extern int out_has_function(int) __attribute__((weak));
extern int out_no_hidden(int) __attribute__((weak, visibility("hidden")));
extern Size strlen(const char*) __attribute__((weak));
extern unsigned char out_strlen_byte __asm__("strlen");
extern int out_no_object __attribute__((weak));
extern int out_has_object __attribute__((weak));
extern short out_no_array[] __attribute__((weak));
extern short out_has_array[] __attribute__((weak));
extern struct { char c; double d; long l[3]; } out_no_struct __attribute__((weak)), out_has_struct __attribute__((weak));
extern char** environ __attribute__((weak));
#pragma weak out_no_pragma
extern int out_no_pragma;
#pragma weak out_has_pragma
int out_has_pragma(int);

// Weak only by a declaration after its use, which clang ignores.
extern int out_has_late;
static int late(void)
{
    return &out_has_late != 0 ? out_has_late : 60;
}
extern int out_has_late __attribute__((weak));

// Defined by this unit, below the uses.
int out_later(int);
static int later(int);
int out_later_object;
__attribute__((weak)) int out_weak(int);

struct Operations
{
    void (*release)(void*);
    void* (*get)(Size);
    Compare* compare[2];
};

static void (*const table[2])(void*) = { free, 0 };

static int call(Compare* f, const char* a, const char* b)
{
    return f(a, b) < 0;
}

static __attribute__((noinline)) Compare* choose(int i)
{
    return i == 0 ? strcmp : i == 1 ? &strcoll : i == 2 ? *strcasecmp : out_named;
}

static void functions(Emit emit)
{
    extern int abs(int);
    struct Operations own = { free, .get = malloc, { strcmp, &strcasecmp } };
    const struct Operations copy = (struct Operations){ .release = own.release, .get = &malloc, { choose(0), choose(2) } };
    int (*number)() = atoi;
    int (*absolute)(int) = abs;
    char* const p = own.get(4);
    p[0] = 'x';
    p[1] = 0;
    emit("calls", call(strcmp, "a", p) + call(copy.compare[1], "Y", p) * 2 + call(choose(3), "a9", "a10") * 4 + number("7") * 8 + absolute(-3) * 100);
    copy.release(p);
    emit("equal", (own.release == free) + (own.get == copy.get) * 2 + (copy.compare[1] == strcasecmp) * 4 + (table[0] == own.release) * 8 +
                      (choose(1) != strcmp) * 16 + (free ? 32 : 0) + (!malloc ? 0 : 64) + ((void*)free != (void*)malloc) * 128);
    const Size at = (Size)free;
    const char* const second = (const char*)free + 2;
    emit("bytes", (second - (const char*)at) + (*(const char*)free == *(const char*)at) * 4 + (((const unsigned char*)free)[2] == *(const unsigned char*)second) * 8);
    int (*f[4])(int);
    f[0] = out_has_plain;
    f[1] = out_has_hidden;
    f[2] = out_has_inline;
    f[3] = out_has_protected;
    long sum = 0;
    for (int i = 0; i < 4; i += 1)
    {
        sum = sum * 100 + f[i](i);
    }
    emit("another unit's", sum);
}

static void weak_functions(Emit emit)
{
    int (*const no)(int) = out_no_function;
    int (*const has)(int) = out_has_function;
    emit("absent", (no == 0) + (out_no_function ? 0 : 2) + (!&out_no_hidden) * 4 + (out_no_function == out_no_hidden) * 8);
    emit("absent call", out_no_function ? out_no_function(1) : 5);
    emit("present", (has != 0) + (out_has_function ? out_has_function(3) : 0) * 2 + (strlen && has == &out_has_function ? (long)strlen("four") * 100 : 0) +
                        (&out_strlen_byte != 0 && out_strlen_byte == *(const unsigned char*)strlen ? 1000 : 0));
    emit("pragma", (out_has_pragma ? out_has_pragma(4) : -1) + (&out_no_pragma == 0) * 1000);
}

static void weak_objects(Emit emit, int i)
{
    int* const no = &out_no_object;
    int* const has = &out_has_object;
    emit("absent", (no == 0) + (&out_no_object ? out_no_object : 2) + (out_no_array ? out_no_array[i] : 4) + (&out_no_struct ? out_no_struct.l[i] : 8) + late());
    if (&out_no_object)
    {
        out_no_object += i;
        out_no_array[i] = out_no_array[3];
        out_no_struct.d *= i;
    }
    if (has)
    {
        out_has_object += i;
        *has *= 3;
        out_has_array[i] += out_has_array[1];
        out_has_array[0] = (short)(out_has_object - 1);
        out_has_struct.d *= out_has_object;
        out_has_struct.l[i] = out_has_struct.c + out_has_array[i];
        out_has_struct.l[1] ^= out_has_array[2];
    }
    emit("present", out_has_object + (long)out_has_struct.d + out_has_struct.l[2] + (out_has_struct.l[1] < out_has_object) + (long)(&out_has_array[3] - out_has_array));
    emit("a library's", &environ != 0 && environ != 0);
}

static void own_symbols(Emit emit)
{
    int (*f[3])(int) = { out_later, later, out_weak };
    int* const p = &out_later_object;
    *p += 2;
    emit("own", f[0](1) + f[1](2) * 10 + f[2](3) * 100 + out_later_object * 1000);
}

void out_run(Emit emit)
{
    functions(emit);
    weak_functions(emit);
    weak_objects(emit, 2);
    own_symbols(emit);
}

int out_later(int x)
{
    return x + 1;
}

static int later(int x)
{
    return x + 2;
}

int out_weak(int x)
{
    return x + 3;
}

int out_later_object = 4;
