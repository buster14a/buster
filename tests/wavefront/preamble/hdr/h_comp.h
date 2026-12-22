#ifndef FORBID_A
#ifdef NEED_B
#if MODE_V == 2
static int h_s0_val(int a, int b)
{
    return a + b + g_s0_x;
}
#else
static int h_s0_val(int a, int b)
{
    return a - b + g_s0_x;
}
#endif
#endif
#endif
#include "h_sub.h"
#ifndef SUB_FLAG
#ifdef NEED_C
#if VER_C == 7
#define HM_PRE_A 1
#define HM_PRE_B 2
#define HM_RUN1_0 100
#define HM_RUN1_1 101
#define HM_RUN1_2 102
#define HM_RUN1_3 103
#define HM_RUN1_4 104
#define HM_RUN1_5 105
#define HM_RUN1_6 106
#define HM_RUN1_7 107
#define HM_RUN1_8 108
#define HM_RUN1_9 109
#define HM_RUN1_10 110
#define HM_RUN1_11 111
#define HM_PRE_C 3
#define HM_RUN2_0 200
#define HM_RUN2_1 201
#define HM_RUN2_2 202
#define HM_RUN2_3 203
#define HM_RUN2_4 204
#define HM_RUN2_5 205
#define HM_RUN2_6 206
#define HM_RUN2_7 207
#define HM_RUN2_8 208
#define HM_RUN2_9 209
struct h_big_syms {
    int sym_s1_0;
    int sym_s1_1;
    int sym_s1_2;
    int sym_s1_3;
    int sym_s1_4;
    int sym_s1_5;
    int sym_s1_6;
    int sym_s1_7;
    int sym_s1_8;
    int sym_s1_9;
    int sym_s1_10;
    int sym_s1_11;
    int sym_s1_12;
    int sym_s1_13;
    int sym_s1_14;
    int sym_s1_15;
    int sym_s1_16;
    int sym_s1_17;
    int sym_s1_18;
    int sym_s1_19;
    int sym_s1_20;
    int sym_s1_21;
    int sym_s1_22;
    int sym_s1_23;
    int sym_s1_24;
    int sym_s1_25;
    int sym_s1_26;
    int sym_s1_27;
    int sym_s1_28;
    int sym_s1_29;
    int sym_s1_30;
    int sym_s1_31;
    int sym_s1_32;
    int sym_s1_33;
    int sym_s1_34;
    int sym_s1_35;
    int sym_s1_36;
    int sym_s1_37;
    int sym_s1_38;
    int sym_s1_39;
    int sym_s1_40;
    int sym_s1_41;
    int sym_s1_42;
    int sym_s1_43;
    int sym_s1_44;
    int sym_s1_45;
    int sym_s1_46;
    int sym_s1_47;
    int sym_s1_48;
    int sym_s1_49;
    int sym_s1_50;
    int sym_s1_51;
    int sym_s1_52;
    int sym_s1_53;
    int sym_s1_54;
    int sym_s1_55;
    int sym_s1_56;
    int sym_s1_57;
    int sym_s1_58;
    int sym_s1_59;
    int sym_s1_60;
    int sym_s1_61;
    int sym_s1_62;
    int sym_s1_63;
    int sym_s1_64;
    int sym_s1_65;
    int sym_s1_66;
    int sym_s1_67;
    int sym_s1_68;
    int sym_s1_69;
    int sym_s1_70;
    int sym_s1_71;
};
static int h_s1_val(struct h_big_syms *p) { return p->sym_s1_0 + p->sym_s1_68 + g_s1_68; }
#else
static int h_s1_val(void *p) { (void)p; return -1; }
#endif
#endif
#else
static int h_s1_val(void *p) { (void)p; return -2; }
#endif
#include "h_triv.h"
