int tested(int n) { int a[n > 0 ? n : 1]; int i = 0; __typeof__((i++, &a)) p = 0; return i * 100 + (p != 0); }
