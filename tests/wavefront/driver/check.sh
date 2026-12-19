#!/usr/bin/env sh
# usage: tests/wavefront/driver/check.sh BUSTER_WF BUSTER_WF_CC [CLANG]
# The drivers' command line (#5301, #5324), against clang where it decides:
#  1. each rejected option, separate and joined, with and without -o, exits non-zero, names the option and writes no
#     object; an option's operand is never compiled as an input;
#  2. each ignored option leaves the object byte-identical; -pthread, -std= and -ffreestanding give clang's values;
#  3. include search: -iquote, -I, -isystem, the system directories, -idirafter, joined and separate, and -oFILE;
#  4. depfiles: -MD and -MMD list clang's files (after realpath) for single units and for a batch whose later units
#     restore the preamble pool, with __has_include hits, guard-skipped headers and system-included headers; -MT and -MQ with ' ', '$' and '#' give clang's bytes; -MP; a failed compile leaves
#     no depfile;
#  5. where ninja is installed, editing a transitive header rebuilds exactly the objects that include it;
#  6. objects are the same with and without a depfile;
#  7. on tmpfs, rewriting a large object in place with one of the same size advances its mtime (#5399).
set -eu
wf="$1"; cc="$2"; clang="${3:-clang}"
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
#  - #include_next across a batch matches clang values and -MD depfiles.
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

wait "$s13" || true
cat s13.log
if [ -s s13.bad ]; then bad=$((bad + $(cat s13.bad))); else fail "sections 1 to 3 ended without their count"; fi
echo "driver fixtures: $bad failures"
[ "$bad" -eq 0 ]
