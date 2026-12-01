// A rejected GNU list item inserts the closer after the preceding token or invocation.
#define NUMBER 1
#define COMMA ,
#define ATTRIBUTE(argument) __attribute__((argument))
#define OPEN_ATTRIBUTE __attribute__((
__attribute__((__clang__::unused)) int direct;
__attribute__((unused,    NUMBER::x)) int after_name;
__attribute__((unused COMMA __clang__::x)) int after_comma;
__attribute__((1::x)) int literal;
__attribute__((unfamiliar, __clang__::x)) int kept_warning;
OPEN_ATTRIBUTE __clang__::x)) int after_open;
// The error within one expansion still names the offending token and its macro source.
ATTRIBUTE(__clang__::x) int expanded;
__attribute__((unused, aligned(8))) int valid;
int later = undeclared;
