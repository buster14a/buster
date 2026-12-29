#!/usr/bin/env python3
# kb.py ROW RUNS OUT < perf-script (-F comm,event,ip,sym): samples of one CPU by what the kernel was asked for (outermost call), by kernel leaf, and by user function
import sys,collections,re
row,runs,out=sys.argv[1],int(sys.argv[2]),open(sys.argv[3],'w')
K=collections.Counter(); L=collections.Counter(); U=collections.Counter(); LB=collections.defaultdict(collections.Counter); tot=0; idle=0
def bucket(ch,comm):
    s=set(ch)
    if any('execve' in x or x in ('load_elf_binary','begin_new_exec','bprm_execve') for x in ch): return 'exec'
    if any(x in s for x in ('exit_mmap','exit_mm','mmput','__mmput')): return 'exit: address space'
    if any(x in s for x in ('exit_files','put_files_struct','close_files','task_work_run')) and any(x.startswith('do_exit') or x=='do_group_exit' for x in ch): return 'exit: files'
    if any(x in s for x in ('do_exit','do_group_exit','__x64_sys_exit_group','x64_sys_exit_group')): return 'exit: rest'
    if any(x in s for x in ('exc_page_fault','asm_exc_page_fault','do_user_addr_fault')):
        if any('huge_pmd' in x or 'thp' in x or 'huge_page' in x for x in ch): return 'fault: 2 MiB'
        if any(x in s for x in ('do_fault_around','filemap_map_pages','do_read_fault','next_uptodate_folio','set_pte_range')): return 'fault: file pages'
        if any(x in s for x in ('do_anonymous_page','alloc_anon_folio','vma_alloc_anon_folio_noprof')): return 'fault: 4 KiB'
        if any(x in s for x in ('wp_page_copy','do_wp_page','do_cow_fault')): return 'fault: copy'
        return 'fault: entry, other'
    for x in ch:
        m=re.match(r'(?:__(?:x64|se|do)_sys_|ksys_)(\w+)',x)
        if m: return 'sys_'+m.group(1)
    if any(x in s for x in ('vfork','kernel_clone','copy_process')): return 'fork'
    if any('entry_SYSCALL' in x or x=='do_syscall_64' or x.startswith('syscall_') for x in ch): return 'syscall entry'
    if any('irq' in x or 'apic' in x or 'softirq' in x or 'rcu' in x for x in ch): return 'interrupts, rcu'
    return 'other'
comm=None; ch=[]; ev=''
def flush():
    global tot,idle
    if comm is None or not ch: return
    if comm.startswith('swapper'): idle+=1; return
    tot+=1; ip,sy=ch[0]
    names=[x[1].split('+')[0] for x in ch]
    if ip>=1<<63:
        kn=[x[1].split('+')[0] for x in ch if x[0]>=1<<63]; b=bucket(kn,comm)
        if comm.startswith(('cold','perf')): b='launcher: '+b
        K[b]+=1; L[names[0]]+=1; LB[b][names[0]]+=1
    else: U[(comm[:10],names[0])]+=1
for l in sys.stdin:
    if not l.strip():
        flush(); comm=None; ch=[]; continue
    if l[0] not in ' \t': comm=l.split()[0]; ch=[]; continue
    p=l.split(None,1)
    try: ch.append((int(p[0],16),p[1].strip() if len(p)>1 else '?'))
    except ValueError: pass
flush()
out.write(f'# {row}: {tot} samples of {runs} runs, idle {idle}\n'); k=sum(K.values())
out.write(f'user {100*(tot-k)/max(1,tot):.2f}% kernel {100*k/max(1,tot):.2f}%\n')
for n,c in K.most_common(40): out.write(f'K {100*c/tot:6.2f}% {n:28s} '+' '.join(f'{a}:{100*b/tot:.2f}' for a,b in LB[n].most_common(6))+'\n')
for n,c in L.most_common(40): out.write(f'L {100*c/tot:6.2f}% {n}\n')
for (a,n),c in U.most_common(120): out.write(f'U {100*c/tot:6.2f}% {n}'+('' if a.startswith(('B','A','buster')) else f' [{a}]')+'\n')
