#!/bin/bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# contain.sh SECONDS COMMAND...: runs a command and returns only when the kernel says that no process of it is left, whatever
# session or user it has (#6367, docs/commands/linker-peers.md). It needs a control group of its own:
#
#   exclusive.sh systemd-run --user --scope --quiet -p Delegate=yes bash contain.sh 100 COMMAND...
#
# After SECONDS the command gets SIGTERM, five seconds later SIGKILL, and what is left of it then is killed through the
# group. A signal to this script ends the command the same way, and its status isn't 0 then.
set -euo pipefail
own=/sys/fs/cgroup$(sed -n 's/^0:://p' /proc/self/cgroup)
group="$own/work"
stopped=0
trap 'stopped=1; echo 1 > "$group/cgroup.kill" || true' TERM INT HUP       # ends the group, and the loop below still runs
mkdir "$group"
( echo "$BASHPID" > "$group/cgroup.procs" && exec timeout -k 5 "$@" ) &     # nothing starts outside the group
status=0
wait "$!" || status=$?
waited=0
while [ -d "$group" ] && ! rmdir "$group" 2> /dev/null; do                  # refused while a process is in it
    echo 1 > "$group/cgroup.kill" || true                                   # any session, any user
    waited=$((waited + 1))
    if [ $((waited % 50)) = 0 ]; then echo "contain.sh: still waiting for $(tr '\n' ' ' < "$group/cgroup.procs")" >&2; fi
    sleep 0.2 || true
done
if [ "$stopped" = 1 ] && [ "$status" = 0 ]; then status=143; fi
exit "$status"
