#include "p_core.h"
#include "p_pack.h"

struct PNode
{
    int v;
    struct PNode* next;
};

int p_unit_a4(int k)
{
    PPoint pt = { 4, k, P_GREEN };
    struct PNode node = { k + 4, 0 };
    struct PPacked pk = { 'a', k };
    const char* s = P_STR(P_CAT(seg, 4));
    int r = p_inline_scale(&pt, P_MAX(k, 4)) + P_VERSION + p_api_sum(&pt, 4);
    r += p_renamed(k) + p_extern_value + (int)sizeof(p_file_len) + (int)sizeof(struct PPacked);
    r += P_C0 + P_C1 * 10 + __COUNTER__ * 100 + __LINE__ * 1000 + node.v + pk.i + (int)s[0];
    r += (int)sizeof(__FILE__) + (int)__builtin_offsetof(struct PPacked, i);
    return r;
}
