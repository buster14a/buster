// __auto_type and typeof in a statement expression after the tokens tape_cc_typeof_lead takes before a
// declaration's type specifier (#4622): an attribute, _Alignas, qualifiers, storage and __extension__ before
// __auto_type, several declarators deducing one type among them, and typeof of an expression after a
// qualifier, an attribute and _Alignas.
long run(long x)
{
    long total = 0;
    long ok = 0;
    total += ({ _Alignas(16) __auto_type b = x * 2; ok += ((unsigned long)&b & 15) == 0; b; });
    total += ({ const __auto_type c = x + 3; c; });
    total += ({ __attribute__((unused)) __auto_type d = x + 4; d; });
    total += ({ __extension__ __auto_type e = x + 5; e; });
    total += ({ register __auto_type f = x + 6; f; });
    total += ({ __attribute__((unused)) _Alignas(16) const __auto_type g = x + 7; ok += ((unsigned long)&g & 15) == 0; g; });
    total += ({ __auto_type h = 1, i = 2; h + i; }) + x;
    total += ({ const typeof(x + 1) j = x + 8; j; });
    total += ({ _Alignas(16) typeof(x + 1) k = x + 9; ok += ((unsigned long)&k & 15) == 0; k; });
    total += ({ __attribute__((unused)) typeof(x + 1) m = x + 10; m; });
    total += ({ __auto_type n = x + 11; n; });
    return total * 100 + ok * 100000;
}
