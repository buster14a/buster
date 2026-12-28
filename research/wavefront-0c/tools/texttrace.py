import sys,re,collections
seen=collections.defaultdict(set); n=collections.Counter(); t=collections.Counter(); rept=collections.Counter(); u=''
for l in open(sys.argv[1],errors='replace'):
    if l.startswith('unit: '): u=l[6:].strip()
    m=re.match(r'lex: d([1-9]\d*) (\S+) from (\d+) toks (\d+) rec (\d)',l)
    if m:
        k=(m.group(2)); pos=int(m.group(3)); n[k]+=1; t[k]+=int(m.group(4))
        if (k,pos) in seen: rept[k]+=int(m.group(4))
        seen[(k,pos)].add(u); seen[k].add(u)
print('chunks',sum(n.values()),'tokens',sum(t.values()),'of these read before',sum(rept.values()))
for k,c in sorted(n.items(),key=lambda x:-x[1])[:int(sys.argv[2])]: print('%5d chunks %6d tokens, %5d again, %2d units  %s'%(c,t[k],rept[k],len(seen[k]),k))
