/* #4644: before C99 a for statement's declaration is clang's extension (-Wgcc-compat) in the enclosing block's scope: a
   repeated loop variable is a redefinition, and the variable outlives the loop. From C99 each loop has its own. */
long run(long x)
{
    long s = 0;
    for (long i = 0; i < x; i += 1) s += i;
    for (long i = 0; i < 3; i += 1) s += i;
    return s;
}
int after(void) { for (int i = 0; i < 3; i++) { } return i; }
int shadow(void) { int i = 0; for (int i = 0; ;) break; return i; }
int body(void) { for (int j = 0; ;) { int j = 1; return j; } }
typedef int T;
int typedefs(void) { for (int T = 0; T < 1; T++) { } return T; }
