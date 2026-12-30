#!/usr/bin/env bash
# verify.sh [COMMIT...]: everything that has to hold for each commit of the series, once for each tree. ~/series/ok/TREE has what each said
export WF0C=~/wf0c WF_SCRATCH=~/wf0c; F=~/series/final; V=~/series/v; mkdir -p ~/series/ok; CL=$(ls -d ~/.cache/buster/toolchain/*/llvm-*/bin/clang | head -1)
B=$(python3 -c "import json;print(json.load(open('$(dirname "$0")/series.json'))['base'])")
[ -d $V ] || git -C $F worktree add -q --detach $V $B
[ $# = 0 ] && set -- $(git -C $F rev-list --reverse $B..HEAD)
exec 9> ~/series/v.lock; flock 9 # verify.sh and cg.sh use the same working tree
for c in "$@"; do t=$(git -C $F rev-parse $c^{tree}); R=~/series/ok/$t; [ -f $R ] && { echo "$(git -C $F log -1 --format='%h %s' $c | cut -c1-60): $(cat $R | tr '\n' ' ')"; continue; }
 git -C $V checkout -q --detach $c; O=~/wf0c/bin/V.$t; X=~/series/ok/$t.log; mkdir -p $X; r=()
 bash ~/wf0c/tools/build.sh $V $O cc wf opt cxx > $X/build 2>&1; r+=("build=$(grep -c ' ok$' $X/build)/4"); r+=("warnings=$(cat $O/*.err | grep -c warning)")
 (cd $V; timeout 100 $O/buster-wf --test > $X/test 2>&1; echo $? > $X/test.rc); r+=("test=$(cat $X/test.rc)")
 ~/wf0c/run.sh objects V.$t > $X/objects 2>&1; grep -q "lnk.*differ 1" $X/objects && { sed -i /^lnk/d $X/objects; ~/wf0c/run.sh objects V.$t lnk >> $X/objects 2>&1; }
 r+=("batches=$(grep -c 'differ 0 \[\] missing \[\] messages same' $X/objects)/8"); ~/wf0c/run.sh units V.$t ctest220 lua33 musl1336 > $X/units 2>&1; r+=("single=$(grep -c 'differ 0 \[\] missing \[\] messages same' $X/units)/3")
 (cd $V; mapfile -d '' -t H < ~/series/hostflags.v3; f=$(sed -n "s/^buster-cc compile //p" src/buster/app/drivers.flags); $CL "${H[@]}" ${f//-mllvm -fs-profile-file=*cc.layout/} -fsyntax-only -Isrc src/buster/app/cc.c > $X/v3 2>&1; echo $? > $X/v3.rc); r+=("v3=$(cat $X/v3.rc)")
 (cd $V; Q=~/series/q; git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | $Q/single_return check > $X/sr 2>&1; echo "single_return=$?"; git ls-files -z | $Q/style check src/buster/tools/ci/style-allowed.txt > $X/st 2>&1; echo "style=$?"; $Q/inventory check > $X/iv 2>&1; echo "inventory=$?"; $Q/guide-size check > $X/gs 2>&1; echo "guide=$?"; $Q/modules check --area base --builds src/buster/tools/ci/modules-builds.txt > $X/mb 2>&1; echo "modules_base=$?"; $Q/modules check > $X/mo 2>&1; echo "modules_problems=$(tail -1 $X/mo | grep -o '[0-9]* problems')") > $X/policy; r+=($(cat $X/policy))
 (cd $V; export PATH=$(dirname $CL):$PATH; $CL -O2 -w src/tests/compiler/gates.c -o $O/wf_gates; one() { s=$1; shift; timeout 400 $O/wf_gates --fixture $s $O/buster-cc $CL "$@" > $X/fx.$s 2>&1; echo $? > $X/fx.$s.rc; }
  p() { while [ $(jobs -rp | wc -l) -ge 4 ]; do wait -n; done; }
  one sema & one errors $O/buster-opt & one references $O/buster-opt & p; for s in diag pptok values target; do one $s & p; done; for s in names tables; do one $s $O/buster-opt & p; done; for s in batch options driver; do one $s $O/buster-wf & p; done
  for s in pragma cond attributes required outside; do one $s & p; done; wait)
 [ "$(git -C $V rev-parse HEAD^{tree})" = $t ] || { echo "the working tree is another commit now: $c"; exit 1; }
 r+=("fixtures=$(cat $X/fx.*.rc | grep -c '^0$')/17"); printf '%s\n' "${r[@]}" > $R; rm -rf $O; echo "$(git -C $F log -1 --format='%h %s' $c | cut -c1-60): ${r[*]}"
done
