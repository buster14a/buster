#define MISALIGNMENT (1 + 2)

#ifndef VALID_ONLY
void *literal(void) __attribute__((assume_aligned(3)));
void *with_offset(void) __attribute__((assume_aligned((3 * 2), 17)));
void *multiline(void) __attribute__((assume_aligned(
    1 + 2, -4)));
void *macro_operand(void) __attribute__((assume_aligned(MISALIGNMENT)));
[[gnu::assume_aligned(-2, 5)]] void *scoped(void);
int bad_object __attribute__((aligned(3)));
int *bad_pointer __attribute__((align_value(0)));
_Alignas(3 + 2) int bad_specifier;
int next(void) { return unavailable; }
#endif

void *valid_result(void) __attribute__((assume_aligned(8, -9)));
int valid_object __attribute__((aligned(16)));
int *valid_pointer __attribute__((align_value(32)));
_Alignas(0) int valid_specifier;
