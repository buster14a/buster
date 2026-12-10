// A lane's unit (#4687) compiled before made-b.c: text the front makes (a paste of long numbers, its stringification)
// left in the front's scratch, which a later unit's made text must not run on into. A lane compiles its larger unit
// first: this one is, whatever the order on the command line.
#define MADE_STR_(x) #x
#define MADE_STR(x) MADE_STR_(x)
#define MADE_CAT_(a, b) a##b
#define MADE_CAT(a, b) MADE_CAT_(a, b)
int MADE_CAT(made_first_, 1234567) = 1;
const char* made_a_where = MADE_STR(MADE_CAT(77777777, 88888888));
// (Its size: this unit is compiled first.)
int made_a_sum(const int* values, int count)
{
    int total = 0;
    for (int i = 0; i < count; i += 1)
    {
        total += values[i] * (i + 1);
    }
    return total;
}
