// __alignof__ of a name reads the largest aligned attribute of its declaration and of the earlier declarations it
// inherits them from (#4162): clang's getDeclAlign takes Decl::getMaxAlignment over the attributes mergeDeclAttributes
// copies, a function's too, which its type can't hold. Where the definition has no attribute, the symbol is still
// aligned as an earlier declaration asks. clang 23's build returns n: no answer wrong.
void f16(void) __attribute__((aligned(16)));
void f16(void)
{
}
void f2(void) __attribute__((aligned(2)));
void f2(void)
{
}
__attribute__((aligned(64))) void f64(void)
{
}
static void s32(void) __attribute__((aligned(32)));
static void s32(void)
{
}
void plain(void)
{
}
void largest(void) __attribute__((aligned(8), aligned(32), aligned(16)));
void largest(void)
{
}
extern long arr4[] __attribute__((aligned(4)));
long arr4[3];
extern long arr32[] __attribute__((aligned(32)));
long arr32[3];
extern long x32 __attribute__((aligned(32)));
long x32;
extern long q32 __attribute__((aligned(32)));
extern long q32 __attribute__((aligned(8)));
long q32;
long y16;
char before_y[__alignof__(y16)];
extern long y16 __attribute__((aligned(16)));
char after_y[__alignof__(y16)];
extern long z2 __attribute__((aligned(2)));
extern long z2 __attribute__((aligned(16)));
long z2;
long m __attribute__((aligned(4), aligned(64)));
extern long m;
// In constant expressions too: arrays' bounds, enumeration constants and _Alignas's operand.
char bound_f[__alignof__(f16)];
char bound_x[__alignof__(x32)];
char bound_s[__alignof__ s32];
enum { enum_f64 = __alignof__(f64), enum_arr4 = __alignof__(arr4) };
static _Alignas(__alignof__(f64)) char by_function;
static _Alignas(__alignof__(arr32)) char by_inherited;
// A block's extern redeclaration inherits the file's.
static unsigned long inner(void)
{
    extern long arr32[];
    return __alignof__(arr32);
}
static int low(const void* p, unsigned long mask)
{
    return (int)((unsigned long)p & mask);
}
int tested(int n)
{
    s32();
    const unsigned long got[] =
    {
        __alignof__(f16), __alignof__(f2), __alignof__(f64), __alignof__(s32), __alignof__(plain), __alignof__(largest),
        __alignof__((f16)), __alignof__(&f16), __alignof__(*f16), __alignof__(__extension__ f16), __alignof__(arr4),
        __alignof__(arr32), __alignof__(x32), __alignof__(q32), sizeof before_y, sizeof after_y, __alignof__(z2),
        __alignof__(m), inner(), sizeof bound_f, sizeof bound_x, sizeof bound_s, enum_f64, enum_arr4,
        __alignof__(_Generic(0, int: x32)), __alignof__(by_function), __alignof__(by_inherited),
    };
    const unsigned long want[] = { 16, 2, 64, 32, 4, 32, 16, 8, 4, 16, 4, 32, 32, 32, 8, 16, 16, 64, 32, 16, 32, 32, 64, 4, 32, 64, 32 };
    // The first wrong answer, 1 + i for got[i]'s, else 0; then a symbol below its declarations' alignment, 100 + its
    // place.
    int wrong = 0;
    for (unsigned i = 0; i < sizeof got / sizeof got[0]; i += 1)
    {
        wrong = wrong == 0 && got[i] != want[i] ? 1 + (int)i : wrong;
    }
    const int places[] =
    {
        low((const void*)f16, 15), low((const void*)f64, 63), low((const void*)largest, 31), low(arr32, 31), low(&x32, 31),
        low(&q32, 31), low(&z2, 15), low(&m, 63), low(&by_function, 63), low(&by_inherited, 31),
    };
    for (unsigned i = 0; i < sizeof places / sizeof places[0]; i += 1)
    {
        wrong = wrong == 0 && places[i] != 0 ? 100 + (int)i : wrong;
    }
    f16();
    f2();
    f64();
    plain();
    largest();
    return wrong * 1000 + n + (int)(arr4[0] + arr32[0] + x32 + q32 + y16 + z2 + m) + by_function + by_inherited;
}
