typedef int Extended __attribute__((ext_vector_type(4)));
typedef int Plain __attribute__((vector_size(16)));
typedef _Bool Mask __attribute__((ext_vector_type(4)));
typedef const Extended QualifiedVector;
typedef int *Pointer;
typedef const Pointer QualifiedPointer;
typedef _Atomic(Pointer) AtomicPointer;

#ifndef VALID_ONLY
struct Record { int member; };
int function(int);
#define CONJUNCTION(a, b) ((a) && (b))

void reject_operands(Extended a, Plain gnu, Mask mask, Pointer pointer, QualifiedVector vector,
                     QualifiedPointer qualified, AtomicPointer atomic, struct Record record, double _Complex complex_value)
{
    int array[4];
    (void)(a && pointer);
    (void)(pointer || a);
    (void)(gnu && pointer);
    (void)(pointer || gnu);
    (void)(a && record);
    (void)(complex_value || a);
    (void)(a && array);
    (void)(function || a);
    (void)(a && (void)0);
    (void)CONJUNCTION(vector, qualified);
    (void)(a || atomic);
#if __STDC_VERSION__ >= 202311L
    (void)(nullptr && a);
#endif
    (void)(mask && pointer);
    (void)(pointer || mask);
    (void)(gnu || gnu);
    unavailable;
}
#endif

void accept_operands(Extended a, Extended b, Pointer pointer)
{
    (void)(a && b);
    (void)(a && 1);
    (void)(1 || a);
    (void)(pointer && pointer);
}
