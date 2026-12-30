# cxx

Run commands and resolve source paths from the repository root. Follow the [shared agent rules](../../AGENTS.md),
including the 9700X lock and `cores` requirements. [Command index](README.md).

The C++ front end on the wavefront engine ([#6135](https://github.com/buster14a/buster/issues/6135),
[design](../cxx-rust-frontends.md)). **It can't compile C++ yet.** Step X1 reads a unit's text into its token tape and
builds the index of its declarations. The [wavefront guide](wavefront.md) has the engine itself.

## The driver, `buster-cxx`

```sh
mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
clang "${zen5[@]}" $(sed -n 's/^buster-cxx compile //p' src/buster/app/drivers.flags) -Isrc \
    src/buster/app/cxx.c -o build/buster-cxx $(sed -n 's/^buster-cxx link //p' src/buster/app/drivers.flags)
build/buster-cxx -std=c++20 --index unit.cpp && echo readable
```

| Option | Does |
| --- | --- |
| `--text` | reads the text and stops. The exit status says whether it could |
| `--index` | builds the index of the declarations too, as `--unchecked` will |
| `--tokens`, `--declarations` | print the tape or the index, one token or declaration a line (`compiler/cxx/print.c` has the format) |
| `-std=c++11` to `c++26`, `gnu++…` | the dialect, `gnu++17` without one |
| `-nostdinc++`, `-fno-exceptions`, `-fno-rtti` | as clang's |
| `--tile-target N` | tokens a tile, for tests |

The other options are the C drivers' ([wavefront](wavefront.md#command-line-options-and-depfiles-5301-5324)). Without an
`-I` or `-isystem` for it, the C++ library is the newest libstdc++ under `/usr/include/c++`, with
its target directory where Debian and Ubuntu (`/usr/include/x86_64-linux-gnu/c++/N`) or Arch (`/usr/include/c++/N/x86_64-pc-linux-gnu`) has it.
A version counts only with `vector` and the target's `bits/c++config.h`, so what a removed GCC left is passed over
(`compiler/cxx/text_library.h`).

## Files

| File | Has |
| --- | --- |
| `compiler/cxx/text_library.h` | where the C++ library is; `wf_cxx_check --self-test` tries it on made trees |
| `compiler/cxx/state.h`, `compiler/cxx/token.h`, `compiler/cxx/words.h` | the unit's state, the token kinds, the keywords by dialect |
| `compiler/cxx/text_facts.h` | clang 23.1's predefined macros and its answers to feature queries, generated from its output |
| `compiler/cxx/text.c` | a file's text before the lexer: raw strings, digit separators, suffixes |
| `compiler/cxx/text_macros.c` | the dialect, `-D` and `-U`, `__has_cpp_attribute` and the like, C++'s words in `#if` |
| `compiler/cxx/tape.c` | a tile's tokens joined, sorted into kinds and appended to the tape |
| `compiler/cxx/names.c` | memory for the unit's tables, and the table of names by scope |
| `compiler/cxx/index.c` | the declarations at namespace scope |

They are compiled into the engine only with `BUSTER_WF_CXX=1`, which `app/cxx.c` defines. C's own files have a few
`#if BUSTER_WF_CXX` blocks. **C's code must stay the same, byte for byte:** build `buster-cc` from both trees with one
command line and compare them (`cmp`). That is the check for "C's objects and speed are unchanged", and it needs no
benchmark.

## The text

C's lexer, interner and preprocessor do the work. The C++ mode adds:

- **Raw strings and digit separators** are rewritten before the lexer sees them (`cxx_normalise`). A scan of 64 bytes a step
  finds the files that have any. A separator becomes a `$` in place. A raw string becomes an ordinary one that holds the
  place of the original, and its line ends become splices, so every line keeps its number.
- **Feature queries** (`__has_builtin`, `__has_cpp_attribute`, `__is_identifier` and others) answer as clang does.
- **`#if`** knows `true`, `false`, `and` and the other operator words, `defined` from a macro, and `__has_include(MACRO)`.
- **`__LINE__`** is clang's. One that stands in the source has its own line, and one out of a macro's body the line where the
  macro call ends. For the second gcc has the line where the call starts, and so has C's mode.
- **Larger limits:** 256 macro parameters, 4,096 headers, 524,288 identifiers, and room for the macros of Boost.Spirit and
  PCL.

C's mode still has some of this wrong: `defined` from a macro ([#6197](https://github.com/buster14a/buster/issues/6197)),
`__has_include(MACRO)` ([#6208](https://github.com/buster14a/buster/issues/6208)), a `__LINE__` on a later line of a macro call
([#6237](https://github.com/buster14a/buster/issues/6237)), and expansions that only the C++ mode gets right
([#6213](https://github.com/buster14a/buster/issues/6213)). Once C has the fixes, the C++ mode's own code for them can go.

**Known differences from clang:**

- A `__LINE__` that touches the line splice in front of it has the line behind the splice. clang has the one before.
- `_Pragma("push_macro(...)")` is refused, and with it libc++, whose headers all use it.
- A paste that makes `::`, `.*`, `->*` or `<=>` is refused.
- A line splice inside a raw string's prefix, or directly beside a digit separator, isn't seen.
- An apostrophe in a number is a digit separator only between a digit and a hexadecimal one. clang takes it for one before any letter
  too, and behind a dot (`1.'5`, `1'x`), where the number is invalid.
- `"a"b` is two tokens. The reader has to refuse it.

## The tape

One entry for each token after preprocessing: a kind byte and 32 bits of data (`compiler/cxx/token.h` lists what they
hold). A bracket's data is its partner's place, so a reader jumps over a body in one step. `::`, `...`, `.*`, `->*` and
`<=>` are joined, and `>>` is left whole.

**Memory.** All of a unit's tables lie in one stretch of address space: the kinds, the data, then whatever `cxx_take` hands
out, one table directly behind the other. A unit whose text ends in its first tile gets ordinary 4 KiB pages for it,
any other gets 2 MiB pages. A 2 MiB page costs the kernel as much as about 70 small ones.

## The index

`cxx_index_unit` writes a 16-byte row for each declaration at namespace scope, in the order of the text: name, first token,
scope, kind and flags. A table of 64-byte buckets finds the newest row by scope and name.

It works in two passes. The first computes each token's bracket depth, 64 tokens a step, and packs the tokens at depth 0
together: the outline, a sixth to a quarter of the tape. The second reads the outline declaration by declaration. Whether a
`<` opens a list can depend on what was declared before it, so names are looked up where both readings are possible. Such a
lookup follows aliases, using-declarations and base classes, to earlier declarations only and for at most 256 steps.

A declaration that it can't read fails the unit, with the count and the first one's place. One kind has no row by design:
`struct A { struct B *b; };` also declares `B`, beside `A` (the head of `compiler/cxx/index.c` has the reason).

## Checks

`wf_gates`' `cxx` gate runs all of these, the last two under ASan and UBSan as well:

```sh
clang -std=gnu17 -O2 -Isrc src/tests/compiler/cxx/check.c -o build/wf_cxx_check
build/wf_cxx_check --self-test
build/wf_cxx_check --facts build/buster-cxx clang        # keywords, predefined macros and queries in 12 dialects
build/wf_cxx_check --places build/buster-cxx clang       # 264 spellings in every place a macro can put them, and #if
build/wf_cxx_check --generate build/buster-cxx clang 1 1000   # random units from a seed: calls over lines, and macros that hand on pasted names
build/wf_cxx_check --fixtures build/buster-cxx clang src/samples/compiler/cxx
build/wf_cxx_check --same BUILT src/samples/compiler/cxx   # two revisions' drivers, as same-code has built them ([guide](receipt.md))
build/wf_cxx_check --unit build/buster-cxx clang FLAGS... unit.cpp    # any unit, against `clang -E -P`
```

- **Tokens** are compared with clang's own, one by one, with their values, types and spellings. No difference is accepted.
- **Generated units** also check C's macro expansion, whose code is the same. Each ends with six families of macros
  (`check_random_family`) that hand each other pasted names, calls and commas, with definitions between their uses. That is how the
  faults of [a macro's plan](wavefront-preprocessor.md#calls-written-out-in-a-macros-plan-6207) beside #6207's own were found.
- **Declarations** of the fixtures named `decls-*` are compared with the frozen lists beside them, which come from clang's
  syntax tree. A fixture whose list is missing, empty or cut short fails. Only `decls-circles.decls` is the index's own: that
  program isn't valid, and the test is that the index gets through it. The plugin that prints the lists, and the scripts that
  ran it over whole libraries, are in the
  [X1 record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/cxx-text-x1-6135-2026-12-23).
- **A new fixture** names its dialects in its first line (`// std: c++17 gnu++20`). One whose name starts with `refused-` must
  be refused by both compilers.
- **Header search:** the fixtures search `include-first`, where every name is a directory, and then `include-second`.
  `text-directories.cpp` and `refused-directory-*.cpp` hold that a directory is no header (#6217).
- **A new clang** needs `compiler/cxx/text_facts.h` and `compiler/cxx/words.h` checked with `--facts`. The record has
  the scripts that
  generate the first.
