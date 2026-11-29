struct Inner { int value; };
struct Outer { struct Inner entries[2]; };
enum { offset = __builtin_offsetof(struct Outer, entries[1]. .value) };
int answer = offset;
