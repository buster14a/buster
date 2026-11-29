// #3601 m1828: taking a member's address keeps its record's const qualifier.
struct S { unsigned value; };
static const struct S object = { 7 };
unsigned *address = &object.value;
