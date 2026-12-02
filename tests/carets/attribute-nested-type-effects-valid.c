enum { Space = 3, Count = 4 };
static void deallocate(void *p) { (void)p; }
#pragma clang diagnostic ignored "-Wignored-attributes"
[[gnu::malloc(deallocate, sizeof(char [[clang::address_space(Space)]]))]] void *first(void);
[[gnu::malloc(deallocate, sizeof(int [[clang::ext_vector_type(Count)]]) / (sizeof(int) * Count))]] void *second(void);
void *third(void) __attribute__((malloc(deallocate, sizeof(int [[clang::address_space(Space)]] *) / sizeof(int *))));
__typeof__(int [[clang::ext_vector_type(Count)]]) vec;
_Static_assert(sizeof(vec) == 4 * sizeof(int));
int run(void) { return sizeof(vec); }
