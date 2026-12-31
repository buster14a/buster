#include "p_alt.h"
#pragma pack(push, 1)
struct U4Plain { char c; double d; };
#include "pop_outer.h"
struct U4Restored { char c; double d; };
_Static_assert(sizeof(struct U4Plain) == 9, "u4 plain push 1");
_Static_assert(sizeof(struct U4Restored) == 16, "u4 pop outer crosses plain and mid");
const char* pack_u4(void)
{
    return "pack right";
}
