// Objects declared with the alias attribute (#5855): every access goes to the target. alias_main.c uses the exported
// aliases from a second unit and overrides al_over; the suite compares the symbols and the printed values with clang's.
int printf(const char *, ...);

typedef struct AlPair AlPair;
struct AlPair
{
    int x;
    long y[3];
};

// Declared before their targets are defined, one through another alias.
extern int al_early __attribute__((alias("al_late")));
extern int al_chain __attribute__((alias("al_link")));
extern int al_link __attribute__((alias("al_late")));
int *al_early_ptr = &al_early;
int al_early_read(void) { return al_early * 100 + al_chain; }

int al_a = 1;
extern int al_b __attribute__((alias("al_a")));
static int al_s = 3;
extern int al_sb __attribute__((alias("al_s")));
static int al_local __attribute__((alias("al_a")));
int al_zero;
extern int al_zb __attribute__((alias("al_zero")));
const int al_ro = 9;
extern const int al_rob __attribute__((alias("al_ro")));

int al_arr[4] = { 1, 2, 3, 4 };
extern int al_arrb[4] __attribute__((alias("al_arr")));
int al_grid[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
extern int al_gridb[2][3] __attribute__((alias("al_grid")));
AlPair al_pair = { 5, { 6, 7, 8 } };
extern AlPair al_pairb __attribute__((alias("al_pair")));
double al_d = 1.5;
extern double al_db __attribute__((alias("al_d")));
long double al_ld = 2.5L;
extern long double al_ldb __attribute__((alias("al_ld")));
char *al_str = "text";
extern char *al_strb __attribute__((alias("al_str")));
int al_add(int a, int b) { return a + b; }
int (*al_fp)(int, int) = al_add;
extern int (*al_fpb)(int, int) __attribute__((alias("al_fp")));
// Functions declared through their type, as musl's weak_alias does.
extern __typeof(al_add) al_addb __attribute__((weak, alias("al_add"))), al_addc __attribute__((alias("al_add")));
// The alias's own type, not its target's.
extern unsigned char al_bytes[16] __attribute__((alias("al_arr")));

// A weak alias, one that alias_main.c overrides, and one of a hidden name.
extern int al_w __attribute__((weak, alias("al_a")));
int al_under = 20;
extern int al_over __attribute__((weak, alias("al_under")));
extern int al_hid __attribute__((visibility("hidden"), alias("al_a")));

// The declarators after an alias, the attribute among the specifiers, an asm label, and declarations on both sides.
extern int al_l1 __attribute__((alias("al_a"))), al_plain, al_l2 __attribute__((alias("al_s")));
int al_plain = 40;
extern __attribute__((alias("al_a"))) int al_m1, al_m2;
extern int al_named __asm__("al_label") __attribute__((alias("al_a")));
extern int al_twice;
extern int al_twice __attribute__((alias("al_a")));
extern int al_twice;

__thread int al_tls = 50;
extern __thread int al_tlsb __attribute__((alias("al_tls")));
static __thread int al_tlss;
extern __thread int al_tlssb __attribute__((alias("al_tlss")));

__attribute__((section("al_sec"))) int al_placed = 60;
extern int al_placedb __attribute__((alias("al_placed")));

// Addresses in static initializers.
int *al_p = &al_b;
int *al_ps = &al_sb;
int *al_pe = &al_arrb[2];
long *al_pm = &al_pairb.y[1];
int *al_table[] = { &al_b, al_arrb + 1, &al_w, &al_gridb[1][1] };

int al_late = 7;

// A block-scope declaration of an alias, and a static local initialized with its address.
static int al_block(void)
{
    extern int al_b;
    static int *p = &al_b;
    al_b += 1;
    return *p * 10 + (p == &al_a);
}

void al_second_unit(void);
int main(void)
{
    printf("early %d %d %d\n", al_early_read(), *al_early_ptr, al_early_ptr == &al_late);
    al_b = 2;
    printf("global %d %d\n", al_a, al_b);
    al_a = 4;
    printf("global %d %d %d\n", al_a, al_b, al_b + al_a);
    al_b++;
    al_sb += 5;
    printf("static %d %d %d %d\n", al_s, al_sb, al_local, al_local - al_a);
    ++al_local;
    al_zb = 11;
    printf("bss %d const %d\n", al_zero, al_rob);
    int i = 3;
    al_arrb[i] = 14;
    al_arrb[0] -= 5;
    al_gridb[1][i - 1] = 16;
    printf("array %d %d %d %d %zu\n", al_arr[3], al_arr[0], al_arrb[1], al_grid[1][2], sizeof(al_arrb));
    al_pairb.y[2] = 18;
    al_pairb.x++;
    AlPair copy = al_pairb;
    copy.y[0] = 21;
    printf("struct %d %ld %ld\n", al_pair.x, al_pair.y[2], copy.y[0] + copy.y[2]);
    al_pairb = copy;
    printf("struct %ld\n", al_pair.y[0]);
    al_db *= 3;
    al_ldb += 1;
    printf("float %g %Lg\n", al_d, al_ld);
    printf("pointer %s %d %d\n", al_strb, al_fpb(2, 3), al_bytes[8]);
    printf("function %d %d %d\n", al_addb(4, 5), al_addc(6, 7), al_addb == al_add);
    printf("same %d %d %d %d\n", &al_a == &al_b, &al_s == &al_sb, &al_arr[1] == &al_arrb[1], &al_pair == &al_pairb);
    printf("same %d %d %d\n", &al_w == &al_a, &al_hid == &al_a, &al_named == &al_a);
    printf("weak %d %d %d\n", al_w, al_over, al_under);
    printf("list %d %d %d %d %d %d\n", al_l1, al_plain, al_l2, al_m1, al_m2, al_twice);
    al_tlsb += 1;
    al_tlssb = 52;
    printf("tls %d %d %d\n", al_tls, al_tlss, &al_tls == &al_tlsb);
    al_placedb += 1;
    printf("section %d\n", al_placed);
    *al_p = 30;
    *al_ps = 31;
    printf("init %d %d %d %ld\n", al_a, al_s, *al_pe, *al_pm);
    printf("table %d %d %d %d\n", *al_table[0], *al_table[1], *al_table[2], *al_table[3]);
    printf("block %d\n", al_block());
    al_second_unit();
    printf("after %d %d %d\n", al_a, al_arr[1], al_pair.x);
    return 0;
}
