#!/usr/bin/env bash
# try.sh ID [quick]: build the four drivers of a state, then its tests and objects
export WF0C=~/wf0c WF_SCRATCH=~/wf0c; i=$1; T=~/series/$i; O=~/wf0c/bin/S.$i; R=~/series/$i.result; cd $T; : > $R
s=$SECONDS; bash ~/wf0c/tools/build.sh $T $O cc wf opt cxx >> $R 2>&1; echo "build $((SECONDS-s)) s" >> $R; grep -l "warning" $O/*.err >> $R
s=$SECONDS; if [ -x $O/buster-wf ]; then timeout 300 $O/buster-wf --test > ~/series/$i.test 2>&1; echo "test exit $? $(tail -1 ~/series/$i.test)" >> $R; fi; echo "test $((SECONDS-s)) s" >> $R
[ "$2" = quick ] && exit; s=$SECONDS
~/wf0c/run.sh objects S.$i > $R.o 2>&1; grep -q "lnk.*differ 1" $R.o && { sed -i /^lnk/d $R.o; ~/wf0c/run.sh objects S.$i lnk >> $R.o 2>&1; }; cat $R.o >> $R; echo "objects $((SECONDS-s)) s" >> $R; s=$SECONDS; ~/wf0c/run.sh units S.$i ${U:-ctest220 lua33} >> $R 2>&1;  echo "units $((SECONDS-s)) s" >> $R; echo done >> $R
