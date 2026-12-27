struct GfdC17 { int a; int b[2]; };
struct GfdC17 gfd_c17 = { .b = { [1] = 7 }, .a = 1 };
int gfd_c17_local(void) { struct GfdC17 v = { .a = 2, .b = { [0] = 4 } }; return v.a + v.b[0]; }
