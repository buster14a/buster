#define DIAGNOSE(condition, message) diagnose_if(condition, message, "warning")

int checked(int x) __attribute__((enable_if(x == 1, "disabled"), DIAGNOSE(x == 2, "dependent")));
int accepted(void) { return checked(1); }

#ifndef VALID_ONLY
int mixed(int x) __attribute__((enable_if(x == 1, "disabled"),
                                DIAGNOSE(1, "independent"),
                                DIAGNOSE(x == 2, "dependent")));
int argument(int x) __attribute__((DIAGNOSE(1, "reading argument")));

int rejected(void) { return checked(2); }
int mixed_rejected(void) { return mixed(2); }
int inactive(void) { return mixed(3); }
int unknown(int x) { return mixed(x); }
int nested(void) { return mixed(argument(2)); }
int wrong_arity(void) { return mixed(2, 3); }

int dependent_error(int x) __attribute__((enable_if(x == 1, "disabled"),
                                          diagnose_if(x == 2, "dependent error", "error"),
                                          DIAGNOSE(x == 2, "shadowed warning")));
int independent_error(int x) __attribute__((enable_if(x == 1, "disabled"),
                                            diagnose_if(1, "independent error", "error"),
                                            DIAGNOSE(x == 2, "unreached warning")));
int reject_with_error(void) { return dependent_error(2); }
int reject_at_name(void) { return independent_error(2); }

int later = undeclared;
#endif
