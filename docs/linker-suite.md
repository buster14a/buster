# mold's benchmark suite: support it and measure with it

This is a design. [#6363](https://github.com/buster14a/buster/issues/6363) tracks it, as part of
[#5841](https://github.com/buster14a/buster/issues/5841).

**Status.** [Version-script patterns](#version-script-patterns) are implemented. The owner decided to land the
[first steps](#first-steps): the inputs are in `main`, and so are the checks, the small options and the refusal of compact
relocations once their pull requests land. [Comparing with other linkers](#compare-with-other-linkers) stays open, and he starts
the [later steps](#later-steps). [The tracker](https://github.com/buster14a/buster/issues/6363) has the state of each.

**What is measured and what is planned.** The suite's sizes and link times are its author's
([paper](https://arxiv.org/abs/2608.23228), [README](https://github.com/rui314/mold#benchmark)), on a Threadripper
7980X with 64 cores. What the objects hold was sampled from the archive on December 24, 2026. Rates of the Ryzen 7 9700X
are from [the scaling record](linker-scaling.md) and the [version-script measurements](#version-script-patterns).
The other steps below describe the plan.

## In brief

- **`buster-ld` links all 21 links of the suite** with the suite's own command lines, AArch64's three included.
- **Every output is checked** against lld's, and its program is started, before a time of it counts.
- **Each link is timed on the 9700X** beside today's mold, wild, lld, bald and auld. The goal is #5841's: at least twice
  as fast as the fastest other linker, at equal work.
- **What is missing:** compact relocations, identical code folding, the GDB index, a few options, and AArch64.
- **What will be slow:** section garbage collection and `--build-id=sha1`.

## Decisions

The owner's, of December 24, 2026:

| Question | Decision |
| --- | --- |
| Which links | All 21, so `buster-ld` gets AArch64 output |
| `--icf=all` and `--gdb-index`, left open by [#5848](https://github.com/buster14a/buster/issues/5848) | Both are built, since Chromium and LibreOffice need them |
| When a later step starts | When the owner says so |
| Files on the 9700X | Inputs on btrfs and outputs on tmpfs. The comparison with other linkers also runs on an ext4 image, as the suite's README asks |

## The suite

One archive on [Zenodo](https://zenodo.org/records/21882261), `bench.tar.gz`, 27,026,675,752 bytes and about 133 GiB
unpacked. Each link is a folder with its objects, archives, libraries and a response file, and replays with
`cd LINK && ld @rsp`. The floor is what writing the output alone takes on the 9700X, at the 12.3 to 14.7 GB/s that
[the scaling record](linker-scaling.md#filesystem-floors) has for a mapped file on tmpfs, new and already there.

| Program | Objects | Release: in / out, GiB | Floor, ms | Debug: in / out, GiB | Floor, ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Blender 5.2 | 9,943 | 0.90 / 0.25 | 18 to 22 | 8.75 / 2.52 | 180 to 220 |
| Chromium 145 | 40,945 | 2.20 / 0.53 | 39 to 46 | 12.31 / 4.53 | 330 to 390 |
| Clang 21.1 | 3,030 | 0.45 / 0.21 | 15 to 18 | 18.11 / 4.25 | 310 to 370 |
| ClickHouse 26.1 | 14,280 | 3.17 / 1.21 | 89 to 110 | 12.82 / 5.59 | 410 to 490 |
| Firefox 149 | 3,155 | 0.60 / 0.22 | 16 to 19 | 6.48 / 2.47 | 180 to 210 |
| Godot 4.6 | 2,682 | 0.46 / 0.15 | 11 to 13 | 4.40 / 1.11 | 81 to 97 |
| LibreOffice 26.2 | 7,185 | 0.58 / 0.19 | 14 to 17 | 4.07 / 1.00 | 73 to 87 |
| PyTorch 2.9 | 2,793 | 0.69 / 0.32 | 23 to 28 | 9.87 / 3.60 | 260 to 310 |
| TensorFlow 2.21 | 8,420 | 1.83 / 0.81 | 59 to 70 | 23.87 / 9.91 | 720 to 860 |

The three for ARM64 are Chromium debug (4.76 GiB out, 350 to 410 ms), Chromium release (0.60, 44 to 52) and Firefox debug
(2.43, 180 to 210).

mold links Firefox debug in 0.9 s with 32 threads of the Threadripper, at least four times this floor. Reading the inputs comes on
top of it, and [the baseline](#compare-with-other-linkers) shows what else does.

### What stands in the way

18 of the 21 command lines were read. Blender debug, TensorFlow debug and Chromium release for ARM64 are left.

| Links | In the way |
| --- | --- |
| Clang, Godot, PyTorch, Blender, Firefox, TensorFlow, debug and release | Nothing found in options or objects. Other versions of Firefox and Godot linked before ([#4981](https://github.com/buster14a/buster/issues/4981), [#4975](https://github.com/buster14a/buster/issues/4975)), up to 2.6 GB |
| ClickHouse, debug and release | `--no-export-dynamic` |
| LibreOffice release | `-z combreloc` |
| LibreOffice debug | The same, and `--gdb-index` |
| Chromium release | CREL relocations, `--icf=all`, `--no-call-graph-profile-sort` |
| Chromium debug | CREL relocations, `--gdb-index`, `--no-call-graph-profile-sort` |
| The three for ARM64 | AArch64 output and `-EL`. Chromium's also need the two rows above and `-mllvm` |

### What is in the objects

Estimated from samples of the archive, in millions. Samples of the links with large objects are small, so these can be off
by half.

| Link | Sections | COMDAT groups | Symbols | Loaded relocations | Debug relocations |
| --- | ---: | ---: | ---: | ---: | ---: |
| Chromium debug | 42 | 14 | 37 | 66 | 100 |
| TensorFlow debug | 53 | 17 | 45 | 75 | 144 |
| Clang debug | 13 | 5 | 13 | 19 | 204 |
| ClickHouse debug | 10 | 2 | 11 | 23 | 125 |
| Firefox debug | 10 | 3 | 10 | 18 | 77 |
| Chromium release | 7 | 2 | 9 | 31 | none |
| TensorFlow release | 5 | 1 | 5 | 14 | none |

## First steps

| Step | Issue |
| --- | --- |
| Refuse compact relocations until they are read | [#6305](https://github.com/buster14a/buster/issues/6305) |
| [The inputs](#the-inputs) | [#6366](https://github.com/buster14a/buster/issues/6366) |
| [The checks](#the-checks) | [#6364](https://github.com/buster14a/buster/issues/6364) |
| The small options of the table above | [#6365](https://github.com/buster14a/buster/issues/6365) |
| [Compare with other linkers](#compare-with-other-linkers) | [#6367](https://github.com/buster14a/buster/issues/6367) |

### The inputs

- **`fetch-suite DEST [LINK...]`** unpacks the links that are named, or all.
- **One link can be fetched alone,** by one range request. Every 1 to 3 MB the archive has a point from which it can be
  unpacked: a decoder that starts there with an empty history gives the right bytes once the history it lacks is out of
  reach. So a fetch starts some MB early, and every file's hash decides. Clang release is about 115 MB this way.
- **A lock file** beside the others in `src/buster/tools/ci` pins the archive's length and MD5. For each link it has the
  byte range, where its first tar header is in the unpacked data, and a hash over sorted paths, types, link targets,
  modes and contents (SHA-256; the MD5 only says that the archive is Zenodo's). An entry that is no file, folder,
  symbolic link or GNU long name is refused, and so is a path twice, one that leaves the link's folder, or a link that
  points out of it.
- **A link appears whole or not at all:** it is unpacked into a folder beside its place, checked against the lock file,
  and then renamed. What a stopped fetch leaves behind never counts as a link.
- **`--archive FILE`** takes a local copy, since Zenodo refuses some networks.
- **It uses the system's zlib,** because `inflate.c` needs AVX-512.
- **Nothing is hosted again.** The inputs carry nine projects' licenses.

### The checks

`test-foreign-corpus --suite DIR [LINK...]` compares an output with lld's as the corpus test does
([guide](commands/foreign-corpus.md)), which has to get stricter first:

- **Symbol versions.** `.gnu.version_d` counts too. A row holds the version, whether it is the default one, and the library
  that an import comes from.
- **No open excuses.** Today any extra symbol and any extra GOT slot passes as documented. A symbol will pass only if the
  archive member that defines it was loaded, whose relative relocations are then counted, and a slot only if the output
  defines the symbol and nothing can replace it.
- **Any size.** Outputs lie on disk and are mapped. Rows are compact records, equal ones cancel, and names are read for
  the rest alone. Runs on 1, 3 and all lanes compare by SHA-256.
- **Contents, in part.** In sections that a global symbol outside COMDAT groups names, and whose name is once in the
  output, it takes the relocations and computes what each field should reach: direct ones, 64-bit addresses, and GOT loads
  and calls, relaxed or not. Thread-local accesses, merged constants and folded code are skipped and counted. The report
  says how much it covered.
- **The program starts,** or the library loads, in a folder of pinned Ubuntu 24.04 packages. Then it does a small piece of
  its work where that needs no display: Clang compiles a file, ClickHouse answers a query. Both are reported apart, since
  starting alone proves little.
- **What the contents check skips is tested elsewhere.** Each kind of field that it skips and the link uses needs a test
  of its own with a planted fault, in the corpus or in the feature's tests. A link that uses a kind without one isn't
  ranked.
- **A link doesn't depend on the machine.** It also runs in a user namespace that holds only its folder, the linker and
  the output, and gives the same bytes there.

A link is *validated* when all of that passes.

### Compare with other linkers

`wf_bench --linker peers` adds the other linkers to [#6322](https://github.com/buster14a/buster/pull/6322)'s command.

- **Equal work:** the same response file and environment for all, no daemon, and bald with `--no-incremental --cache=0`.
  Only validated outputs are ranked. A linker that doesn't do what the line asks is shown and not ranked, as wild is on
  Chromium release, which it links without folding.
- **A turn** removes the output, links, waits for the linker's leftover processes and for quiet CPUs, links again over that
  output, and waits again.
- **Two times:** until the caller gets control, which ranks, and until the last process is gone. A rank that differs is
  marked.
- **#5841's three modes:** default lanes, one lane on CPU 2, and one lane on any CPU.
- **A link counts** only if its processes read nothing from storage, by the kernel's `read_bytes` for them.
- **Rounds:** six. A row is the median over the rounds of the ratio within a round, and its interval goes from the
  smallest ratio to the largest: with six independent rounds it holds the true median in 97 of 100 cases. That is for
  one look after a fixed number of rounds. Each hold's median is reported too, so that a hold that differs shows. Six
  rounds rank linkers that differ by far more than 1%; a row whose interval includes 1 has no winner. Debug links on one
  lane get three rounds and only an output that isn't there before, shown as a range.
- **The 1% gate** takes the release links in a committed list. A link gets in if its smallest batch fits in a hold: 34 links
  with hashing and reading the inputs, the pauses and both output checks, measured as a whole. Their rounds add up over several
  holds, and a row decides from 20 rounds in at least two holds on. That isn't #6322's rule for stopping, so it is
  qualified by itself first, with two equal builds and planted delays, every look at a row counted. Until then these rows decide
  nothing. A row that is open after 80 rounds stays undecided, which is no pass, and a listed link that fails fails the gate.
- **The baseline** is the first such comparison, with `--time`'s stages and peak memory for every link that works.

## Later steps

| Step | Issue |
| --- | --- |
| [Compact relocations](#compact-relocations) | [#6368](https://github.com/buster14a/buster/issues/6368) |
| [Identical code folding](#identical-code-folding) | [#6369](https://github.com/buster14a/buster/issues/6369) |
| [The GDB index](#the-gdb-index) | [#6370](https://github.com/buster14a/buster/issues/6370) |
| [Section garbage collection](#section-garbage-collection) | [#6371](https://github.com/buster14a/buster/issues/6371) |
| [Version-script patterns](#version-script-patterns) | [#6372](https://github.com/buster14a/buster/issues/6372) |
| [`--build-id=sha1`](#--build-idsha1) | [#6373](https://github.com/buster14a/buster/issues/6373) |
| [AArch64](#aarch64) | [#6374](https://github.com/buster14a/buster/issues/6374) |

**Order:** compact relocations come first, since four links need them. Folding and the index follow in either order. The
three about speed depend on nothing, and the baseline says which comes first. Each keeps links that don't use it within 1%.

### Compact relocations

Clang's CREL (`SHT_CREL`, `-Wa,--crel`) stores a relocation in 3 to 4 bytes, not 24: a byte of flags with the low bits of
the distance from the one before, then the differences of symbol, type and addend that aren't zero, in LEB128.

- **The count** is in the section's first bytes. The header pass reads it, so that the tables can be sized.
- **Decoding in blocks:** 256 relocations go into the layout that the vector kernels read, on the lane's stack, right
  before a kernel runs. No expanded table is kept, which would be 4 GB for Chromium debug.
- **Debug sections** are read twice, by the check and by the writer, which may start anywhere. The check keeps the
  decoder's state every 32 KB of the section, the writer's unit of work.
- **The decoder** finds the ends of LEB128 numbers in 64 bytes at once. Where a relocation starts depends on the one
  before it: that chain is resolved by pointer jumping, or stays scalar if the 9700X says so. At 13 cycles a relocation,
  Chromium debug's take 50 ms on 8 lanes.
- **`-r`** writes ordinary relocations.

**Done when** the same source with and without `--crel` links to the same bytes on every path and lane count, broken
streams are refused, and Chromium's objects are read.

### Identical code folding

`--icf=all` keeps one of several functions that do the same. New file `linker/icf.c`, after garbage collection has marked.

1. **What may fold** is lld's rule: code, and constants whose address nothing compares by `.llvm_addrsig`. Never `.init`
   and `.fini`, sections named as a C identifier, or anything writable.
2. **A first hash** of each section: size, bytes, relocations (offset, kind, addend) and its unwind record. A section with
   a hash of its own is out, which most are.
3. **Refining:** a section's new key is its old group's number and what its relocations reach, until no group splits any
   more. With the old number in it, groups only ever split, so this ends, and functions that call each other in a circle
   fold too. What a relocation reaches is the group of the section there and the offset in it. A symbol that is compared
   as itself, never by its contents: one from a library, with its version; one that another module can replace; a
   thread-local one; and anything outside the sections that may fold.
4. **Comparing:** the sections of each final group are compared with the group's first: bytes, relocations by what they
   reach in the final groups, flags, alignment, and unwind records with their handlers. So a hash that collides folds
   nothing.
5. **Folding:** symbols move to the first section in link order. The others go as dead ones do, with their unwind records.
   Debug information that names them gets lld's tombstone.

**Done when** small programs fold as they should: functions that call each other in a circle, and pairs that differ in one
addend, one target, one handler or one symbol's version, which must not fold. Then Chromium release is validated, and what
it folds is what lld lists with `--print-icf-sections`.

### The GDB index

`--gdb-index` writes `.gdb_index`, version 7, so that GDB doesn't read all debug information at its start.

- **Names** come from `.debug_gnu_pubnames` and `.debug_gnu_pubtypes`, which then leave the output, as in lld and mold.
- **Units** come from `.debug_info`. **Address ranges** come from each unit's first entry, which needs `.debug_abbrev`, and
  then `.debug_ranges` with `.debug_addr`, or DWARF 5's `.debug_rnglists`. All of them are read decompressed and
  relocated, and dead code gives no range. Both links here have split DWARF 4; DWARF 5 and type units are covered too.
- **On the lanes:** each lane collects its units' names. They are joined by the hash partitions that symbol names use,
  and prefix sums place them. The size is known before the layout, the addresses are filled in after it.

**Done when** Chromium debug and LibreOffice debug are validated, and `llvm-dwarfdump --gdb-index` shows lld's units,
ranges and names.

### Section garbage collection

`linker/gc_link.c` runs on one lane. It marks from the roots, then copies every kept byte and adds each record to a new
link one at a time. At least 7 of the 21 links use `--gc-sections`.

- **Mark on the lanes,** with a shared bitset and a queue for each lane.
- **Copy nothing.** A dead section stays where it is, and the writer, literals, placement, debug information and unwind
  records skip it, as they skip a COMDAT group's losing copy.
- **Links without `--gc-sections`** must not pay for the test.

**Done when** the outputs are today's, byte for byte, and the stage gets faster with the lanes.

### Version-script patterns

TensorFlow has 24 global patterns and about 2.5 million symbols. Checking every pattern for each name used to
repeat the same work for visibility, version assignment and exports. Each lane now decides once for each of its
names. Export collection reads those decisions after the lanes join.

The linker looks up exact names in the name table (each version of a `.symver` name has an entry of its own there,
which finds them by their text instead), records the winning bare `*` and groups prefixes and suffixes
by their anchored byte. For the other patterns it takes a required literal run where possible. Three 64-byte
tables describe the first three bytes of all those runs. A bit in a table can stand for several runs. A short
run accepts any byte in the remaining positions.

One pass over a name tests 64 starts at a time. Byte permutes look up the three consecutive bytes at each
start, including starts in the last two positions of a block. Only hits need verification. For `*tensorflow*`
that is a byte comparison at the hit. For `*perftools*gputools*` the glob matcher checks the whole name once
on the first hit in its bucket. Patterns without a usable literal go straight to the glob matcher. The
[precedence rules](commands/foreign-driver.md) decide the winner independently of hit order.

On the 9700X, TensorFlow release took 1.32 s on eight lanes, down from 5.81 s with #6412 (medians of six
links each). The entire names phase took 94 ms and exports took 7 ms. Both phases include other work.
The [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-version-script-6372-2026-12-26)
has the measurements, output hashes and a replay of 1,500 generated scripts.

### `--build-id=sha1`

Firefox's three links and ClickHouse's two ask for it. `executable_build_id_digest_span` then reads the whole output again
on one thread. lld and mold hash pieces in parallel and then the hashes. The lanes will do that while they write, as for
buster's own hash. The ID's value changes once. The same goes for `--build-id=md5`.

### AArch64

Best after the linker is split into modules (Mod 4 of [#6269](https://github.com/buster14a/buster/issues/6269)), since most
x86-only code is in the writer. It follows [the targets' design](targets.md): constants, chosen when it is built.

1. **A description of the target** for the linker: machine, relocations, code of the PLT, pages, thread-local layout.
   x86-64's program stays the same *file*, which [`same-code`](commands/same-code.md) shows. AArch64's is a program of its
   own, which `buster-ld` starts for `-m aarch64linux`, or without `-m` when the first object is AArch64.
2. **Relocations, GOT, PLT, dynamic relocations, 64 KiB pages.** The sampled objects use 18 types: `ABS64`, `ABS32`,
   `PREL32`, `CALL26`, `JUMP26`, `ADR_PREL_PG_HI21`, `ADD_ABS_LO12_NC`, the five `LDST*_ABS_LO12_NC`, `ADR_GOT_PAGE`,
   `LD64_GOT_LO12_NC` and four of `TLSDESC`. The C runtime's objects add a few.
3. **Thread-local storage,** whose block follows the thread pointer here, and the notes and attributes for branch
   protection (`.note.gnu.property`, `SHT_AARCH64_ATTRIBUTES`).
4. **Islands for branches past ±128 MiB.** A branch out of reach goes to a small piece of code in reach that jumps on.

**Placing the islands,** for `CALL26` and `JUMP26`:

- Lay out all executable sections without islands, and set a margin M aside.
- On the lanes, mark every branch that is longer than 128 MiB − M. Count one entry for each island, target and addend.
- Add up the islands' bytes, each island rounded up to 64, and the alignment of every section that needs more than 64. If
  that is more than M, raise M to it and mark again. Marks only grow, so this ends.
- Place the islands at most 64 MiB apart. No distance grows by more than M, so a branch that wasn't marked stays in
  reach. A marked one has an island within 64 MiB and a section, which with M has to stay below 128 MiB.
- The writer still checks each branch's final distance, and fails the link rather than write a wrong one.

Shorter branches (`CONDBR19`, `TSTBR14`) can't use an island. Out of reach they are refused by name.

**Tests** run under `qemu-user` in a container and on GitHub's arm64 runners, as for the compiler's target. The three
links' programs start under a pinned static `qemu-aarch64`, with the same packages for arm64.

**Done when** the three links are validated, and both kinds of branch are right just inside and just outside the limit,
forwards and backwards, with islands between them and with a second marking.

## On the 9700X

- **Lock:** every hold stays under two minutes. A full comparison takes about three and a half hours of it on tmpfs, 50
  minutes of them for the default lanes, and an hour on ext4, where only the default lanes run. These are rough
  estimates from the published times. It is spread over days, the default lanes first.
- **A link over 100 s** fits no hold and is listed as not run.
- **Memory:** 43 GiB were available on December 24. TensorFlow debug needs about 37 for mold, and 47 when it writes over
  its last output on tmpfs, which is listed as not run.
- **The ext4 image** has 60 GB and takes one link at a time. The kernel starts writing back at about 4.5 GB, so the five
  larger outputs are marked there.

## Not planned

- **A CI job.** The links are too large for hosted runners, and CI shouldn't depend on Zenodo.
- **GNU ld and gold in the timings.** They take up to 93 s a link on the suite author's machine, and GNU ld can't do 7 of
  the 18 x86-64 links.
