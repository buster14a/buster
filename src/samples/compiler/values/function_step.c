// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Arithmetic on functions (#6169). GNU C takes a function for an object of size 1 there, as it does void, so `f + 1` is one byte
// behind f. ISO C has no such arithmetic (C17 6.5.6p2). function_step_main.c prints what each function returns, and the values
// suite compares that with clang's output, linked with -pie and with -no-pie: above 4 GB, a sum that was cut to 32 bits shows.
// Every step comes in at run time, also a step of 0, which a compiler may drop if it sees it.

typedef int (*FsFn)(int);

int fs_int(int x)
{
    return x;
}

int fs_other(int x)
{
    return -x;
}

double fs_double(void)
{
    return 3;
}

// A name has the type of a pointer to the function in every operator, and not its result's.
long fs_name(long k)
{
    return (long)(fs_int + k) - (long)fs_int;
}

long fs_name_of_double(long k)
{
    return (long)(fs_double + k) - (long)fs_double;
}

long fs_name_by_int(int k)
{
    return (long)(fs_int + k) - (long)fs_int;
}

long fs_name_second(long k)
{
    return (long)(k + fs_int) - (long)fs_int;
}

long fs_name_back(long k)
{
    return (long)(fs_int - k) - (long)fs_int;
}

long fs_pointer(FsFn fp, long k)
{
    return (char*)(fp + k) - (char*)fp;
}

long fs_pointer_by_char(FsFn fp, signed char k)
{
    return (char*)(fp + k) - (char*)fp;
}

long fs_pointer_by_constant(FsFn fp)
{
    return (char*)(fp + 3) - (char*)fp;
}

long fs_star(FsFn fp, long k)
{
    return (char*)(*fp + k) - (char*)fp;
}

long fs_member(const struct { char c; FsFn f; }* s, long k)
{
    return (char*)(s->f + k) - (char*)s->f;
}

long fs_conditional(int c, FsFn f, FsFn g, long k)
{
    return (char*)((c ? f : g) + k) - (char*)(c ? f : g);
}

long fs_conditional_null(int c, FsFn f, long k)
{
    return (char*)((c ? f : (void*)0) + k) - (char*)f;
}

long fs_conditional_names(int c, long k)
{
    return (char*)((c ? fs_int : fs_other) + k) - (char*)(c ? fs_int : fs_other);
}

long fs_added(FsFn fp, long k)
{
    const FsFn was = fp;
    fp += k;
    return (char*)fp - (char*)was;
}

long fs_taken(FsFn fp, long k)
{
    const FsFn was = fp;
    fp -= k;
    return (char*)fp - (char*)was;
}

long fs_counted(FsFn fp)
{
    const FsFn a = fp++;
    const FsFn b = ++fp;
    const FsFn c = fp--;
    const FsFn d = --fp;
    return ((char*)b - (char*)a) * 100 + ((char*)c - (char*)a) * 10 + ((char*)d - (char*)a);
}

long fs_distance(FsFn f, FsFn g)
{
    return f - g;
}

// A pointer to a pointer to a function steps by a pointer.
long fs_table(FsFn* table, long k)
{
    return (char*)(table + k) - (char*)table;
}

long fs_sizes(FsFn fp)
{
    return (long)(sizeof(*fp) * 100 + sizeof(fp + 1) * 10 + sizeof(*(fp + 1)));
}
