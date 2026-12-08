// -Warray-bounds of a constant subscript whose base is no constant array (#4461): clang's CheckArrayAccess warns
// where the element after the indexed one would end past the 64-bit address space, for a pointer, an incomplete
// array, a flexible array member and its emulations, through casts of the base. A 64-bit index of ~0 wraps to 0
// and stays quiet, a 128-bit one doesn't; a negative signed index, a byte's element, a cast's or `sizeof`'s operand
// and an initializer list's element stay quiet. An index's range leaves out its parentheses, a bounded array's too.
extern int incomplete[];
struct Flexible
{
    int n;
    int tail[];
};
struct Emulated
{
    int n;
    int tail[1];
};

long pointer(long* v, long c)
{
    return v[- sizeof c];
}

long quiet(long* v, char* bytes, long c)
{
    return v[0xffffffffffffffffUL] + bytes[- sizeof c] + v[-2] + v[0x7ffffffffffffffeL / 8] + (long)sizeof(v[1ULL << 62]) + (long)v[1ULL << 62];
}

long wide(char* bytes, long* v)
{
    return bytes[(unsigned __int128)~0UL] + v[(__int128)1 << 70] + v[0x7fffffffffffffffL];
}

int members(struct Flexible* f, struct Emulated* e)
{
    return f->tail[1ULL << 62] + e->tail[1ULL << 62] + (1ULL << 63)[incomplete];
}

long through(long** rows, long (*matrix)[4], void* any)
{
    return rows[1ULL << 61][0] + matrix[1ULL << 59][0] + ((long*)any)[1ULL << 61];
}

long* addresses(long* v)
{
    long* list[2] = { v, &v[1ULL << 62] };
    return &v[1ULL << 62] + (list[0] != 0);
}

int parenthesized(int* p)
{
    static int bounded[4];
    return p[(1ULL << 62)] + bounded[(5)] + (6)[bounded];
}
