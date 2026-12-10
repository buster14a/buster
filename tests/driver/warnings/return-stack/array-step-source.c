/* A local array's address moved by pointer arithmetic warns as its decay does, a fixed-size one's and a variable
   length one's (#4668), as clang's lifetime check looks through the step; a static array's and a parameter's don't. */
int *fixed_step(void) { int a[4]; return a + 1; }
int *fixed_step_first(void) { int a[4]; return 2 + a; }
int *fixed_step_back(void) { int a[4]; return a - 1; }
long *variable_step(int n) { long a[n]; return a + 1; }
long *variable_decay(int n) { long a[n]; return a; }
int *element_address(void) { int a[4]; return &a[1]; }
int *fixed_decay(void) { int a[4]; return a; }
int *static_step(void) { static int a[4]; return a + 1; }
int *parameter_step(int *q) { return q + 1; }
long difference(void) { int a[4]; return (a + 3) - a; }
unsigned long sizeof_step(void) { short a[4]; return sizeof(a + 0 + 1); }
