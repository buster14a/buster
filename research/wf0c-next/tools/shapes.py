import os,subprocess,re,collections
W=os.environ['WF_SCRATCH']
def shape(t):
    t=re.sub(r'/\*.*?\*/|//.*','',t,flags=re.S).replace('\\\n',' '); w=re.findall(r'[A-Za-z_]\w*|\d\w*|[^\s\w]',t)
    o=''
    for x in w: o+='D' if x=='defined' else ('a' if re.match(r'[A-Za-z_]',x) else ('0' if x[0].isdigit() else x))
    return o
for c,n in (('lua33',4),('ctest220',7),('musl1336',60),('shell',0),('sqlite3',0),('radbin',0)):
    rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '.'; C=collections.Counter(); X=collections.Counter(); E={}
    for u in (un[:1] if not n else un[::n]):
        r=subprocess.run([W+'/bin/kif/buster-cc']+fl+[u,'-o','/dev/shm/kd.o'],capture_output=True,cwd=cwd if cwd!='.' else None).stderr.decode('latin-1')
        for t in re.findall('\x01(.*?)\x02',r,flags=re.S): k=shape(t); C[k]+=1; X[t]+=1; E.setdefault(k,' '.join(t.split())[:90])
    T=sum(C.values()); pure=sum(v for k,v in C.items() if re.fullmatch(r'[D(a)!&|]+',k) and re.sub(r'D\(a\)|Da','x',k).replace('a','#').find('#')<0)
    print('==',c,T,'conditions,',len(C),'shapes,',len(X),'texts; only defined(): %.0f%%'%(100*pure/max(T,1)))
    for k,v in C.most_common(16): print('  %5.1f%% %-34s %s'%(100*v/T,k[:34],E[k]))
