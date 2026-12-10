// A lane's unit (#4686) compiled before or after config-b.c, each object the unit's alone: config.h read without
// config-b.c's macros and with `unix` undefined. A lane compiles its larger unit first: this one is, so that the
// header's record is this unit's when config-b.c is compiled, whatever the order on the command line.
#undef unix
#include "config.h"
const char* config_a_version(void)
{
    return config_version;
}
int config_a_flags(void)
{
#ifdef FAST
    const int fast = 1;
#else
    const int fast = 0;
#endif
    return config_feature * 100 + config_unix * 10 + fast;
}
// (Its size: config.h's record is made here, with none of config-b.c's names a macro, and replayed there unless it
// holds that they are none there too.)
int config_a_sum(const int* values, int count)
{
    int total = 0;
    for (int i = 0; i < count; i += 1)
    {
        total += values[i] * (i + 1);
    }
    return total;
}
