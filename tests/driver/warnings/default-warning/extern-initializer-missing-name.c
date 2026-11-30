extern int c[] = { undeclared };
extern int ok[] = { 1 }, bad[] = { 0, (undeclared_array_value) }, later[] = { 2 };
extern int sized[2] = { [1] = undeclared_sized_value };
extern int values[][2] = { { 1, 2 }, { 3, undeclared_nested_value } };
#define BAD_VALUE undeclared_scalar_value
extern int scalar = BAD_VALUE;
extern int declaration_only;
int unrelated = undeclared_elsewhere;
extern int nonconstant = ok[0];
extern int last = 3;
