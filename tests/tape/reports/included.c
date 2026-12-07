// A warning of a header's, and one of the unit's own after it (#4403): the reporting variant says both, the first
// behind its include stack.
#include "shift.h"

unsigned long included_use(unsigned x, unsigned long y)
{
    return reports_swap(x) - y >> 1;
}
