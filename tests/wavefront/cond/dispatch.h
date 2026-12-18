#if defined(NEED_A) && !defined(HAVE_A)
int disp_a;
#define HAVE_A
#endif
#if defined(NEED_B) && !defined(HAVE_B)
int disp_b;
#define HAVE_B
#endif
#ifdef NEED_B
#if 0
#else
#endif
#endif
