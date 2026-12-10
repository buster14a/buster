#define DEBUG 0
void take(int *);
int dead_if(void)        { int x; if (DEBUG) x = 1; return x; }
int after_goto(void)     { int x; goto l; x = 1; l: return x; }
int cleanup(int c)       { int x; if (c) goto out; return 0; x = 1; out: return x; }
int after_return(int c)  { int x; if (c) { return 0; x = 1; } return x; }
int after_break(void)    { int x; for (;;) { break; x = 1; } return x; }
int before_case(int c)   { int x; switch (c) { x = 1; case 1: break; } return x; }
int in_typeof(void)      { int x; __typeof__(x = 1) y = 0; return x + y; }
int short_circuit(void)  { int x; (void)(1 || (x = 1)); return x; }
int dead_address(void)   { int x; if (0) take(&x); return x; }
