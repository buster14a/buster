# classify.py OUT...: sorts the differing programs of mfuzz runs by what clang says about the file
import sys,re,subprocess,os,collections
W=os.environ['WF0C']+'/bin/'
K=collections.defaultdict(list)
for o in sys.argv[1:]:
    for l in open(o):
        m=re.match(r'DIFFER seed \d+: (\S+)',l)
        if not m: continue
        d=m.group(1);ks=set()
        fs=sorted(f for f in os.listdir(d) if re.match(r'p\d\.c$',f))
        for f in fs:
            try: t=subprocess.run(['clang','-E','-P','-w','-ferror-limit=0',f],cwd=d,capture_output=True,timeout=4).stderr.decode('latin1')
            except subprocess.TimeoutExpired: t=''; ks.add('clang takes too long')
            if 'pasting formed' in t: ks.add('invalid paste')
        r=[subprocess.run([W+b+'/buster-cc','-c']+fs,cwd=d,capture_output=True) for b in ('DB',os.environ.get('BB','DN2'))]
        e=[re.findall(rb'error: ([^\n]*)',x.stdout+x.stderr) for x in r]
        if e[0]!=e[1]: ks.add('messages %s | %s'%(b';'.join(e[0][:2]).decode()[:70],b';'.join(e[1][:2]).decode()[:70]))
        elif [re.sub(rb'\b2:\d+',b'2:N',x.stdout) for x in r][0]==re.sub(rb'\b2:\d+',b'2:N',r[1].stdout): 
            c=b''
            for f in fs:
                try: c+=subprocess.run(['clang','-E','-P','-w','-ferror-limit=0',f],cwd=d,capture_output=True,timeout=4).stdout
                except subprocess.TimeoutExpired: pass
            c=re.findall(rb'\d+',re.sub(rb'"[^"\n]*"',b'',c)); n=[re.findall(rb'\b2:(\d+)',x.stdout) for x in r]
            bad=[(a,b) for a,b in zip(*n) if a!=b]
            ks.add('only numbers (__LINE__), new %s clang'%('as' if all(c.count(b)>=1 for a,b in bad) else 'NOT AS'))
        K[' + '.join(sorted(ks)) or 'tokens'].append(d)
for k,v in sorted(K.items(),key=lambda x:-len(x[1])): print(len(v),k,' '.join(v[:3]))
