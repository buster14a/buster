/* Code after a call that doesn't return is unreachable, as clang's CFG ends the block there (#4743): its runtime
   warnings (-Wunused-value, -Wconstant-conversion, -Wshift-count-overflow, -Wdivision-by-zero, -Warray-bounds) are
   dropped, as after a return, while the same statements before the call, and after a call that may return, warn. */
void stop(void) __attribute__((noreturn));
_Noreturn void finish(void);
void abort(void);
void maybe(void);
extern int number;
extern char character;
extern int table[2];
void after_attribute(void)
{
    stop();
    number + 1;
}
void after_builtin_abort(void)
{
    __builtin_abort();
    character = 300;
}
void after_noreturn_keyword(void)
{
    finish();
    number = number << 40;
}
void after_library_abort(void)
{
    abort();
    number = number / 0;
}
void after_trap(void)
{
    __builtin_trap();
    number = table[5];
}
void after_both_arms(int x)
{
    if (x)
    {
        stop();
    }
    else
    {
        __builtin_abort();
    }
    number + 2;
}
void after_block(void)
{
    {
        stop();
    }
    character = 301;
}
void before_and_after_maybe(void)
{
    number + 3;
    maybe();
    character = 302;
}
