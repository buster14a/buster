#ifndef P_CORE_H
#define P_CORE_H
typedef unsigned int p_u32;
typedef struct PPoint
{
    int x;
    int y;
    p_u32 tag;
} PPoint;
enum PColor
{
    P_RED = 3,
    P_GREEN = 5,
    P_BLUE = 9
};
struct PNode;
typedef int (*p_cmp_fn)(const void* a, const void* b);
extern int p_extern_value;
int p_api_sum(const PPoint* p, int n);
int p_renamed(int v) __asm__("p_real_impl");
static inline int p_inline_scale(const PPoint* p, int k)
{
    return (p->x + p->y) * k + (int)p->tag;
}
#define P_MAX(a, b) ((a) > (b) ? (a) : (b))
#define P_STR(x) #x
#define P_CAT(a, b) a##b
#define P_VERSION 42
typedef char p_file_len[sizeof(__FILE__)];
enum
{
    P_C0 = __COUNTER__,
    P_C1 = __COUNTER__
};
#endif
