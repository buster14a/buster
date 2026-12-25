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
cd ~/suite/clang-release && mold @rsp -o /tmp/output && cd -
build/check-linked check ~/linked ~/suite/clang-release /tmp/output /usr/bin/mold
```

- **`prepare DIR LOCK`** fetches the Ubuntu 24.04 packages of the lock file, 40 MB, checks their hashes and
  unpacks them into `DIR/root`. Nothing of a package is run.
- **How long a check takes:** on the 9700X 8 to 55 s for the debug links of Blender, Clang, Firefox, Godot and PyTorch. ClickHouse debug
  needs more than the 100 s of one hold of its lock, so it can't be checked there.
- **`check DIR FOLDER OUTPUT LINKER [OPTION...]`** takes an output that `LINKER @rsp -o OUTPUT OPTION...` made in
  `FOLDER`, and exits with 0 if it is right. What it learns of a link once, from `buster-ld --trace` and from lld, it keeps in
  `DIR/links`.

## What it checks

Each has a line in what it prints. The first four have to pass.

| | |
| --- | --- |
| **fields** | The relocated fields, those of debug sections included, by [`test-foreign-corpus --output`](foreign-corpus.md). With `-s` in the response file, the same linker makes a twin without it. Both have to have the same program headers and the same bytes in every segment, but for the section table with its three fields in the ELF header, and the build ID, which is a hash of the file. The twin's fields are checked then. wild has the section table inside the first segment, so its bytes don't count either |
| **names** | Beside lld's output: the same needed libraries, and the exported names with their versions, of which one in 10,000 may be missing. Each linker keeps its own copy of a COMDAT group, with the vague names that only that copy brings. More exported names, and undefined ones that are missing, are counted |
| **isolated** | The linker writes the same bytes in a sandbox with nothing but the link's folder, itself and its libraries |
| **starts** | The program starts, or the library loads with all of its names (`RTLD_NOW`) |
| **works** | A small piece of work where that needs no display: Clang compiles a function, Godot runs a script, ClickHouse answers a query, PyTorch and TensorFlow answer a call. Blender, Firefox and LibreOffice need more than the suite has, so nothing is asked of them |

**What a program loads** comes from the link's own folder, but for the C and C++ libraries, which come from the packages, as they
have to fit the loader. Names that neither has get stand-ins: functions that return 0, allocators that call `malloc`, and
zeros for flags and tables. Firefox's library takes 204 names from the `firefox` program that way, and LibreOffice's libraries
11 from four libraries that the suite doesn't have.

**wild** collects garbage unless it is told not to. With `--no-gc-sections` it writes a quarter more code than lld for Godot, so its default is
the closer to equal work.

## The sandbox

`tools/ci/sandbox.c` runs a program with only what it is given:

```sh
build/sandbox --read /usr --read /lib --read /lib64 --write out:/out --folder /out --seconds 10 --memory 512 -- /usr/bin/env
build/sandbox --self-test
```

It has namespaces of its own, a root with the paths that `--read` and `--write` name, `/proc`, a few devices and its own `/tmp`,
no network, no capability, and only the variables of `--set`. All of its processes end with the command, after `--seconds`, or
when they hold more than `--memory` MiB together. That is looked at 50 times a second, so a program can go over it for a
moment. It can't make a user namespace, in which it would have capabilities again: the kernel's limit for them is 0 in there. A
program that tries is told "not permitted", by a filter of system calls, as the limit's own error stops Firefox's debug build.
The self-test tries what it has to prevent, and the limit without the filter. It needs user namespaces, which Ubuntu gives only to root.
Even root sees no more in there than any user may read, so another user's private folder can't be given.

## The packages

`tools/ci/linked-packages.lock` has a snapshot of Ubuntu's archive, and each package's version, size, hash and path in it. The
list is every package that has a library which the outputs of the eight release links need, or which those need in turn, as
`ldconfig -p` and `dpkg -S` name them on Ubuntu 24.04. The hashes are those of Ubuntu's signed index.
