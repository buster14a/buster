// #4632: a K&R definition merging with a written prototype of as many parameters gets its deprecation warning at the merge,
// before a conflicting-types error and before its body's diagnostics, and again after its body once that conflict leaves
// it unmerged; another count is the error alone.
int f(int *);
int f(a) long a; { return 0; }
int g(int);
int g(a, b) int a, b; { return 0; }
int h(int);
int h(a) int a; { int x = {{1}}; return a + x; }
