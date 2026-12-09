// #4614: a K&R definition whose promoted parameter a written prototype doesn't accept merges with it by clang's GNU rule:
// -Wknr-promoted-parameter at the parameter, with a note at the prototype's parameter, named or not, not conflicting types.
int f(const char *);
int f(s) char *s; { return s[0]; }
int g(float named);
int g(x) float x; { return x > 0; }
int h(char, short);
int h(c, s) char c; short s; { return c + s; }
unsigned long strlen(const char *);
unsigned long strlen(s) char *s; { return s[0]; }
// The merged definition's calls stay unprototyped and convert to its declared parameter types.
int k(void) { return f("a", 2) + g(1.5f, 2); }
