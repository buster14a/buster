/* a longer unit, whose text puts the header at another place */ #define HASH_D 5
#define D(x) 1
#define hl_header_(n) hash_c
/* c */ #define HL_COUNT 4
/* c */ #include "hash_line.h"
/* c */ #define HASH_C HL_HEADER
int hash_c_returned = HASH_C;
/* c */ #undef HL_HEADER
int hash_d = HASH_D;
