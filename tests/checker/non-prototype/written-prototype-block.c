// #4632, #4614: a block-scope prototype merges with a later K&R definition at file scope (with the parameter's warning and
// note), and the definition's completion finds no file-scope prototype, so it warns again after its body.
void g(void) { int f(const char *); }
int f(s) char *s; { return 0; }
