#!/usr/bin/env sh
# usage: tests/wavefront/preamble/check.sh BUSTER_WF BUSTER_WF_CC
# The preamble pool's fixtures: pooled batches in three orders against plain ones, with the pool's counts asserted
# after the first, then each unit compiled alone against the production driver's pooled batch.
set -eu
wf="$1"; cc="$2"
here=$(cd "$(dirname "$0")" && pwd)
units="a_1.c a_2.c a_3.c a_4.c big_1.c b_1.c b_22.c b_333.c l_1.c l_2.c m_mid.c l_3.c s_1.c s_2.c s_3.c t_1.c t_2.c t_3.c r_1.c r_2.c r_3.c f_1.c f_22.c f_333.c e_1.c e_2.c e_3.c c_1.c c_2.c c_3.c d_1.c d_2.c d_3.c"
cd "$here"
# Compositional header replay (#4961) records p_line_fresh.h: its second include of the #pragma once p_once.h is an
# include point, where the flat recorder aborted. P_HERE then stays lazy until a unit uses it, so the r_ group's block
# is captured and restored rather than refused; the l_ group still covers the __LINE__ refusal.
"$wf" --bench-restore 10 --reps 1 --expect 14,6,4 -Iinc -- $units
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
mkdir "$out/batch" "$out/alone"
(cd "$out/batch" && "$cc" -c -w "-I$here/inc" --preamble-stats $(for u in $units; do printf '%s/%s ' "$here" "$u"; done))
bad=0
for u in $units; do
    (cd "$out/alone" && "$cc" -c -w "-I$here/inc" "$here/$u")
    b=${u%.c}.o
    if ! cmp -s "$out/batch/$b" "$out/alone/$b"; then echo "batch differs from alone: $u"; bad=$((bad + 1)); fi
done
echo "preamble fixtures: $bad of $(echo $units | wc -w) units differ between the pooled batch and alone"
[ "$bad" -eq 0 ]

# Capture the one- and two-include blocks, then extend them. The last
# file has a different quoted header and can reuse only the first line.
"$wf" --bench-restore 3 --reps 1 --expect 5,2,0 -Iinc -- prefix.c prefix.c suffix.c suffix.c longest.c local/shadow.c

# Warm multi-TU batch macro-marking isolation (#5233 Part C): CLI -D across T1S/T1M/T1L/>56B,
# unit-local #define/#undef, keyword-as-macro (kw_mac), __LINE__ dyn-line macros, and header replay.
mkdir -p "$out/mac/batch" "$out/mac/batch_nopre" "$out/mac/alone"
cat > "$out/mac/mh.h" <<'EOF'
#ifndef MH_GUARD_H
#define MH_GUARD_H
#define MH_S 5
#define MH_MED_MACRO_16 7
#define MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES 9
#define MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST 13
#define MH_VFS_HEX 0x1fu
#define MH_VFS_CHR 'A'
#define MH_VFS_STR "mh_vfs_5270"
#define MH_VFS_LEAF(x) (((x) + (int)MH_VFS_HEX + (int)MH_VFS_CHR) + (int)(unsigned char)(MH_VFS_STR[0]))
#define MH_VFS_WRAP(x) (MH_VFS_LEAF((x) + 1) + MH_VFS_LEAF((x) + 2))
#define MH_TMP 99
#undef MH_TMP
#endif
EOF
cat > "$out/mac/m1.c" <<'EOF'
#include "mh.h"
#define U1S 3
#define U1_MED_MACRO_16 4
#define U1_LONG_MACRO_OVER_TWENTY_FOUR_BYTES 6
#define U1_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST 8
#define U1_LINE (__LINE__ + 1)
#define signed unsigned
int m1_fn(void)
{
    signed int u = 0xffffffffu;
    int r = C1S + CLI_MED_MACRO_16 + CLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
          + CLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
          + MH_S + MH_MED_MACRO_16 + MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
          + MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
          + U1S + U1_MED_MACRO_16 + U1_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
          + U1_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
          + U1_LINE + (u > 0 ? 1 : 0) + MH_VFS_WRAP(3);
    return r;
}
EOF
cat > "$out/mac/m2.c" <<'EOF'
#undef C1S
#undef CLI_MED_MACRO_16
#undef CLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
#undef CLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
static inline int m2_helper(const int x)
{
    signed int s = -x;
    return s;
}
int m2_fn(int C1S, int CLI_MED_MACRO_16, int CLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES,
          int CLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST)
{
    int U1S = 1;
    int U1_MED_MACRO_16 = 2;
    int U1_LONG_MACRO_OVER_TWENTY_FOUR_BYTES = 3;
    int U1_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST = 4;
    int U1_LINE = 5;
    int MH_S = 6;
    int MH_MED_MACRO_16 = 7;
    int MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES = 8;
    int MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST = 9;
    return m2_helper(C1S + CLI_MED_MACRO_16 + CLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
                     + CLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
                     + U1S + U1_MED_MACRO_16 + U1_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
                     + U1_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
                     + U1_LINE + MH_S + MH_MED_MACRO_16
                     + MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
                     + MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST);
}
EOF
cat > "$out/mac/m3.c" <<'EOF'
#include "mh.h"
#define const
#define M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES 17
int m3_a(const int x)
{
    int MH_TMP = 2;
    return x + MH_S + MH_TMP + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES;
}
#undef const
#undef MH_S
#undef M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
int m3_b(const int MH_S, int M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES)
{
    return MH_S + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES + C1S;
}
EOF
cat > "$out/mac/m4.c" <<'EOF'
#include "mh.h"
int m4_fn(void)
{
    int M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES = 10;
    return C1S + CLI_MED_MACRO_16 + CLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
         + CLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
         + MH_S + MH_MED_MACRO_16 + MH_LONG_MACRO_OVER_TWENTY_FOUR_BYTES
         + MH_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST
         + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES + MH_VFS_WRAP(5);
}
EOF
mflags="-I$out/mac -DC1S=11 -DCLI_MED_MACRO_16=22 -DCLI_LONG_MACRO_OVER_TWENTY_FOUR_BYTES=33 -DCLI_XLONG_MACRO_NAME_EXCEEDING_FIFTY_SIX_BYTES_IN_LENGTH_TEST=44"
(cd "$out/mac/batch" && "$cc" -c -w $mflags "$out/mac/m1.c" "$out/mac/m2.c" "$out/mac/m3.c" "$out/mac/m4.c")
(cd "$out/mac/batch_nopre" && "$cc" --no-preamble-pool -c -w $mflags "$out/mac/m1.c" "$out/mac/m2.c" "$out/mac/m3.c" "$out/mac/m4.c")
mbad=0
for u in m1.c m2.c m3.c m4.c; do
    (cd "$out/mac/alone" && "$cc" -c -w $mflags "$out/mac/$u")
    b=${u%.c}.o
    if ! cmp -s "$out/mac/batch/$b" "$out/mac/alone/$b"; then echo "batch macro isolation differs from alone: $u"; mbad=$((mbad + 1)); fi
    if ! cmp -s "$out/mac/batch_nopre/$b" "$out/mac/alone/$b"; then echo "batch_nopre macro isolation differs from alone: $u"; mbad=$((mbad + 1)); fi
done
echo "batch macro isolation fixtures: $mbad of 8 comparisons differ from alone"
[ "$mbad" -eq 0 ]

# A restored preamble keeps the source spelling of a header macro's long-double literal (#5448, #5611):
# stringizing an ordinary header macro written as 1.2500L must keep 1.2500L, not reformat the value.
mkdir -p "$out/ldstr/batch" "$out/ldstr/alone"
cat > "$out/ldstr/ldstr.h" <<'EOF'
#ifndef LDSTR_H
#define LDSTR_H
#define LDSTR1(x) #x
#define LDSTR(x) LDSTR1(x)
#define LDSTR_LIT 1.2500L
#endif
EOF
i=1
while [ "$i" -le 4 ]; do
    cat > "$out/ldstr/u$i.c" <<EOF
#include "ldstr.h"
const double ldstr_fresh_u$i = 2.5 + 0.125 * $i;
const char* ldstr_u$i(void) { return LDSTR(LDSTR_LIT); }
EOF
    i=$((i + 1))
done
(cd "$out/ldstr/batch" && "$cc" -c -w "-I$out/ldstr" --preamble-stats "$out/ldstr/u1.c" "$out/ldstr/u2.c" "$out/ldstr/u3.c" "$out/ldstr/u4.c" 2> stats.txt)
grep -q 'restored=[1-9]' "$out/ldstr/batch/stats.txt" || { echo "ldstr: the batch restored no preamble"; exit 1; }
ldsbad=0
for i in 1 2 3 4; do
    (cd "$out/ldstr/alone" && "$cc" -c -w "-I$out/ldstr" "$out/ldstr/u$i.c")
    if ! cmp -s "$out/ldstr/batch/u$i.o" "$out/ldstr/alone/u$i.o"; then
        echo "preamble long-double spelling differs from alone: u$i.c"
        ldsbad=$((ldsbad + 1))
    fi
    if ! grep -aqF '1.2500L' "$out/ldstr/batch/u$i.o"; then
        echo "preamble long-double spelling lost 1.2500L: u$i.c"
        ldsbad=$((ldsbad + 1))
    fi
done
echo "preamble long-double spelling fixtures: $ldsbad failures"
[ "$ldsbad" -eq 0 ]

# Baked header-segment replay & validation bitmask regression (#5272 Phase 1 + #5273 Ideas 1 & 2):
# exercises contiguous full-run (>32 macros) & multi-run vector copy, bitmask-AND overlap fallback,
# has_pdep ident_mac_ver bumping, k0/k1/k2 & multi-word must_not_be_macro pass/fail on both seg 0
# (wf_hdr_try_match_cold) and seg >= 1 (wf_hdr_seg_ok_cold), trivially-valid 0xfffe segments, and -MD.
mkdir -p "$out/hdr/batch" "$out/hdr/batch_nopre" "$out/hdr/batch_rev" "$out/hdr/alone"
{
    echo "#ifndef H_CONTIG_GUARD"
    echo "#define H_CONTIG_GUARD"
    i=0
    while [ "$i" -lt 40 ]; do
        echo "#define HC_$i $((i + 10))"
        i=$((i + 1))
    done
    echo "#endif"
} > "$out/hdr/h_contig.h"
cat > "$out/hdr/h_sub.h" <<'EOF'
#ifdef WANT_SUB
#define SUB_FLAG 1
#endif
EOF
cat > "$out/hdr/h_triv.h" <<'EOF'
/* empty child header for trivially-valid trailing segment */
EOF
{
    cat <<'EOF'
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
EOF
    i=0
    while [ "$i" -lt 12 ]; do
        echo "#define HM_RUN1_$i $((i + 100))"
        i=$((i + 1))
    done
    echo "#define HM_PRE_C 3"
    i=0
    while [ "$i" -lt 10 ]; do
        echo "#define HM_RUN2_$i $((i + 200))"
        i=$((i + 1))
    done
    echo "struct h_big_syms {"
    i=0
    while [ "$i" -lt 72 ]; do
        echo "    int sym_s1_$i;"
        i=$((i + 1))
    done
    echo "};"
    echo "static int h_s1_val(struct h_big_syms *p) { return p->sym_s1_0 + p->sym_s1_68 + g_s1_68; }"
    echo "#else"
    echo "static int h_s1_val(void *p) { (void)p; return -1; }"
    echo "#endif"
    echo "#endif"
    echo "#else"
    echo "static int h_s1_val(void *p) { (void)p; return -2; }"
    echo "#endif"
    echo '#include "h_triv.h"'
} > "$out/hdr/h_comp.h"

cat > "$out/hdr/u1.c" <<'EOF'
int HM_PRE_A, HM_PRE_B, HM_PRE_C;
int g_s0_x = 1;
int g_s1_68 = 2;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#include "h_contig.h"
#include "h_comp.h"
int u1_fn(void) { struct h_big_syms s = {0}; s.sym_s1_0 = HC_0 + HC_39 + HM_RUN1_5 + HM_RUN2_4; return h_s0_val(1, 2) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u2.c" <<'EOF'
int g_s0_x = 1;
int g_s1_68 = 2;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#include "h_contig.h"
#include "h_comp.h"
int u2_fn(void) { struct h_big_syms s = {0}; s.sym_s1_68 = HC_17 + HC_35 + HM_RUN1_11 + HM_RUN2_9; return h_s0_val(3, 4) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u3.c" <<'EOF'
int g_s0_x = 1;
int g_s1_68 = 2;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#define HC_17 999
#define HM_RUN1_3 888
#include "h_contig.h"
#include "h_comp.h"
int u3_fn(void) { struct h_big_syms s = {0}; s.sym_s1_0 = HC_17 + HC_39 + HM_RUN1_3 + HM_RUN2_0; return h_s0_val(5, 6) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u4.c" <<'EOF'
int g_s0_x = 1;
int g_s1_68 = 2;
#define FORBID_A 1
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#include "h_comp.h"
int u4_fn(void) { struct h_big_syms s = {0}; s.sym_s1_0 = HM_RUN1_0; return h_s1_val(&s); }
EOF
cat > "$out/hdr/u5.c" <<'EOF'
int g_s0_x = 1;
int g_s1_68 = 2;
#define NEED_B 1
#define MODE_V 3
#define NEED_C 1
#define VER_C 7
#include "h_comp.h"
int u5_fn(void) { struct h_big_syms s = {0}; s.sym_s1_0 = HM_RUN2_1; return h_s0_val(10, 3) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u6.c" <<'EOF'
int g_s1_68 = 2;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#define g_s0_x 99
#include "h_comp.h"
int u6_fn(void) { struct h_big_syms s = {0}; s.sym_s1_0 = 4; return h_s0_val(7, 8) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u7.c" <<'EOF'
int g_s0_x = 1;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#define WANT_SUB 1
#include "h_comp.h"
int u7_fn(void) { return h_s0_val(2, 9) + h_s1_val((void *)0); }
EOF
cat > "$out/hdr/u8.c" <<'EOF'
int g_s0_x = 1;
#define NEED_B 1
#define MODE_V 2
#define NEED_C 1
#define VER_C 7
#define g_s1_68 77
#include "h_comp.h"
int u8_fn(void) { struct h_big_syms s = {0}; s.sym_s1_68 = 12; return h_s0_val(1, 1) + h_s1_val(&s); }
EOF
cat > "$out/hdr/u9.c" <<'EOF'
#define USE_HC(x) ((x) + HC_5)
int u9_before(void) { int HC_5 = 3; return USE_HC(10); }
#include "h_contig.h"
int u9_after(void) { return USE_HC(10) + HC_38; }
EOF

hunits="u1.c u2.c u3.c u4.c u5.c u6.c u7.c u8.c u9.c"
hunits_rev="u9.c u8.c u7.c u6.c u5.c u4.c u3.c u2.c u1.c"
hflags="-I$out/hdr -MD"
(cd "$out/hdr/batch" && "$cc" -c -w $hflags $(for u in $hunits; do printf '%s/hdr/%s ' "$out" "$u"; done))
(cd "$out/hdr/batch_nopre" && "$cc" --no-preamble-pool -c -w $hflags $(for u in $hunits; do printf '%s/hdr/%s ' "$out" "$u"; done))
(cd "$out/hdr/batch_rev" && "$cc" -c -w $hflags $(for u in $hunits_rev; do printf '%s/hdr/%s ' "$out" "$u"; done))
hbad=0
for u in $hunits; do
    (cd "$out/hdr/alone" && "$cc" -c -w $hflags "$out/hdr/$u")
    b=${u%.c}.o
    d=${u%.c}.d
    if ! cmp -s "$out/hdr/batch/$b" "$out/hdr/alone/$b"; then echo "hdr5272/5273 batch .o differs: $u"; hbad=$((hbad + 1)); fi
    if ! cmp -s "$out/hdr/batch_nopre/$b" "$out/hdr/alone/$b"; then echo "hdr5272/5273 batch_nopre .o differs: $u"; hbad=$((hbad + 1)); fi
    if ! cmp -s "$out/hdr/batch_rev/$b" "$out/hdr/alone/$b"; then echo "hdr5272/5273 batch_rev .o differs: $u"; hbad=$((hbad + 1)); fi
    if ! cmp -s "$out/hdr/batch/$d" "$out/hdr/alone/$d"; then echo "hdr5272/5273 batch .d differs: $u"; hbad=$((hbad + 1)); fi
    if ! cmp -s "$out/hdr/batch_rev/$d" "$out/hdr/alone/$d"; then echo "hdr5272/5273 batch_rev .d differs: $u"; hbad=$((hbad + 1)); fi
done
echo "hdr5272/5273 bitmask replay/validation fixtures: $hbad of 45 comparisons differ from alone"
[ "$hbad" -eq 0 ]

# Sticky warm reset (#5216): exercises undo_structs, undo_fn_sigs, undo_binds, undo_protos, saved_syms,
# undo_undefs (including #undef + re-#define), post_memb_slots, sticky_src_hwm, pre_inl_emitted_dirty,
# post-preamble macro/array/struct rollback, and sticky -> fallback same_ent -> sticky transitions.
mkdir -p "$out/stk/batch" "$out/stk/batch_nopre" "$out/stk/batch_rev" "$out/stk/alone"
cat > "$out/stk/stk_pre.h" <<'EOF'
#ifndef STK_PRE_H
#define STK_PRE_H
#define STK_VAL 42
#define STK_HELPER 7
#define STK_CHAIN(x) ((x) + STK_HELPER)
#define STK_SPLICE(x) \
    ((x) + 100)
struct StkLazy { int a; double b; };
struct StkPair { long x; long y; };
extern int stk_ext_fn(int x);
extern double stk_fp_fn(double x, struct StkPair p);
extern int stk_asm_fn(int x) __asm__("stk_real_name");
static inline int stk_inl(int v) { return v * 3 + 1; }
#endif
EOF
cat > "$out/stk/s1.c" <<'EOF'
#include "stk_pre.h"
int s1_fn(int k) { return STK_VAL + STK_CHAIN(k) + stk_inl(k); }
EOF
cat > "$out/stk/s2.c" <<'EOF'
#include "stk_pre.h"
#undef STK_VAL
#define LOCAL_MAC 99
struct LocalS { int m1; int m2; };
int stk_ext_fn(int x) { return x + LOCAL_MAC; }
double s2_fn(int k)
{
    int STK_VAL = k + 1;
    struct StkLazy lz = { STK_VAL, 2.5 };
    struct StkPair pr = { k, k + 2 };
    struct LocalS ls = { 3, 4 };
    int arr[7] = { 1, 2, 3, 4, 5, 6, 7 };
    return stk_fp_fn(lz.b + (double)STK_SPLICE(lz.a + ls.m1 + arr[2] + stk_inl(k)), pr);
}
EOF
cat > "$out/stk/s3.c" <<'EOF'
#include "stk_pre.h"
#undef STK_VAL
#define STK_VAL 777
double stk_fp_fn(double x, struct StkPair p) { return x + (double)(p.x + p.y + STK_VAL); }
int s3_fn(int k)
{
    int LOCAL_MAC = 5;
    return LOCAL_MAC + STK_VAL + STK_CHAIN(k) + stk_inl(k) + stk_ext_fn(k);
}
EOF
cat > "$out/stk/s4.c" <<'EOF'
#include "stk_pre.h"
int s4_before(int k)
{
    struct StkLazy lz = { k, 1.5 };
    return STK_VAL + STK_SPLICE(lz.a) + stk_ext_fn(k) + stk_asm_fn(k);
}
#define STK_VAL 888
int s4_after(void) { return STK_VAL; }
EOF
cat > "$out/stk/s5.c" <<'EOF'
#include "stk_pre.h"
int s5_fn(int k)
{
    struct StkPair pr = { 1, k };
    return STK_VAL + STK_SPLICE(k) + stk_inl(k) + (int)stk_fp_fn(1.0, pr);
}
EOF
cat > "$out/stk/s6.c" <<'EOF'
#include "stk_pre.h"
int s6_fn(int k)
{
    struct StkLazy lz = { STK_VAL, 3.0 };
    return lz.a + STK_CHAIN(k) + stk_inl(k) + stk_asm_fn(k);
}
EOF
sunits="s1.c s2.c s3.c s4.c s5.c s6.c"
sunits_rev="s6.c s5.c s4.c s3.c s2.c s1.c"
(cd "$out/stk/batch" && "$cc" --preamble-stats -c -w "-I$out/stk" $(for u in $sunits; do printf '%s/stk/%s ' "$out" "$u"; done)) 2> "$out/stk/stats.txt"
cat "$out/stk/stats.txt"
grep -q "sticky=3 " "$out/stk/stats.txt"
(cd "$out/stk/batch_nopre" && "$cc" --no-preamble-pool -c -w "-I$out/stk" $(for u in $sunits; do printf '%s/stk/%s ' "$out" "$u"; done))
(cd "$out/stk/batch_rev" && "$cc" -c -w "-I$out/stk" $(for u in $sunits_rev; do printf '%s/stk/%s ' "$out" "$u"; done))
sbad=0
for u in $sunits; do
    (cd "$out/stk/alone" && "$cc" -c -w "-I$out/stk" "$out/stk/$u")
    b=${u%.c}.o
    if ! cmp -s "$out/stk/batch/$b" "$out/stk/alone/$b"; then echo "stk5216 batch differs: $u"; sbad=$((sbad + 1)); fi
    if ! cmp -s "$out/stk/batch_nopre/$b" "$out/stk/alone/$b"; then echo "stk5216 batch_nopre differs: $u"; sbad=$((sbad + 1)); fi
    if ! cmp -s "$out/stk/batch_rev/$b" "$out/stk/alone/$b"; then echo "stk5216 batch_rev differs: $u"; sbad=$((sbad + 1)); fi
done
echo "sticky5216 rollback torture fixtures: $sbad of 18 comparisons differ from alone"
[ "$sbad" -eq 0 ]

# Trivial partial-prefix admission filter (#5216): a tiny Lua-like 1-header prefix (<=15 macros, 0 binds, 0 structs)
# followed by distinct second headers is skipped rather than captured/restored, with byte-identical objects.
mkdir -p "$out/triv/batch" "$out/triv/alone"
cat > "$out/triv/triv_p.h" <<'EOF'
#ifndef TRIV_P_H
#define TRIV_P_H
#define TP_A 1
#define TP_B 2
#define TP_C 3
#define TP_D 4
#endif
EOF
for k in 1 2 3 4; do
    printf '#define T_%s %s\n' "$k" "$k" > "$out/triv/triv_$k.h"
    printf '#include "triv_p.h"\n#include "triv_%s.h"\nint triv_fn_%s(void) { return TP_A + TP_D + T_%s; }\n' "$k" "$k" "$k" > "$out/triv/t$k.c"
done
(cd "$out/triv/batch" && "$cc" --preamble-stats -c -w "-I$out/triv" "$out/triv/t1.c" "$out/triv/t2.c" "$out/triv/t3.c" "$out/triv/t4.c") 2> "$out/triv/stats.txt"
cat "$out/triv/stats.txt"
grep -q "captured=0 " "$out/triv/stats.txt"
tbad=0
for k in 1 2 3 4; do
    (cd "$out/triv/alone" && "$cc" -c -w "-I$out/triv" "$out/triv/t$k.c")
    if ! cmp -s "$out/triv/batch/t$k.o" "$out/triv/alone/t$k.o"; then echo "triv5216 differs: t$k.c"; tbad=$((tbad + 1)); fi
done
echo "triv5216 partial-prefix filter fixtures: $tbad of 4 comparisons differ from alone"
[ "$tbad" -eq 0 ]

# Adaptive small-batch breaker (#5216 / #5537 review): a 20-unit mixed batch (16 distinct full preambles
# followed by a 4-unit repeated-header tail) trips the per-batch breaker after 16 unseen preambles with
# 0 restores, trading off the late repeated tail. In --bench-batch, clearing the pool at each batch
# boundary resets the breaker so it trips again during every timed repetition (while --no-preamble-pool
# remains an independent CLI opt-out).
mkdir -p "$out/brk/batch" "$out/brk/batch_nopre" "$out/brk/alone"
cat > "$out/brk/brk_tail.h" <<'EOF'
#ifndef BRK_TAIL_H
#define BRK_TAIL_H
struct BrkPair { int a; int b; };
extern int brk_tail_ext(struct BrkPair p);
#define BRK_T1 11
#define BRK_T2 22
#endif
EOF
bunits=""
i=1
while [ "$i" -le 16 ]; do
    printf '#ifndef BRK_U_%s_H\n#define BRK_U_%s_H\n#define BRK_U_%s %s\nextern int brk_u_%s_ext(int x);\n#endif\n' "$i" "$i" "$i" "$i" "$i" > "$out/brk/brk_u_$i.h"
    printf '#include "brk_u_%s.h"\nint brk_fn_%s(int x) { return brk_u_%s_ext(x + BRK_U_%s); }\n' "$i" "$i" "$i" "$i" > "$out/brk/b$i.c"
    bunits="$bunits $out/brk/b$i.c"
    i=$((i + 1))
done
while [ "$i" -le 20 ]; do
    printf '#include "brk_tail.h"\nint brk_fn_%s(int x) { struct BrkPair p = { x + BRK_T1, BRK_T2 + %s }; return brk_tail_ext(p); }\n' "$i" "$i" > "$out/brk/b$i.c"
    bunits="$bunits $out/brk/b$i.c"
    i=$((i + 1))
done
"$wf" --bench-batch 2 "-I$out/brk" -- $bunits > "$out/brk/bench_batch.txt"
grep "preamble pool:" "$out/brk/bench_batch.txt"
grep -q "restored=0 " "$out/brk/bench_batch.txt"
grep -q "captured=0 " "$out/brk/bench_batch.txt"
grep -q "first_sight=48 " "$out/brk/bench_batch.txt"
grep -q "breaker_trips=3 " "$out/brk/bench_batch.txt"
"$wf" --bench-batch 1 --no-preamble-pool "-I$out/brk" -- $bunits > "$out/brk/bench_nopre.txt"
grep -q "preamble pool: off" "$out/brk/bench_nopre.txt"
(cd "$out/brk/batch" && "$cc" --preamble-stats -c -w "-I$out/brk" $bunits) 2> "$out/brk/stats.txt"
cat "$out/brk/stats.txt"
grep -q "restored=0 " "$out/brk/stats.txt"
grep -q "captured=0 " "$out/brk/stats.txt"
grep -q "first_sight=16 " "$out/brk/stats.txt"
grep -q "breaker_trips=1 " "$out/brk/stats.txt"
(cd "$out/brk/batch_nopre" && "$cc" --no-preamble-pool -c -w "-I$out/brk" $bunits)
bbad=0
i=1
while [ "$i" -le 20 ]; do
    (cd "$out/brk/alone" && "$cc" -c -w "-I$out/brk" "$out/brk/b$i.c")
    if ! cmp -s "$out/brk/batch/b$i.o" "$out/brk/alone/b$i.o"; then echo "brk5216 batch differs: b$i.c"; bbad=$((bbad + 1)); fi
    if ! cmp -s "$out/brk/batch_nopre/b$i.o" "$out/brk/alone/b$i.o"; then echo "brk5216 batch_nopre differs: b$i.c"; bbad=$((bbad + 1)); fi
    i=$((i + 1))
done
echo "brk5216 adaptive breaker fixtures: $bbad of 40 comparisons differ from alone"
[ "$bbad" -eq 0 ]

# Stray byte in a preamble macro body (#5450 review): the preamble pseudo-unit parses a macro body whose stray byte
# is discarded; a later TU redefines the discarding macro and expands the parsed body into active code. The preamble
# must not be cached with a replayable WF_TOK_STRAY while the per-unit scan flag resets, so the pooled batch and the
# standalone later TU both fail with the stray diagnostic. The header's #pragma pack keeps the header recorder from
# replaying the header, so the preamble pseudo-unit lexes it and materializes STRAY_BODY's body.
mkdir -p "$out/stray/batch" "$out/stray/batch_nopre" "$out/stray/alone"
cat > "$out/stray/stray_pre.h" <<'EOF'
#ifndef STRAY_PRE_H
#define STRAY_PRE_H
#define STRAY_DROP(x)
#define STRAY_BODY STRAY_DROP(@)
#pragma pack(push, 1)
struct StrayPack { char c; int x; };
#pragma pack(pop)
extern int stray_pre_probe STRAY_BODY;
#endif
EOF
cat > "$out/stray/stray_1.c" <<'EOF'
#include "stray_pre.h"
int stray_1_fn(void) { return stray_pre_probe; }
EOF
cat > "$out/stray/stray_1b.c" <<'EOF'
#include "stray_pre.h"
int stray_1b_fn(void) { return stray_pre_probe + 1; }
EOF
cat > "$out/stray/stray_2.c" <<'EOF'
#include "stray_pre.h"
#undef STRAY_DROP
#define STRAY_DROP(x) x
int stray_2_fn(void) { return STRAY_BODY; }
EOF
spbad=0
if ! (cd "$out/stray/alone" && "$cc" -c -w "-I$out/stray" "$out/stray/stray_1.c" > "$out/stray/s1.txt" 2>&1); then
    echo "stray preamble: standalone first TU failed: $(head -1 "$out/stray/s1.txt")"
    spbad=$((spbad + 1))
fi
(cd "$out/stray/batch" && "$cc" --preamble-stats -c -w "-I$out/stray" "$out/stray/stray_1.c" "$out/stray/stray_1b.c") 2> "$out/stray/stats.txt"
if ! grep -q "captured=0 " "$out/stray/stats.txt"; then
    echo "stray preamble: a preamble with a materialized stray token was captured"
    cat "$out/stray/stats.txt"
    spbad=$((spbad + 1))
fi
sstatus=0
(cd "$out/stray/alone" && "$cc" -c -w "-I$out/stray" "$out/stray/stray_2.c") > "$out/stray/alone.txt" 2>&1 || sstatus=$?
if [ "$sstatus" -eq 0 ] || ! grep -q "stray '@' in program" "$out/stray/alone.txt"; then
    echo "stray preamble: standalone later TU was not refused with the stray diagnostic (exit $sstatus)"
    spbad=$((spbad + 1))
fi
for mode in batch batch_nopre; do
    opts=""
    if [ "$mode" = batch_nopre ]; then opts="--no-preamble-pool"; fi
    sstatus=0
    (cd "$out/stray/$mode" && "$cc" $opts -c -w "-I$out/stray" "$out/stray/stray_1.c" "$out/stray/stray_2.c") > "$out/stray/$mode.txt" 2>&1 || sstatus=$?
    if [ "$sstatus" -eq 0 ] || ! grep -q "stray '@' in program" "$out/stray/$mode.txt"; then
        echo "stray preamble: pooled $mode later TU was not refused with the stray diagnostic (exit $sstatus)"
        spbad=$((spbad + 1))
    fi
done
echo "stray preamble fixtures: $spbad of 4 checks failed"
[ "$spbad" -eq 0 ]


