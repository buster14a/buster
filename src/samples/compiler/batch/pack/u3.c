#include "p_outer.h"
#pragma pack(pop, missing)
struct U3Still1 { char c; double d; };
#pragma pack(pop, inner)
struct U3Outer2 { char c; double d; };
#pragma pack(pop, outer)
struct U3Restored { char c; double d; };
_Static_assert(sizeof(struct U3Still1) == 9, "u3 unmatched preserves pack 1");
_Static_assert(sizeof(struct U3Outer2) == 10, "u3 inner pop restores 2");
_Static_assert(sizeof(struct U3Restored) == 16, "u3 outer pop restores default");
const char* pack_u3(void)
{
    return "pack right";
}
