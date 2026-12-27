#ifndef LD_HDR_H
#define LD_HDR_H
#define LD_HDR_VALUE 0.1L
static inline long double ld_hdr_mix(long double x) { return x + LD_HDR_VALUE * 3; }
#endif
