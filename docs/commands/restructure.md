# restructure

In Mod 2 of [#6269](https://github.com/buster14a/buster/issues/6269) the repository's files, directories and programs got
new places and names ([the layout](../structure.md#layout-and-modules)). `src/buster/tools/ci/restructure.c` did that from
a map beside it, `restructure.map`. It also brings a branch from before the move over it, and refuses a new file in an old
place.

Run commands from the repository root. Follow the [shared agent rules](../../AGENTS.md). [Command index](README.md).

## A branch from before the move

Don't use `git merge` for this one merge. `main` was also changed by hand, so you would get conflicts in places that you
never touched. Commit your changes, and then:

```sh
git fetch origin main
git show origin/main:src/buster/tools/ci/restructure.c > build/restructure.c
clang -O2 -o build/restructure build/restructure.c
build/restructure merge origin/main
```

- **The result is an ordinary merge commit** of your branch and `main`, with your files in their new places. After it,
  `git merge` works as ever.
- **It moves your branch and the commit that it started from,** each by itself, and merges with these two. So only what you
  changed meets what `main` changed.
- **A conflict that is left is a real one.** Resolve it, `git add` the file, and `git commit`. `git merge --abort` takes the
  whole merge back.
- **It prints what the map can't decide:** a new file of yours without a place, and each mention that your branch brings of
  a directory whose files went to several, such as `tools/wavefront/`. Those are yours to correct.
- **It loses nothing of yours.** If anything that Git doesn't know or ignores stands at a new place, or if a directory above a
  file is a link, it names that and changes nothing.
- **Your samples keep every byte.** An old name in one can be what it tests, so the tool only names each new sample that has
  any. Correct it by hand if it should follow the move. The exceptions are the 44 samples that the map names with `edit`:
  they follow the move as a whole, with what your branch has put into them.

If you have used `git merge` already, files of yours can be left in old places, and CI's policy job names each with its new
place. `build/restructure apply` moves them and their mentions. It refuses in the same cases as `merge`.

## The map

The first lines of `restructure.c` have its format: where files go, by exact paths and patterns, what a directory is called
in texts, the programs' names, the files that keep old names on purpose, and the samples that follow the move.

- **A new file in an old place fails** in CI (`restructure check`), with the place where it belongs.
- **A path in a comment or a guide** can leave out `src/buster/` or `src/`, as in `linker/gc.c` and `tests/lane.c`. The
  [style check](ci.md) finds out whether it exists.
- **A tool that builds old and new revisions** takes the places in either from `src/buster/tools/dev/revisions.h`.

## The move can be repeated

The commit of the move has nothing but the tool's output. In the commit before it, the tool and the map are in `tools/ci/`,
and there this gives the move's own tree, byte for byte:

```sh
clang -O2 -o build/restructure tools/ci/restructure.c && build/restructure apply
```

What had to be changed by hand is in the commits after it.

## Tests

```sh
build/restructure --self-test
```

It moves small repositories with one of each case, twice, and merges a branch without a conflict and one with one. CI runs it
in the policy job.
