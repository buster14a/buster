#!/usr/bin/env bash
# faults.sh BIN FLAGS... FILE: every page fault of a compile, by region and by the function that caused it
PERF=$(ls /usr/lib/linux-tools/*/perf | head -1); B=$1; shift; rm -f /dev/shm/pf; $PERF record -q -e page-faults -c 1 -d -o /dev/shm/pf $B "$@" 2>/dev/null
$PERF script -i /dev/shm/pf -F addr,ip,sym 2>/dev/null | python3 -c '
import sys,collections
R=collections.OrderedDict()
def reg(a):
    if a<0x800000: return "image"
    if a<0xa00000: return "bss 0x8..,0x9.. (engine front)"
    if a<0xc00000: return "bss 0xa..,0xb.."
    if a<0xe00000: return "bss 0xc..,0xd.. (huge page)"
    if a<0x1000000: return "bss 0xe..,0xf.."
    if a<0x7f0000000000>>8: return "slab after the image"
    if a>=0x7ff000000000: return "stack"
    return "mmap"
for l in sys.stdin:
    p=l.split()
    if len(p)<2: continue
    a=int(p[0],16); s=p[-1] if len(p)>2 else p[1]; R.setdefault(reg(a),collections.Counter())[s]+=1
print("faults:",sum(sum(c.values()) for c in R.values()))
for r,c in R.items(): print("  %-32s %3d  %s"%(r,sum(c.values())," ".join("%s:%d"%x for x in c.most_common(9))))'
