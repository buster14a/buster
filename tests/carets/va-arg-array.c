// va_arg of an array type: clang's -Wvarargs warning at the type, where arguments will never be compatible with
// the array type (#4858). Pointer types are quiet controls, as is a va_arg in an unevaluated operand.
#include <stdarg.h>

typedef int A3[3];
struct S
{
    int x;
};

long take_array(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int* d = va_arg(ap, int[3]);
    va_end(ap);
    return d != 0;
}
long take_array_char(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    char* d = va_arg(ap, char[10]);
    va_end(ap);
    return d != 0;
}
long take_array_float(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    float* d = va_arg(ap, float[2]);
    va_end(ap);
    return d != 0;
}
long take_array_typedef(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int* d = va_arg(ap, A3);
    va_end(ap);
    return d != 0;
}
long take_array_vla(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int* d = va_arg(ap, int[n]);
    va_end(ap);
    return d != 0;
}
long take_pointer(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int* d = va_arg(ap, int*);
    va_end(ap);
    return d != 0;
}
long take_pointer_pointer(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    char** d = va_arg(ap, char**);
    va_end(ap);
    return d != 0;
}
long take_struct_pointer(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    struct S* d = va_arg(ap, struct S*);
    va_end(ap);
    return d != 0;
}
long take_sizeof(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long d = sizeof(va_arg(ap, int[3])) != 0;
    va_end(ap);
    return d;
}
