static void *bump(int *p) { ++*p; return 0; }int tested(int n) { int a[3]; int x = 0; (void)n; __typeof__((bump(&x), &a)) p = 0; return x * 100 + (p != 0); }
