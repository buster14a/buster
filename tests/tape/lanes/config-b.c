// A lane's unit (#4686) compiled before or after config-a.c, each object the unit's alone: config.h read with its
// macros defined (a stringified version, an enabled feature, a FAST the header undefines) and `unix` predefined.
#define VERSION_MAJOR 3
#define VERSION_MINOR 14
#define FEATURE 1
#define FAST 1
#include "config.h"
const char* config_b_version(void)
{
    return config_version;
}
int config_b_flags(void)
{
#ifdef FAST
    const int fast = 1;
#else
    const int fast = 0;
#endif
    return config_feature * 100 + config_unix * 10 + fast;
}
