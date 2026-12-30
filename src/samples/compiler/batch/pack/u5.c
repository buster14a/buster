#include "p_outer.h"
_Pragma("pack(pop, outer)")
struct U5Restored { char c; double d; };
#include "pop_outer.h"
struct U5EmptyPop { char c; double d; };
_Static_assert(sizeof(struct U5Restored) == 16, "u5 _Pragma pop outer");
_Static_assert(sizeof(struct U5EmptyPop) == 16, "u5 unmatched header pop");
const char* pack_u5(void)
{
    return "pack right";
}
