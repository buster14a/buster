typedef int GNUVector __attribute__((vector_size(16)));
typedef int Vector __attribute__((ext_vector_type(4)));
typedef float Floating __attribute__((ext_vector_type(4)));
typedef const Floating ConstFloating;
typedef const Vector ConstVector;
typedef _Bool Mask __attribute__((ext_vector_type(4)));
typedef short Small __attribute__((ext_vector_type(4)));
typedef short SmallAlias __attribute__((ext_vector_type(4)));
typedef short Wide __attribute__((ext_vector_type(8)));

#ifndef VALID_ONLY
#define SELECT(c, a, b) ((c) ? (a) : (b))

void bad(ConstFloating f, ConstVector c, Vector v, Small a, SmallAlias b,
         Wide w, GNUVector g, int n, long l, double d)
{
    (void)SELECT(f, v, v);
    (void)(c ? n : l);
    (void)(c ? a : a);
    (void)(c ? a : b);
    (void)(c ? w : w);
    (void)(c ? a : (short)1);
    (void)(n ? g : d);
    (void)(n ? d : g);
    (void)(c ? g : d);
    (void)(g ? n : n);
    missing;
}
#endif

Small select_mask(Mask c, Small a, Small b)
{
    return c ? a : b;
}

Vector select_vector(Vector c, Vector a, Vector b)
{
    return c ? a : b;
}

GNUVector select_scalar(int c, GNUVector a, short b)
{
    return c ? a : b;
}
