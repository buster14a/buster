#if defined(P_NEED_A) && !defined(P_DEF_A)
typedef struct { int p_field_A_lo; int p_field_A_hi; } p_cond_a_t;
#define P_DEF_A
#endif
#if defined(P_NEED_B) && !defined(P_DEF_B)
typedef struct { int p_field_B_lo; int p_field_B_hi; } p_cond_b_t;
#define P_DEF_B
#endif
#if defined(P_NEED_C) && !defined(P_DEF_C)
typedef struct { int p_field_C_lo; int p_field_C_hi; } p_cond_c_t;
#define P_DEF_C
#endif
#if defined(P_NEED_D) && !defined(P_DEF_D)
typedef struct { int p_field_D_lo; int p_field_D_hi; } p_cond_d_t;
#define P_DEF_D
#endif
#if defined(P_NEED_E) && !defined(P_DEF_E)
typedef struct { int p_field_E_lo; int p_field_E_hi; } p_cond_e_t;
#define P_DEF_E
#endif
#if defined(P_NEED_F) && !defined(P_DEF_F)
typedef struct { int p_field_F_lo; int p_field_F_hi; } p_cond_f_t;
#define P_DEF_F
#endif
#if defined(P_NEED_G) && !defined(P_DEF_G)
typedef struct { int p_field_G_lo; int p_field_G_hi; } p_cond_g_t;
#define P_DEF_G
#endif
#if defined(P_NEED_H) && !defined(P_DEF_H)
typedef struct { int p_field_H_lo; int p_field_H_hi; } p_cond_h_t;
#define P_DEF_H
#endif
#undef P_NEED_A
#undef P_NEED_B
#undef P_NEED_C
#undef P_NEED_D
#undef P_NEED_E
#undef P_NEED_F
#undef P_NEED_G
#undef P_NEED_H
