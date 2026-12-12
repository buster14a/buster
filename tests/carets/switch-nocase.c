enum E { A = 1, B = 2 };
#define V 1
#define SW switch (1) { case 2: return 2; }
int a(void) { switch (1) { case 2: return 2; } return 0; }
int b(void) { switch (1 + 1) { case 3: return 3; } return 0; }
int c(void) { switch ((1)) { case 2: return 2; } return 0; }
int d(void) { switch ((long)1) { case 2: return 2; } return 0; }
int e(void) { switch (-1) { case 2: return 2; } return 0; }
int f(void) { switch ('a') { case 'b': return 2; } return 0; }
int g(void) { const int x = 1; switch (x) { case 2: return 2; } return 0; }
int h(void) { switch (A) { case B: return 2; } return 0; }
int i(void) { switch (V) { case 2: return 2; } return 0; }
int j(void) { SW return 0; }
int k(void) { switch (sizeof(int)) { case 2: return 2; } return 0; }
int l(void) { switch (4294967297LL) { case 2: return 2; } return 0; }
int m(void) { switch (1) { case 1: return 1; case 2: return 2; } return 0; }
int n(void) { switch (1) { case 2: return 2; default: return 9; } }
int o(int x) { switch (x) { case 2: return 2; } return 0; }
int p(void) { switch (3) { case 2 ... 5: return 2; } return 0; }
