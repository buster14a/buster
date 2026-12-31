/* Valid conditionals that the checks of #5294 must accept, with clang's symbols. */
#define GOOD_LEVEL 1
#include "good.h"
#include "good.h"
#define NEED_A
#include "dispatch.h"
#define NEED_B
#include "dispatch.h"
#include "dispatch.h"
#if 1
#define BAL_SIDE 1
#include "balanced.h"
#else
#include "balanced.h"
#endif
#if 0
#else
#undef BAL_SIDE
#define BAL_SIDE 0
#include "balanced.h"
#endif
#if 0
int s0;
#elif 0
int s1;
#elif 1
int s2;
#elif 1
int s3;
#else
int s4;
#endif
#if 1
int t0;
#elif 1
int t1;
#elif 0
int t2;
#else
int t3;
#endif
#if 0
#if 1
#elif 1
#else
#endif
#ifdef X
#else
#if 0
#else
#endif
#endif
#elif 1
int u0;
#if 0
#else
int u1;
#if 1
int u2;
#else
#endif
#endif
#else
int u3;
#endif
#ifndef NOT_DEFINED
#ifdef NEED_A
int v0;
#else
int v1;
#endif
#endif
/* A conditional in a comment, a string and a splice is not a directive: #else #endif */
const char* w0 = "#else";
int w1; // #endif
#if 0
/* #else */
const char* w2 = "#else";
#else
int w3;
#endif
/* C23 #elifdef / #elifndef coverage (#6741). */
#define ED_FLAG 1
#if 0
#error skipped
#elifdef ED_FLAG
int ed_selected;
#elifndef ED_FLAG
#error wrong arm
#else
#error missed directive
#endif
#if 0
int ed_n0;
#elifdef ED_UNDEF
int ed_n1;
#elifndef ED_UNDEF
int ed_n2;
#elifdef ED_FLAG
int ed_n3;
#else
int ed_n4;
#endif
/* Earlier taken arm skips later #elifdef/#elifndef, including malformed ones. */
#if 1
int ed_taken;
#elifdef ED_FLAG
int ed_taken_d1;
#elifndef ED_UNDEF
int ed_taken_d2;
#elifdef
int ed_taken_d3;
#elifdef 123
int ed_taken_d4;
#elifndef
int ed_taken_d5;
#else
int ed_taken_d6;
#endif
/* Nested skipped groups with #elifdef / #elifndef. */
#if 0
#if 1
#elifdef ED_FLAG
#elifndef ED_UNDEF
#else
#endif
#ifdef ED_UNDEF
#elifndef ED_FLAG
#else
#endif
#elifndef ED_UNDEF
int ed_nested_ok;
#else
int ed_nested_dead;
#endif
/* Macro names are tested without expansion. */
#define ED_ALIAS ED_UNDEF
#if 0
#elifdef ED_ALIAS
int ed_noexp_alias;
#else
#error alias should be defined
#endif
#define ED_TARGET 1
#define ED_DROPPED ED_TARGET
#undef ED_DROPPED
#if 0
#elifdef ED_DROPPED
#error dropped should not expand to target
#elifndef ED_DROPPED
int ed_noexp_dropped;
#else
#error missed dropped elifndef
#endif
#define ED_ZERO 0
#define ED_EMPTY
#define ED_FN(x) 0
#if 0
#elifdef ED_ZERO
int ed_zero_def;
#endif
#if 0
#elifdef ED_EMPTY
int ed_empty_def;
#endif
#if 0
#elifdef ED_FN
int ed_fn_def;
#endif
#if 0
#elifdef defined
#error defined is not a macro
#elifndef defined
int ed_defined_undef;
#endif
#define ED_A$B 1
#if 0
#elifdef ED_A$B
int ed_dollar_def;
#endif
enum
{
    ED_CTR0 = __COUNTER__,
};
#if 0
#elifdef __COUNTER__
enum
{
    ED_CTR1 = __COUNTER__,
};
#endif
int ed_ctr_check[(ED_CTR1 == ED_CTR0 + 1) ? 1 : -1];
/* Adjacent comments, multi-line comments, splices, and digraphs. */
#if 0
#elifdef/*cmt*/ED_FLAG
int ed_cmt_adj;
#endif
#if 0
#/*cmt*/elifndef/*cmt*/ED_UNDEF
int ed_cmt_both;
#endif
#if 0
/*cmt*/#elifdef ED_FLAG/*tail*/
int ed_cmt_lead;
#endif
#if 0
#elifdef /* multi
line */ ED_\
FLAG
int ed_cmt_multiline_splice;
#endif
#if 0
%:elifdef ED_FLAG
int ed_digraph_def;
#endif
#if 0
%:elifndef ED_UNDEF
int ed_digraph_ndef;
#endif
#if 0
%\
:elifdef ED_FLAG
int ed_digraph_spl1;
#endif
#if 0
%:\
el\
ifdef ED_FLAG
int ed_digraph_spl2;
#endif
#if 0
%:elif\
def ED_FLAG
int ed_digraph_spl3;
#endif
#if 0
#\
elifdef ED_FLAG
int ed_spl_hash;
#endif
#if 0
#el\
ifdef ED_FLAG
int ed_spl_mid;
#endif
#if 0
#elif\
def ED_FLAG
int ed_spl_after_elif;
#endif
#if 0
#elif\
ndef ED_UNDEF
int ed_spl_after_elifn;
#endif
#if 0
#elifnde\
f ED_UNDEF
int ed_spl_end_elifn;
#endif
#if 0
#elifdef\
x
#else
int ed_spl_unknown_skipped;
#endif
#if 1
int ed_spl_active_live;
#elif\
def ED_FLAG
int ed_spl_active_dead;
#endif
/* Guarded-looking headers with #elifdef / #elifndef must not skip second include. */
#include "elifdef_guard.h"
#define ED_G1_B 1
#include "elifdef_guard.h"
#include "elifdef_guard_long.h"
#include "elifdef_guard_long.h"
/* Conditional-dispatch header with #elifdef arm. */
#define ED_DISP_A 1
#include "elifdef_dispatch.h"
#define ED_DISP_B2 1
#include "elifdef_dispatch.h"
#include "elifdef_dispatch.h"
