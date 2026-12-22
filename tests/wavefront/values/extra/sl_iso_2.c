#include "static_linkage_hdr.h"
int sl_never_defined(int x);
int slh_plain(int x) { return x + 20; }
extern int slh_extern(int x) { return x + 21; }
int slh_inl_live(int x) { return x + 22; }
int slh_inl_dead(int x) { return sl_never_defined(x + 2); }
int slh_kept(int x) { return x + 23; }
int sl_tu2(int x) { return slh_plain(x) + slh_extern(x) + slh_inl_live(x); }
