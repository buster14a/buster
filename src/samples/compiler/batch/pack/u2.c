#include "p_alt.h"
struct U2Mid { char c; double d; };
#pragma pack(pop, mid)
struct U2Outer { char c; double d; };
#pragma pack(pop, outer)
struct U2Restored { char c; double d; };
_Static_assert(sizeof(struct U2Mid) == 10, "u2 mid");
_Static_assert(sizeof(struct U2Outer) == 12, "u2 outer");
_Static_assert(sizeof(struct U2Restored) == 16, "u2 restored");
const char* pack_u2(void)
{
    return "pack right";
}
