int g(int x) { static const void *const t[] = { &&a, &&b }; static const int d = &&b - &&a; goto *t[x]; a: x += d; b: return x; }
