/* A pointer difference is an integer, not an address of stack memory, so none of these returns warns (#4342). Clang
   prints nothing for them. The address of a local still reaches a return through the difference's operands, where
   nothing else makes it one. */
typedef __PTRDIFF_TYPE__ Diff;
long plain(int a, int b) { return &a - &b; }
long through_pointers(int a, int b) { int *p = &a; int *q = &b; return p - q; }
long cast_difference(int a, int b) { return (long)(&a - &b); }
Diff typedef_difference(int a, int b) { return &a - &b; }
long array_difference(int a[4]) { return &a[3] - &a[0]; }
long sum_of_differences(int a, int b) { return (&a - &b) + (&b - &a); }
long comparison_beside(int a, int b) { return (&a == &b) + (&a - &b); }
long difference_in_condition(int a, int b) { return (&a - &b) ? 1 : 2; }
long difference_beside_address(int a, int b) { return (&a - &b) + (long)&a; }
long cast_address_plus(int a) { return (long)&a + 1; }
