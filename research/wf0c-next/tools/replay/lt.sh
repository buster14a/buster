#!/bin/bash
# lt.sh NAME BASE [SLOT]: the work tree with a layout of its own as NAME: objects of eight corpora against B, and the prices of the five units against BASE
cd /root/wf0c; S=${3:-1}; export WF0C=/root/wf0c; R=/home/user/buster/research/wf0c-next/tools/run.sh
rm -rf w$S/src; cp -r /home/user/buster/src w$S/src; ./lay.sh /root/wf0c/w$S $1 > /tmp/lay.$1 2>&1; grep -q "cc ok" /tmp/lay.$1 || { grep -v "^ src" /tmp/lay.$1 | head -${LINES_MAX:-30}; exit 1; }
( for i in 1 2 3; do o=$($R objects $1 lnk); case "$o" in *"differ 0"*messages\ same*) o=; break;; esac; done; [ -n "$o" ] && echo "$o" | cut -c1-300; $R objects $1 sqlite3 shell radbin raddbg ctest220 lua33 musl1336 | grep -v "differ 0.*messages same" | cut -c1-300 )
./cnh.sh $1; ./cph.sh $2 $1
