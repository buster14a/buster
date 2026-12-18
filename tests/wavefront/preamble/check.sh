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
          + U1_LINE + (u > 0 ? 1 : 0);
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
         + M3_LONG_MACRO_OVER_TWENTY_FOUR_BYTES;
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

