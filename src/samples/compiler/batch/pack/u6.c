#include "p_outer.h"
#pragma pack(push, outer, 4)
struct U6DupTop { char c; double d; };
#pragma pack(pop, outer)
struct U6DupMid { char c; double d; };
#include "pop_outer.h"
struct U6DupBase { char c; double d; };
_Static_assert(sizeof(struct U6DupTop) == 12, "u6 dup top pack 4");
_Static_assert(sizeof(struct U6DupMid) == 9, "u6 first pop restores inner pack 1");
_Static_assert(sizeof(struct U6DupBase) == 16, "u6 second pop restores default");
const char* pack_u6(void)
{
    return "pack right";
}
