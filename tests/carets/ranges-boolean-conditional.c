typedef _Bool Mask __attribute__((ext_vector_type(4)));
typedef const Mask ConstMask;
typedef int Vector __attribute__((ext_vector_type(4)));

#ifndef VALID_ONLY
#define SELECT(c, l, r) ((c) ? (l) : (r))

Mask reject_scalar_return(int c, Mask a, Mask b)
{
    return c ? a : b;
}

void reject_scalar_predicate(int c, int *pointer, Mask a, Mask b, ConstMask qualified, Vector v)
{
    (void)(c ? a : b);
    (void)(pointer ? a : 0);
    (void)(c ? 0 : a);
    (void)(c ? v : a);
    (void)(c ? (a ? a : b) : b);
    (void)((c) ?: a);
    (void)SELECT(c, qualified, b);
    unavailable;
}
#endif

Mask accept_mask_predicate(Mask predicate, Mask a, Mask b)
{
    return predicate ? a : b;
}

Vector accept_scalar_predicate(int predicate, Vector a, Vector b)
{
    return predicate ? a : b;
}
