enum { FLAG = 4 };
void work(void);
int negated(int x) { return !(x | 2); }
int negated_enum(int x) { return !(x | FLAG); }
int and_rhs(int x, int y) { return y && (x | 2); }
int or_lhs(int x, int y) { return (x | 2) || y; }
void loop(int x) { do { work(); } while (!(x | 1)); }
