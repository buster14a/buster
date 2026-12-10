/* A _Generic association whose type name defines its tag (#4743): an unnamed or named struct, a union and an enum,
   each a type of its own that the controlling expression matches or doesn't, its tag and enumerators in scope after. */
int tested(int n)
{
    struct { int a; } s = { n };
    const int plain = _Generic(n, struct { int a; }: 1, default: 3);
    const int named = _Generic(n, struct Named { int a; long b; }: 5, default: 7);
    const int unioned = _Generic(1.0, union Mixed { int i; double d; }: 11, double: (int)sizeof(union Mixed));
    const int counted = _Generic((enum Counted { FIRST = 4, SECOND })0, enum Counted: SECOND, default: 2);
    const int pointer = _Generic(&s, struct { int a; } *: 13, default: 17);
    struct Named later = { n, 2 };
    return plain + 10 * named + 100 * unioned + 1000 * counted + 10000 * pointer + (int)later.b + s.a;
}
