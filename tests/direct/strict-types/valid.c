typedef unsigned int Word;
struct Inner { char tag; int value; };
struct Outer { int header; struct Inner entries[2][3]; };
enum { offset = __builtin_offsetof(struct Outer, entries[1][2].value) };
// The full pipeline refuses a variadic function type name in an enumerator, an array bound, a designator or a
// bit-field width ("invalid or unsupported declaration"), so the variadic type name is checked in a static assertion.
_Static_assert(sizeof(int (*)(int, unsigned long, const Word *, ...)) == 8, "variadic function pointer");
enum { empty_size = sizeof(int (*)(void)) };
enum { old_size = sizeof(int (*)()) };
enum { array_size = sizeof(unsigned long long[2][3]) };
enum { pointer_size = sizeof(int (*)) };
enum { pointed_array_size = sizeof(int (*)[2][3]) };
enum { signed_wide = sizeof(signed __int128) };
enum { unsigned_wide = sizeof(unsigned __int128) };
enum { builtin_wide = sizeof(__int128_t) + sizeof(__uint128_t) };
_Static_assert(offset == 48, "member offset");
_Static_assert(empty_size == 8 && old_size == 8, "function pointers");
_Static_assert(array_size == 48 && pointer_size == 8 && pointed_array_size == 8, "array and pointer sizes");
_Static_assert(signed_wide == 16 && unsigned_wide == 16, "wide integer types");
_Static_assert(builtin_wide == 32, "builtin wide typedefs");
struct Functions { int (*function)(void); };
struct Forward;
struct Forward *forward_pointer;
void accept(void *values[10], int matrix[][3], void (*callback)(const char *, ...));
int result = offset + array_size;
