// #3601 m12372: an unsigned constant can fill every bit yet change the field's value.
struct Bits { signed long long value : 40; };
struct Bits object = { 0x89abcdef01ULL };
