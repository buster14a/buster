#if defined(MISMATCH)
extern _Alignas(16) int x;
_Alignas(8) int x = 1;
int get(void) { return x; }
#elif defined(TENTATIVE)
_Alignas(16) int y;
int y;
int get(void) { return y; }
#elif defined(ARRAY)
extern _Alignas(32) char t[4];
char t[4] = {1};
int get(void) { return t[0]; }
#elif defined(INHERITED)
extern _Alignas(16) int x;
extern int x;
extern int x;
int x = 1;
#elif defined(BLOCK)
void f(void) { extern _Alignas(16) int g; }
int g;
#elif defined(LAST)
extern _Alignas(8) int e;
_Alignas(4) _Alignas(16) int e;
#else
int z;
_Alignas(16) int z;
extern int u;
_Alignas(16) int u = 2;
__attribute__((aligned(16))) int a;
int a;
extern _Alignas(16) _Alignas(8) int b;
_Alignas(16) int b;
extern _Alignas(int) int c;
_Alignas(4) int c;
extern _Alignas(0) int d;
_Alignas(4) int d;
extern _Alignas(16) int w;
extern int w;
int get(void) { return z + u + a + b + c + d + w; }
#endif
