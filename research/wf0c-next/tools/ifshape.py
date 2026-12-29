import sys,re,collections
C=collections.Counter(); X={}; T=0
for f in sys.argv[1:]:
    for l in open(f,errors='replace'):
        p=l.rstrip('\n').split(' ',4); q=re.match(r'#\s*(el)?if\b(.*)',p[4])
        if not q: continue
        t=re.sub(r'/\*.*?\*/|//.*',' ',q.group(2)).replace('\\',' ')
        t=re.sub(r'defined\s*\(\s*\w+\s*\)|defined\s+\w+','D',t); t=re.sub(r'\b\d\w*','#',t); t=re.sub(r'\b(?!D\b)[A-Za-z_]\w*\s*\(([^()]*)\)','C()',t); t=re.sub(r'\b(?![DC]\b)[A-Za-z_]\w*','N',t); t=re.sub(r'\s+','',t)
        C[t]+=int(p[3]); X[t]=p[4][:70]; T+=int(p[3])
c=0
for k,v in C.most_common(34):
    c+=v; print('%4d %5.1f%% %5.1f%%  %-34s %s'%(v,100*v/T,100*c/T,k,X[k]))
