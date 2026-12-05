#ifdef VALID_ONLY
enum { size = 3 };
int first[size], second[sizeof first];
_Static_assert(sizeof second == sizeof first * sizeof(int), "");
#else
#define UNDECLARED missing_macro
int first[missing_first], negative[-1], fractional[1.5], (*array[UNDECLARED])[missing_outer];
int later = missing_later;
int qualified[missing_qualified], constant[const missing_constant][missing_inner], minimum[static missing_minimum], star[*][missing_star];

int initialized[missing_bound] = initial, extent[sizeof initialized], skipped[missing_skipped] = not_read;
int after = missing_after;

int header[missing_header], function(int size, int known[size], int unknown[missing_parameter]);
int unavailable = function;

int tag_bound[missing_tag], tag_array[sizeof(enum E { enum_size = 3 }) + missing_operand];
int accepted_bound[enum_size];
#endif
