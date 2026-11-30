#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# A tiny private Linux runtime proves the target build never falls back to the preparation machine's headers or
# GCC/startfiles. Configure the real graph and link only the fixture; no Buster or znver5 executable is run.
set -euo pipefail
packages=0
case "${1:-}" in
    '') [ "$#" -eq 0 ] ;;
    --packages) [ "$#" -eq 1 ]; packages=1 ;;
    *) echo 'usage: zen5-sysroot.sh [--packages]' >&2; exit 2 ;;
esac
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
clang=$(command -v clang)
cmake=$(command -v cmake)
ninja=$(command -v ninja)
sysroot="$work/pinned root"
gcc_root="$sysroot/usr/lib/gcc/x86_64-linux-gnu/99.0.0"
libroot="$sysroot/usr/lib/x86_64-linux-gnu"
mkdir -p "$sysroot/usr/include" "$gcc_root/include" "$libroot"
printf '#define BUSTER_SYSROOT_SENTINEL 2035\n' > "$sysroot/usr/include/buster-sysroot-fixture.h"
# Clang's intrinsic-header preprocessing probe includes stdlib.h; no target unit below needs a C library header.
printf '#include <stddef.h>\nvoid *malloc(size_t);\nvoid free(void *);\n' > "$sysroot/usr/include/stdlib.h"
cat > "$work/start.s" <<'ASM'
.text
.globl _start
_start:
    xorl %edi, %edi
    movl $60, %eax
    syscall
.section .note.GNU-stack,"",@progbits
ASM
printf '.section .note.GNU-stack,"",@progbits\n' > "$work/empty.s"
"$clang" --target=x86_64-unknown-linux-gnu -c "$work/start.s" -o "$libroot/crt1.o"
"$clang" --target=x86_64-unknown-linux-gnu -c "$work/empty.s" -o "$work/empty.o"
cp "$libroot/crt1.o" "$libroot/Scrt1.o"
for name in crti crtn; do cp "$work/empty.o" "$libroot/$name.o"; done
for name in crtbegin crtbeginS crtbeginT crtend crtendS; do cp "$work/empty.o" "$gcc_root/$name.o"; done
for name in libc libm libdl; do ar cr "$libroot/$name.a" "$work/empty.o"; done
for name in libgcc libgcc_eh; do ar cr "$gcc_root/$name.a" "$work/empty.o"; done
cat > "$work/library.s" <<'ASM'
.text
.globl buster_sysroot_fixture
buster_sysroot_fixture:
    xorl %eax, %eax
    ret
.section .note.GNU-stack,"",@progbits
ASM
"$clang" --target=x86_64-unknown-linux-gnu -c "$work/library.s" -o "$work/library.o"
ar r "$libroot/libc.a" "$work/library.o"
cat > "$work/probe.c" <<'C'
#include <buster-sysroot-fixture.h>
#if BUSTER_SYSROOT_SENTINEL != 2035
#error "the build used another root's headers"
#endif
int buster_sysroot_fixture(void);
int main(void)
{
    return buster_sysroot_fixture();
}
C
settings=(-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld
          "-DBUSTER_SYSROOT=$sysroot" "-DBUSTER_GCC_TOOLCHAIN=$sysroot/usr")
describe=("$cmake" "-DBUSTER_C_COMPILER=$clang" -DBUSTER_PRINT=compile-flags "-DBUSTER_PRINT_OUTPUT=$work/flags"
          "${settings[@]}" -P "$root/cmake/BusterPrint.cmake")
"${describe[@]}"
mapfile -t flags < "$work/flags"
grep -Fx -- "--target=x86_64-unknown-linux-gnu" "$work/flags"
grep -Fx -- "--sysroot=$sysroot" "$work/flags"
grep -Fx -- "--gcc-toolchain=$sysroot/usr" "$work/flags"
# The shell front end passes the settings too, with the default GCC prefix selected from the private root.
env BUSTER_TOOLCHAIN=path BUSTER_HOST_ARCH=znver5 BUSTER_DEBUG_INFO=0 BUSTER_BAKE=0 BUSTER_LINKER=lld \
    BUSTER_SYSROOT="$sysroot" BUSTER_GCC_TOOLCHAIN= BUSTER_SANITIZER=none BUSTER_BUILD_DEFINES= \
    BUSTER_PGO=0 BUSTER_SELF_BUILT= BUSTER_FUZZ_AVAILABLE=0 BUSTER_FUZZ_ENTRY= \
    "$root/build.sh" print-compile-flags --config Release | tr '\0' '\n' > "$work/wrapper-flags"
cmp "$work/flags" "$work/wrapper-flags"
"$clang" "${flags[@]}" -c "$work/probe.c" -o "$work/probe.o"
"$clang" "${flags[@]}" -static -fuse-ld=lld -Wl,--trace "$work/probe.o" -o "$work/probe" > "$work/link-inputs"
while IFS= read -r input; do
    case "$input" in
        "$work/probe.o"|"$sysroot/"*) ;;
        *) echo "sysroot fixture: link read outside its closure: $input" >&2; exit 1 ;;
    esac
done < "$work/link-inputs"
grep -F "$libroot/libc.a(library.o)" "$work/link-inputs" > /dev/null
grep -F "$gcc_root/crtbeginT.o" "$work/link-inputs" > /dev/null
readelf -h "$work/probe" | grep -q 'Advanced Micro Devices X86-64'
# stdio.h exists on the build host and deliberately does not exist in this root. An accidental host search passes.
printf '#include <stdio.h>\n' > "$work/host-header.c"
if "$clang" "${flags[@]}" -fsyntax-only "$work/host-header.c" > "$work/host-header.log" 2>&1; then
    echo 'sysroot fixture: target compilation used host stdio.h' >&2
    exit 1
fi
grep -q "stdio.h.*file not found" "$work/host-header.log"

# A host GCC prefix, a link escaping the root and an absent input must all fail before a product can be published.
if "$cmake" "-DBUSTER_C_COMPILER=$clang" -DBUSTER_PRINT=compile-flags -DBUSTER_PRINT_OUTPUT=/dev/null \
    "${settings[@]}" -DBUSTER_GCC_TOOLCHAIN=/usr -P "$root/cmake/BusterPrint.cmake" > "$work/outside.log" 2>&1; then
    echo 'sysroot fixture: accepted GCC outside the private root' >&2
    exit 1
fi
grep -q 'BUSTER_GCC_TOOLCHAIN must stay inside' "$work/outside.log"
mv "$gcc_root/libgcc.a" "$work/libgcc.a"
ln -s "$work/libgcc.a" "$gcc_root/libgcc.a"
if "${describe[@]}" > "$work/escape.log" 2>&1; then
    echo 'sysroot fixture: accepted a runtime link outside the private root' >&2
    exit 1
fi
grep -q 'outside its tree' "$work/escape.log"
rm "$gcc_root/libgcc.a"
mv "$work/libgcc.a" "$gcc_root/libgcc.a"
mv "$gcc_root/crtbeginT.o" "$work/crtbeginT.o"
if "${describe[@]}" > "$work/missing.log" 2>&1; then
    echo 'sysroot fixture: accepted missing crtbeginT.o' >&2
    exit 1
fi
grep -q 'BUSTER_SYSROOT has no crtbeginT.o' "$work/missing.log"
mv "$work/crtbeginT.o" "$gcc_root/crtbeginT.o"

# No target compiler may execute in a cross build's optional training/self-hosting routes.
for option in BUSTER_PGO=1 BUSTER_SELF_BUILT=tests; do
    if "$cmake" "-DBUSTER_C_COMPILER=$clang" -DBUSTER_PRINT=compile-flags -DBUSTER_PRINT_OUTPUT=/dev/null \
        "${settings[@]}" "-D$option" -P "$root/cmake/BusterPrint.cmake" > "$work/execute.log" 2>&1; then
        echo 'sysroot fixture: accepted target execution during preparation' >&2
        exit 1
    fi
    grep -q 'BUSTER_SYSROOT does not support' "$work/execute.log"
done

# Real CMake/Ninja command generation includes the custom native-code parts and every checker placement. Building
# the host splitters is unnecessary: their command lines must use the host headers/GCC, never this target root.
"$cmake" -S "$root" -B "$work/cmake" -G 'Ninja Multi-Config' "-DCMAKE_C_COMPILER=$clang" \
    "-DCMAKE_MAKE_PROGRAM=$ninja" "${settings[@]}" -DBUSTER_PARALLEL_CODEGEN=1 -DBUSTER_SHIFT_SOURCE=main_unit_checker.c \
    '-DBUSTER_SHIFTS=0;16;32;48' -DBUSTER_CHECKER_PLACEMENTS=1 > "$work/configure.log" 2>&1 ||
    { cat "$work/configure.log"; exit 1; }
: > "$work/commands"
for configuration in Release Develop; do
    "$ninja" -C "$work/cmake" -f "build-$configuration.ninja" -t commands compiler shifts call-graph-ir >> "$work/commands"
done
targets=0
helpers=0
parts=0
while IFS= read -r command; do
    # CMake may spell --sysroot="PATH" or "--sysroot=PATH"; both are one shell argument, including a space in PATH.
    command=${command//\"/}
    if [[ "$command" == *"$clang"* ]]; then
        case "$command" in
            *'/tools/codegen/'*)
                [[ "$command" != *--sysroot=* && "$command" != *--gcc-toolchain=* && "$command" != *-march=znver5* ]]
                helpers=$((helpers + 1))
                ;;
            *'/src/'*|*'-x ir '*|*' -o Release/compiler.link '*|*' -o Release/shifts/compiler-'*|*' -o Develop/compiler.link '*|*' -o Develop/shifts/compiler-'*)
                [[ "$command" == *"--sysroot=$sysroot"* && "$command" == *"--gcc-toolchain=$sysroot/usr"* ]]
                targets=$((targets + 1))
                if [[ "$command" == *'-x ir '* ]]; then parts=$((parts + 1)); fi
                ;;
        esac
    fi
done < "$work/commands"
[[ "$targets" -gt 40 && "$helpers" -gt 0 && "$parts" -gt 0 ]]
for configuration in Release Develop; do
    for shift in 16 32 48; do
        tr -d '"' < "$work/commands" | grep -F " -o $configuration/shifts/compiler-$shift.link " | grep -F -- "--sysroot=$sysroot" > /dev/null
    done
done
grep -F -- '-DBAKE=0' "$work/commands" > /dev/null

# The unconfigured, ordinary build keeps its original ISA-only host flag and no sysroot or GCC override.
"$cmake" -DBUSTER_PRINT=host-flags -DBUSTER_PRINT_OUTPUT=/dev/stdout -DBUSTER_HOST_ARCH=znver5 \
    -P "$root/cmake/BusterPrint.cmake" > "$work/native-flags"
printf '%s\n' -march=znver5 | cmp -s - "$work/native-flags"

# Hosted preparation also exercises the actual package-owned header and archive snapshot. A real libc/libm/libgcc
# link catches missing transitive headers or absolute linker-script paths that the deliberately tiny root cannot.
# This explicit mode needs the Debian/Ubuntu package database; no download or target execution is involved.
if [ "$packages" -eq 1 ]; then
    package_root="$work/package root"
    bash "$root/tools/ci/zen5-bundle.sh" sysroot "$package_root" "$work/package-records"
    package_settings=("${settings[@]}" "-DBUSTER_SYSROOT=$package_root" "-DBUSTER_GCC_TOOLCHAIN=$package_root/usr")
    "$cmake" "-DBUSTER_C_COMPILER=$clang" -DBUSTER_PRINT=compile-flags "-DBUSTER_PRINT_OUTPUT=$work/package-flags" \
        "${package_settings[@]}" -P "$root/cmake/BusterPrint.cmake"
    mapfile -t package_flags < "$work/package-flags"
    cat > "$work/package-probe.c" <<'C'
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <linux/limits.h>
volatile double angle = 0.75;
volatile __int128 numerator = (__int128)UINT64_MAX * UINT32_MAX;
volatile __int128 denominator = 32769;
int main(void)
{
    printf("%f %ld %d\n", sin(angle), (long)(numerator / denominator), PATH_MAX);
    return 0;
}
C
    "$clang" "${package_flags[@]}" -H -c "$work/package-probe.c" -o "$work/package-probe.o" 2> "$work/package-headers" ||
        { cat "$work/package-headers"; exit 1; }
    resource=$("$clang" --print-resource-dir)
    while IFS= read -r header; do
        case "$header" in
            "$package_root/"*|"$resource/"*) ;;
            *) echo "sysroot fixture: package compilation read a host header: $header" >&2; exit 1 ;;
        esac
    done < <(sed -n 's/^\.\{1,\} //p' "$work/package-headers")
    "$clang" "${package_flags[@]}" -static -fuse-ld=lld -Wl,--trace "$work/package-probe.o" -lm -ldl \
        -o "$work/package-probe" > "$work/package-link-inputs"
    while IFS= read -r input; do
        case "$input" in
            "$work/package-probe.o"|"$package_root/"*) ;;
            *) echo "sysroot fixture: package link read outside its closure: $input" >&2; exit 1 ;;
        esac
    done < "$work/package-link-inputs"
    grep -F 'libc.a(' "$work/package-link-inputs" > /dev/null
    grep -F 'libgcc.a(' "$work/package-link-inputs" > /dev/null
    grep -E '/libm[^/]*\.a\(' "$work/package-link-inputs" > /dev/null
    readelf -h "$work/package-probe" | grep -q 'Advanced Micro Devices X86-64'
    if readelf -l "$work/package-probe" | grep -q INTERP; then
        echo 'sysroot fixture: package link created a dynamic executable' >&2
        exit 1
    fi
    "$cmake" -S "$root" -B "$work/package-cmake" -G 'Ninja Multi-Config' "-DCMAKE_C_COMPILER=$clang" \
        "-DCMAKE_MAKE_PROGRAM=$ninja" "${package_settings[@]}" -DBUSTER_PARALLEL_CODEGEN=1 \
        -DBUSTER_SHIFT_SOURCE=main_unit_checker.c '-DBUSTER_SHIFTS=0;16;32;48' -DBUSTER_CHECKER_PLACEMENTS=1 \
        > "$work/package-configure.log" 2>&1 || { cat "$work/package-configure.log"; exit 1; }
    echo 'Zen 5 package sysroot: passed (real headers, static libc/libm/libgcc link, repository CMake configuration)'
fi
echo "Zen 5 sysroot fixtures: passed ($targets target commands, $helpers host helper commands, $parts native parts)"
