#ifndef STK_PRE_H
#define STK_PRE_H
#define STK_VAL 42
#define STK_HELPER 7
#define STK_CHAIN(x) ((x) + STK_HELPER)
#define STK_SPLICE(x) \
    ((x) + 100)
struct StkLazy { int a; double b; };
struct StkPair { long x; long y; };
extern int stk_ext_fn(int x);
extern double stk_fp_fn(double x, struct StkPair p);
extern int stk_asm_fn(int x) __asm__("stk_real_name");
static inline int stk_inl(int v) { return v * 3 + 1; }
#endif
