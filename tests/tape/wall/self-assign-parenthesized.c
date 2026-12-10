int g;
void lhs(int x) { (x) = x; }
void both(int x) { (x) = (x); }
void global(void) { (g) = g; }
void pointer(int *p) { ((p)) = p; }
