int selected(int n) __attribute__((enable_if(n == 1, "disabled"),
                                  diagnose_if(n == 2, "dependent", "warning")));
__typeof__(selected(1)) accepted;

#ifndef VALID_ONLY
int independent(int n) __attribute__((diagnose_if(1, "independent", "warning"),
                                     diagnose_if(n == 2, "dependent alone", "warning")));
int hard(int n) __attribute__((diagnose_if(1, "independent error", "error"),
                              diagnose_if(n == 2, "unreached warning", "warning")));
int *pointer(int *p) __attribute__((enable_if(p != 0, "null"),
                                  diagnose_if(p != 0, "non-null", "warning")));
int object;
__typeof__(selected(2)) rejected;
__typeof__((selected)(2)) parenthesized;
_Atomic(__typeof__(selected(2))) nested;
__typeof__(independent(2)) warned;
__typeof__(hard(2)) error;
__typeof__(pointer(&object)) nonnull_pointer;
__typeof__(pointer((void *)0)) null_pointer;

int graph_calls(void) { return sizeof(selected(2)) + sizeof(independent(2)); }
int embedded_query(void) { return sizeof(__typeof__(selected(2))); }
int indirect_control(int (*f)(int)) { __typeof__(f(2)) value; return sizeof(value); }
int later = undeclared;
#endif
