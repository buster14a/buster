#!/bin/bash
# sanitize.sh TREE OUT [COUNT [FIRST]]: runs mfuzz's programs through two drivers of TREE built into OUT, one with AddressSanitizer and
# UBSan and one with MemorySanitizer. A program "differs" if one of them reports something: OUT/asan.log and OUT/msan.log name them, and
# b.txt in their directories has the report. OUT/mfuzz is built from the file beside this script.
set -e
here=$(cd "$(dirname "$0")" && pwd); tree=$(cd "$1" && pwd); mkdir -p "$2"; out=$(cd "$2" && pwd); count=${3:-10000}; first=${4:-1}
clang=$(ls -d "${XDG_CACHE_HOME:-$HOME/.cache}"/buster/toolchain/*/llvm-*/bin/clang | head -1)
cd "$tree"; mapfile -d '' -t host < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags 2>/dev/null)
common=(-O1 -g "${host[@]}" -fno-strict-aliasing -fno-omit-frame-pointer -w -Isrc src/tests/compiler/driver.c -lm)
# Its vpternlog takes the lanes behind the text's end, too, which MemorySanitizer counts as a use of them all.
printf 'fun:wf_flat_mark_arg_pastes\n' > "$out/msan.ignore"
clang -O2 -o "$out/mfuzz" "$here/mfuzz.c"
"$clang" -fsanitize=address,undefined -DBUSTER_WF_CHECK_LABELS=1 "${common[@]}" -o "$out/asan"
"$clang" -fsanitize=memory -fsanitize-memory-track-origins=2 -fsanitize-ignorelist="$out/msan.ignore" "${common[@]}" -o "$out/msan"
printf '#!/bin/bash\nexit 0\n' > "$out/nothing"
for m in asan msan; do
    cat > "$out/run-$m" <<S
#!/bin/bash
export ASAN_OPTIONS=detect_leaks=0:exitcode=77 UBSAN_OPTIONS=halt_on_error=1:exitcode=77:print_stacktrace=1 MSAN_OPTIONS=exitcode=77
o=\$("$out/$m" -c "\${@:2}" 2>&1); r=\$?
if [ \$r = 77 ] || [ \$r -gt 128 ]; then echo "\$o"; exit 99; fi
exit 0
S
done
chmod +x "$out"/nothing "$out"/run-*
for m in asan msan; do "$out/mfuzz" "$out/nothing" "$out/run-$m" "$first" "$count" 2 > "$out/$m.log" 2>&1 & done
wait || true
grep -H 'job\|DIFFER' "$out"/asan.log "$out"/msan.log
