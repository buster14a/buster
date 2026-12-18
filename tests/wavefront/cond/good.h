#ifndef GOOD_H
#define GOOD_H
#if GOOD_LEVEL > 1
int good_hi;
#elif GOOD_LEVEL > 0
int good_mid;
#else
int good_lo;
#endif
#if 0
#if 1
#else
#endif
#elif 0
#else
int good_tail;
#endif
#endif
