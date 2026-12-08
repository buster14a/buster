/* A returned value that is itself an address of a local (or an address that still is one after pointer arithmetic
   with an integer, or a cast, or a conditional's arm) warns, as clang does (#4342). */
int *plain(int a) { return &a; }
int *plus_integer(int a) { return &a + 1; }
int *minus_integer(int a, int b) { return &a - 1; }
long cast_address(int a) { return (long)&a; }
int *arm_of_conditional(int a, int b) { return (&a - &b) ? &a : &b; }
