struct GfdStrictLocal { int a; int b[2]; };
int gfd_strict_local(void) { struct GfdStrictLocal v = { b: { [0] = 3 }, a: 2 }; return v.a + v.b[0]; }
