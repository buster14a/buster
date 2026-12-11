_ExtInt(32) extint_plain;
unsigned _ExtInt(32) extint_unsigned;
signed _ExtInt(16) extint_signed;
typedef _ExtInt(8) ExtInt8;
typedef unsigned _ExtInt(7) UExtInt7;
_BitInt(32) bitint_quiet;
unsigned _BitInt(32) bitint_unsigned_quiet;
struct ExtIntRecord { _ExtInt(24) member; unsigned _ExtInt(7) bits : 5; };
_ExtInt(32) extint_function(_ExtInt(8) parameter) { _ExtInt(16) local = parameter; return local; }
long extint_queries(void) { return (long)sizeof(_ExtInt(32)) + (long)(_ExtInt(8))1 + (long)sizeof((_ExtInt(16))0); }
_ExtInt(32) extint_array[2];
ExtInt8 extint_via_typedef;
int extint_bound[(_ExtInt(8))4];
