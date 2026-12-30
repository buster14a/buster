# restructure

The repository gets [a new structure](../structure.md) step by step ([#6269](https://github.com/buster14a/buster/issues/6269)).
`src/buster/tools/ci/restructure.c` makes the moves, from the lists beside it. It also brings a branch from before a move
over it, and refuses what comes to an old place.

| Move | List | State |
| --- | --- | --- |
| Files, directories and programs got new places and names (Mod 2) | `restructure.map` | In force since December 27, 2026 |
| Definitions go from the base's files to [modules](../modules.md#mod-3-the-base) (Mod 3) | `restructure.names` | In force since December 28, 2026 |
| The same for [the linker and its tests](../modules.md#mod-4-the-linker) (Mod 4) | `restructure.linker.names` | In force since Mod 4b |

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md). [Command index](README.md).

## A branch from before a move

Don't use `git merge` for this one merge. `main` was also changed by hand, so you would get conflicts in places that you
never touched. Commit your changes, and then:

```sh
git fetch origin main
git show origin/main:src/buster/tools/ci/restructure.c > build/restructure.c
clang -O2 -o build/restructure build/restructure.c
build/restructure merge origin/main
```

- **The result is an ordinary merge commit** of your branch and `main`, with your files and definitions in their new
  places. After it, `git merge` works as ever.
- **It makes the moves that `main` has and your branch doesn't,** one after the other. If there is none, it says so.
- **It moves your branch and the commit that it started from,** each by itself, and merges with these two. So only what you
  changed meets what `main` changed.
- **A file of a list that came to `main` after your branch started** comes with the merge, in its new place.
- **If your branch has merged another one that `main` has too,** the two have started from more than one commit. The tool
  merges those first, as `git merge` does.
- **A conflict that is left is a real one.** Resolve it, `git add` the file, and `git commit`. `git merge --abort` takes the
  whole merge back.
- **It prints what the map can't decide:** a new file of yours without a place, and each mention that your branch brings of
  a directory whose files went to several, such as `tools/wavefront/`. Those are yours to correct.
- **It loses nothing of yours.** If anything that Git doesn't know or ignores stands at a new place, or if a directory above a
  file is a link, it names that and changes nothing.
- **Your samples keep every byte.** An old name in one can be what it tests, so the tool only names each new sample that has
  any. Correct it by hand if it should follow the move. The exceptions are the 44 samples that the map names with `edit`:
  they follow the move as a whole, with what your branch has put into them.

**Definitions of yours in a file that a move takes apart:**

- **A change inside a definition** goes along with it.
- **A new definition** goes where its name fits. If it fits nothing, it stays in the file with the old name. The tool names
  each. A new function is private to its new file. If others need it, declare it in the module's header.
- **It stops for a definition without a place,** in a file that is gone after the move. Say where it goes:
  `build/restructure --place NAME=FILE merge origin/main`.
- **It also stops for a change that can't come along:** to the old file's first lines or its `#include` lines, to an `#if` that
  the move decides, or to the `static` of what a header now declares. It says which line that is and changes nothing. Take
  the change back, merge, and make it again in the new file.

If you have used `git merge` already, files of yours can be left in old places, and CI's policy job names each with its new
place. `build/restructure apply` moves them and their mentions. It refuses in the same cases as `merge`.

## The map

The first lines of `restructure.c` have its format: where files go, by exact paths and patterns, what a directory is called
in texts, the programs' names, the files that keep old names on purpose, and the samples that follow the move.

- **A new file in an old place fails** in CI (`restructure check`), with the place where it belongs.
- **A path in a comment or a guide** can leave out `src/buster/` or `src/`, as in `linker/gc.c` and `tests/lane.c`. The
  [style check](ci.md) finds out whether it exists.
- **A tool that builds old and new revisions** takes the places in either from `src/buster/tools/dev/revisions.h`.

## The lists of names

The first lines of `restructure.c` have their format too. For each old file a list says which names go to which file, which
header declares them, what an `#include` of the old file becomes, and which conditions the move decides. It also has the
first lines of each new file.

- **`staged` in its first line** keeps a list out of force. `check` and `merge` pass over it then. `apply --staged` moves the
  definitions and takes that line away. That also makes the pull request one that [needs a receipt](receipt.md#when-its-needed).
- **There is one list for each move,** in the order of the moves. A later one starts from the files that those before it have
  made, and `check`, `merge` and `account` go through all of them. If a later list has moved, those before it have too, even
  if some of the files that they made have gone since.
- **What only the linker's list needs:**

| Line | For |
| --- | --- |
| `decide MACRO=-` | A condition about a macro that nobody defines, such as `BUSTER_UNIT` in `buster-ld` |
| `means MACRO static` | A macro that stands for `static` and goes, such as `BUSTER_LINKER_ENTRY` |
| `means MACRO inline` | One that makes a function inline, and stays, such as `BUSTER_INLINE` |
| `size NAME=NUMBER` | A table without a size. The header's declaration needs one, and clang holds it against the definition |
| `units PROGRAM` | A program that has other units after the move. For `account` they count together |

- **`restructure cut FILE`** prints the pieces that the tool sees in a file, each with its lines, what it gives and its name.
  Below `src/buster/` it can't name assembly at the top level, and `compiler/lower_walk_expr.c` is no file of definitions.
- **`apply` prints what it drops:** old first lines, `#include` lines, decided conditions, and what the list calls `gone`.
- **`check` finds** a definition in a file that it has left, and says where it belongs.

### Try a move

This tries a list that is staged:

```sh
git worktree add --detach build/trial HEAD
build/restructure apply --staged build/trial
```

Changes by hand follow. Then clang's lists of both trees say whether every definition is there again, once, where it
belongs, with its text ([why](../modules.md#every-definition-is-accounted-for)). `modules` needs
[clang's library](../modules.md#the-check):

```sh
builds=src/buster/tools/ci/modules-builds.txt                       # sanitizer builds, build/compiler's units and more
build/modules --builds $builds raw > build/old.txt
build/modules --builds $builds --root build/trial raw > build/new.txt
build/restructure account . build/old.txt build/trial build/new.txt
```

A definition that was changed by hand needs a line `hand` with the reason. If a program has given up some definitions on
purpose, lines `without` name each of them. The program must have had them before, and none after. The last line says how
many these were.

**An assertion has no name,** so `account` knows it by its text, and doesn't ask which file has it. A structure that a new
header only names (`typedef struct X X;`) is no definition, if the list has that line at the top of this header.

**Every open branch that changes one of the old files** gets a trial too before the move merges: `restructure merge` onto
the trial has to give the same files as merging the branch first and moving afterwards.

## The first move can be repeated

The commit of the move of files has nothing but the tool's output. In the commit before it, the tool and the map are in
`tools/ci/`, and there this gives the move's own tree, byte for byte:

```sh
clang -O2 -o build/restructure tools/ci/restructure.c && build/restructure apply
```

What had to be changed by hand is in the commits after it.

## Tests

```sh
build/restructure --self-test
```

It moves small repositories with one of each case, twice, and merges a branch without a conflict and one with one. For the
definitions it makes 13 kinds of change on a branch from before the move and by hand after it, and compares the files. It
tries each change that can't come along, plants faults in a moved tree for `account`, and merges at each stage, also with two
lists one after the other, and with a branch that has started from up to three commits. CI runs it among the glue fixtures,
and `check` in the policy job.
