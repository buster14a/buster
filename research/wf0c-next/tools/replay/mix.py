#!/usr/bin/env python3
# mix.py BUILD ROW: executed instructions by kind, for all code and for the lowering
import sys,os,subprocess,re,bisect,collections,pickle
W='/root/wf0c'; b,row=sys.argv[1:3]; exe=f'{W}/bin/{b}/buster-cc'; pk=f'{W}/out/{b}.dis.pkl'
if os.path.exists(pk) and os.path.getmtime(pk)>os.path.getmtime(exe): I=pickle.load(open(pk,'rb'))
else:
    I=[]; fn=''
    for l in subprocess.run(['llvm-objdump','-d','--x86-asm-syntax=intel',exe],capture_output=True,text=True).stdout.split('\n'):
        m=re.match(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$',l)
        if m: I.append((int(m[1],16),len(m[2].split()),bytes.fromhex(m[2].replace(' ','')),m[3],fn))
        else:
            m=re.match(r'^[0-9a-f]+ <(.*)>:',l)
            if m: fn=m[1]
    pickle.dump(I,open(pk,'wb'))
A=[x[0] for x in I]; front=re.compile(r'pp_|lex_|intern|warp|directive|encode|elf|register_define|define_|hdr_|include|late_|if_|macro|vfs|structure|normalize|spelled|parse_int|unescape|memmove|memchr|memset|memcpy|spell_|t1|scan_string')
C=[collections.Counter(),collections.Counter()]; F=collections.Counter(); P=collections.Counter()
for l in open(f'{W}/out/{b}.{row}.h'):
    q=l.split(); a=int(q[0],16); n=int(q[1]); c=int(q[4]); i=bisect.bisect_left(A,a)
    for k in range(i,min(i+n,len(I))):
        _,ln,raw,t,f=I[k]; op=t.split()[0] if t else ''
        if op in('push','pop'): z='push/pop'
        elif op in('call','ret'): z='call/ret'
        elif re.match(r'(sub|add)\s+rsp',t): z='frame'
        elif re.match(r'mov\w*\s+.*\[(rsp|rbp -)',t) and op.startswith('mov'): z='reload' if not re.match(r'mov\w*\s+\w+ ptr \[(rsp|rbp)',t) else 'spill'
        elif op.startswith('j'): z='jump' if op=='jmp' else 'branch'
        elif op in('cmp','test','bt'): z='compare'
        elif op in('mov','movzx','movsx','movsxd') and '[' in t: z='load' if not re.match(r'mov\w*\s+\w+ ptr',t) else 'store'
        elif op=='mov': z='reg move/imm'
        elif op.startswith('v') or op.startswith('k'): z='vector'
        else: z='alu'
        low=not front.search(f); C[0][z]+=c
        if low: C[1][z]+=c; 
        if low and z in('push/pop','frame','spill','reload'): F[f]+=c
for name,x in (('all',C[0]),('lowering',C[1])): t=sum(x.values()); print('%s %.1fM: '%(name,t/1e6)+'  '.join('%s %.1f%%'%(k,100*v/t) for k,v in x.most_common()))
t=sum(C[1].values()); print('saving and spilling by function (%% of the lowering): '+'  '.join('%s %.2f'%(k.replace('wf_',''),100*v/t) for k,v in F.most_common(22)))
