// #4625: an argument count error notes the callee's declaration only where clang gives it no builtin ID: a library
// builtin's declaration, written, empty-list, defined or redeclared in a block, has one; a user-named or static one hasn't.
int abs(int);
long labs(long x) { return x; }
static int mine(int);
int written(void) { return abs(1, 2); }
int empty(void) { int llabs(); return llabs(); }
long defined(void) { return labs(1, 2); }
int block(void) { int abs(int); return abs(); }
int user(void) { return mine(1, 2); }
static int mine(int x) { return x; }
