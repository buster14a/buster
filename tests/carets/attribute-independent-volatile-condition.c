extern volatile int x;
extern const int stable;

#ifndef VALID_ONLY
void enable_read(void) __attribute__((enable_if((x, 1), "volatile read")));
void diagnose_read(void) __attribute__((diagnose_if((x, 1), "volatile read", "warning")));
void uses_recovered_declarations(void) { enable_read(); diagnose_read(); }
#endif

void const_read(void) __attribute__((enable_if((stable, 1), "discard const value")));
void folded_literal(void) __attribute__((enable_if((0, 1), "discard literal")));
void short_circuit(void) __attribute__((enable_if(1 || x, "unreached operand")));
void conditional(void) __attribute__((enable_if(1 ? 1 : x, "unselected arm")));
void unevaluated(void) __attribute__((enable_if(sizeof(x) > 0, "unevaluated operand")));

void accepted(void)
{
    folded_literal();
    short_circuit();
    conditional();
    unevaluated();
}
