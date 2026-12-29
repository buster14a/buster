#!/usr/bin/env bash
# bp.sh push FILE... | sh 'COMMAND' | hold NAME 'COMMAND' (under the lock, detached; its output in runs/NAME.log) | wait NAME [SECONDS] | get FILE
H=david@benchpress; D=/dev/shm/claude-wf0c-next
c=$1; shift
case $c in
push) tar -C "${FROM:-.}" -cf - "$@" | zstd -q -3 | timeout 300 tailscale ssh $H "mkdir -p $D && cd $D && zstd -dq | tar xf -" ;;
sh) timeout ${T:-100} tailscale ssh $H "cd $D && $*" ;;
hold) n=$1; shift; printf '%s\n' "#!/bin/bash" "cd $D" "date -Is; ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu | head -5; cat /proc/loadavg" "$*" 'echo "exit $?"; cat /proc/loadavg; date -Is; echo DONE' | timeout 60 tailscale ssh $H "mkdir -p $D/runs && cat > $D/runs/$n.sh && chmod +x $D/runs/$n.sh && rm -f $D/runs/$n.log && cd $D && (EXCLUSIVE_OWNER=claude-4961-next EXCLUSIVE_TITLE='Wavefront 0C prototype after #6826' EXCLUSIVE_LINK=https://claude.ai/code/session_01TiDLnsHiNt2HD72KndiKah setsid nohup ~/buster-fast-bench/exclusive.sh timeout -k 5 ${LIMIT:-118} $D/runs/$n.sh > $D/runs/$n.log 2>&1 < /dev/null &)" ;;
wait) n=$1; e=$((SECONDS + ${2:-540})); while [ $SECONDS -lt $e ]; do timeout 60 tailscale ssh $H "tail -n 1 $D/runs/$n.log 2>/dev/null" | grep -q '^DONE' && { echo "$n done"; exit 0; }; sleep 12; done; timeout 60 tailscale ssh $H "tail -n 3 $D/runs/$n.log"; exit 3 ;;
get) timeout 200 tailscale ssh $H "cd $D && cat $1" ;;
esac
