typedef volatile int Volatile;
extern volatile int global_state;
extern volatile int a[4];

#ifndef VALID_ONLY
void direct(int result, volatile int read) __attribute__((enable_if((read, result), "direct")));
void aliased(int result, Volatile read) __attribute__((enable_if((read, result), "typedef")));
void pointer(int result, int *volatile read) __attribute__((enable_if((read, result), "pointer")));
void from_global(int result) __attribute__((enable_if((global_state, result), "global")));

void plain(int result, int x) __attribute__((enable_if((x, result), "plain")));
void array(int result) __attribute__((enable_if((a, result), "array decay")));
void pointee(int result, volatile int *p) __attribute__((enable_if((p, result), "pointee volatility")));
void quiet(int result, int unused) __attribute__((enable_if(((void)unused, result), "explicit discard")));
#endif

void accepted(int input) __attribute__((enable_if(input == 0, "accepted condition")));
