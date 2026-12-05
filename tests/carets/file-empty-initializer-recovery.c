int independent = ;

int following_function(void)
{
    return missing + independent;
}

int retained = , sibling = 3;
extern int external[] = ;
static const int readonly = ;

int complete = 4;
int complete = ;

struct Forward;
extern struct Forward incomplete = ;

int incomplete_array(void)
{
    return sizeof(external);
}

int deduced_prior = 7;
__auto_type deduced_prior = ;
__auto_type deduced_new = ;
#if __STDC_VERSION__ >= 202311L
int c23_prior = 9;
auto c23_prior = ;
#endif

int unaffected(void)
{
    int unused_in_function;
    return complete + retained + sibling + readonly + deduced_prior + deduced_new;
}

int valid_values[] = { 1, 2 }, valid_sibling = 3;

int valid_control(void)
{
    return valid_values[1] + valid_sibling;
}
