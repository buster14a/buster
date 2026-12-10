/* A block's automatic array with an initializer whose bounds fold (#4743): clang folds it to a constant array, as it
   does a static one's, with -Wgnu-folding-constant at its name, `= {}` and a string's too; one whose bound doesn't fold
   stays variable and its initializer is the error; a pointer to such an array, an array without an initializer and an
   array of pointers that doesn't fold stay variable and quiet. */
extern int n;
int folded_list(int x) { int s[1 ? 2 : n] = { 1 }; return s[0] + x; }
int folded_empty(int x) { int s[1 ? 2 : n] = {}; return s[0] + x; }
int folded_string(int x) { char s[1 ? 2 : n] = "a"; return s[0] + x; }
int folded_both(int x) { int s[1 ? 2 : n][1 ? 3 : n] = { 1 }; return s[0][0] + x; }
int folded_grouped(int x) { int (s[1 ? 2 : n]) = { 1 }; return s[0] + x; }
int folded_second(int x) { int a[x], s[1 ? 2 : n] = { 1 }; return s[0] + a[0] + x; }
int folded_register(int x) { register int s[1 ? 2 : n] = { 1 }; return x; }
int folded_pointers(int x) { int *s[1 ? 2 : n] = { 0 }; return (s[0] != 0) + x; }
int variable_inner(int x) { int s[n][1 ? 2 : n] = { 1 }; return s[0][0] + x; }
int variable_outer(int x) { int s[1 ? 2 : n][n] = { 1 }; return s[0][0] + x; }
int variable_plain(int x) { int s[n] = { 1 }; return s[0] + x; }
int quiet_pointer(int x) { int (*p)[1 ? 2 : n] = 0; return (p != 0) + x; }
int quiet_uninitialized(int x) { int s[1 ? 2 : n]; s[0] = x; return s[0]; }
