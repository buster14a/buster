#include "p_ab.h"
#include "p_cond.h"

#define P_NEED_D
#define P_NEED_E
#include "p_cond.h"
#include "p_cond.h"

int p_cond_unit_2(int k)
{
    p_cond_a_t a = { k, 2 };
    p_cond_b_t b = { k * 2, k };
    p_cond_d_t d = { k, k };
    p_cond_e_t e = { 2, k };
    return a.p_field_A_lo + b.p_field_B_hi + d.p_field_D_hi + e.p_field_E_lo + a.p_field_A_hi;
}
