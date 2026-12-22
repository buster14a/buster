#define USE_HC(x) ((x) + HC_5)
int u9_before(void) { int HC_5 = 3; return USE_HC(10); }
#include "h_contig.h"
int u9_after(void) { return USE_HC(10) + HC_38; }
