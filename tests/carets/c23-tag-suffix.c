#ifndef CORRECT_PLACEMENT
enum E [[deprecated, gnu::aligned(8)]] [[clang::neon_vector_type(2)]];
enum E *enum_use;

struct Old [[fallthrough]] [[deprecated("replacement is New"), gnu::aligned(16)]];
struct Old *old_use;

#define DEPRECATED [[deprecated]]
union Before DEPRECATED;
union Before *before_use;

#define WHOLE_DECLARATION struct Inside DEPRECATED
WHOLE_DECLARATION;
struct Inside *inside_use;

struct Mixed __attribute__((unused)) [[deprecated]];
struct Mixed *mixed_use;
enum Reverse [[deprecated]] __attribute__((unused));
enum Reverse *reverse_use;

struct Placed [[deprecated]] { int x; };
struct Placed *placed_use;

union Multi
[[deprecated]]
[[gnu::aligned(8)]];
union Multi *multi_use;

int followup = unknown;
#endif

struct [[gnu::aligned(16)]] New { int x; };
_Static_assert(_Alignof(struct New) == 16, "");
struct New *new_use;
enum Current { current };
enum Current *current_use;
