#!/usr/bin/env python3
# parens.py ROW[:STEP]...: how many pairs of parentheses in function bodies change nothing, in clang's preprocessed text
import subprocess,sys,re,os,collections
W=os.environ['WF_SCRATCH']; CL='clang'
TOK=re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_$][\w$]*|\.?\d(?:[eEpP][+-]|[\w.])*|->|\+\+|--|<<=|>>=|<<|>>|<=|>=|==|!=|&&|\|\||[-+*/%&|^]=|\.\.\.|[^\s]')
KW=set('if while for switch sizeof _Alignof __alignof__ __typeof__ typeof __attribute__ return else do case int char long short unsigned signed float double void _Bool const volatile struct union enum static register inline __inline __extension__ asm __asm__ goto default _Generic __builtin_offsetof __builtin_va_arg __builtin_types_compatible_p'.split())
for a in sys.argv[1:]:
    c,_,n=a.partition(':'); rd=lambda e:open(f'{W}/args/{c}.{e}','rb').read()
    fl=[x.decode() for x in rd('flags').split(b'\0')[:-1]]; un=[x.decode() for x in rd('units').split(b'\0')[:-1]]; cwd=rd('cwd').decode() or '/'
    S=collections.Counter()
    for u in un[::int(n or 1)]:
        t=subprocess.run([CL,'-E','-P','-w']+[f for f in fl if not f.startswith('--')and f not in('-c',)]+[u],capture_output=True,text=True,errors='replace',cwd=cwd).stdout
        K=TOK.findall(t); m=[-1]*len(K); st=[]; dep=[0]*len(K); types=set(); d=0
        for i,k in enumerate(K):
            if k in'([{' and len(k)==1: st.append(i)
            elif k in')]}' and len(k)==1 and st: j=st.pop(); m[i]=j; m[j]=i
            if k=='{' : d+=1
            dep[i]=d
            if k=='}' : d-=1
            if k==';' and d==0 and i and K[i-1][0].isalpha(): types.add(K[i-1])
        # typedef names: any `typedef ... NAME ;`
        for x in re.finditer(r'\btypedef\b[^;{}]*?(?:\{[^}]*\})?[^;{}]*?\b(\w+)\s*(?:\[[^\]]*\])*;',t): types.add(x.group(1))
        S['tokens']+=len(K); S['in bodies']+=sum(1 for x in dep if x>0)
        isop=lambda k: not(k[0].isalnum() or k[0] in '_$"\')]}')
        gone=set()
        for r in range(4):
            for i,k in enumerate(K):
                if k!='(' or dep[i]==0 or m[i]<0 or i in gone: continue
                e=m[i]; p=i-1
                while p>=0 and p in gone: p-=1
                q=e+1
                while q<len(K) and q in gone: q+=1
                f=i+1
                while f in gone: f+=1
                l=e-1
                while l in gone: l-=1
                P=K[p]; Q=K[q] if q<len(K) else ';'
                if P in KW and P!='return' and P!='case': continue
                if P[0].isalnum() and P not in('return','case') or P[0] in '_$)]"': continue
                if K[f] in '{)' or K[f] in KW or K[f] in types and f==l: continue
                if f==l:
                    if Q[0].isalnum() or Q[0] in '_"(' : continue
                    if K[f][0].isdigit() or K[f] not in types: gone|={i,e}; S['one token']+=1
                elif P in('(',',','=','[','return','{',';','?','+=','-=','|=','&=','&&=') and Q in (')',',',';',']','}'):
                    dd=0; comma=False
                    for z in range(f,l+1):
                        if K[z] in '([{' and len(K[z])==1: dd+=1
                        elif K[z] in ')]}' and len(K[z])==1: dd-=1
                        elif K[z]==',' and dd==0: comma=True; break
                    if not comma and not(P==';'): gone|={i,e}; S['whole operand']+=1
    print(c,'tokens %d, in braces %d, pairs around one token %d, around a whole operand %d: %.1f%% of the tokens in braces'%(S['tokens'],S['in bodies'],S['one token'],S['whole operand'],200*(S['one token']+S['whole operand'])/max(1,S['in bodies'])))
