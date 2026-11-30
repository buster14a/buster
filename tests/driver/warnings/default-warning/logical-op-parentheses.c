#define MIXED(x) x && 1 || 2
#define OR ||
#define AND &&

int left(int x) { return x && 1 || 2; }
int right(int x) { return 1 || x && 2; }
int both(int x, int y) { return x && 1 || y && 1; }
int grouped(int x) { return (x && 1) || (x && 1); }
int macro_or(int x) { return MIXED(x) + (x && 1 OR 2); }
int macro_and(int x) { return x AND 1 || 0; }
int string_left(int x) { return (("left")) && x || x; }
int string_right(int x) { return x || x && (("right")); }
int string_middle(int x) { return x || x && (("middle")) || x; }
int sizeof_expression(int x) { return sizeof(x && 1 || 2); }
int unreachable(int x) { if (0) return x && 1 || 0; return x; }
__typeof__(1 && 1 || 0) queried;
_Static_assert(1 && 1 || 2, "ok");
int initialized = 1 && 0 || 2;
