struct Record { int value; };
enum { offset = __builtin_offsetof(struct Record, .value) };
int answer = offset;
