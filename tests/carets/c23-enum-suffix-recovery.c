#ifndef CORRECT_ENUMS
enum Rejected [[deprecated]] { withheld };
int enumerator_was_discarded = withheld;

enum Multiple [[gnu::aligned(8), deprecated]] [[fallthrough]] { other };
enum Typed [[clang::neon_vector_type(2)]] { typed };
enum Unknown [[unrecognized]] { unknown };
enum Fixed [[deprecated]] : int { fixed };
enum [[deprecated]] Prefix [[deprecated]] { prefix_value };
enum Prefix *prefix_ref;
enum Operand [[clang::address_space(missing_address_space)]] { operand };
enum BadMessage [[deprecated(4)]] { bad_message };
enum BadCount [[fallthrough(4)]] { bad_count };

#define MISPLACED [[deprecated]]
enum Macro MISPLACED { macro_value }
int independent = missing;

int local(void)
{
    enum Local [[deprecated]] { local_value };
    return local_value + another_missing;
}
#endif

enum [[maybe_unused]] Good { good = 5 };
_Static_assert(good == 5, "");
int valid_enum(void) { return good; }
