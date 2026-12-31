#include "p_outer.h"
struct U1Packed { char c; int i; };
#include "pop_outer.h"
struct U1Restored { char c; double d; };
#pragma pack(push, u1_leak, 1)
struct U1Leak { char c; double d; };
_Static_assert(sizeof(struct U1Packed) == 5, "u1 packed");
_Static_assert(sizeof(struct U1Restored) == 16, "u1 restored");
_Static_assert(sizeof(struct U1Leak) == 9, "u1 leak");
const char* pack_u1(void)
{
    return "pack right";
}
