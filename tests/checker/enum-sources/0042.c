enum E { A = sizeof(int (*)(int, ...)), B = _Alignof(int (*)(const char *, ...)) + A, C };
_Static_assert(A == 8 && B == 16 && C == 17, "variadic type names in enumerator values");
