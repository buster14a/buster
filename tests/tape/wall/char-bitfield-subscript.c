struct B { char c : 4; };
int a[256];
int get(struct B b) { return a[b.c]; }
void set(struct B *b) { a[b->c] = 1; }
