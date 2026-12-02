typedef int Vector __attribute__((vector_size(16)));
typedef int Alias __attribute__((vector_size(16)));
typedef float FloatVector __attribute__((vector_size(16)));
typedef float Extended __attribute__((ext_vector_type(4)));
typedef int ExtendedInt __attribute__((ext_vector_type(4)));
typedef const Vector ConstVector;
typedef _Bool BoolVector __attribute__((ext_vector_type(4)));
typedef const BoolVector ConstBoolVector;
typedef int Number;

#ifndef VALID_ONLY
#define LOGIC(a, b) ((a) || (b))
#define WRAP(x) ((x))

Vector left(void);
Alias right(void);

int bad(Vector a, Vector b, Number n, FloatVector v, Extended e, ConstVector cv)
{
    (void)(a && b);
    (void)((left()) || (right()));
    (void)(a || v);
    (void)(WRAP(a) && n);
    (void)(n || (Vector){ 1, 2, 3, 4 });
    (void)LOGIC(a, v);
    (void)(a && e);
    (void)(cv && n);
    return missing;
}

void bad_masks(BoolVector x, BoolVector y, ConstBoolVector z, ExtendedInt v, int n)
{
    (void)((x) && (y));
    (void)LOGIC(x, y);
    (void)(x || v);
    (void)(n && z);
}
#endif

int good(int a, int b, ExtendedInt x, ExtendedInt y, Extended e, Vector v)
{
    (void)(x && y);
    (void)(e && v);
    return a || b;
}

BoolVector good_masks(BoolVector a, BoolVector b)
{
    return a & b;
}
