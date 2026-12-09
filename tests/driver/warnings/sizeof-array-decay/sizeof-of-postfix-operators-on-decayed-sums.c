struct pair { int x; char y; };
unsigned long f(void) { short a[4]; struct pair p[2]; int (*t[3])(void); return sizeof (a + 1)[0] + sizeof (p + 1)->y + sizeof (1 + a)[2] + sizeof ((a + 1))[0] + sizeof (t + 1)[0] + sizeof (0, a)[1] + sizeof (a + 1)[0] * 2 + sizeof (a + 1); }
