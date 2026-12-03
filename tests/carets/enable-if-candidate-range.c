int permitted(int n) __attribute__((enable_if(n > 0, "positive")));
int use_permitted(void) { return permitted(1); }

#ifndef PERMITTED_ONLY
int rejected(int n) __attribute__((enable_if(n > 0, "positive")));
int use_rejected(void) { return rejected(0); }

int inherited(int n) __attribute__((enable_if(n > 0, "inherited")));
int inherited(int n);
int use_inherited(void) { return inherited(0); }

int first(int n) __attribute__((enable_if(n > 0, "first"))),
    second(int n) __attribute__((enable_if(n > 0, "second")));
int use_group(void) { return first(0) + second(0); }

#define REQUIRE(N) __attribute__((enable_if(N > 0, "macro positive")))
int wrapped(int n) REQUIRE(n);
int use_wrapped(void) { return wrapped(0); }

__attribute__((enable_if(0, "disabled definition")))
int defined(void)
{
    return 17;
}
int use_defined(void) { return defined(); }
#endif
