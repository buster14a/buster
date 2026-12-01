struct Record;
typedef struct Record Arg;
union Other;
extern int array[];

void variadic(int, ...);
void with_pointer(int *, ...);
void void_value(void);
extern void (*_Atomic atomic_callee)(int, ...);

void calls(Arg *p, union Other *q, void (*indirect)(int, ...))
{
    variadic(0, *p, array, (void_value()), (*p));
    indirect(0, void_value(), p, (*q), q);
    atomic_callee(0, *p, *q);
    with_pointer(12, *p, *q);
}

struct Record { int value; };
void after_completion(Arg value)
{
    variadic(0, value, array, variadic);
}
