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
