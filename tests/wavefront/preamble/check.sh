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
