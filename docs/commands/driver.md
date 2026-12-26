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
are a separate cache, which a link's eviction leaves. A line with `-v`, `-V`,
`--version`, `--trace`, `-t`, `--print-map` or either spelling of
`--print-icf-sections` gets no response, so its client runs it itself.
The response cannot carry standard output (#5844, #6369). Such a line takes
no link's room. For a cached
`--icf=all` link, an edit can split or join a group of functions. The daemon
relinks changed inputs in full.

`buster-ldc` (`buster_ld_client.c`) is the client alone, 9 KB without a C
library. Where no daemon serves the link, it starts the `buster-ld` beside it
with the same arguments, and that one asks the daemon once more before it links
by itself. Without a `buster-ld` beside it, it says so and ends with 127.
So a daemon that never serves shows in no output. `tests/foreign/client.c`, a
correctness block, therefore puts a relay between each client and the daemon,
which must have handed on one whole request, and runs `buster-ldc` alone in a
directory. It also tries each client with no socket, a dead one and six false
daemons, which close their listening socket with the first connection, so that
nothing serves the second request.

**What it checks before it serves a kept output**
([#6107](https://github.com/buster14a/buster/issues/6107)): the output, by its
identity, size and time of modification; each input, by those and its time of
its last change (`st_ctim`, which `touch -r` can't set back); and what else
decided the link, which the link records as it looks (`foreign_ask` in
`foreign.c`):

- the files of `--version-script`, `--dynamic-list`,
  `--export-dynamic-symbol-list`, `--symbol-ordering-file`, `-T` and `-dT`
  (`foreign_driver_read_file`, which reads every option's file);
- the thin archives' members that it read;
- each place where a search found no file and went on: `-l`'s and a script's
  inputs in the `-L` directories, a thin archive's member in the working
  directory, the `.so` that would make the output dynamic, and `-R`'s argument;
- what GNU ld's search for the `DT_NEEDED` names off the line read or missed,
  with `/etc/ld.so.conf`, its includes and every directory whose names decide
  what an include's wildcards match (`foreign_ask_pattern`).

An input that changed is compared and patched or linked anew; one of the others
that changed, or a place that has a file now, is a full link.

**What a request has of its client**
([#6312](https://github.com/buster14a/buster/issues/6312)), beside the
arguments (`DaemonClient`): its working directory, by its path and its identity,
`LD_RUN_PATH` and `LD_LIBRARY_PATH`, which GNU ld's search for the names off the
line reads, and its umask, for the output's mode. All are in the kept link's key;
a variable that isn't set is as good as an empty one. The daemon goes to the path
for each request, since a build directory that was made again has the path of the
old one. Where that isn't the client's directory (another took its place
meanwhile, or the client runs in a container or namespace of its own), the
request gets no answer, and the client links by itself, as one does whose
directory is gone.
A link that comes to read anything else of its process has to get it from there.
Between links the daemon keeps the interpreter that it looked up on the host, for
lines without `-dynamic-linker`, never one that a line gave. `buster-ld` and the
thin client `buster-ldc` (`buster_ld_client.c`) each write the request, whose
form is in `buster_ld_wire.h`, as is the answer's, for both, the daemon and the
tests. Change `BUSTER_LD_MAGIC` there with it, so that a daemon of another
version gives no answer. The test runs these cases through both.

**Times that prove nothing.** Without the finer timestamps of Linux 6.13 and
later (ext4, XFS, btrfs, tmpfs), the kernel stamps a change with its clock's
last tick, up to 10 ms old, so a file rewritten at its size in the tick in which
it was read keeps its times. Where a file system keeps whole seconds (ext4 with
128-byte inodes, FAT), that takes up to two seconds. A file read that soon after
a change is `young` (`foreign_file_times`), and its times never count: an input is read and compared
again at the next request, the cache of files gives its bytes to no later link,
and one of the others means a full link. A link or a patch makes the daemon
forget the other links' outputs at the same file, since two lines may write one
output in turn. What isn't seen is another program that rewrites an output, at
its size, in the tick in which the daemon wrote it.

On the 9700X (#5397), a sweep of 220 small executables took 93 ms a pass with
16 entries and 32 ms once warm with the defaults, at 205 MB; 220 links of
sqlite3's shell reached the byte budget at 743 MB of resident memory. With the
1 TiB resolution arena that `link-foreign` reserves, the 149th cached link's
reservations failed, so `buster-ld` reserves 64 GiB for it instead
(`buster_ld.c`). `tests/foreign/daemon.c`, a correctness block, links through a
daemon and checks every patched output against a fresh link: its bytes, or, where
a section was patched at a new size, its runs, symbols and line tables. Its table
of what else decides a link (`daemon_test_besides`) has a row for each of the
above: an option that reads a file, or a new place to search, adds one. Files
rewritten right after a link run on a ramfs as well, whose times are the clock's
ticks, since finer ones hide a daemon that trusts a tick. The test mounts it in a
namespace of its own, and prints how many rewrites kept the file's identity, size
and times; where it can't mount one or sees too few, it says that nothing was
shown. `--coarse DIRECTORY` runs them there instead and fails for too few; hosted
CI gives it a ramfs in its row without a sanitizer.

The patches read the link's atoms by the objects' section maps. The writer may
reorder the atoms (link order, `__start_`/`__stop_` runs); it reorders the slot
sizes with them and reports each atom's new id (`ExecutableOptions.atom_places`),
which `link-foreign` applies to the section maps after a captured write (#5397:
before that, `--incremental` gave `.text` atoms' slack to `.init_array` atoms,
and the patches wrote other atoms' addresses).

A reference that an edit brings is patched in place only if a full link would take
it and the output has what it reads (`daemon_fixup_fits`, #5885): the writer's own
rule says whether anything can relocate it (`executable_is_refused`), and the
capture which symbols have a stub or a GOT slot. A TLS pair isn't known by its
dialect, so an access that reads one is patched only in an atom that had it.
Otherwise the daemon links in full, and refuses what a fresh link refuses. A new
kind of fixup, or a new thing that a full link makes for one, needs its case there
and a row in the test's `daemon_test_references`.

**`--incremental`** leaves slack after the sections that may grow, so that the
daemon patches an edit that changes their size instead of relinking. A slot is
the section's size and a quarter of it, at least 256 bytes for `.text` and 64
for the others, at most 64 KiB (`foreign_driver_slot_sizes`). Only the sections
of the command line's own objects that are named `.text`, `.rodata`, `.data` or
`.bss`, or one of those and a dot, have one. The objects' section headers decide
it, since the link keeps no name that starts with a dot: slack inside `.init`,
the arrays, a note or a custom section, whose parts a program may walk between a
begin and an end marker or `__start_` and `__stop_`, would be read as entries
(#5397, #5049). The writer keeps a section's slot in its link-order run (#5843:
from #5126 on it counted the bare size there, so nothing was reserved and every
growth relinked), and the capture has the bytes it reserved for each atom, which
bound what the daemon may write.

A section that changes its size within its slot is still relinked in full when
the edit also ([#5884](https://github.com/buster14a/buster/issues/5884)):

- adds or removes a section or a symbol of the object, or changes a section's
  alignment;
- changes the size of a section without a slot, such as `.eh_frame`,
  `.gcc_except_table`, a string section, `.debug_loclists` or, but for the last
  object's, `.debug_info`, or changes `.debug_str` at all;
- in a PIE or a shared library, moves a function or a variable whose address
  another section holds as a pointer (a table of functions), or changes a
  section that holds one, since the loader's relocation isn't rewritten;
- moves a symbol that has a GOT slot or is in `.dynsym`.

A link with `-Map` or `--print-map` is relinked for every change of a size, and
one with `--gc-sections` for every edit.

**A link that merges**, as every link does but one with `--no-dedup-unwind` and
`--no-merge-strings` (#5841), is patched where a fresh link would merge the same (`buster_ld_merged.c`,
[#5900](https://github.com/buster14a/buster/issues/5900)). The daemon keeps what
the merges left: the CIEs of each `.eh_frame` section that lost one, with where
its FDEs point (`ExecutableCapture.cies`), and the literals' maps and pools
(`ForeignLiterals`), 0.2 to 2.8 MB for the five large inputs of
[#4273](https://github.com/buster14a/buster/issues/4273). It relinks in full when:

- an edit changes a CIE of the object, its bytes or its personality, or adds or
  removes a reference to an `.eh_frame` section;
- a changed string has another length, was also in another section or twice in
  its own, or is one that the pool already has; or an edit changes two strings
  to the same one, or more than 64;
- a merged constant changes, or a string of 2- or 4-byte characters;
- a symbol moves within a merged section, or changes its size there;
- a string changes in a link that keeps a section whole after its pool
  ([foreign string merging](../foreign-string-merging.md)), or whose pool has
  32 MB or more.

With `--no-merge-strings` and `--no-dedup-unwind` the daemon patches those too, if
every section keeps its size: a letter of a string that another object has, or a
byte of a constant, takes it 0.6 ms on the 9700X, and by default as long as the
whole link, 20 to 52 ms for three large inputs
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-merge-default-5841-2026-12-23)).
An edit of code or of an unwind record takes the same either way, and one of a
string that no other object has up to 0.1 ms more with the merges. A string that
grows is a full link with them and without: string sections have no slot.

A reference to another string or constant of the object is patched. Every changed
`.eh_frame` section's entries in `.eh_frame_hdr` are rewritten, for one object or
several (#5873), unless their order changes, which relinks.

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
`host_tier.h`; [the wavefront guide](wavefront-throughput.md#start-up-a-compile-ends-before-glibc-starts-4961)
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
