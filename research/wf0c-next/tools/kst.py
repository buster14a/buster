#!/usr/bin/env python3
# kst.py DIR ROW [N]: kernel cycles of a compile by entry (system call or fault, with what a fault does) and by leaf function, from kern.sh's stacks
import sys,os,collections,subprocess
W=os.environ['WF_SCRATCH']; d,row=sys.argv[1:3]; n=int(sys.argv[3]) if len(sys.argv)>3 else 30; r=row.replace(':','_')
runs=2*sum(1 for _ in open(f'{W}/bp/prof/{d}/{r}.runs')); P=100003
E=collections.Counter(); L=collections.defaultdict(collections.Counter); T=0; st=[]
def flush(st):
    global T
    if not st: return
    T+=1; f=[x for x in st]; e='other'
    for x in f:
        if x.startswith('__x64_sys_') or x.startswith('__do_sys_'): e=x.replace('__x64_sys_','').replace('__do_sys_','')
    j=' '.join(f)
    if 'exc_page_fault' in j or 'asm_exc_page_fault' in j: e='fault: '+('huge page' if 'do_huge_pmd_anonymous_page' in j else 'image' if 'filemap_map_pages' in j or 'do_fault' in j else 'anonymous' if 'do_anonymous_page' in j else 'other')+(' in '+e if e!='other' else '')
    elif 'do_exit' in j and e in('exit_group','other'): e='exit: '+('memory' if 'exit_mmap' in j or 'mmput' in j else 'files' if 'exit_files' in j or 'put_files' in j or 'filp_close' in j or 'task_work' in j else 'rest')
    elif e=='other': e='other: '+(f[-2] if len(f)>1 else f[0])
    E[e]+=1; L[e][f[0]]+=1
for l in subprocess.run(['zstd','-dqc',f'{W}/bp/prof/{d}/{r}.st.zst'],capture_output=True,text=True).stdout.split('\n'):
    if not l.strip():
        flush(st); st=[]; continue
    p=l.split()
    if l[0]=='\t' and len(p)>=2: st.append(p[1])
flush(st); k=P/runs/1e6
print('%s: %.2fM kernel cycles a compile (%d runs)'%(row,T*k,runs))
for e,c in E.most_common(n): print('  %7.3fM %5.1f%%  %-34s %s'%(c*k,100*c/T,e,', '.join('%s %.0f%%'%(x,100*v/c) for x,v in L[e].most_common(6))))
