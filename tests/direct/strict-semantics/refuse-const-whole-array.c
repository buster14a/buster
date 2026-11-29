struct S { unsigned values[2][3]; };
static const struct S object = { { { 1, 2, 3 }, { 4, 5, 6 } } };
unsigned (*address)[2][3] = &object.values;
