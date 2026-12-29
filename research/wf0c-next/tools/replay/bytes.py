#!/usr/bin/env python3
# bytes.py BUILD ROW...: what the bytes of executed code are, plain and weighted by the L1I misses of the line they stand in
import sys,os,subprocess,re,bisect,collections,pickle
W='/root/wf0c'; os.environ['WF0C']=W; sys.path.insert(0,W+'/tools'); b=sys.argv[1]; exe=f'{W}/bin/{b}/buster-cc'
pk=f'{W}/out/{b}.dis.pkl'
if os.path.exists(pk) and os.path.getmtime(pk)>os.path.getmtime(exe): I=pickle.load(open(pk,'rb'))
else:
    I=[]; fn=''
    for l in subprocess.run(['llvm-objdump','-d','--no-leading-addr' if False else '--x86-asm-syntax=intel',exe],capture_output=True,text=True).stdout.split('\n'):
        m=re.match(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$',l)
        if m: I.append((int(m[1],16),len(m[2].split()),bytes.fromhex(m[2].replace(' ','')),m[3],fn))
        else:
            m=re.match(r'^[0-9a-f]+ <(.*)>:',l)
            if m: fn=m[1]
    pickle.dump(I,open(pk,'wb'))
A=[x[0] for x in I]
def disp32(t,raw):
    m=re.search(r'\[([^\]]*)\]',t)
    if not m: return None
    q=re.search(r'([+-]) (0x[0-9a-f]+|\d+)$',m[1])
    if not q: return None
    v=int(q[2],0); v=-v if q[1]=='-' else v
    if -128<=v<=127: return None
    if raw[:1]==b'\x62' : # EVEX: disp8*N
        n={'zmm':64,'ymm':32,'xmm':16}.get(next((r for r in ('zmm','ymm','xmm') if r in t),''),1)
        if v%n==0 and -128<=v//n<=127: return None
    base=m[1].split()[0]; return base,v
for row in sys.argv[2:]:
    ex={}; miss=collections.Counter()
    for l in open(f'{W}/out/{b}.{row}.batch'):
        q=l.split(); a=int(q[0],16); n=int(q[1]); i=bisect.bisect_left(A,a)
        for k in range(i,min(i+n,len(I))): ex[k]=ex.get(k,0)+int(q[4])
        miss[a>>6]+=int(q[6])
    # a block's misses go to its first line; good enough as a weight for the block's bytes
    C=collections.Counter(); H=collections.Counter(); tot=0; F=collections.Counter(); lines=set(); fld=collections.Counter()
    for l in open(f'{W}/out/{b}.{row}.batch'):
        q=l.split(); a=int(q[0],16); n=int(q[1]); m=int(q[6]); i=bisect.bisect_left(A,a); s=sum(I[k][1] for k in range(i,min(i+n,len(I)))) or 1
        for k in range(i,min(i+n,len(I))):
            _,ln,raw,t,f=I[k]; w=m*ln/s
            for z in range(I[k][0]>>6,(I[k][0]+ln-1>>6)+1): lines.add(z)
            tot+=ln; cat=[]
            d=disp32(t,raw); op=t.split()[0] if t else ''
            H['bytes']+=ln; C['bytes']+=w
            if d and d[0]!='rip':
                H['disp32']+=4; C['disp32']+=m*4/s
                if d[0] not in ('rsp','rbp') or True: fld[(d[0],d[1])]+=1
            if d and d[0]=='rip': H['rip']+=4; C['rip']+=m*4/s
            if op.startswith('j') and raw[0] in (0x0f,0xe9): H['jump32']+=4; C['jump32']+=m*4/s
            if op=='call': H['call']+=ln; C['call']+=w
            if op in ('push','pop'): H['push/pop']+=ln; C['push/pop']+=w
            if 'nop' in t: H['nop run']+=ln; C['nop run']+=w
            if raw[0]==0x62: H['evex']+=ln; C['evex']+=w
            if re.search(r'\[rsp',t) or re.search(r'\[rbp -',t): H['stack']+=ln; C['stack']+=w
            if op in ('mov','movabs') and re.search(r', (0x[0-9a-f]+|-?\d+)$',t) and ln>=5: H['mov imm']+=ln; C['mov imm']+=w
            if op.startswith('v'): H['vector']+=ln; C['vector']+=w
    print('%s: executed %.0f KB of %.0f KB in the lines that they touch, %.0fK L1I misses'%(row,H['bytes']/1024,len(lines)*64/1024,C['bytes'] and sum(miss.values())/1e3))
    print('   '+'  '.join('%s %.1f%% (%.1f%%)'%(k,100*H[k]/H['bytes'],100*C[k]/max(1,C['bytes'])) for k in ['disp32','rip','jump32','call','push/pop','nop run','stack','mov imm','vector','evex']))
    # padding between executed blocks in touched lines
    pad=0; nop=0
    for i,(a,ln,raw,t,f) in enumerate(I):
        if (a>>6) in lines and i not in ex: pad+=ln; nop+=ln if ('nop' in t or t.startswith('int3')) else 0
    print('   not executed in these lines: %.0f KB, of which padding %.1f KB'%(pad/1024,nop/1024))
    print('   disp32 by offset:',' '.join('%s%+#x:%d'%(k[0],k[1],v) for k,v in fld.most_common(12)))
