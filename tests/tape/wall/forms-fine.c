int ok1(int c) { int x; if (c) x = 1; return x; }
int ok2(void) { int x; x = 1; return x; }
int ok3(int c) { int x = c; while (c--) x += c; return x; }
int ok4(int c) { int x; switch (c) { case 1: x = 1; break; default: x = 2; } return x; }
int ok5(int *p) { int x; *p = 0; (x) = *p; return x; }
#define SET(v, e) ((v) = (e))
int ok6(int y) { int x; SET(x, y); return x; }
int ok7(int a) { _Bool b = a != 0; int s = a << 1; return b + s; }
struct B2 { signed char c : 4; unsigned char u : 4; };
int arr[16];
int ok8(struct B2 b) { return arr[b.c] + arr[b.u]; }
int ok9(int x) { return x | 0; }
