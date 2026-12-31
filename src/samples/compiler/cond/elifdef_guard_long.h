#ifndef ED_G2
#define ED_G2
int edg2_a;
/* Pad past the 64-byte SIMD guard-detection loop threshold so both loops see elifndef. */
int edg2_pad;
#elifndef ED_G2_SKIP
int edg2_b;
#endif
