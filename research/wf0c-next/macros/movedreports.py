# molog.py DIR: the different reports in ASan's logs, by who accesses and what moved the table
import sys,re,glob,collections
K=collections.Counter(); ex={}
fr=lambda t:re.findall(r'#\d+ 0x[0-9a-f]+ in (\S+) \S*?/([^/\s]+:\d+)',t)
fs=glob.glob(sys.argv[1]+'/*')
for f in fs:
    t=open(f,errors='replace').read()
    for r in t.split('ERROR: AddressSanitizer: ')[1:]:
        m=re.search(r'(READ|WRITE) of size \d+',r); acc=fr(r.split('freed by')[0])[:3]; fre=[x for x in fr(r.split('freed by')[1].split('previously')[0]) if not re.match('wf_grow|free|__inter|wf_libc',x[0])][:7] if 'freed by' in r else []
        k=(r.split(' ')[0],m.group(0) if m else '',' < '.join('%s %s'%x for x in acc),' < '.join(x[0] for x in fre)); K[k]+=1; ex.setdefault(k,f)
print(len(fs),'logs')
for k,n in sorted(K.items(),key=lambda x:x[0][2]): print(n,*k,'|',ex[k].split('/')[-1])
