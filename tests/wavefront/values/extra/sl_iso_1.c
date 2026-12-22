#include "static_linkage_hdr.h"
int sl_never_defined(int x);
static int sl_warm_iso(void);
int sl_warm_iso(void) { return 11; }
int slh_plain(int x) { return x + 10; }
extern int slh_extern(int x) { return x + 11; }
int slh_inl_live(int x) { return x + 12; }
int slh_inl_dead(int x) { return sl_never_defined(x + 1); }
int slh_kept(int x) { return x + 13; }
int sl_tu1(int x) { return slh_plain(x) + slh_extern(x) + slh_inl_live(x) + sl_warm_iso(); }
