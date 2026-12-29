#!/usr/bin/env python3
# Writes one NUL-separated argument list per corpus (without argv[0]) and its working directory.
# The definitions repeat src/buster/tools/dev/corpora.h of the pinned revision.
import os,sys,subprocess
S,out,rad_headers=sys.argv[1],sys.argv[2],sys.argv[3:]
corpus,lua,ctest,rad=S+'/corpus',S+'/lua/src',S+'/c-testsuite/tests/single-exec',S+'/raddebugger'
def cfiles(d,exc=None): return [d+'/'+f for f in sorted(os.listdir(d)) if f.endswith('.c') and f!=exc and os.path.isfile(d+'/'+f)] if os.path.isdir(d) else []
RAD=['-c','-w','-O0','-mcx16','-DBUILD_DEBUG=1','-D_GNU_SOURCE','-D_USE_MATH_DEFINES','-Dstrdup=_strdup','-Dgnu_printf=printf','-DLNX_WM_ICON=1','-DBUILD_GIT_HASH="5b0d5f6"','-DBUILD_GIT_HASH_FULL=5b0d5f67a46af5fffa52322e95a116dabf393103','-nostdinc','-I../src','-I../local']+rad_headers
def musl():
    src=corpus+'/libc/musl/src'; parts=[src+'/'+d for d in sorted(os.listdir(src)) if os.path.isdir(src+'/'+d) and not os.path.islink(src+'/'+d)]
    units,names=[],set()
    # x86_64 sources stand in for the generic ones of the same name: they are listed second and skipped if a name is taken,
    # exactly as wf_corpora_units does (parts first, then PART/x86_64).
    for d in parts+[p+'/x86_64' for p in parts]:
        for f in cfiles(d):
            n=os.path.basename(f)
            if n in names: continue
            names.add(n); units.append(f)
    return units
K={'sqlite3':(['-w','-c','-DSQLITE_THREADSAFE=0','-DSQLITE_OMIT_LOAD_EXTENSION','-I'+corpus+'/sqlite'],[corpus+'/sqlite/sqlite3.c'],None),
'shell':(['-w','-c','-I'+corpus+'/sqlite'],[corpus+'/sqlite/shell.c'],None),
'lua33':(['-w','-std=gnu99','-DLUA_COMPAT_5_3','-DLUA_USE_LINUX','-c'],cfiles(lua,'luac.c'),None),
'musl1336':(['-w','-std=c99','-nostdinc','-ffreestanding','-D_XOPEN_SOURCE=700']+['-I'+corpus+x for x in ('/libc/musl/arch/x86_64','/libc/musl/arch/generic','/musl-generated/obj/src/internal','/libc/musl/src/include','/libc/musl/src/internal','/musl-generated/obj/include','/libc/musl/include')]+['-c'],musl(),None),
'ctest220':(['-w','-c'],cfiles(ctest),None),
'raddbg':(RAD,['../src/raddbg/raddbg_main.c'],rad+'/build'),
'radbin':(RAD,['../src/radbin/radbin_main.c'],rad+'/build'),
'lnk':(RAD,['../src/linker/lnk.c'],rad+'/build')}
os.makedirs(out,exist_ok=True)
for k,(fl,un,cwd) in K.items():
    open(f'{out}/{k}.flags','wb').write(b''.join(a.encode()+b'\0' for a in fl))
    open(f'{out}/{k}.units','wb').write(b''.join(a.encode()+b'\0' for a in un))
    open(f'{out}/{k}.cwd','w').write(cwd or '')
    print(k,len(un),'units')
