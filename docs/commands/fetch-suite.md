# fetch-suite

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

`src/buster/tools/ci/fetch-suite.c` gets the links of
[mold's benchmark suite](https://github.com/rui314/mold#benchmark), which
[#6363](https://github.com/buster14a/buster/issues/6363) wants `buster-ld` to
link. They are one gzipped tar archive on Zenodo, 27 GB and about 133 GiB
unpacked.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/fetch-suite.c -lz -o build/fetch-suite
build/fetch-suite --list
build/fetch-suite ~/suite clang-release godot-release
build/fetch-suite --archive bench.tar.gz ~/suite clang-debug
build/fetch-suite --self-test
```

- **`fetch-suite DESTINATION [LINK...]`** unpacks the links named, or all, each
  into a folder of its name. A link is replayed there with `ld @rsp`. Each is one
  range request, which starts again where a connection stops. The answer has to be
  that range of an archive of the lock file's size. `--archive FILE`
  reads a local copy instead, for a machine that has one or that Zenodo refuses.
- **`src/buster/tools/ci/linker-suite.lock`** says where each link is in the archive, how many
  files and bytes it has, and has a SHA-256 over its entries: type, mode, size,
  contents and path. A link is
  unpacked into a hidden folder beside its place, `.LINK.XXXXXX`, and renamed only
  when it has ended and all three are right, so a folder that is there is whole. One that is there
  already is left alone, and the command fails. Each attempt has a hidden folder of
  its own and removes no other; a killed one leaves its behind. A file's mode is the
  archive's, with reading and writing for its owner added.
- **What is refused:** an entry that is no file, folder or symbolic link, a path
  or a symbolic link that leaves the link's folder, and a path twice.
- **`--index ARCHIVE`** made the lock file, from the whole archive (`-` for
  standard input). For each link it finds a place some MB before it from which
  unpacking gives the right bytes, and proves that with a second decoder. A folder
  without a response file is left out. The lock file was made from the archive with
  Zenodo's MD5, `b0f80c0367464bc93df37dee8582ef9c`.

The inputs carry the licenses of their nine projects, so they aren't kept in this
repository or its releases. The tool links the system's zlib, runs `curl` as
`fetch-pinned` does, and needs a CPU with the SHA extensions, or says so. The
self-test runs in CI, without the network: its HTTP server is its own.
