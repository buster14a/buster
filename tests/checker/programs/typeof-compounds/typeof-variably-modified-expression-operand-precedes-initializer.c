static void *bump(int *p, int v) { *p = *p * 10 + v; return 0; }int tested(int n) { int a[n > 0 ? n : 1]; int x = 0; __typeof__((bump(&x, 1), &a)) p = bump(&x, 2); (void)p; return x; }
