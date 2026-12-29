#!/usr/bin/env python3
# reorder2.py ORDERFILE FOUND: writes FOUND's functions first into ORDERFILE, in that order, behind wf_text_pad; the rest stays as it was
import sys
o=open(sys.argv[1]).read().split('\n'); f=open(sys.argv[2]).read().split(); s=set(f); keep=[x for x in o if x and x not in s]; assert keep[0]=='wf_text_pad'
open(sys.argv[1],'w').write('\n'.join([keep[0]]+[x for x in f if x!='wf_text_pad']+keep[1:])+'\n'); print(len(f),'placed,',len(keep),'kept')
