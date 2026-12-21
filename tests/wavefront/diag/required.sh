#!/usr/bin/env sh
# usage: tests/wavefront/diag/required.sh BUSTER_WF_CC [CLANG] (run by check.sh after the pairs)
# Required diagnostics (#5564, C17 5.1.1.3): each `bad` unit violates one syntax rule or constraint; clang must refuse
# it, and buster-wf-cc must exit nonzero, print the given message and write no object. Each `ok` unit is a valid
# neighbour of a bad one; both compilers must compile it. A unit is one line of printf format (\n is a newline).
# case_wide_ok and dup_case_wide are unordered unsigned 64-bit switches spanning the sign bit: too wide for the bitset,
# they reach wf_switch_dup_check_cold's pairwise AVX-512 comparison, the repeat landing in the masked last group.
set -eu
cc="$1"; clang="${2:-clang}"
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
bad=0
n_bad=0
n_ok=0

# kind|name|message (bad) or empty (ok)|unit
cases='bad|sa_file|static assertion failed: ILP32 only|_Static_assert(sizeof(long) == 4, "ILP32 only");
ok|sa_file_ok||_Static_assert(sizeof(long) == 8, "LP64");
bad|sa_macro|static assertion failed: wire header|#include <assert.h>\nstruct hdr { char tag; int len; };\nstatic_assert(sizeof(struct hdr) == 5, "wire header");
ok|sa_macro_ok||#include <assert.h>\n#include <stddef.h>\nstruct hdr { char tag; int len; };\nstatic_assert(sizeof(struct hdr) == 8 && offsetof(struct hdr, len) == 4, "wire header");
bad|sa_struct|static assertion failed: in struct|struct s { int a; _Static_assert(0, "in struct"); };\nstruct s v;
ok|sa_struct_ok||struct s { int a; _Static_assert(1, "in struct"); int b; };\n_Static_assert(sizeof(struct s) == 8, "size");
bad|sa_block|static assertion failed: in block|int main(void) { _Static_assert(1 == 2, "in block"); return 0; }
ok|sa_block_ok||int main(void) { int a[7]; _Static_assert(sizeof a / sizeof *a == 7, "in block"); return 0; }
bad|sa_concat|static assertion failed: two parts|_Static_assert(0, "two " "parts");
bad|sa_nonconst|static assertion failed: nonconst|int x;\n_Static_assert(x, "nonconst");
ok|sa_nomsg_ok||_Static_assert(1);
bad|undecl_var|use of undeclared identifier '"'"'y'"'"'|int main(void) { y = 5; return y; }
bad|undecl_init|use of undeclared identifier '"'"'y'"'"'|int *p = &y;
ok|self_init_ok||struct T { struct T *n; } nil = { &nil };
ok|func_ok||const char *f(void) { return __func__; }
bad|undecl_fn|call of undeclared function '"'"'foo'"'"'|int main(void) { return foo(1); }
bad|no_member|no member named '"'"'zzz'"'"'|struct s { int a; };\nint main(void) { struct s v = { 1 }; return v.zzz; }
bad|no_member_desig|no member named '"'"'b'"'"'|struct s { int a; };\nstruct s v = { .b = 1 };
ok|typedef_member_ok||typedef int s;\nstruct A { int a; int s; };\n_Static_assert(sizeof(struct A) == 8, "both members");\nint f(struct A *p) { return p->s; }
ok|paren_decl_ok||static const char *(names[]) = { "a", "b" };\n_Static_assert(sizeof names / sizeof names[0] == 2, "two names");\nconst char *f(int i) { return names[i]; }
bad|break_out|'"'"'break'"'"' statement not in loop or switch statement|int main(void) { break; return 0; }
bad|continue_out|'"'"'continue'"'"' statement not in loop statement|int main(void) { switch (1) { case 1: continue; } return 0; }
ok|continue_ok||int main(void) { for (int i = 0; i < 2; i++) { switch (i) { default: continue; } } return 0; }
bad|undef_label|use of undeclared label '"'"'nowhere'"'"'|int main(void) { goto nowhere; return 0; }
bad|dup_label|redefinition of label '"'"'L'"'"'|int main(void) { L: L: return 0; }
ok|label_ok||int main(void) { int i = 0; L: i++; if (i < 3) goto L; return i; }
bad|dup_case|duplicate case value|int f(int x) { switch (x) { case 1: case 1: return 1; } return 0; }
bad|dup_case_conv|duplicate case value|int f(int x) { switch (x) { case -1: case 4294967295u: return 1; } return 0; }
bad|dup_case_range|duplicate case value|int f(int x) { switch (x) { case 3 ... 5: return 2; case 4: return 3; } return 0; }
ok|case_ok||int f(char x) { switch (x) { case 1: case 257: return 1; } return 0; }
ok|case_wide_ok||int f(unsigned long x) { switch (x) { case 0x8000000000000001UL: return 0; case 5: return 1; case 0xffffffffffffffffUL: return 2; case 0x7fffffffffffffffUL: return 3; case 1: return 4; case 0x8000000000000000UL: return 5; case 100000: return 6; case 3: return 7; case 0xfffffffffffffff0UL: return 8; case 2: return 9; } return -1; }
bad|dup_case_wide|duplicate case value|int f(unsigned long x) { switch (x) { case 0x8000000000000001UL: return 0; case 5: return 1; case 0xffffffffffffffffUL: return 2; case 0x7fffffffffffffffUL: return 3; case 1: return 4; case 0x8000000000000000UL: return 5; case 100000: return 6; case 3: return 7; case 0xfffffffffffffff0UL: return 8; case 2: return 9; case 0x8000000000000001UL: return 10; } return -1; }
bad|unknown_dir|invalid preprocessing directive '"'"'#bogus'"'"'|#bogus
ok|skipped_dir_ok||#if 0\n#bogus\n#endif\n#warning a warning\nint x;
bad|unknown_type|unknown type name '"'"'foo_t'"'"'|foo_t x;
bad|unbal_paren|a '"'"'('"'"' is never closed|int main(void) { return (1 + 2; }
bad|unbal_brace|a '"'"'{'"'"' is never closed|int main(void) { return 0;
bad|void_return_val|void function should not return a value|void f(void) { return 1; }
bad|nonvoid_return|non-void function should return a value|int f(void) { return; }
ok|void_return_ok||void g(void);\nvoid f(int x) { if (x) return; return g(); }'

write_unit()
{
    printf "$2\n" > "$out/$1.c"
}

printf '%s\n' "$cases" | while IFS='|' read -r kind name msg unit; do
    write_unit "$name" "$unit"
    if [ "$kind" = bad ]; then
        if "$clang" -std=c17 -w -c "$out/$name.c" -o "$out/$name-clang.o" 2> /dev/null; then
            echo "FAIL: $name: clang accepts the invalid unit"
        fi
        status=0
        rm -f "$out/$name.o"
        "$cc" -std=c17 -c "$out/$name.c" -o "$out/$name.o" > "$out/$name.txt" 2>&1 || status=$?
        if [ "$status" -eq 0 ] || [ -e "$out/$name.o" ] || ! grep -qF -- "$msg" "$out/$name.txt"; then
            echo "FAIL: $name: not refused with \"$msg\" (exit $status)"
            cat "$out/$name.txt"
        fi
    else
        if ! "$clang" -std=c17 -w -c "$out/$name.c" -o "$out/$name-clang.o" 2> "$out/$name-clang.txt"; then
            echo "FAIL: $name: clang refuses the valid unit"
            cat "$out/$name-clang.txt"
        fi
        if ! "$cc" -std=c17 -c "$out/$name.c" -o "$out/$name.o" > "$out/$name.txt" 2>&1; then
            echo "FAIL: $name: the valid unit does not compile"
            cat "$out/$name.txt"
        fi
    fi
done > "$out/report.txt"
n_bad=$(printf '%s\n' "$cases" | grep -c '^bad|')
n_ok=$(printf '%s\n' "$cases" | grep -c '^ok|')
bad=$(grep -c '^FAIL' "$out/report.txt" || true)
cat "$out/report.txt"
if [ "$bad" -ne 0 ]; then
    echo "diag: $bad failures over $n_bad required diagnostics and $n_ok valid controls"
    exit 1
fi
echo "diag: $n_bad required diagnostics refused with their message, $n_ok valid controls compiled"
