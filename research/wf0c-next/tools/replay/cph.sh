#!/bin/bash
# cph.sh OLD NEW...: the five units by the prices 0.235, 29.4, 10.5 from cnh.sh's counts
python3 -I - "$@" <<'P'
import sys,os; W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); import spmu
cy=lambda v:0.235*v[0]+29.4*v[4]+10.5*v[5]; R=['sqlite3','shell','raddbg','radbin','lnk']; a=sys.argv[1]
L=lambda b,r: spmu.load(f'{W}/bin/{b}/buster-cc',f'{W}/out/{b}.{r}.h')[1]
A={r:L(a,r) for r in R}
for b in sys.argv[2:]:
    o=[]; t=0
    for r in R:
        try: x=L(b,r)
        except OSError: continue
        y=A[r]; o.append('%s %+.2f%% (i %+.2f m %+.2f l %+.1f)'%(r,100*(cy(x)/cy(y)-1),100*(x[0]/y[0]-1),100*(x[4]/y[4]-1),100*(x[5]/y[5]-1))); t+=cy(x)/cy(y)-1
    print('%-10s %+.3f%% | %s'%(b,100*t/len(o),'  '.join(o)))
P
