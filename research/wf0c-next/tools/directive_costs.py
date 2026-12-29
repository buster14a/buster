import subprocess,sys,os
W='/root/w'; B=sys.argv[1]; n=100
def cnt(t,name):
    open('/dev/shm/uq/m/%s.c'%name,'w').write(t); o='/dev/shm/uq/m/%s.pmu'%name
    if os.path.exists(o): os.remove(o)
    r=subprocess.run([W+'/sde/kit/pinkit/pin','-t',W+'/pmu/obj-intel64/pmu.so','-model','1','-o',o,'--',f'{W}/bin/{B}/buster-cc','-c',name+'.c','-o',name+'.o'],capture_output=True,cwd='/dev/shm/uq/m')
    if r.returncode: print(name,r.stderr[:200])
    a=b=0
    for l in open(o):
        p=l.split(); a+=int(p[1])*int(p[4]); b+=int(p[5])
    return a,b
pre='#include "e.h"\n'; open('/dev/shm/uq/m/e.h','w').write('#ifndef E_H\n#define E_H 1\nint e;\n#endif\n')
base=cnt(pre+'int x;\n','base')
long10='#if '+' && '.join(('!defined(__need_name_%d)'%i)+(' \\\n    ' if i%2 else '') for i in range(9))+' && !defined(__need_last)\n#endif\n'
L={'ifdef no':'#ifdef __USE_GNU_NOT\nint y;\n#endif\n','ifdef yes':'#ifdef __STDC__\n#endif\n','if defined 1':'#if defined(__STDC__)\n#endif\n','if defined 2':'#if defined(__STDC__) && !defined(__need_a)\n#endif\n','if 10 defined':long10,
 'if 10 on one line':'#if '+' && '.join('!defined(n%d)'%i for i in range(5))+'\n#endif\n','mvs':'#if defined(__MVS__) && __has_include_next(<stddef.h>)\n#endif\n','size_t':'#if !defined(_SIZE_T) ||                                                       \\\n    (__has_feature(modules) && !__building_module(_Builtin_stddef))\n#endif\n',
 'include guarded':'#include "e.h"\n','std >=':'#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L\n#endif\n','word':'#if __WORDSIZE == 64\n#endif\n','undef':'#undef A_NAME\n','endif pair':'#if 1\n#endif\n','else':'#if 1\n#else\nint x;\n#endif\n','gnuc':'#if __GNUC_PREREQ (4, 3)\n#endif\n','hasattr':'#if __glibc_has_attribute (__cold__)\n#endif\n','comment line':'/* a comment here */\n#if 1\n#endif\n'}
D='#define __WORDSIZE 64\n#define __GNUC_PREREQ(maj, min) \\\n	((__GNUC__ << 16) + __GNUC_MINOR__ >= ((maj) << 16) + (min))\n# define __glibc_has_attribute(attr) __has_attribute (attr)\n'
base=cnt(pre+D+'int x;\n','base')
for k,t in L.items():
    a,b=cnt(pre+D+t*n+'int x;\n','t'); print('%-18s %6.0f instructions, %.2f mispredictions'%(k,(a-base[0])/n,(b-base[1])/n))
