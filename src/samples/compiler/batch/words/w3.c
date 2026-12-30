#undef __float128
#undef typeof
#define asm(x) x
int w3 = asm(3);
__float128 w3_a = 1;
