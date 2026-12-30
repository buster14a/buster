# plancount.py TREE: counts plans made, plans given up and what the general expander does, printed at the end of the process
import sys,re
p=sys.argv[1]+'/src/buster/compiler/pp.c'; s=open(p).read()
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
i=s.index('BUSTER_WF_WARM_FE'); 
s=s[:i]+'''#include <stdio.h>
static uint64_t pc_n[8];
__attribute__((destructor)) static void pc_print(void) { fprintf(stderr, "plans %lu, without %lu, for one use %lu, second readings %lu; general expander %lu runs, %lu tokens in, %lu work\\n", pc_n[0], pc_n[1], pc_n[2], pc_n[3], pc_n[4], pc_n[5], pc_n[6]); }
'''+s[i:]
rep('''    p.ok = p.ok && !eng->failed && odd == 0u;
''','''    p.ok = p.ok && !eng->failed && odd == 0u;
    pc_n[0] += 1u;
    pc_n[1] += p.ok ? 0u : 1u;
    pc_n[2] += mid == 0u ? 1u : 0u;
    pc_n[3] += p.again ? 1u : 0u;
''')
rep('''    uint32_t result = 0u;
    if (in_count != 0u)
    {
        WfPpTok* const stk =''','''    uint32_t result = 0u;
    pc_n[4] += 1u;
    pc_n[5] += in_count;
    if (in_count != 0u)
    {
        WfPpTok* const stk =''')
rep('''        result = frames[0].out_cnt;
''','''        result = frames[0].out_cnt;
        pc_n[6] += work;
''')
open(p,'w').write(s)
# The driver ends without running destructors, and without glibc's start.
p=sys.argv[1]+'/src/buster/app/cc.c'; s=open(p).read(); assert s.count('_exit(0);')>=2; open(p,'w').write(s.replace(' _exit(0);',' pc_print(); _exit(0);'))
p=sys.argv[1]+'/src/buster/app/drivers.flags'; s=open(p).read().replace(' -Wl,-e,wf_cc_start',''); open(p,'w').write(s)
