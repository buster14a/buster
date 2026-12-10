enum { A = (char *)4 - (char *)2, B = (char *)8 > (char *)4, C = ((char *)4 - (char *)2 == 2), D = (int *)8 - (int *)4 };
_Static_assert(A == 2 && B == 1 && C == 1 && D == 1, "enumerators from integer-made pointers");
struct S { unsigned x : ((char *)4 - (char *)2); unsigned y : ((char *)8 > (char *)4); };
int a[(char *)4 - (char *)2];
int f(int i) { switch (i) { case (char *)4 - (char *)2: return A; case (char *)8 > (char *)4: return B; default: return C; } }
