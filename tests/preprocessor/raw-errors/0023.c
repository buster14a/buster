#define IGNORE(x) 17
#define ALIAS IGNORE
#pragma GCC poison poisoned
IGNORE(poisoned \u0041)
IGNORE(\u0041 poisoned)
ALIAS(poisoned \u0041)
IGNORE(poisoned \uD800 poisoned \u0042 poisoned)
