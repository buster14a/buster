#define DORMANT_BUILTIN __builtin_constant_p(1)
#if 0
int skipped_builtin = __builtin_constant_p(1);
#endif
#define STRINGIZE(x) #x
static const char* builtin_spelled = STRINGIZE(__builtin_constant_p(1));
static const char* builtin_literal = "__builtin_constant_p";
int __builtin_declared_extra(int x) { return x + 1; }
int call_declared_extra(int x) { return __builtin_declared_extra(x); }
int unknown_builtin_ok(void) { return (builtin_spelled != 0) + (builtin_literal != 0) + call_declared_extra(2); }
