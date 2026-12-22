// The second unit of alias.c (#5855): it sees the aliases as ordinary external objects, and defines al_over, which
// overrides the weak alias of that name.
int printf(const char *, ...);
typedef struct AlPair AlPair;
struct AlPair
{
    int x;
    long y[3];
};
extern int al_a, al_b, al_sb, al_w, al_arrb[4];
extern int al_named __asm__("al_label");
extern AlPair al_pairb;
extern __thread int al_tlsb;
int al_over = 70;
static int *al_other_ptr = &al_b;

void al_second_unit(void)
{
    printf("second %d %d %d %d %d %ld\n", al_b, al_sb, al_w, al_named, al_tlsb, al_pairb.y[2]);
    *al_other_ptr += 5;
    al_arrb[1] = 71;
    al_pairb.x = 72;
    printf("second %d\n", al_a);
}
