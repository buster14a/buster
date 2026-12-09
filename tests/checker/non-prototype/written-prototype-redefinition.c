// #4632: a K&R redefinition of a prototyped definition: its deprecation warning at the merge, then the redefinition's error,
// then its body's warning, and none after the body.
int f(int a) { return a; }
int f(a) int a; { int x = {{1}}; return a + x; }
