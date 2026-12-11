// va_arg of a promotable type: clang's -Wvarargs warning at the type, naming the type arguments are promoted to
// (#4858). Valid types, and a va_arg in an unevaluated operand, are quiet controls.
#include <stdarg.h>

enum EShort : short
{
    ES0
};
enum EUChar : unsigned char
{
    EU0
};
enum EPlain
{
    EP0
};
typedef float F;
typedef unsigned char UC;
typedef enum EShort ES;
struct S
{
    int x;
};

float take_float(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    float d = va_arg(ap, float);
    va_end(ap);
    return d;
}
long take_bool(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    _Bool d = va_arg(ap, _Bool);
    va_end(ap);
    return d;
}
long take_char(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    char d = va_arg(ap, char);
    va_end(ap);
    return d;
}
long take_schar(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    signed char d = va_arg(ap, signed char);
    va_end(ap);
    return d;
}
long take_uchar(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    unsigned char d = va_arg(ap, unsigned char);
    va_end(ap);
    return d;
}
long take_short(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    short d = va_arg(ap, short);
    va_end(ap);
    return d;
}
long take_ushort(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    unsigned short d = va_arg(ap, unsigned short);
    va_end(ap);
    return d;
}
float take_const_float(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    float d = va_arg(ap, const float);
    va_end(ap);
    return d;
}
long take_volatile_uchar(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    unsigned char d = va_arg(ap, volatile unsigned char);
    va_end(ap);
    return d;
}
float take_typedef_float(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    F d = va_arg(ap, F);
    va_end(ap);
    return d;
}
long take_typedef_uchar(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    UC d = va_arg(ap, UC);
    va_end(ap);
    return d;
}
long take_enum_short(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    enum EShort d = va_arg(ap, enum EShort);
    va_end(ap);
    return d + ES0;
}
long take_enum_uchar(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    enum EUChar d = va_arg(ap, enum EUChar);
    va_end(ap);
    return d + EU0;
}
long take_enum_typedef(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    ES d = va_arg(ap, ES);
    va_end(ap);
    return d;
}
long take_int(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int d = va_arg(ap, int);
    va_end(ap);
    return d;
}
long take_uint(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    unsigned int d = va_arg(ap, unsigned int);
    va_end(ap);
    return d;
}
double take_double(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    double d = va_arg(ap, double);
    va_end(ap);
    return d;
}
long take_long_double(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    long double d = va_arg(ap, long double);
    va_end(ap);
    return (long)d;
}
long take_enum_plain(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    enum EPlain d = va_arg(ap, enum EPlain);
    va_end(ap);
    return d + EP0;
}
long take_pointer(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int* d = va_arg(ap, int*);
    va_end(ap);
    return d != 0;
}
struct S take_struct(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    struct S d = va_arg(ap, struct S);
    va_end(ap);
    return d;
}
double take_complex_float(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    _Complex float d = va_arg(ap, _Complex float);
    va_end(ap);
    return d != 0;
}
double take_complex_double(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    _Complex double d = va_arg(ap, _Complex double);
    va_end(ap);
    return d != 0;
}
double take_float16(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    _Float16 d = va_arg(ap, _Float16);
    va_end(ap);
    return (double)d;
}
double take_sizeof(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    double d = sizeof(va_arg(ap, float)) != 0;
    va_end(ap);
    return d;
}
