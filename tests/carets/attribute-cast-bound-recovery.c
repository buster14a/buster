typedef int Element;
typedef long Word __attribute__((mode(SI)));
_Static_assert(sizeof(Word) == 4, "word mode");

#ifndef VALID_ONLY
int before __attribute__((mode((int [unknown_extent])discarded_operand)));
int fixed __attribute__((mode((int [2])unknown_value)));
int sized __attribute__((mode(sizeof(int [unknown_sizeof]) + queried_tail)));
int nested __attribute__((mode(sizeof((int [unknown_inner])discarded_inner) + resumed_lookup)));
int grouped __attribute__((mode((Element [(unknown_grouped)])discarded_grouped)));
int matrix __attribute__((mode((Element [unknown_rows][unknown_columns])discarded_matrix)));
int later_item __attribute__((mode((int (*)[unknown_target])discarded_pointer), mode(-1)));
int skip_tail __attribute__((mode((int [unknown_outer])discarded_cast + discarded_tail)));

[[gnu::mode((int [c23_extent])discarded_c23)]] int standard;
[[gnu::mode((int [(c23_grouped_extent)])discarded_standard_grouped)]] int standard_grouped;
[[gnu::mode(sizeof((int [standard_inner_extent])discarded_standard_inner) + another_lookup)]] int standard_nested;

void block(void)
{
    int local __attribute__((mode((int [unknown_block_extent])discarded_block)));
    int independent = unknown_declaration;
}
#endif
