typedef int Extended __attribute__((ext_vector_type(4)));
typedef int ExtendedWide __attribute__((ext_vector_type(8)));
typedef int Plain __attribute__((vector_size(16)));
typedef int PlainWide __attribute__((vector_size(32)));
typedef float FloatVector __attribute__((ext_vector_type(4)));
typedef const Extended QualifiedVector;

#ifndef VALID_ONLY
#define DISJUNCTION(a, b) ((a) || (b))

void reject_operands(Extended a, ExtendedWide wide, Plain gnu, PlainWide gnu_wide, QualifiedVector qualified, float real)
{
    (void)(a && 1.5);
    (void)(1.5 || a);
    (void)(qualified && real);
    (void)(real || qualified);
    (void)(gnu && 1.5);
    (void)DISJUNCTION(1.5, gnu);
    (void)(a && wide);
    (void)(wide || a);
    (void)(gnu && gnu_wide);
    (void)(gnu_wide || gnu);
    (void)(gnu && wide);
    (void)(wide || gnu);
    (void)(gnu && 1);
    (void)(real || gnu);
    unavailable;
}
#endif

Extended accept_operands(Extended a, Extended b, Plain gnu, FloatVector floating, int scalar, float real)
{
    (void)(a && 1);
    (void)(scalar || a);
    (void)(floating && real);
    (void)(2 || floating);
    (void)(a && b);
    (void)(a || gnu);
    return gnu || a;
}
