[[maybe_unused]] static int before;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wpedantic"
[[maybe_unused]] static int quiet;
#pragma clang diagnostic pop

#pragma clang diagnostic push
#pragma clang diagnostic warning "-Wpedantic"
[[maybe_unused]] static int restored;
#pragma clang diagnostic pop

#define UNUSED [[maybe_unused]]
UNUSED static int expanded;

int unnamed_parameter(int) { return 0; }
int bit_precise_literal = 1wb;
