// #4629: a K&R definition's too-many and too-few arguments warnings underline the callee's expression, as clang's
// Fn->getSourceRange() does: a name, a parenthesized name and a dereference, user-named and a library builtin's.
int mine(a) int a; { return a; }
int pair(a, b) int a, b; { return a + b; }
int abs(a) int a; { return a; }
int f(void) { return mine(1, 2) + (mine)(3, 4) + pair(5) + (*pair)(6) + abs(7, 8); }
