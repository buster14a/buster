# driver

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/main.c` is the executable's entry point:
  `./build/compiler COMMAND [ARGUMENT]...` runs one of its commands:
  `link-foreign`, `parallel`,
  `check-call-graph`, the profile tools ([profiling](profiling.md)) and the
  `test-*` and `benchmark-*` commands the [command index](README.md) lists.
  The driver's unit asks each of the other units (`main_unit_link.c`,
  `main_unit_executable.c` and `main_unit_dynamic.c`) for the command in turn, then runs its own (#270;
  [the build guide](build.md) has the units). A command line that names no
  command prints a usage message on standard error and exits with status 1;
  `--help` prints it on standard output and exits with status 0 (the hosted
  product's install runs it to see that the executable starts on its runner).
- The C driver was deleted with the rest of the C compile path
  ([#5156](https://github.com/buster14a/buster/issues/5156)): `build/compiler`
  compiles no C, and has no `-c`, `-S`, `-E`, `-fsyntax-only`, `parse` or
  `check`, and no gcc-style link of sources and objects. The C compiler is the
  wavefront engine ([#4961](https://github.com/buster14a/buster/issues/4961)),
  whose drivers are `buster-wf-cc` and `buster-wf` ([wavefront](wavefront.md)).
  `link-foreign` links other compilers' objects
  ([foreign-driver](foreign-driver.md)). The assembler (`assemble`) and the
  disassembler (`disassemble`) were deleted in
  [#5383](https://github.com/buster14a/buster/issues/5383): neither the
  linker nor the wavefront compiler used them.

## The `buster-ld` daemon

`buster-ld --daemon --socket PATH` keeps links it has made (their resolution,
layout and inputs' state) and serves later requests for the same command line
from them, patching the output in place where only input bytes changed; a
client is `buster-ld` with `--socket PATH` or `BUSTER_LD_SOCKET` set, and
`--stop` or `--ping` with the same socket. It keeps up to 256 links, least
recently used first out (`--entries N`, 1 to 4,096, with `--daemon` only), and
fewer when they hold more: it also evicts the least recently used links while
their arenas have written more than 512 MiB together, and, after a request that
made a link, while its address space is past 96 TiB, since each link keeps its
arenas' reservations (64 GiB for the resolution's, 64 GiB a resolution lane's
and 80 GiB for the link's). A reservation that fails anyway takes the oldest
links' room. The link just made or patched always stays. The inputs' mappings
are a separate cache, which a link's eviction leaves. A line with `-v`, `-V` or
`--version` gets no response, so its client runs it itself: the version goes to
standard output, which a response doesn't carry (#5844). Such a line takes no
link's room.

On the 9700X (#5397), a sweep of 220 small executables took 93 ms a pass with
16 entries and 32 ms once warm with the defaults, at 205 MB; 220 links of
sqlite3's shell reached the byte budget at 743 MB of resident memory. With the
1 TiB resolution arena that `link-foreign` reserves, the 149th cached link's
reservations failed, so `buster-ld` reserves 64 GiB for it instead
(`buster_ld.c`). `tests/foreign/daemon.c`, a correctness block, links through a
daemon and checks every patched output against a fresh link.

The patches read the link's atoms by the objects' section maps. The writer may
reorder the atoms (link order, `__start_`/`__stop_` runs); it reorders the slot
sizes with them and reports each atom's new id (`ExecutableOptions.atom_places`),
which `link-foreign` applies to the section maps after a captured write (#5397:
before that, `--incremental` gave `.text` atoms' slack to `.init_array` atoms,
and the patches wrote other atoms' addresses).

## Response files

`buster-ld`, the standalone linker executable (`buster_ld.c`, the CMake target
`buster-ld`, which `./build.sh --config Release` builds with the compiler and
publishes as `build/buster-ld`, #5465), expands `@file` arguments before it reads its options
(`main_response.c`, #1476). Arguments replace that word in place, including
after `--`; write `./@name` to name a file whose basename starts with `@`.
Nested paths use the process's working directory. `build/compiler link-foreign`
expands none.

Before anything else, `buster-ld`'s entry (`buster_ld_entry`, linked with `-Wl,-e,buster_ld_entry`; a link without
it checks in `main`) asks the CPU which version of the linker it runs ([#5672](https://github.com/buster14a/buster/issues/5672),
`host_tier.h`; [the wavefront guide](wavefront.md#start-up-a-compile-ends-before-glibc-starts-4961)
has the selection). The entry runs before glibc starts, whose amd64v3 variant would itself need instructions an
older CPU lacks. A build holds the Zen 5 version alone for now: a CPU or OS
without `host_isa.h`'s AVX-512 gets one line on standard error and exit status
1, not SIGILL. `--host-tier=zen5` or `--host-tier=v3` as the first argument
forces a version and is dropped before the options are read.

The byte grammar uses ASCII whitespace as separators, single or double quotes
to keep whitespace inside a word, and backslash to quote the next byte inside
or outside either quote. Quoted and unquoted portions join; empty quoted words
remain arguments. A bare `@` stays literal. There is no shell or environment
expansion. These are the GNU-style response-file conventions described in
[GCC 7.1's overall options](https://gcc.gnu.org/onlinedocs/gcc-7.1.0/gcc/Overall-Options.html);
malformed-input behavior is this reader's explicit refusal, not a claim of
complete GCC/Clang compatibility.

Expansion admits regular files only, at most 32 active files, 4,096 file
occurrences, 16 MiB of aggregate response bytes and 65,536 expanded operands.
Active device/inode pairs detect cycles, while repeated sibling files are
allowed and charged again. Missing/nonregular files, read errors, changed file
sizes, embedded NULs, unfinished quotes/escapes and exhausted budgets fail
before any input or output is opened. Successful argument storage lives until
process exit, as the original `argv` does.
