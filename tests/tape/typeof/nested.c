// typeof inside a declaration's specifiers (#4622): in an enumerator's value, in a member's type, and typeofs of type
// names inside typeof's type name, read from the innermost out, in declarations, casts, compound literals and sizeof.
long file_value = 9;
enum { FILE_A = 1, FILE_B = sizeof(__typeof__(file_value + FILE_A)), FILE_C = sizeof(__typeof__(int[3])), FILE_D };
struct holder { __typeof__(file_value * 2) wide; __typeof__((char)file_value) narrow; };
typeof(typeof(typeof(short))) chained_short = 3;
typeof(typeof(int) *) chained_pointer;
typeof(typeof(typeof(int[2]))) chained_array = { 4, 5 };
typeof(int (*)[sizeof(typeof(typeof(short)))]) chained_row;

long run(long x)
{
    enum { A = 2, B = sizeof(__typeof__(x * A)), C };
    struct { __typeof__(x + 1) m; __typeof__((short)x) s; } local = { x, 7 };
    struct holder h = { x * 3, 1 };
    chained_pointer = &chained_array[1];
    typeof(typeof(typeof(int[2]))) pair = { 1, 2 };
    long total = A + B * 10 + C * 100 + FILE_B * 1000 + FILE_C * 10000 + FILE_D * 100000;
    total += local.m + local.s + h.wide + h.narrow + chained_short + *chained_pointer + pair[1];
    total += (long)sizeof(local.s) * 3 + (long)sizeof(h.narrow) * 5 + (long)sizeof(*chained_row) * 7 + (long)sizeof(pair) * 11;
    total += (long)sizeof(typeof(typeof(typeof(long)) *)) * 13 + (typeof(typeof(int)))x * 17 + (long)sizeof((typeof(typeof(char[5]))){ 0 }) * 19;
    return total;
}
