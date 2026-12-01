// The predefined macro's complete invocation is editable in a declaration list.
[[__clang__::unused]] int direct;
[[gnu::unused, __clang__, __clang__::deprecated]] int grouped;
void local(void) {
    [[__clang__::unused]] int value;
}
[[clang::annotate("explicit"), _Clang::annotate("explicit")]] int explicit_scope;
[[__clang__::unused]] int later = undeclared;

// Macro replacement lists and the explicit spelling need no replacement.
#define WRAPPED_LIST [[__clang__::unused]]
WRAPPED_LIST int wrapped;
