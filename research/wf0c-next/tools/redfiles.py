#!/usr/bin/env python3
# redfiles.py BAD GOOD DIR FLAGS -- UNITS: removes lines from all files of DIR while BAD still says "unterminated" for the batch and GOOD takes it
import subprocess,sys,os,glob
W='/root/w'; bad,good,d=sys.argv[1:4]; i=sys.argv.index('--'); fl=sys.argv[4:i]; un=sys.argv[i+1:]
def run(b): return subprocess.run([W+'/bin/'+b+'/buster-cc']+fl+['-c']+un,cwd=d,capture_output=True)
def ok():
    r=run(bad)
    return r.returncode and b'unterminated' in r.stderr and run(good).returncode==0
assert ok(),run(bad).stderr[-300:]
fs=[p for p in sorted(glob.glob(d+'/**/*.[ch]',recursive=True))]
ch=True
while ch:
    ch=False
    for p in fs:
        L=open(p,encoding='latin1').read().split('\n'); n=max(1,len(L)//2)
        while True:
            i=0
            while i<len(L):
                M=L[:i]+L[i+n:]; open(p,'w',encoding='latin1').write('\n'.join(M))
                if ok(): L=M; ch=True
                else: i+=n
            open(p,'w',encoding='latin1').write('\n'.join(L))
            if n==1: break
            n//=2
print('done')
