// #4628: a block-scope declaration without a prototype isn't a K&R definition's possible prototype: only the definition
// warns, and a library builtin's merged definition not at all. A file-scope one still gets the declaration form.
void f(void) { int mine(); int abs(); }
int mine(a) int a; { return a; }
int abs(a) int a; { return a; }
int other();
void g(void) { int other(); }
int other(a) int a; { return a; }
