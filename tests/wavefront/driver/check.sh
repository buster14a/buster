#!/usr/bin/env sh
# usage: tests/wavefront/driver/check.sh BUSTER_WF BUSTER_WF_CC [CLANG]
# The drivers' command line (#5301, #5324), against clang where it decides:
#  1. each rejected option, separate and joined, with and without -o, exits non-zero, names the option and writes no
#     object; an option's operand is never compiled as an input; the removed --hdr-cache and --no-hdr-cache likewise,
#     by buster-wf-opt (beside BUSTER_WF_CC) too;
#  2. each ignored option leaves the object byte-identical; -pthread, -std= and -ffreestanding give clang's values;
#  3. include search: -iquote, -I, -isystem, the system directories, -idirafter, joined and separate, and -oFILE;
#  4. depfiles: -MD and -MMD list clang's files (after realpath) for single units and for a batch whose later units
#     restore the preamble pool, with __has_include hits, guard-skipped headers and system-included headers; -MT and -MQ with ' ', '$' and '#' give clang's bytes; -MP; a failed compile leaves
#     no depfile;
#  5. where ninja is installed, editing a transitive header rebuilds exactly the objects that include it;
#  6. objects are the same with and without a depfile;
#  7. on tmpfs, rewriting a large object in place with one of the same size advances its mtime (#5399);
#  8. VFS/I/O invariants (symlinked include directories, fresh vs overwrite, boundary sizes, #include_next);
#  9. batch manifests (#5307): length-delimited binary and GNU Make text forms, explicit destinations, per-unit
#     depfiles and preamble hits, alias/duplicate rejection, bounds, failure status/report framing and a GNU Make
#     $(file >>manifest) clean/header-edit/no-op replay;
# 10. --host-tier (#5672): zen5 changes nothing, v3 and unknown names exit 1 with one line and no object.
set -eu
wf="$1"; cc="$2"; clang="${3:-clang}"
script_dir="$(cd "$(dirname "$0")" && pwd)"
# The script works in a temporary directory: name the drivers from anywhere.
wf="$(cd "$(dirname "$wf")" && pwd)/$(basename "$wf")"
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
big=
trap 'rm -rf "$out" ${big:+"$big"}' EXIT
cd "$out"
bad=0
fail() { echo "FAIL: $*"; bad=$((bad + 1)); }

# Fixtures. Each header defines `which`, so the header chosen shows in the linked program's output.
mkdir -p A B Q d1 inc sys run
echo 'int which = 1;' > A/x.h
echo 'int which = 2;' > B/x.h
printf '#define QUOTE_SERVED_ANGLED 1\n' > Q/time.h
printf 'int which = 3;\n' > Q/q.h
printf 'int which = 4;\n' > d1/after.h
printf '#include <x.h>\nint get(void) { return which; }\n' > order.c
printf '#include <time.h>\n#include "q.h"\n#ifdef QUOTE_SERVED_ANGLED\nint get(void) { return -1; }\n#else\nint get(void) { return which + (int)sizeof(time_t); }\n#endif\n' > quote.c
printf '#include <after.h>\nint get(void) { return which; }\n' > after.c
printf 'int get(void) { return 5; }\n' > t.c
printf '#define M 1\n' > m.h
printf '#include <stdio.h>\nint get(void);\nint main(void) { printf("%%d\\n", get()); return 0; }\n' > main.c
"$clang" -c main.c -o main.o
# Prints get()'s value from the unit compiled by $1 with the remaining arguments ("-" when the compile fails).
value()
{
    compiler="$1"
    shift
    rm -f run/v.o
    if "$compiler" -c "$@" -o run/v.o 2> /dev/null && "$clang" main.o run/v.o -o run/v; then ./run/v; else echo "-"; fi
}

# Sections 1 to 3 read only the fixtures above and write only their own files, so they run in a copy of them beside
# sections 4 to 8 (#5466: about 7 s of the script's 16 in a 4-CPU container); their messages and count join at the end.
mkdir s13
cp -R A B Q d1 inc sys order.c quote.c after.c t.c m.h main.c main.o s13/
mkdir s13/run
(
cd s13
bad=0
# 1. Rejected options. Operands are files that exist, so taking one for an input would compile it.
for spec in -E -S -M -MM -MG -m32 -mx32 -mno-red-zone -funsigned-char -fno-signed-char -fshort-enums -fshort-wchar \
            -fpack-struct -fpack-struct=4 -fPIC -fpic -fcommon -ffast-math -Ofast -ansi -std=c89 -std=gnu89 -std=c2x \
            -std=c23 -Wp,-MD,x.d -Wa,--noexecstack -I- -x:c++ -xc++ \
            -imacros:m.h -imacrosm.h -isysroot:A -isysrootA --sysroot:A --sysroot=A -iprefix:A -iprefixA \
            -iwithprefix:A -iwithprefixA -iwithprefixbefore:A -isystem-after:A -include-pch:m.h -Xclang:m.h \
            -Xpreprocessor:m.h -Xassembler:m.h -Xlinker:m.h -MJ:m.h -MJm.h -target:m.h --target=x86_64 --param:m.h \
            --param=max=1 -L:A -lm -; do
    opt=$(printf '%s' "$spec" | cut -d: -f1)
    operand=$(printf '%s' "$spec" | cut -s -d: -f2)
    for drv in "$cc" "$wf"; do
        for with_o in yes no; do
            rm -rf rej && mkdir rej rej/A && cp t.c m.h rej/
            set -- "$opt"
            if [ -n "$operand" ]; then set -- "$@" "$operand"; fi
            if [ "$with_o" = yes ]; then set -- "$@" -o o.o; fi
            if (cd rej && "$drv" -c "$@" t.c) > err.txt 2>&1; then
                fail "$(basename "$drv") accepted $* (with -o: $with_o)"
            elif ! grep -qF -- "'$opt'" err.txt; then
                fail "$(basename "$drv") rejected $* without naming it: $(head -1 err.txt)"
            elif [ -n "$(cd rej && ls ./*.o 2> /dev/null)" ]; then
                fail "$(basename "$drv") wrote an object for rejected $*: $(cd rej && ls ./*.o)"
            fi
        done
    done
done
# The removed header cache on disk (#5825) is an unknown option to all three drivers.
for drv in "$cc" "$wf" "$(dirname "$cc")/buster-wf-opt"; do
    for opt in "--hdr-cache hc" --no-hdr-cache; do
        rm -rf rej && mkdir rej && cp t.c rej/
        if (cd rej && "$drv" $opt -c t.c -o o.o) > err.txt 2>&1; then
            fail "$(basename "$drv") accepted $opt"
        elif ! grep -qF -- "unsupported option '${opt%% *}'" err.txt; then
            fail "$(basename "$drv") rejected $opt without naming it: $(head -1 err.txt)"
        elif [ -e rej/o.o ] || [ -e rej/hc ]; then
            fail "$(basename "$drv") wrote a file for rejected $opt"
        fi
    done
done
for drv in "$cc" "$wf"; do
    if "$drv" -c t.c -o 2> /dev/null; then fail "$(basename "$drv") accepted -o without its operand"; fi
done
for opt in -I -D -U -include -iquote -isystem -idirafter -MF -MT -MQ -x; do
    for drv in "$cc" "$wf"; do
        if "$drv" -c t.c "$opt" > err.txt 2>&1; then
            fail "$(basename "$drv") accepted $opt without its operand"
        elif ! grep -qF -- "'$opt'" err.txt; then
            fail "$(basename "$drv") missing operand for $opt did not name it: $(head -1 err.txt)"
        fi
    done
done

# 2. Ignored options: the object is byte-identical. Values: clang's.
"$cc" -c t.c -o base.o
for opt in -O -O0 -O1 -O2 -O3 -Os -Oz -Og -g -g0 -g3 -ggdb -gdwarf-5 -Wall -Wextra -Werror -Wno-unused -Wl,--as-needed -w \
           -pedantic -pipe -march=znver5 -mtune=generic -m64 -mcx16 -std=c17 -std=gnu17 -std=gnu18 -fno-strict-aliasing -fwrapv \
           -fno-omit-frame-pointer -fno-common -fsigned-char -fno-stack-protector -fPIE -fpie -fno-pic -fno-PIE \
           -fno-builtin -fno-builtin-memcpy -fno-asynchronous-unwind-tables -fdiagnostics-color=always \
           -fvisibility=default -x:c -xc; do
    set -- $(printf '%s' "$opt" | tr ':' ' ')
    "$cc" -c "$@" t.c -o ign.o || fail "buster-wf-cc rejected ignored $opt"
    cmp -s base.o ign.o || fail "ignored $opt changed the object"
done
cat > macros.c << 'EOF'
#ifndef _REENTRANT
#define _REENTRANT 0
#endif
#ifndef __STRICT_ANSI__
#define __STRICT_ANSI__ 0
#endif
int get(void) { return (int)(__STDC_VERSION__ % 100000) * 1000 + __STDC_HOSTED__ * 100 + _REENTRANT * 10 + __STRICT_ANSI__; }
EOF
for opts in "" -pthread "-pthread -U_REENTRANT" -std=c99 -std=gnu99 -std=c11 -std=gnu11 -std=iso9899:2011 -std=c17 \
             -std=gnu17 "-std=c99 -std=gnu17" -ffreestanding "-ffreestanding -fhosted" "-U_REENTRANT -D_REENTRANT=7" \
             "-D_REENTRANT=7 -U_REENTRANT" "-D_REENTRANT=7 -U_REENTRANT -D_REENTRANT=8" "-U_REENTRANT -pthread"; do
    for drv in "$cc" "$wf"; do
        got=$(value "$drv" $opts macros.c)
        want=$(value "$clang" $opts macros.c)
        [ "$got" = "$want" ] || fail "$(basename "$drv") $opts: value $got, clang's $want"
    done
done

# 3. Include search order, against clang.
for opts in "-isystem A -I B order.c" "-isystemA -IB order.c" "-I A -isystem B order.c" "-iquote A -I B order.c" \
            "-iquote Q -I Q quote.c" "-iquote Q quote.c" "-iquoteQ quote.c" "-idirafter d1 after.c" "-idirafterd1 after.c" \
            "-idirafter A -I B order.c" "-isystem A -idirafter B order.c" "-include Q/q.h t.c"; do
    for drv in "$cc" "$wf"; do
        got=$(value "$drv" $opts)
        want=$(value "$clang" $opts)
        [ "$got" = "$want" ] || fail "$(basename "$drv") $opts: value $got, clang's $want"
    done
done
rm -f order_joined.o && "$cc" -c order.c -IB -oorder_joined.o && [ -e order_joined.o ] || fail "-oFILE did not write FILE"
echo "$bad" > ../s13.bad
) > s13.log 2>&1 &
s13=$!

# 4. Depfiles.
printf '#ifndef COMMON_H\n#define COMMON_H\n#include "trans.h"\nint common(void);\n#endif\n' > inc/common.h
printf '#ifndef TRANS_H\n#define TRANS_H\n#define TRANS 3\n#endif\n' > inc/trans.h
printf '#ifndef SYS_H\n#define SYS_H\n#include "sys_rel.h"\n#endif\n' > sys/sys.h
printf '#define SYS_REL 1\n' > sys/sys_rel.h
printf '#define PRE 1\n' > pre.h
for i in 1 2 3 4; do
    printf '#include <stdio.h>\n#include <stdlib.h>\n#include "common.h"\n#include "common.h"\nint u%d(void) { return TRANS; }\n' "$i" > "u$i.c"
done
printf '#include <stdio.h>\n#include <stdlib.h>\n#include "common.h"\n#include <sys.h>\nint u5(void) { return SYS_REL; }\n' > u5.c
printf '#include <stdio.h>\nint u6(void) { return 6; }\n' > u6.c
# A depfile's files, one per line, through realpath: clang names its resource directory through a symbolic link.
# Clang's builtin headers (stddef.h, stdarg.h, ...) are compared by name: the engine takes them from the system's
# /usr/lib/clang/N/include, and the oracle clang from its own resource directory, which differs where the oracle is
# a staged toolchain (the 9700X's).
files() { tr -d '\\\n' < "$1" | tr ' ' '\n' | grep -v -e '^$' -e ':$' | while read -r f; do realpath -m "$f"; done | sed 's#^.*/lib/clang/[0-9][0-9]*/include/#<clang builtin>/#' | sort -u; }
units="u1.c u2.c u3.c u4.c u5.c u6.c"
for mode in -MD -MMD; do
    mkdir -p "clang$mode"
    for u in $units; do
        "$clang" -c "$mode" -Iinc -isystem sys -include pre.h "$u" -o "clang$mode/${u%.c}.o"
    done
    for drv in "$cc" "$wf"; do
        name=$(basename "$drv")
        rm -rf single batch && mkdir single batch
        for u in $units; do
            "$drv" -c "$mode" -Iinc -isystem sys -include pre.h "$u" -o "single/${u%.c}.o"
        done
        (cd batch && "$drv" -c "$mode" -I../inc -isystem ../sys --preamble-stats $(for u in $units; do printf '../%s ' "$u"; done) 2> stats.txt)
        grep -q 'restored=[1-9]' batch/stats.txt || fail "$name $mode: the batch restored no preamble: $(cat batch/stats.txt)"
        for u in $units; do
            d=${u%.c}.d
            files "clang$mode/$d" > want.txt
            files "single/$d" > got.txt
            cmp -s want.txt got.txt || { fail "$name $mode $u: files differ from clang's"; diff want.txt got.txt || true; }
            "$clang" -c "$mode" -Iinc -isystem sys "$u" -o "clang$mode/batch.o"
            files "clang$mode/batch.d" > want.txt
            (cd batch && files "$d") > got.txt
            cmp -s want.txt got.txt || { fail "$name $mode $u in a batch: files differ from clang's"; diff want.txt got.txt || true; }
        done
    done
done
mkdir 'sp ace$#d'
cp inc/*.h 'sp ace$#d/'
printf '#include "common.h"\nint z(void) { return TRANS; }\n' > 'sp ace$#d/z c.c'
for targets in "-MT:ob j\$x#y.o:-MT:second" "-MQ:ob j\$x#y.o:-MQ:second" "-MQ:ob j\$x#y.o:-MT:t\$2" "-MTjoined" ""; do
    for extra in "" -MP; do
        IFS=:
        set -- $targets
        unset IFS
        for drv in "$cc" "$wf" "$clang"; do
            rm -f quoted.d
            "$drv" -c -MD -MF quoted.d $extra "$@" 'sp ace$#d/z c.c' -o 'o $#.o'
            mv quoted.d "quoted-$(basename "$drv").d"
        done
        cmp -s "quoted-$(basename "$clang").d" "quoted-$(basename "$cc").d" || fail "buster-wf-cc $extra $*: the depfile differs from clang's"
        cmp -s "quoted-$(basename "$clang").d" "quoted-$(basename "$wf").d" || fail "buster-wf $extra $*: the depfile differs from clang's"
    done
done
"$cc" -c -MD -MFjoined.d -Iinc u1.c -o joined.o && [ -s joined.d ] || fail "-MFFILE did not write FILE"
"$cc" -c -MD -Iinc u1.c -o 'dir.o' && [ -s dir.d ] || fail "-MD did not write the object's .d"
printf '#include "common.h"\n#error stop\n' > failing.c
for drv in "$cc" "$wf"; do
    echo stale > failing.d
    if "$drv" -c -MD -Iinc failing.c -o failing.o 2> /dev/null; then fail "$(basename "$drv") compiled failing.c"; fi
    [ ! -e failing.d ] || fail "$(basename "$drv") left a depfile after a failed compile"
    [ -z "$(ls ./*.wftmp* 2> /dev/null)" ] || fail "$(basename "$drv") left a temporary depfile"
done
if "$cc" -c -MD -MF x.d u1.c u2.c 2> /dev/null; then fail "-MF with two inputs was accepted"; fi
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    echo stale > keep.d
    echo old > failed.o
    if "$drv" -c -MD -MF keep.d failing.c -o failed.o 2> /dev/null; then fail "$name compiled failing.c with -MF"; fi
    [ ! -e keep.d ] || fail "$name left a stale -MF depfile after a failed compile"
    [ ! -e failed.o ] || fail "$name left a stale object after a failed compile"
    echo old > missing.o
    echo stale > missing.d
    if "$drv" -c -MD missing.c -o missing.o 2> /dev/null; then fail "$name compiled missing.c"; fi
    [ ! -e missing.d ] || fail "$name left a stale depfile for a missing source"
    [ ! -e missing.o ] || fail "$name left a stale object for a missing source"
    echo old > unwritable.o
    if "$drv" -c -MD -MF . t.c -o unwritable.o 2> /dev/null; then fail "$name accepted directory -MF ."; fi
    [ ! -e unwritable.o ] || fail "$name left an object after an unwritable depfile destination"
    mkdir -p dot
    rm -f dot/.d
    "$drv" -c -MD t.c -o dot/.hidden || fail "$name failed with -o dot/.hidden"
    [ -s dot/.d ] || fail "$name -o dot/.hidden did not write dot/.d"
    rm -rf dot
done

# 4b. Files a depfile lists that the unit never enters, and -MMD's system headers, against clang (#5301):
#  - a header __has_include finds, even in an #if operand that is already false, and through a macro;
#  - a user-directory header entered from a system header, which -MMD leaves out as clang does;
#  - a guarded header skipped through the batch's VFS because a header before it defined its guard (d1.c includes
#    g.h twice, which records its guard in the VFS);
#  - a header replayed in a batch whose segment after an include point does not hold (#5368): d3.c records n.h with
#    s.h guard-skipped under WANT_S, and d4.c, without WANT_S, lists neither s.h nor what n.h skipped there.
#  - probes in a dead operand reached through a macro that names another (HI2), through an object-like name for
#    __has_include (HI3), and through a header's macro call that d5.c defines as 0 and d6.c as __has_include, so a
#    recording of r.h in d5.c must not stand for d6.c's (#5368);
#  - a user header (u.h, with u2.h) recorded while a system header includes it (d7.c) and replayed from a user file
#    (d8.c), both in one unit (d9.c), and recorded from a user file and replayed from a system header (d10.c): -MMD
#    lists it exactly when clang does (#5368).
mkdir -p dx/inc dx/sys
printf '#define PROBE 1\n' > dx/inc/probe.h
printf '#define PROBE2 1\n' > dx/inc/probe2.h
printf '#define PROBE3 1\n' > dx/inc/probe3.h
printf '#define PROBE4 1\n' > dx/inc/probe4.h
printf '#define PROBE5 1\n' > dx/inc/probe5.h
printf '#define PROBE6 1\n' > dx/inc/probe6.h
printf '#ifndef R_H\n#define R_H\n#if defined(NOT_DEFINED) && MAYBE(<probe6.h>)\n#endif\nint r;\n#endif\n' > dx/inc/r.h
printf '#define MAYBE(x) 0\n#include "r.h"\nint d5(void) { return 5; }\n' > dx/d5.c
printf '#ifndef U2_H\n#define U2_H\nint u2;\n#endif\n' > dx/inc/u2.h
printf '#ifndef U_H\n#define U_H\n#include "u2.h"\nint u;\n#endif\n' > dx/inc/u.h
printf '#ifndef SYSA_H\n#define SYSA_H\n#include <u.h>\n#endif\n' > dx/sys/sysa.h
printf '#include <sysa.h>\nint d7(void) { return 7; }\n' > dx/d7.c
printf '#include "u.h"\nint d8(void) { return 8; }\n' > dx/d8.c
printf '#include <sysa.h>\n#include "u.h"\nint d9(void) { return 9; }\n' > dx/d9.c
printf '#include <sysa.h>\nint d10(void) { return 10; }\n' > dx/d10.c
printf '#define MAYBE(x) __has_include(x)\n#include "r.h"\nint d6(void) { return 6; }\n' > dx/d6.c
printf '#define FROM_SYS 1\n' > dx/inc/user_from_sys.h
printf '#ifndef SYSX_H\n#define SYSX_H\n#include <user_from_sys.h>\n#endif\n' > dx/sys/sysx.h
printf '#ifndef G_H\n#define G_H\nint g;\n#endif\n' > dx/inc/g.h
printf '#define G_H 1\n' > dx/inc/def.h
printf '#define HAS_INC(x) __has_include(x)\n#if defined(NOT_DEFINED) && __has_include("probe.h")\n#endif\n#if defined(NOT_DEFINED) && HAS_INC(<probe3.h>)\n#endif\n#define HI2(x) HAS_INC(x)\n#define HI3 __has_include\n#if 1 || HI2(<probe4.h>)\n#endif\n#if 0 && HI3(<probe5.h>)\n#endif\n#if __has_include(<probe2.h>) && !__has_include("missing.h")\n#endif\n#include <sysx.h>\n#include "g.h"\n#include "g.h"\nint d1(void) { return FROM_SYS; }\n' > dx/d1.c
printf '#include "def.h"\n#include "g.h"\nint d2(void) { return 2; }\n' > dx/d2.c
printf '#ifndef F_H\n#define F_H\n#endif\n' > dx/inc/f.h
printf '#ifndef S_H\n#define S_H\n#include "f.h"\nint s;\n#endif\n' > dx/inc/s.h
printf '#ifndef N_H\n#define N_H\n#include "f.h"\nint n;\n#if defined(WANT_S)\n#include "s.h"\n#endif\n#endif\n' > dx/inc/n.h
printf '#define WANT_S 1\n#include "s.h"\n#include "n.h"\nint d3(void) { return 3; }\n' > dx/d3.c
printf '#include "n.h"\nint d4(void) { return 4; }\n' > dx/d4.c
for mode in -MD -MMD; do
    for drv in "$cc" "$wf"; do
        name=$(basename "$drv")
        rm -rf dx/one dx/batch dx/clang && mkdir dx/one dx/batch dx/clang
        for u in d1 d2 d3 d4 d5 d6 d7 d8 d9 d10; do
            "$clang" -c "$mode" -Idx/inc -isystem dx/sys "dx/$u.c" -o "dx/clang/$u.o"
            "$drv" -c "$mode" -Idx/inc -isystem dx/sys "dx/$u.c" -o "dx/one/$u.o"
            files "dx/clang/$u.d" > want.txt
            files "dx/one/$u.d" > got.txt
            cmp -s want.txt got.txt || { fail "$name $mode dx/$u.c: files differ from clang's"; diff want.txt got.txt || true; }
        done
        (cd dx/batch && "$drv" -c "$mode" -I../inc -isystem ../sys ../d1.c ../d2.c ../d3.c ../d4.c ../d5.c ../d6.c ../d7.c ../d8.c ../d9.c ../d10.c)
        for u in d1 d2 d3 d4 d5 d6 d7 d8 d9 d10; do
            files "dx/clang/$u.d" > want.txt
            (cd dx/batch && files "$u.d") > got.txt
            cmp -s want.txt got.txt || { fail "$name $mode dx/$u.c in a batch: files differ from clang's"; diff want.txt got.txt || true; }
        done
    done
done

# 5. Ninja: an edit of the transitive header rebuilds exactly the objects that include it.
if command -v ninja > /dev/null 2>&1; then
    mkdir nj && cd nj
    mkdir inc
    printf '#ifndef C_H\n#define C_H\n#include "t.h"\n#endif\n' > inc/c.h
    printf '#define T 1\n' > inc/t.h
    printf '#define O 1\n' > inc/o.h
    printf '#include "c.h"\nint a(void) { return T; }\n' > a.c
    printf '#include "c.h"\nint b(void) { return 2; }\n' > b.c
    printf '#include "o.h"\nint c(void) { return O; }\n' > c.c
    printf 'rule cc\n  command = %s -MD -MF $out.d -Iinc -c $in -o $out\n  depfile = $out.d\n  deps = gcc\nbuild a.o: cc a.c\nbuild b.o: cc b.c\nbuild c.o: cc c.c\n' "$cc" > build.ninja
    ninja > /dev/null
    sleep 1
    touch inc/t.h
    rebuilt=$(ninja -v | grep -o ' -o [a-z]\.o' | sort | tr -d ' \n')
    [ "$rebuilt" = "-oa.o-ob.o" ] || fail "ninja rebuilt [$rebuilt] after editing t.h, not a.o and b.o"
    cd ..
else
    echo "ninja is not installed: the incremental test is skipped"
fi

# 6. Objects with and without a depfile.
rm -rf plain dep && mkdir plain dep
for u in $units; do
    "$cc" -c -Iinc -isystem sys "$u" -o "plain/${u%.c}.o"
    "$cc" -c -MD -Iinc -isystem sys "$u" -o "dep/${u%.c}.o"
    cmp -s "plain/${u%.c}.o" "dep/${u%.c}.o" || fail "$u: the object changes with -MD"
done
(cd plain && "$cc" -c -I../inc -isystem ../sys $(for u in $units; do printf '../%s ' "$u"; done))
(cd dep && "$cc" -c -MD -I../inc -isystem ../sys $(for u in $units; do printf '../%s ' "$u"; done))
for u in $units; do cmp -s "plain/${u%.c}.o" "dep/${u%.c}.o" || fail "$u: the batch object changes with -MD"; done

# 7. A unit of 64 KiB or more rewrites an existing object on tmpfs through a shared mapping; with the size unchanged,
# only the mtime tells make, ninja and buster-ld --daemon that the object is new.
shm=/dev/shm
if [ "$(stat -f -c %T "$shm" 2> /dev/null)" = tmpfs ]; then
    big="$shm/wf_driver_mtime_$$"
    mkdir "$big"
    size=
    for drv in "$cc" "$wf"; do
        for k in 7 8; do
            awk -v k="$k" 'BEGIN { printf "int seed = %d;\n", k; for (i = 0; i < 6000; i += 1) printf "int f%d(int x) { return x * %d + seed; }\n", i, i + 1 }' > big.c
            if [ "$k" = 8 ]; then touch -d 2000-01-01 "$big/big.o"; fi
            "$drv" -c big.c -o "$big/big.o" || fail "$(basename "$drv") failed on the large unit"
            size="$size$(stat -c %s "$big/big.o") "
        done
        set -- $size
        if [ "$1" != "$2" ] || [ "$1" -lt 65536 ]; then
            fail "$(basename "$drv"): the large objects are $1 and $2 bytes, not one size of 64 KiB or more"
        elif [ "$(stat -c %Y "$big/big.o")" -lt 1000000000 ]; then
            fail "$(basename "$drv") rewrote a same-size object on tmpfs without advancing its mtime"
        fi
        printf 'extern int seed;\nint main(void) { return seed; }\n' > seed.c
        "$clang" seed.c "$big/big.o" -o seed && rc=0 && ./seed || rc=$?
        [ "$rc" = 8 ] || fail "$(basename "$drv"): the rewritten object holds seed $rc, not 8"
        size=
        rm -f "$big/big.o"
    done
    rm -rf "$big"
else
    echo "$shm is not tmpfs: the mtime test is skipped"
fi

# 8. VFS and I/O invariants (#5247):
#  - symlinked directory + `..` include resolves against physical target directory (never textual collapse), matching clang in single and batch modes with -MD/-MMD;
#  - fresh vs overwrite (including shrinking an existing larger .o) and batch fresh+overwrite in a subdirectory produce byte-identical objects;
#  - boundary TU sizes (0 B, exact 8,192 B, exact 65,536 B) compile identically across single and batch modes;
#  - #include_next across a batch matches clang values and -MD depfiles;
#  - large .rodata, .data and .tdata sections emitted through writev spans match the contiguous memory image (#5238).
mkdir -p sym/real/sub sym/fake
printf 'int which = 11;\n' > sym/real/x.h
printf 'int which = 22;\n' > sym/fake/x.h
printf '#include "../x.h"\nint get(void) { return which; }\n' > sym/real/sub/a.c
printf '#include "../x.h"\nint get(void) { return which + 100; }\n' > sym/real/sub/b.c
ln -s ../real/sub sym/fake/sub
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    got_a=$(value "$drv" sym/real/sub/a.c)
    want_a=$(value "$clang" sym/real/sub/a.c)
    [ "$got_a" = "$want_a" ] || fail "$name symlink real/sub/a.c: got $got_a, want $want_a"
    got_b=$(value "$drv" sym/fake/sub/b.c)
    want_b=$(value "$clang" sym/fake/sub/b.c)
    [ "$got_b" = "$want_b" ] || fail "$name symlink fake/sub/b.c: got $got_b, want $want_b"
    rm -rf sym/out && mkdir sym/out
    "$clang" -c -MD sym/real/sub/a.c -o sym/out/cl_a.o
    "$clang" -c -MD sym/fake/sub/b.c -o sym/out/cl_b.o
    (cd sym/out && "$drv" -c -MD ../real/sub/a.c ../fake/sub/b.c)
    files sym/out/cl_a.d > want.txt && (cd sym/out && files a.d) > got.txt
    cmp -s want.txt got.txt || { fail "$name symlink batch a.d differs from clang"; diff want.txt got.txt || true; }
    files sym/out/cl_b.d > want.txt && (cd sym/out && files b.d) > got.txt
    cmp -s want.txt got.txt || { fail "$name symlink batch b.d differs from clang"; diff want.txt got.txt || true; }
    "$clang" main.o sym/out/b.o -o run/sym_b && [ "$(./run/sym_b)" = "$want_b" ] || fail "$name symlink batch b.o wrong value"
done

mkdir -p io/fresh io/over
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    rm -f io/fresh/t.o io/over/t.o
    "$drv" -c t.c -o io/fresh/t.o || fail "$name fresh t.o failed"
    awk 'BEGIN { for (i = 0; i < 4096; i += 1) printf "0123456789abcdef0123456789abcdef" }' > io/over/t.o
    "$drv" -c t.c -o io/over/t.o || fail "$name shrinking overwrite t.o failed"
    cmp -s io/fresh/t.o io/over/t.o || fail "$name shrinking overwrite t.o differs from fresh"
    rm -rf io/bfresh io/bover && mkdir io/bfresh io/bover
    (cd io/bfresh && "$drv" -c -I../../inc -isystem ../../sys $(for u in $units; do printf '../../%s ' "$u"; done))
    (cd io/bover && "$drv" -c -I../../inc -isystem ../../sys $(for u in $units; do printf '../../%s ' "$u"; done))
    (cd io/bover && "$drv" -c -I../../inc -isystem ../../sys $(for u in $units; do printf '../../%s ' "$u"; done))
    for u in $units; do
        o=${u%.c}.o
        cmp -s "io/bfresh/$o" "io/bover/$o" || fail "$name batch overwrite $o differs from fresh"
    done
done

: > io/sz0.c
awk 'BEGIN { s = "int get(void) { return 81; }\n"; printf "%s", s; n = 8192 - length(s); for (i = 0; i < n; i += 1) printf " " }' > io/sz8k.c
awk 'BEGIN { s = "int get(void) { return 65; }\n"; printf "%s", s; n = 65536 - length(s); for (i = 0; i < n; i += 1) printf " " }' > io/sz64k.c
[ "$(stat -c %s io/sz8k.c)" = 8192 ] && [ "$(stat -c %s io/sz64k.c)" = 65536 ] || fail "boundary fixtures wrong size"
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    "$drv" -c io/sz0.c -o io/sz0.o || fail "$name failed on 0 B TU"
    [ "$(value "$drv" io/sz8k.c)" = 81 ] || fail "$name failed on exact 8192 B TU"
    [ "$(value "$drv" io/sz64k.c)" = 65 ] || fail "$name failed on exact 65536 B TU"
    rm -rf io/bsz && mkdir io/bsz
    (cd io/bsz && "$drv" -c ../sz0.c ../sz8k.c ../sz64k.c) || fail "$name batch failed on boundary TUs"
    "$drv" -c io/sz8k.c -o io/sz8k_s.o && cmp -s io/sz8k_s.o io/bsz/sz8k.o || fail "$name 8192 B single vs batch differs"
    "$drv" -c io/sz64k.c -o io/sz64k_s.o && cmp -s io/sz64k_s.o io/bsz/sz64k.o || fail "$name 65536 B single vs batch differs"
done

# Large .rodata, .data and .tdata sections travel as writev spans on the file path; the object matches buster-wf's
# (which never sets elf_direct_data), a batch unit, stdout, and forced short-write recovery.
mkdir -p spans spans/batch
{
    printf 'const char* big_ro = "'
    awk 'BEGIN { for (i = 0; i < 6000; i += 1) printf "a" }'
    printf '";\nunsigned char big_data[5000] = {1};\n__thread unsigned char big_tls[5000] = {2};\nint get(void) { return big_ro[0] + big_data[0] + big_tls[0]; }\n'
} > spans/big.c
"$cc" -c spans/big.c -o spans/big_cc.o || fail "buster-wf-cc failed on large sections"
"$wf" -c spans/big.c -o spans/big_wf.o || fail "buster-wf failed on large sections"
cmp -s spans/big_cc.o spans/big_wf.o || fail "large-section writev object differs from buster-wf's"
(cd spans/batch && "$cc" -c ../big.c) || fail "buster-wf-cc batch failed on large sections"
cmp -s spans/big_cc.o spans/batch/big.o || fail "large-section batch object differs from single"
"$cc" -c spans/big.c -o - > spans/big_stdout.o || fail "buster-wf-cc large-section stdout failed"
cmp -s spans/big_cc.o spans/big_stdout.o || fail "large-section stdout object differs from the file object"
for limit in 128 8192; do
    "$wf" --short-write "$limit" -c spans/big.c -o "spans/big_short_$limit.o" || fail "buster-wf short-write $limit failed"
    cmp -s spans/big_cc.o "spans/big_short_$limit.o" || fail "short-write $limit fallback object differs from the file object"
done

# UTF-8 byte order marks (#5608) are skipped in the main file and in included files, including mapped files over
# 64 KiB and a batch whose preamble pool restores the BOM source.
mkdir -p bom/batch
printf '\357\273\277#ifndef BOM_H\n#define BOM_H\n#define BOM_VAL 40\n#endif\n' > bom/bom_h.h
printf '\357\273\277#include "bom_h.h"\nint get(void) { return BOM_VAL + __LINE__; }\n' > bom/bom.c
want_small=$(value "$clang" bom/bom.c)
[ "$want_small" = 42 ] || fail "clang BOM fixture returned $want_small, not 42"
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    got=$(value "$drv" bom/bom.c)
    [ "$got" = "$want_small" ] || fail "$name BOM main/header: got $got, want $want_small"
done
{
    printf '\357\273\277'
    head -c 70000 /dev/zero | tr '\0' ' '
    printf '\n#include "bom_big_h.h"\nint get(void) { return bom_big_hdr() * 10 + __LINE__; }\n'
} > bom/bom_big.c
{
    printf '\357\273\277'
    head -c 70000 /dev/zero | tr '\0' ' '
    printf '\nstatic inline int bom_big_hdr(void) { return __LINE__; }\n'
} > bom/bom_big_h.h
want_big=$(value "$clang" bom/bom_big.c)
[ "$want_big" = 23 ] || fail "clang mapped-BOM fixture returned $want_big, not 23"
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    got=$(value "$drv" bom/bom_big.c)
    [ "$got" = "$want_big" ] || fail "$name mapped BOM main/header: got $got, want $want_big"
    rm -f bom/batch/*.o bom/batch/stats.txt
    for i in 1 2 3 4; do cp bom/bom.c "bom/batch/u$i.c"; done
    cp bom/bom_h.h bom/batch/bom_h.h
    (cd bom/batch && "$drv" -c --preamble-stats u1.c u2.c u3.c u4.c 2> stats.txt) || fail "$name BOM batch failed"
    grep -q 'restored=[1-9]' bom/batch/stats.txt || fail "$name BOM batch restored no preamble: $(cat bom/batch/stats.txt)"
    for i in 1 2 3 4; do
        "$clang" main.o "bom/batch/u$i.o" -o run/v && [ "$(./run/v)" = "$want_small" ] || fail "$name BOM batch u$i.o wrong value"
    done
done

# GNU line markers (#5613): direct markers with flags and a real clang -E preprocessed source, against clang.
mkdir -p lm
printf '#define LMH 5\n' > lm/lmh.h
printf '#include "lmh.h"\n# 100 "gen/parser.y"\nint get(void) {\n# 7 "other.c" 1 3 4\n    return __LINE__ + (__FILE__[0] == '\''o'\'' ? 1000 : 0) + LMH;\n}\n' > lm/lm.c
want=$(value "$clang" lm/lm.c)
[ "$want" = 1012 ] || fail "clang line-marker fixture returned $want, not 1012"
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    got=$(value "$drv" lm/lm.c)
    [ "$got" = "$want" ] || fail "$name direct line marker: got $got, want $want"
done
"$clang" -E lm/lm.c -o lm/lm.i
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    got=$(value "$drv" lm/lm.i)
    [ "$got" = "$want" ] || fail "$name clang -E line markers: got $got, want $want"
done

mkdir -p nx1 nx2 nx_out
printf '#ifndef CHAIN_H\n#define CHAIN_H\n#include_next <chain.h>\n#endif\n' > nx1/chain.h
printf '#define NX_VAL 42\n' > nx2/chain.h
for i in 1 2 3 4; do
    printf '#include <chain.h>\nint get(void) { return NX_VAL + %d; }\n' "$i" > "nx_out/n$i.c"
done
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    rm -rf nx_out/b nx_out/c && mkdir nx_out/b nx_out/c
    for i in 1 2 3 4; do
        "$clang" -c -MD -Inx1 -Inx2 "nx_out/n$i.c" -o "nx_out/c/n$i.o"
    done
    (cd nx_out/b && "$drv" -c -MD -I../../nx1 -I../../nx2 ../n1.c ../n2.c ../n3.c ../n4.c)
    for i in 1 2 3 4; do
        files "nx_out/c/n$i.d" > want.txt && (cd nx_out/b && files "n$i.d") > got.txt
        cmp -s want.txt got.txt || { fail "$name #include_next batch n$i.d differs from clang"; diff want.txt got.txt || true; }
        "$clang" main.o "nx_out/b/n$i.o" -o run/nx && [ "$(./run/nx)" = "$((42 + i))" ] || fail "$name #include_next batch n$i.o wrong value"
    done
done

# 9. Batch manifest protocol (#5307).
"$clang" -std=c17 -O2 -Wall -Wextra -Werror "$script_dir/manifest_tool.c" -o "$out/manifest_tool"
mt="$out/manifest_tool"
mkdir -p mf/d1 mf/d2 mf/inc mf/out mf/newout mf/sp\ ace\$\#dir mf/make/src mf/make/out
printf 'int a1(void) { return 11; }\n' > mf/d1/a.c
printf 'int a2(void) { return 22; }\n' > mf/d2/a.c
printf '#ifndef H_H\n#define H_H\n#define HVAL 7\n#endif\n' > mf/inc/h.h
printf '#include "h.h"\nint hf(void) { return HVAL; }\n' > 'mf/h src.c'
printf 'int zf(void) { return 29; }\n' > 'mf/sp ace$#dir/z c.c'
printf 'int a1(void); int a2(void); int hf(void); int zf(void);\nint main(void) { return a1() + a2() + hf() + zf() == 69 ? 0 : 1; }\n' > mf/main.c
printf '#error boom\n' > mf/bad.c
printf '%s\t%s\t%s\t%s\t%s\n' \
    'd1/a.c' 'out/a1.o' 'out/a1.d' 'out/a1-alt.o' 'r1' \
    'd2/a.c' 'out/a2.o' 'out/a2.d' '' 'r2' \
    'h src.c' 'out/h $#.o' 'out/h $#.d' 'out/h $#.o' 'r3' \
    'sp ace$#dir/z c.c' 'out/z $#.o' 'out/z $#.d' 'out/z $#.o' 'r4' | "$mt" write mf/batch.bin
for drv in "$cc" "$wf"; do
    name=$(basename "$drv")
    rm -f mf/out/a1.o mf/out/a1.d mf/out/a2.o mf/out/a2.d 'mf/out/h $#.o' 'mf/out/h $#.d' 'mf/out/z $#.o' 'mf/out/z $#.d' mf/report.bin
    (cd mf && "$drv" -Iinc -MD @batch.bin --manifest-report report.bin) || fail "$name manifest batch failed"
    (cd mf && "$mt" report report.bin > report.txt)
    cat > mf/want_report.txt << 'EOF'
r1	ok	
r2	ok	
r3	ok	
r4	ok	
EOF
    cmp -s mf/report.txt mf/want_report.txt || { fail "$name manifest report differs"; diff mf/want_report.txt mf/report.txt || true; }
    grep -q '^out/a1-alt\.o: d1/a\.c$' mf/out/a1.d || fail "$name manifest custom depfile target missing"
    grep -q '^out/a2\.o: d2/a\.c$' mf/out/a2.d || fail "$name manifest default depfile target missing"
    for f in 'out/a1.o' 'out/a2.o' 'out/h $#.o' 'out/z $#.o'; do
        [ -s "mf/$f" ] || fail "$name manifest did not write $f"
    done
    (cd mf && "$clang" main.c out/a1.o out/a2.o 'out/h $#.o' 'out/z $#.o' -o prog && ./prog) || fail "$name manifest objects do not link or run"
done
(cd mf && rm -f prog && "$cc" -Iinc -MD @batch.bin --manifest-report report_cc.bin) || fail "manifest cc rerun failed"
cat > mf/names.txt << 'EOF'
out/a1.o
out/a1.d
out/a2.o
out/a2.d
out/h $#.o
out/h $#.d
out/z $#.o
out/z $#.d
EOF
(cd mf && while IFS= read -r f; do sha256sum "$f" || exit 1; done < names.txt | sort > cc.hash) || fail "manifest cc hash failed"
[ "$(wc -l < mf/cc.hash)" -eq 8 ] || fail "manifest cc hash list has $(wc -l < mf/cc.hash) entries, not 8"
rm -f mf/out/a1.o mf/out/a2.o mf/out/a1.d mf/out/a2.d 'mf/out/h $#.o' 'mf/out/h $#.d' 'mf/out/z $#.o' 'mf/out/z $#.d' mf/report_wf.bin
(cd mf && "$wf" -Iinc -MD @batch.bin --manifest-report report_wf.bin) || fail "manifest wf rerun failed"
(cd mf && while IFS= read -r f; do sha256sum "$f" || exit 1; done < names.txt | sort > wf.hash) || fail "manifest wf hash failed"
[ "$(wc -l < mf/wf.hash)" -eq 8 ] || fail "manifest wf hash list has $(wc -l < mf/wf.hash) entries, not 8"
cmp -s mf/cc.hash mf/wf.hash || fail "manifest objects/depfiles differ between buster-wf-cc and buster-wf"
cmp -s mf/report_cc.bin mf/report_wf.bin || fail "manifest reports differ between buster-wf-cc and buster-wf"
# A text manifest is line-oriented and ignores blank lines; spaces and shell metacharacters are literal.
cat > mf/text.manifest << 'EOF'

#buster-wf-manifest-v1
job t1
src h src.c
obj out/t1.o
dep out/t1.d
target out/t1.o

job t2
src d1/a.c
obj out/t2.o
dep out/t2.d
target out/t2.o
EOF
(cd mf && "$cc" -Iinc -MD @text.manifest --manifest-report text.report && "$mt" report text.report > text.txt)
grep -q '^t1	ok	$' mf/text.txt && grep -q '^t2	ok	$' mf/text.txt || fail "text manifest report wrong"
[ -s mf/out/t1.o ] && [ -s mf/out/t1.d ] && [ -s mf/out/t2.o ] || fail "text manifest outputs missing"
rm -f mf/out/t1.o mf/out/t1.d mf/out/t2.o mf/out/t2.d mf/stdin.report
(cd mf && "$cc" -Iinc -MD @- --manifest-report=- < text.manifest > stdin.report) || fail "manifest stdin or --manifest-report=- failed"
(cd mf && "$mt" report stdin.report > stdin.txt)
cmp -s mf/stdin.txt mf/text.txt || fail "stdin manifest report differs"
(cd mf && "$cc" -Iinc -MD --manifest text.manifest --manifest-report=text2.report) || fail "--manifest alias failed"
(cd mf && "$mt" report text2.report > text2.txt)
cmp -s mf/text2.txt mf/text.txt || fail "--manifest alias report differs"
# A manifest batch restores the preamble pool and lists clang's files, including system headers under -MD and not under -MMD.
mkdir -p man
for mode in -MD -MMD; do
    mkdir -p "clang-mf$mode"
    for u in u1 u2 u3 u4 u5 u6; do
        "$clang" -c "$mode" -Iinc -isystem sys "$u.c" -o "clang-mf$mode/$u.o"
    done
done
printf '%s\t%s\t%s\t%s\t%s\n' \
    u1.c man/u1.o man/u1.d '' m1 u2.c man/u2.o man/u2.d '' m2 u3.c man/u3.o man/u3.d '' m3 \
    u4.c man/u4.o man/u4.d '' m4 u5.c man/u5.o man/u5.d '' m5 u6.c man/u6.o man/u6.d '' m6 | "$mt" write man.bin
"$cc" -MD -Iinc -isystem sys @man.bin --preamble-stats --manifest-report man.report 2> man.stats
grep -q 'restored=[1-9]' man.stats || fail "manifest batch did not restore a preamble: $(cat man.stats)"
for u in u1 u2 u3 u4 u5 u6; do
    files "clang-mf-MD/$u.d" > want.txt
    files "man/$u.d" > got.txt
    cmp -s want.txt got.txt || { fail "manifest -MD $u differs from clang"; diff want.txt got.txt || true; }
done
mkdir -p man2
printf '%s\t%s\t%s\t%s\t%s\n' \
    u1.c man2/u1.o man2/u1.d '' n1 u2.c man2/u2.o man2/u2.d '' n2 u3.c man2/u3.o man2/u3.d '' n3 \
    u4.c man2/u4.o man2/u4.d '' n4 u5.c man2/u5.o man2/u5.d '' n5 u6.c man2/u6.o man2/u6.d '' n6 | "$mt" write man2.bin
"$wf" -MMD -Iinc -isystem sys @man2.bin || fail "manifest -MMD failed"
for u in u1 u2 u3 u4 u5 u6; do
    files "clang-mf-MMD/$u.d" > want.txt
    files "man2/$u.d" > got.txt
    cmp -s want.txt got.txt || { fail "manifest -MMD $u differs from clang"; diff want.txt got.txt || true; }
done
# Duplicate destinations, including lexical, directory-symlink and inode aliases, are rejected before compiling.
ln -s out mf/linkout
mkdir -p dup
cat > dup/want_none << 'EOF'
EOF
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/dup.o out/dup.d '' d1 d2/a.c out/../out/dup.o out/dup2.d '' d2 | "$mt" write dup/lex.bin
if (cd mf && "$cc" -Iinc -MD @../dup/lex.bin 2> ../dup/lex.err); then fail "manifest accepted lexically duplicate destinations"; fi
grep -q 'duplicate output destination' dup/lex.err || fail "duplicate diagnostic missing: $(cat dup/lex.err)"
[ ! -e mf/out/dup.o ] && [ ! -e mf/out/dup.d ] || fail "duplicate manifest wrote an output"
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/sym.o out/sym1.d '' s1 d2/a.c linkout/sym.o out/sym2.d '' s2 | "$mt" write dup/sym.bin
if (cd mf && "$cc" -Iinc -MD @../dup/sym.bin 2> ../dup/sym.err); then fail "manifest accepted symlink parent duplicate"; fi
grep -q 'duplicate output destination' dup/sym.err || fail "symlink duplicate diagnostic missing"
[ ! -e mf/out/sym.o ] || fail "symlink duplicate manifest wrote an output"
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/col.o out/col.d '' c1 d2/a.c out/col.d out/col2.d '' c2 | "$mt" write dup/objdep.bin
if (cd mf && "$cc" -Iinc -MD @../dup/objdep.bin 2> ../dup/objdep.err); then fail "manifest accepted object/depfile collision"; fi
grep -q 'duplicate output destination' dup/objdep.err || fail "object/depfile collision diagnostic missing"
[ ! -e mf/out/col.o ] && [ ! -e mf/out/col.d ] || fail "object/depfile collision manifest wrote an output"
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/d1.o out/shared.d '' x1 d2/a.c out/d2.o out/shared.d '' x2 | "$mt" write dup/deps.bin
if (cd mf && "$cc" -Iinc -MD @../dup/deps.bin 2> ../dup/deps.err); then fail "manifest accepted duplicate depfile destinations"; fi
grep -q 'duplicate output destination' dup/deps.err || fail "duplicate depfile destination diagnostic missing"
printf 'int old(void) { return 1; }\n' > mf/out/exist1.o
ln -s exist1.o mf/out/exist2.o
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/exist1.o '' '' e1 d2/a.c out/exist2.o '' '' e2 | "$mt" write dup/inode.bin
if (cd mf && "$cc" -Iinc @../dup/inode.bin 2> ../dup/inode.err); then fail "manifest accepted inode alias destinations"; fi
grep -q 'duplicate output destination' dup/inode.err || fail "inode alias diagnostic missing"
rm -f mf/out/exist1.o mf/out/exist2.o
# The report path joins preflight: it must not alias outputs, depfiles, inputs or the manifest itself.
mkdir -p repcol
printf 'sentinel\n' > mf/out/rcol.o
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/rcol.o out/rcol.d '' rc1 | "$mt" write repcol/obj.bin
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/rc2.o out/rc2.d '' src1 | "$mt" write repcol/src.bin
if (cd mf && "$cc" -Iinc -MD @../repcol/obj.bin --manifest-report out/rcol.o 2> ../repcol/obj.err); then fail "accepted report path alias of an object"; fi
grep -q 'duplicate output destination' repcol/obj.err || fail "report/object collision diagnostic missing: $(cat repcol/obj.err)"
[ "$(cat mf/out/rcol.o)" = "sentinel" ] || fail "report collision overwrote the object path"
[ ! -e mf/out/rcol.d ] || fail "report collision compiled outputs"
if (cd mf && "$cc" -Iinc -MD @../repcol/obj.bin --manifest-report out/rcol.d 2> ../repcol/dep.err); then fail "accepted report path alias of a depfile"; fi
grep -q 'duplicate output destination' repcol/dep.err || fail "report/depfile collision diagnostic missing"
[ ! -e mf/out/rcol.d ] || fail "report/depfile collision wrote a depfile"
[ "$(cat mf/out/rcol.o)" = "sentinel" ] || fail "report/depfile collision overwrote the object path"
src_hash=$(sha256sum mf/d1/a.c)
if (cd mf && "$cc" -Iinc -MD @../repcol/src.bin --manifest-report ./d1/a.c 2> ../repcol/src.err); then fail "accepted report path alias of an input source"; fi
grep -q 'collides with an input path' repcol/src.err || fail "report/source collision diagnostic missing: $(cat repcol/src.err)"
[ "$(sha256sum mf/d1/a.c)" = "$src_hash" ] || fail "report/source collision overwrote the source"
[ ! -e mf/out/rc2.o ] && [ ! -e mf/out/rc2.d ] || fail "report/source collision compiled outputs"
cp repcol/src.bin mf/repcol.manifest
man_hash=$(sha256sum mf/repcol.manifest)
if (cd mf && "$cc" -Iinc -MD @repcol.manifest --manifest-report ./repcol.manifest 2> ../repcol/man.err); then fail "accepted report path alias of the manifest"; fi
grep -q 'collides with an input path' repcol/man.err || fail "report/manifest collision diagnostic missing: $(cat repcol/man.err)"
[ "$(sha256sum mf/repcol.manifest)" = "$man_hash" ] || fail "report/manifest collision overwrote the manifest"
# Malformed manifests, bounded fields and incompatible options.
: > dup/empty.bin
if "$cc" @dup/empty.bin 2> dup/empty.err; then fail "accepted empty manifest"; fi
printf 'WFMAN001' > dup/short.bin
if "$cc" @dup/short.bin 2> dup/short.err; then fail "accepted truncated binary manifest"; fi
printf 'not a manifest\n' > dup/bad.txt
if "$cc" @dup/bad.txt 2> dup/bad.err; then fail "accepted bad text manifest"; fi
printf '#buster-wf-manifest-v1\njob t\nsrc t.c\nobj o.o\n' > dup/truncated.txt
if "$cc" @dup/truncated.txt 2> dup/truncated.err; then fail "accepted truncated text manifest"; fi
long=$(awk 'BEGIN { for (i = 0; i < 4100; i += 1) printf "a" }')
{
    printf '#buster-wf-manifest-v1\njob l\nsrc t.c\nobj %s.o\n' "$long"
    printf 'dep o.d\ntarget o.o\n'
} > dup/long.txt
if "$cc" @dup/long.txt 2> dup/long.err; then fail "accepted overlong manifest path"; fi
printf '#buster-wf-manifest-v1\njob l\nsrc t.c\nobj o.o\ndep o.d\ntarget o.o\n' > dup/oktext.txt
if "$cc" @dup/oktext.txt t.c 2> dup/mix.err; then fail "accepted manifest mixed with input"; fi
if "$cc" -o o.o @dup/oktext.txt 2> dup/out.err; then fail "accepted -o with manifest"; fi
if "$cc" -MF x.d @dup/oktext.txt 2> dup/mf.err; then fail "accepted -MF with manifest"; fi
if "$cc" @dup/oktext.txt @dup/oktext.txt 2> dup/two.err; then fail "accepted two manifests"; fi
if "$cc" -c t.c --manifest-report r.bin 2> dup/rep.err; then fail "accepted --manifest-report without manifest"; fi
# Failure outcomes: prior unit OK, failed unit loses stale outputs, later units stay UNSTARTED, report and stderr frame it.
printf 'stale\n' > mf/out/f2.o
printf 'stale\n' > mf/out/f2.d
rm -f mf/out/f3.o mf/out/f3.d mf/out/f1.o mf/out/f1.d mf/fail.report
printf '%s\t%s\t%s\t%s\t%s\n' \
    d1/a.c out/f1.o out/f1.d '' f1 bad.c out/f2.o out/f2.d '' f2 d2/a.c out/f3.o out/f3.d '' f3 | "$mt" write mf/fail.bin
if (cd mf && "$cc" -Iinc -MD @fail.bin --manifest-report fail.report 2> ../fail.err); then fail "manifest failure returned success"; fi
[ -s mf/out/f1.o ] && [ -s mf/out/f1.d ] || fail "manifest failed entry dropped its prior OK output"
[ ! -e mf/out/f2.o ] && [ ! -e mf/out/f2.d ] || fail "manifest failed entry left stale object or depfile"
[ ! -e mf/out/f3.o ] && [ ! -e mf/out/f3.d ] || fail "manifest compiled an UNSTARTED entry"
(cd mf && "$mt" report fail.report > fail.txt)
awk -F '\t' 'NR == 1 { if ($1 != "f1" || $2 != "ok") exit 1 } NR == 2 { if ($1 != "f2" || $2 != "failed" || $3 !~ /#error/) exit 1 } NR == 3 { if ($1 != "f3" || $2 != "unstarted" || $3 != "") exit 1 } END { if (NR != 3) exit 1 }' mf/fail.txt || fail "manifest failure report statuses wrong: $(cat mf/fail.txt)"
grep -q '\[request f2\].*#error' fail.err || fail "manifest failure stderr missing framed request: $(cat fail.err)"
# A depfile write failure removes the object and reports FAILED, never success.
printf '%s\t%s\t%s\t%s\t%s\n' d1/a.c out/df.o missingdir/df.d '' df | "$mt" write mf/depfail.bin
rm -f mf/out/df.o
if (cd mf && "$cc" -Iinc -MD @depfail.bin --manifest-report depfail.report 2> ../depfail.err); then fail "manifest returned success when depfile write failed"; fi
[ ! -e mf/out/df.o ] || fail "manifest left an object after depfile failure"
(cd mf && "$mt" report depfail.report > depfail.txt)
awk -F '\t' 'NR == 1 { if ($1 != "df" || $2 != "failed" || $3 !~ /depfile/) exit 1 }' mf/depfail.txt || fail "depfile failure report wrong: $(cat mf/depfail.txt)"
# GNU Make $(file >>manifest) replay: clean build, header edit rebuilds only dependents, no-op writes no report.
if command -v make >/dev/null 2>&1 && make --version 2>/dev/null | head -1 | grep -q '^GNU Make 4\.\|^GNU Make [5-9]\.'; then
    printf '#include "h.h"\nint m1(void) { return HV; }\n' > mf/make/src/a.c
    printf '#include "h.h"\nint m2(void) { return HV + 1; }\n' > mf/make/src/b.c
    printf 'int m3(void) { return 3; }\n' > mf/make/src/c.c
    printf '#ifndef H_H\n#define H_H\n#define HV 5\n#endif\n' > mf/make/src/h.h
    {
        printf 'CC := %s\n' "$cc"
        cat << 'MK'
MANIFEST := batch.manifest
SRCS := src/a.c src/b.c src/c.c
OBJS := out/a.o out/b.o out/c.o
JOBS := job/a.stamp job/b.stamp job/c.stamp
$(file >$(MANIFEST),#buster-wf-manifest-v1)
all: .batch
job/%.stamp: src/%.c
	@mkdir -p job
	$(file >>$(MANIFEST),job job/$*.stamp)
	$(file >>$(MANIFEST),src $<)
	$(file >>$(MANIFEST),obj out/$*.o)
	$(file >>$(MANIFEST),dep out/$*.o.d)
	$(file >>$(MANIFEST),target job/$*.stamp)
	@touch $@
.batch: $(JOBS)
	@$(CC) -Isrc -MD @$(MANIFEST) --manifest-report report.bin || { rm -f $(JOBS); exit 1; }
	@touch $@
-include $(addsuffix .d,$(OBJS))
MK
    } > mf/make/Makefile
    (cd mf/make && make -s all) || fail "GNU Make manifest clean build failed"
    [ -s mf/make/out/a.o ] && [ -s mf/make/out/b.o ] && [ -s mf/make/out/c.o ] || fail "GNU Make manifest clean build missed objects"
    (cd mf/make && "$mt" report report.bin > report.txt)
    [ "$(awk -F '\t' '$2 == "ok"' mf/make/report.txt | wc -l)" -eq 3 ] || fail "GNU Make manifest clean report wrong: $(cat mf/make/report.txt)"
    c_before=$(stat -c %Y mf/make/out/c.o)
    sleep 1
    touch mf/make/src/h.h
    (cd mf/make && make -s all) || fail "GNU Make manifest header-edit build failed"
    (cd mf/make && "$mt" report report.bin > report.txt)
    [ "$(awk -F '\t' '$2 == "ok"' mf/make/report.txt | wc -l)" -eq 2 ] || fail "GNU Make manifest header edit rebuilt wrong count: $(cat mf/make/report.txt)"
    grep -q '^job/a\.stamp	ok	$' mf/make/report.txt && grep -q '^job/b\.stamp	ok	$' mf/make/report.txt || fail "GNU Make header edit missed dependent unit"
    [ "$(stat -c %Y mf/make/out/c.o)" = "$c_before" ] || fail "GNU Make header edit rebuilt independent unit c.o"
    rm -f mf/make/report.bin
    (cd mf/make && make -s all) || fail "GNU Make manifest no-op build failed"
    [ ! -e mf/make/report.bin ] || fail "GNU Make no-op build invoked the compiler"
else
    echo "GNU Make 4 is not installed: the manifest Makefile replay is skipped"
fi

# Literal option operands spelled "--wf-opt" must stay on ordinary buster-wf-cc even without sibling buster-wf-opt (#5522).
mkdir -p iso_opt
cp "$cc" iso_opt/buster-wf-cc
chmod +x iso_opt/buster-wf-cc
(cd iso_opt && ./buster-wf-cc -c ../t.c -o --wf-opt) || fail "ordinary buster-wf-cc -o --wf-opt failed"
[ -s iso_opt/--wf-opt ] || fail "ordinary buster-wf-cc -o --wf-opt did not write object"
"$clang" main.o iso_opt/--wf-opt -o iso_opt/prog && [ "$(./iso_opt/prog)" = "5" ] || fail "ordinary buster-wf-cc -o --wf-opt object did not run"
(cd iso_opt && ./buster-wf-cc -c ../t.c -MD -MF dep.d -MT --wf-opt -o mt.o) || fail "ordinary buster-wf-cc -MT --wf-opt failed"
grep -q '^--wf-opt:' iso_opt/dep.d || fail "ordinary buster-wf-cc -MT --wf-opt depfile target missing"
if (cd iso_opt && ./buster-wf-cc -c ../t.c -Xclang --wf-opt 2> xclang.err); then
    fail "ordinary buster-wf-cc accepted -Xclang --wf-opt"
elif ! grep -qF -- "unsupported option '-Xclang'" iso_opt/xclang.err; then
    fail "ordinary buster-wf-cc -Xclang --wf-opt misrouted: $(cat iso_opt/xclang.err)"
fi
printf '#buster-wf-manifest-v1\njob lit\nsrc ../t.c\nobj lit.o\ndep \ntarget \n' > iso_opt/--wf-opt
(cd iso_opt && ./buster-wf-cc --manifest --wf-opt) || fail "ordinary buster-wf-cc --manifest --wf-opt failed"
[ -s iso_opt/lit.o ] || fail "ordinary buster-wf-cc --manifest --wf-opt did not write lit.o"

# 10. The host's version of the engine (#5672, host_tier.h), which buster-wf-cc picks before anything else runs. A
# first argument --host-tier=zen5 changes nothing; --host-tier=v3, which this build has no version for, and a name that
# is neither exit 1 (no signal) with one line that says why and write no object; anywhere but first the option is an
# unsupported one; and a diagnostic after it still starts glibc, in the frame the option was dropped from.
mkdir -p tier
"$cc" -c t.c -o tier/plain.o || fail "buster-wf-cc failed before the --host-tier checks"
"$cc" --host-tier=zen5 -c t.c -o tier/zen5.o || fail "buster-wf-cc --host-tier=zen5 failed"
cmp -s tier/plain.o tier/zen5.o || fail "buster-wf-cc --host-tier=zen5 changed the object"
for name in v3 bogus ''; do
    rm -f tier/no.o
    if "$cc" "--host-tier=$name" -c t.c -o tier/no.o 2> tier/err.txt; then
        fail "buster-wf-cc accepted --host-tier=$name"
    else
        status=$?
        case "$name" in v3) want='no x86-64-v3 version' ;; *) want='--host-tier takes zen5 or v3' ;; esac
        [ "$status" -eq 1 ] || fail "buster-wf-cc --host-tier=$name exited $status, not 1"
        [ "$(wc -l < tier/err.txt)" -eq 1 ] && grep -q '^buster-wf-cc: error: ' tier/err.txt && grep -qF -- "$want" tier/err.txt ||
            fail "buster-wf-cc --host-tier=$name didn't say why: $(cat tier/err.txt)"
        [ ! -e tier/no.o ] || fail "buster-wf-cc --host-tier=$name wrote an object"
    fi
done
if "$cc" -c t.c --host-tier=zen5 -o tier/late.o 2> tier/err.txt; then
    fail "buster-wf-cc accepted --host-tier=zen5 after another argument"
elif ! grep -qF -- "--host-tier=zen5" tier/err.txt; then
    fail "buster-wf-cc didn't name a late --host-tier=zen5: $(cat tier/err.txt)"
fi
printf '#error stop here\n' > tier/bad.c
plain_status=0
"$cc" -c tier/bad.c -o tier/bad.o 2> tier/plain.err || plain_status=$?
tier_status=0
"$cc" --host-tier=zen5 -c tier/bad.c -o tier/bad.o 2> tier/tier.err || tier_status=$?
[ "$plain_status" -ne 0 ] && [ "$plain_status" -lt 128 ] && [ "$tier_status" -eq "$plain_status" ] && [ -s tier/plain.err ] && cmp -s tier/plain.err tier/tier.err ||
    fail "buster-wf-cc --host-tier=zen5 changed a diagnostic: status $tier_status against $plain_status: $(head -1 tier/tier.err)"

wait "$s13" || true
cat s13.log
if [ -s s13.bad ]; then bad=$((bad + $(cat s13.bad))); else fail "sections 1 to 3 ended without their count"; fi
echo "driver fixtures: $bad failures"
[ "$bad" -eq 0 ]
