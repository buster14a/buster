#ifndef QUIET_CONDITIONS
int inherited(int n) __attribute__((diagnose_if((n == 2 || n == 3), "inherited warning", "warning")));
int inherited(int n);

int call_inherited(void)
{
    return inherited(1) + inherited(3);
}

#define CONDITION(n) ((n) > 2)
int warned(int n) __attribute__((diagnose_if(CONDITION(n), "macro warning", "warning")));

int call_warned(void)
{
    return warned(3);
}

int stopped(int n) __attribute__((diagnose_if((
    n == 0 ||
    n == 4
), "hard error", "error")));

int call_stopped(void)
{
    return stopped(4);
}

int grouped(void) __attribute__((diagnose_if(1, "grouped warning", "warning", "deprecated-declarations")));

int call_grouped(void)
{
    return grouped();
}
#endif

int quiet(int n) __attribute__((diagnose_if(n == 2, "inactive error", "error")));

int call_quiet(void)
{
    return quiet(1);
}
