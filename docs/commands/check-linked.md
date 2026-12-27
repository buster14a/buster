# check-linked

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

`tools/ci/check-linked.c` says whether one output of a link of
[mold's benchmark suite](../linker-suite.md) is right, whichever linker made it
([#6364](https://github.com/buster14a/buster/issues/6364)). It is the checker of
[`wf_bench --linker peers`](linker-peers.md), which ranks no output that it hasn't
passed.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror tools/ci/check-linked.c -o build/check-linked
clang -std=c17 -O2 -Wall -Wextra -Werror tools/ci/sandbox.c -o build/sandbox
build/check-linked prepare ~/linked tools/ci/linked-packages.lock
ln -s "$PWD"/build/{sandbox,compiler,buster-ld} "$(command -v ld.lld)" ~/linked/
ln -s "$PWD"/tools/ci/linked-absent.lock ~/linked/absent
cd ~/suite/clang-release && mold @rsp -o /tmp/output && cd -
build/check-linked check ~/linked ~/suite/clang-release /tmp/output /usr/bin/mold
```

- **`prepare DIR LOCK`** fetches the Ubuntu 24.04 packages of the lock file, 40 MB, checks their hashes and
  unpacks them into `DIR/root`. Nothing of a package is run.
- **How long a check takes:** on the 9700X 8 to 55 s for the debug links of Blender, Clang, Firefox, Godot and PyTorch. ClickHouse debug
  needs more than the 100 s of one hold of its lock, so it can't be checked there.
- **`check DIR FOLDER OUTPUT LINKER [OPTION...]`** takes an output that `LINKER @rsp -o OUTPUT OPTION...` made in
  `FOLDER`, and exits with 0 if it is right, with 3 if it is right in part, as it starts only with stand-ins, and with 1 if not. lld's
  names of a link are kept in `DIR/links`, by the contents of the link's files.
- **`lacks DIR FOLDER OUTPUT`** prints what an output needs that neither the link's folder nor the packages have, as lines for
  `linked-absent.lock`.
- **The test** is `tests/ci/check-linked.c`, which CI runs: a small link's right outputs, and changed ones that each check has to refuse.

## What it checks

Each has a line in what it prints. The first four have to pass.

| | |
| --- | --- |
| **fields** | The relocated fields, those of debug sections included, by [`test-foreign-corpus --output`](foreign-corpus.md), against [the files that this link loaded](#the-files-of-a-link). With `-s` in the response file, the same linker makes a twin without it. Both have to have the same program headers and the same bytes in every segment, but for the section table with its three fields in the ELF header, and the build ID, which is a hash of the file. The twin's fields are checked then. wild has the section table inside the first segment, so its bytes don't count either |
| **names** | Beside lld's output: the same needed libraries, and the exported names with their versions, of which one in 10,000 may be missing or more. Each linker keeps its own copy of a COMDAT group, with the vague names that only that copy brings. An import comes from the same library, or from another one that has it at that version, as `libpthread.so.0` and `libc.so.6` of older C libraries do. Imports that are missing are counted, and weak ones that are strong in lld's output |
| **isolated** | The linker writes the same bytes in a sandbox with nothing but the link's folder, itself and its libraries |
| **starts** | The program starts, or the library loads with all of its names (`RTLD_NOW`). Nothing that it needs may be missing but what `tools/ci/linked-absent.lock` lists for the link. A weak import may be, unless it is strong in lld's output |
| **works** | A small piece of work where that needs no display: Clang compiles a function, Godot runs a script, ClickHouse answers a query, PyTorch and TensorFlow answer a call. Blender, Firefox and LibreOffice need more than the suite has, so nothing is asked of them |

**What a program loads** comes from the link's own folder, but for the C and C++ libraries, which come from the packages, as they
have to fit the loader. `tools/ci/linked-absent.lock` has what neither has, for two links: 204 names of the `firefox` program, and
for LibreOffice 11 names and four libraries. They get stand-ins: functions that return 0, allocators that call `malloc`, zeros for
flags and tables, and empty libraries. Which these are doesn't depend on the output, and the check says "right in part" then.
Any other name or library that is missing is a fault.

## The files of a link

The fields can be checked only against the files that this output was made of. An archive's members and the options decide them, so each
output's own link is made again, with its options and `--trace`.

- **`buster-ld`, lld, auld and bald** print their files. The link has to give the same bytes again.
- **mold** also prints members that it didn't load, and **wild** has no such option. They get `buster-ld`'s files, by a link with the same
  options. mold has to print all of these too.
- **For every linker** the output's names have to be the files': each one that it defines, local ones too, is one that a file
  defines, and each import is one that a file refers to (`foreign_corpus_names_test.c`). So a member that the list
  doesn't have shows. Members of one name in one archive can't be told apart.
- **GNU ld** prints archives without their members, so its outputs can't be checked.

**wild** collects garbage unless it is told not to. With `--no-gc-sections` it writes a quarter more code than lld for Godot, so its default is
the closer to equal work.

## The sandbox

`tools/ci/sandbox.c` runs a program with only what it is given:

```sh
build/sandbox --read /usr --read /lib --read /lib64 --write out:/out --folder /out --seconds 10 --memory 512 -- /usr/bin/env
build/sandbox --self-test
```

It has namespaces of its own, a root with the paths that `--read` and `--write` name, `/proc`, a few devices and its own `/tmp`,
no network, no capability, and only the variables of `--set`. Of the caller's open files it has standard output and standard error alone,
and its standard input is `/dev/null`. All of its processes end with the command, after `--seconds`, or
when they hold more than `--memory` MiB together. That is looked at 50 times a second, so a program can go over it for a
moment. It can't make a user namespace, in which it would have capabilities again: the kernel's limit for them is 0 in there. A
program that tries is told "not permitted", by a filter of system calls, as the limit's own error stops Firefox's debug build.
The self-test tries what it has to prevent, and the limit without the filter. It needs user namespaces, which Ubuntu gives only to root.
Even root sees no more in there than any user may read, so another user's private folder can't be given.

## The packages

`tools/ci/linked-packages.lock` has a snapshot of Ubuntu's archive, and each package's version, size, hash and path in it. The
list is every package that has a library which the outputs of the eight release links need, or which those need in turn, as
`ldconfig -p` and `dpkg -S` name them on Ubuntu 24.04. The hashes are those of Ubuntu's signed index.
