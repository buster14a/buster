#!/usr/bin/env bash
# fuzz.sh ID...: random programs through a state's buster-cc against the state `fix`, which has main's behaviour but for its three mistakes
export WF0C=~/wf0c WF_SCRATCH=~/wf0c; T=/home/user/buster/research/wf0c-next/tools; C=/home/user/buster/research/wf0c-next/series/cut.py
for i in fix "$@"; do h=$(python3 $C build $i ~/series/$i && cd ~/series/$i && git add -A && git write-tree && git reset -q | tail -1); h=$(echo "$h" | head -1); [ "$(cat ~/wf0c/bin/F.$i/tree 2>/dev/null)" = "$h" ] || { bash $T/build.sh ~/series/$i ~/wf0c/bin/F.$i cc > /dev/null; echo $h > ~/wf0c/bin/F.$i/tree; }; done
B=~/wf0c/bin/F.fix/buster-cc
for i in "$@"; do L=~/series/$i.fuzz; : > $L; N=~/wf0c/bin/F.$i/buster-cc
 { python3 $T/batchfuzz.py F.$i ctest220 1 60 4; python3 $T/batchfuzz.py F.$i lua33 1 60 4; python3 $T/batchfuzz.py F.$i musl1336 1 60 4; } 2>&1 | tail -4 >> $L
 BASE=$B python3 $T/deffuzz.py F.$i 1 ${DEF:-3000} 4 2>&1 | tail -4 >> $L; MILD=1 BASE=$B python3 $T/deffuzz.py F.$i 100000 ${DEF:-3000} 4 2>&1 | tail -4 >> $L
 python3 $T/iffuzz.py $B $N ${IF:-4000} 7 2>&1 | tail -3 >> $L; (cd /tmp; python3 $T/exprfuzz.py F.fix F.$i ${EX:-3000} 5; python3 $T/declfuzz.py $B $N ${DE:-2000} 9) 2>&1 | tail -6 >> $L
 echo "== $i"; cat $L; done
