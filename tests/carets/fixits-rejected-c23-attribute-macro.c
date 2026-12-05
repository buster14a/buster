#define ALIAS __clang__
#define NUMBER 3
#define COMMA ,
#define OPEN [[
#define WRAPPED [[ALIAS::unused]]
#define ATTR(x) [[x::unused]]
#define EXPLICIT _Clang

// Explicit or directly recognized names still parse.
[[EXPLICIT::unused]] int explicit_name;
[[__clang__::unused]] int direct_name;

// The preceding token or invocation is an editable insertion point.
[[ALIAS::unused]] int first;
[[maybe_unused, ALIAS::unused]] int after_comma;
[[maybe_unused COMMA ALIAS::unused]] int after_comma_macro;
OPEN ALIAS::unused]] int after_open_macro;
int [[ALIAS::unused]] after_type;
[[,, NUMBER::unused]] int another_macro;

// A delimiter inside an expansion cannot be edited.
WRAPPED int wrapped;
ATTR(ALIAS) int argument;

// Once the scope has been read the parser expects an identifier.
[[gnu::ALIAS]] int after_scope;

// A later token diagnostic still appears.
@
