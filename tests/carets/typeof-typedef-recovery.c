typedef __typeof__(unavailable) Broken;
Broken *first_use;
int diagnosed = missing_initializer;

typedef double Broken;
_Static_assert(sizeof(Broken) == sizeof(int), "the first binding retains int");

typedef double Existing;
typedef __typeof__(missing_redeclaration) Existing;
_Static_assert(sizeof(Existing) == sizeof(double), "the earlier valid binding remains");

#define LEFT missing_left
typedef __typeof__(LEFT + missing_right) Grouped, Discarded;
Grouped value;
int *typed_use = &value;

typedef __typeof__(another_missing) First, Skipped = 1;
First kept;

typedef __typeof__(1.0) Valid;
_Static_assert(sizeof(Valid) == sizeof(double), "valid typedef still binds normally");
int final = missing_final;
Discarded rejected;
