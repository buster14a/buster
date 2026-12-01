typedef int CounterType;
extern int operand;

int gnu_name __attribute__((mode((const CountreType)operand)));
int c23_name [[gnu::mode((const CountreType)missing), gnu::unrelated]];
int gnu_keyword __attribute__((mode(sizeof(volatile unsignd))));

#define CAST(T) mode((const T)operand)
int macro_argument __attribute__((CAST(CountreType)));

int unresolved __attribute__((mode((const UnrelatedType)operand), unrelated));
int known_type [[gnu::mode((const CounterType)operand)]];
int valid [[gnu::mode(SI)]];
