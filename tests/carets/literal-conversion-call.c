// #4626: a call argument's -Wliteral-conversion ranges the converted literal with its sign, inside its parentheses,
// after the callee's range; and follows the call's -Wabsolute-value and its notes.
int abs(int);
int mine(int);
int f(int a) { return mine(1.5) + mine(-1.5) + mine((1.5)) + mine(a ? 1.5 : 2); }
int g(void) { return abs(1.5); }
int h(void) { int x = abs(2.5); return x + abs(-3.5) * 2; }
