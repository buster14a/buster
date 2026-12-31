# same-code

Whether two revisions give the shipped programs the same machine code. It is for a change that moves, splits or renames
source and should do nothing else ([the design](../structure.md#the-same-code)). For any other change it names the
functions that became different.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md). [Command index](README.md).

## Use

```sh
clang -O2 -o build/same-code src/buster/tools/ci/same-code.c
build/same-code revisions build/same                            # HEAD and its merge base with origin/main
build/same-code revisions build/same BASE HEAD buster-ld        # other revisions, or some of the programs
```

- **It builds both revisions** of `buster-cc`, `buster-opt`, `buster-cxx`, `buster-ld` and `buster-ldc`, each
  with its own tree's flags, for the Zen 5 version. All five take about a minute on four CPUs.
- **The directory is its own:** the trees, the texts (`base.out/PROGRAM.s`) and the programs stay there, for a closer
  look.
- **Only what is committed counts.** Commit the change first.
- **The exit status** is 0 for the same code, 1 for different code and 2 for a wrong use or a build that fails.
- **`--strict`** takes no exception: it refuses `--names` and `--allow`, and doesn't read the list of the tree that it
  builds ([below](#what-may-differ)).
- **`--file`** asks for more: the linked programs have to be the same files, byte for byte.

`text PROGRAM BASE.s HEAD.s` and `programs BASE HEAD [--hot NAME...]` compare what is built already. A text is made with
`-S -fno-verbose-asm`, and with `-Wno-builtin-macro-redefined -D__LINE__=1 -D__FILE__='"file"'` if its program has asserts.

## Reading the report

```text
buster-ld: the same code: 421 functions and 971 other pieces
  linked: the same from outside, 2006 functions, 0 at another address, 0 elsewhere in their line, 0 in their page
```

| It says | It means |
| --- | --- |
| *the same code* | The same functions in the same order, instruction for instruction, and the same data. Only names that no other file sees may differ |
| *linked: the same file* | The programs are byte-identical |
| *linked: the same from outside* | Every function is there, of its size and in its order. Entry, segments, the sections' flags and alignment, the calls at start and exit, thread-local storage, and dynamic names with their sizes are the same. The files still differ, by internal names for example |
| *hot function … moved* | Its code is the same, but not its place in the cache line or the page. That alone can cost up to 1%, so the change needs one full comparison on the 9700X. It doesn't change the exit status |
| *different code: 3 of 1392 …* | The first difference in each function or object, base above head |
| *by name: 158 … changed* | The revisions don't have the same functions, so each is compared with the one of its name |
| *base: commit … tree …* | What was compared, last: both commits with their trees, each program with the first 16 digits of its SHA-256, and clang. Other tools print the same hashes of these programs, so a record can show that all of them saw the same ones |

The hot functions are in `src/buster/tools/dev/hot_functions.h`, a list for each program. `wf_bench --check-placements`
reads them too. Each has to be in both programs exactly once, or the comparison fails: of a function that isn't there, or is
there twice, nobody could say that it didn't move.

The last lines begin with `evidence`. They are for [the receipt](receipt.md) of a change that only moves code.

## How it compares

- **Each shipped program is one translation unit,** and clang's assembly text of it has all that the object has:
  instructions, constants, tables, what each reference points to, sections, alignment, binding, visibility and the order
  of the start functions. Assembled with the program's `-march` it gives the object of a direct compile, byte for byte.
  That held for all five programs at `98cfd653`, and the self-test checks it on its fixture.
- **An internal name may change,** if it stands for one name of the other text wherever it occurs. So a call to another
  function is found even if both have the same code.
- **A name that another file sees** has to stay: one that is exported or weak, or that the C library defines.
- **The linked programs** are compared for what a text doesn't have: where the functions lie, the entry and the
  segments. A function is the one of its name, or of the new name that the texts have proved. It is never just the next
  one, so two functions of one size that changed places are found. Names that share an address have to go on sharing it,
  and no others. `programs` has no texts, so there `--names` says what was renamed.
- **The calls at start and exit** are compared by the function that each one means, or in a shared library by the symbol
  that the loader looks up. A relocation of another kind there ends the comparison.
- **An assert's file and line** change wherever code moves to. In the linker's text, which has asserts, they are fixed.

## What may differ

- **New names on purpose:** `--names FILE` has two words a line, an old name and its new one. They count for names that
  another file sees, for sections, and inside the texts that a program prints.
- **A function that has to change** although nothing else does stands in `src/buster/tools/ci/same-code-allowed.txt`,
  with the reason and what removes the entry. `revisions` reads the head's file, and `--allow FILE` names another.

**An exception proves nothing about its function,** since that isn't compared at all. The report names each one as *not
compared*, and something else has to show that it is right. Take a message whose length is written as a number: it is
right for a program's old name and wrong for the new one. Compared with the old revision, the function that has it must
be an exception, which hides the fault. So a change of names is proved in another way:

1. Give the base the new names in a small commit of its own, made by hand and not by the tool that changes the head.
2. Compare the head with that commit, with `--strict`.

For everything else, such as where the hot functions lie and all timings, the base stays the unchanged one: new names can
move code too.

## The objects that the drivers write

`wf_gates` compares those of two revisions, for every corpus and at both levels
([guide](wavefront-checks.md#the-object-checker-wf_objcheck-5837)). For a [receipt](receipt.md), use the drivers that
`revisions` leaves in `base.out/` and `head.out/`.

## What it doesn't see

- A difference that comes from the compiler, the linker or the C library: both revisions are built with the ones here.
- Debug information. Both are built without it.
- The order of `buster-cc`'s blocks ([code layout](wavefront-timing.md#code-layout-wf_layout)), which goes by the lines of the
  source. Both are built without it, so the hot functions' places are also those of a build without it.
  So *the same code* doesn't say that the shipped `buster-cc` is the same file: a line more in a hot function leaves its counts
  behind, which costs up to 0.4% until `wf_layout` makes them again. Whether a timing counts for another head is asked of the
  shipped files' SHA-256 (`same` in [the queue's facts](ci.md#facts)).
- Programs of several translation units. No shipped program is one, and [the structure](../structure.md#build) keeps
  that.

## Tests

```sh
build/same-code --self-test src/tests/tools/ci/same-code.c
```

It compiles the fixture once for each planted difference: a constant, a branch target, a reference, a callee, a data
byte, a pointer in a table, two swapped functions, a binding, a visibility, an alignment, the size of `.bss` and of
thread-local storage, a section's flag, two start functions in another order, a visible name and a text. Then it links
the fixture as programs and shared libraries: at other addresses, with two functions of one size swapped, with an alias
made a function, with the start functions swapped, bound at link time and by the loader, with a larger visible object,
and with other names, once with what the texts prove and once without. A message with the wrong length passes where its
function is an exception, and `--strict` finds it. CI runs it with the glue's fixtures in `9700x.yml`.

Beyond the fixture, at `98cfd653`: with all 30,759 internal names of `buster-cc`'s text changed it said *the same
code*, and it found each of 400 random single changes in that text. A commit that renamed a file and a family of
functions of the linker in 214 lines gave *the same code*, and no function another address.
