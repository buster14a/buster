static void *bump(int *p) { ++*p; return 0; }int tested(int n) { int a[n > 0 ? n : 1]; int x = 0; __typeof__((bump(&x), &a)) p = 0; return x * 100 + (p != 0); }
