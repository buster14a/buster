# Graft (`buster-wf-graft`)

A compile that keeps what the previous compile of the same unit already made. It is a layer over the
[wavefront engine](wavefront.md) (`src/buster/compiler/c_wavefront_graft*.c`, driver `tools/wavefront/wf_graft.c`):
a first build is a wavefront compile plus a list of its input files; the first build that finds a unit changed
compiles it again and records an index; from then on a build reads the inputs, finds what changed, compiles only
the changed function bodies with the same engine, and patches the object.

**The gate:** every object graft writes is byte for byte what `buster-wf-cc` writes for the same sources from
scratch. Whenever a check on the way cannot establish that, graft compiles the unit from scratch.

Measured results and their limits: [buster-performance, `graft-2026-12-13`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/graft-2026-12-13).
On the 9700X against `buster-wf-cc` from scratch, for sqlite3.c, RAD's unity build, Lua's 33 units and musl's
1,336, through the server: a build in which nothing changed is 11x to 27x faster with every input read and 44x
to 151x trusting stat; a build after an edit in one function 6.0x to 14.0x and 7.2x to 25.6x (sqlite3.c is the
7.2x: its one 9.5 MB file is read whole to find the edit). A first build, an edit outside every function and a
header every unit reads cost wavefront's time and 5% to 14% more. With one process per build the same edits are
4.3x to 12.7x and 6.5x to 19.3x, and the build that records a unit takes about twice wavefront's time.
A compile from scratch is not made faster by any of this.

## Tools

| Tool | Source | Purpose |
| --- | --- | --- |
| `buster-wf-graft` | `tools/wavefront/wf_graft.c` | `-c` driver with a cache directory; one unit or a batch |
| `wf_graft_gates` | `tools/wavefront/wf_graft_gates.c` | Gates: edits against a from-scratch reference, batches, renumbering, test programs |
| `buster-wf-graft-client` | `tools/wavefront/wf_graft_client.c` | The same command line, handed to a server that keeps the engine (below); becomes the driver when no server can be used |
| `wf_graft_bench` | `tools/wavefront/wf_graft_bench.c` | Timings: graft's cases against the reference driver, round by round, objects checked after every build |

```sh
clang -O3 -march=znver5 -fno-strict-aliasing -Wall -Wextra -Werror -static -Isrc tools/wavefront/wf_graft.c -o build/buster-wf-graft
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_graft_gates.c -o build/wf_graft_gates
clang -O2 -Wall -Wextra -Werror -static tools/wavefront/wf_graft_client.c -o build/buster-wf-graft-client
```

The recorder's hooks in the engine are macros that expand to nothing unless `BUSTER_WF_GRAFT` is 1, which only
`wf_graft.c` sets: `buster-wf-cc` and `buster-wf` compile the same code as without graft.

## Use

```sh
buster-wf-graft --graft-dir DIR [flags] -c unit.c -o unit.o      # one unit
buster-wf-graft --graft-dir DIR [flags] -c a.c b.c c.c           # a batch: a.o b.o c.o in the working directory
```

The flags are `buster-wf-cc`'s. Graft's own:

| Option | Meaning |
| --- | --- |
| `--graft-dir DIR` (or `BUSTER_GRAFT_DIR`) | The cache. Without it, or with `--graft-off` / `BUSTER_GRAFT_OFF`, the compile is a plain one. |
| `--graft-trust-stat` | An input whose size, time, inode and device are the recorded ones is not read. Without it every input is read and hashed. |
| `--graft-stats` | One line on stderr: what was done (`same`, `splice`, `full`, `refused`, `retry`, or a batch summary) and where the time went. |
| `--graft-no-splice` | Never patch: an edit recompiles the unit. |
| `--graft-record-all` | Give every unit an index at its first build (the census and `--graft-info` need one). |
| `--graft-info`, `--graft-census` | Print what the unit's index holds; for every function body, whether an edit inside it would be patched, and why not. |

The cache key is this build of the compiler, the working directory, every argument that is neither an input nor
the output nor graft's own, and the input. `SOURCE_DATE_EPOCH` pins `__DATE__` and `__TIME__` (graft builds only);
a unit that expands them is patched only while it is set to the recorded value.

## A unit's builds

- **First build.** A plain compile; the cache gets a manifest of the files it read (their identity, and their
  hash unless stat is trusted). Recording costs more than the compile it rides on (25.6 ms against 11.1 ms for
  sqlite3.c), so a build that no edit follows does not pay for it.
- **Nothing changed.** The manifest, or the index once there is one, is checked against the files, and the
  object against what the last build left at the output path.
- **First change.** The unit is compiled again, recorded: it gets its index. In a batch only a unit whose own
  file changed gets one.
- **Later changes** are patched by function where they can be (below), and otherwise the unit is compiled and
  recorded again.

The object lives in one place, the output path; the cache holds no copy. The index remembers which file it left
there (device, inode, size, modification and change time) and, unless stat is trusted, its hash: an output that
is gone or is another file means a compile from scratch. A patch writes the new object from the old one as it is
made: bytes that did not change go from the old object's mapping to the file with no copy between, the rest
through one 64 KB window. Where the cache and the output share a filesystem it is written over a spare file the
cache keeps (the object before last, whose pages already exist) and the two swap names in one step
(`renameat2`, `RENAME_EXCHANGE`); elsewhere it is written beside the output and renamed over it. Builds that use
the cache run with transparent huge pages off (`PR_SET_THP_DISABLE`): they touch little memory, and with huge
pages the kernel clears 2 MB for the first byte written to each fresh range, which was 31% of a small patch.

## The server

`buster-wf-graft-client` takes the driver's command line and hands it to a server that listens in the cache
directory (`DIR/server.sock`); it starts one when none answers (`buster-wf-graft --graft-serve DIR`, the driver
beside the client or `$BUSTER_GRAFT_BIN`). The server is one thread and takes one build at a time. What a build
saves is everything that does not depend on the edit: starting and ending a process that maps the index and sets
up an engine.

- **What the server compiles.** Only reduced units, with an engine it keeps from one patch to the next. Every
  other compile (a first build, a unit to record, text outside bodies) runs as a command of its own, this same
  driver, so what is compiled from scratch is compiled exactly as without a server.
- **After a reduced unit that did not end in a patch** the server starts over as a fresh process on the same
  socket: only successful compiles are ever followed by another in the same engine.
- **The object is patched where it lies.** The server keeps the index and the object of the unit it built last
  mapped, with where every item's bytes start in the object. An edit that changes a function's bytes and nothing
  about the object's symbols (the same symbols created in the same order, the same static data and bss lengths)
  is applied to the mapped object in place: the bytes past the function move as they are, the relocations and
  symbols past it get their new places, section-relative addends follow what they point at, and the section table
  is rewritten. Nothing else of the object is read or written. Any other edit makes the whole new object in
  memory, as the driver alone writes it to a file, and copies it over the old one. `--graft-stats` says which:
  `how=place`, `how=copy`, or `how=file` without a server.
- **While an object is being patched the index says so** (its dirty mark, set before the first byte is written
  and cleared when the index describes the new object); a build that finds the mark compiles from scratch. The
  object's times are set when the patch is whole, since a write through a mapping does not move them reliably.
  The file keeps its inode, as it does when a compiler writes over an object.
- **The server trusts the object by the identity the index records** (device, inode, size, both times) and takes
  no hash of it, with or without `--graft-trust-stat`. The driver alone still hashes it unless told to trust stat.
- **What a build mapped is let go after its answer is out**, and the kept geometry is brought up to date then.
  Before any command of its own runs, the server lets go of everything it keeps: that command may write it.
- **Recording is put off.** A compile the server asks for is plain (`--graft-defer-index`), and once its answer
  has gone out the server records the unit's index (`--graft-index`: compile with the recorder on, keep the index
  only if the object equals the one at the output path byte for byte, write no object). A build that arrives
  meanwhile waits for it. The first edit of a unit is then a patch like any other. In a batch only the unit whose
  own file changed is recorded, at that build, as without a server.
- **`--graft-sync`** returns once the server has nothing left to do; `wf_graft_bench --sync` uses it so that no
  build is timed while an earlier one's index is being recorded, and reports that work in rows of its own.
- **The client becomes the driver** whenever the server cannot be used: no cache directory, an option that is the
  driver's own (`--graft-off`, `--graft-info`, `--graft-census`, `--graft-record-all`, `--graft-no-splice`), a
  `WFG_` variable set, or no answer. A build never depends on a server being there.
- A server keeps one engine, set up with the flags of the first command it saw; a command with other flags is
  run as a command of its own. It exits when its socket is gone or replaced, or after ten minutes idle
  (`BUSTER_GRAFT_SERVER_IDLE_MS`). Builds started at once (`make -j`) wait for one another: it is one thread.

## How a unit is patched

1. **Record.** Hooks in the lexer, preprocessor and lowering record, per top-level item: its tokens after
   preprocessing as text (a function gives its signature), the names it declares and uses, the byte range of a
   function body, what it added to each section, the symbols it created; every `#define` and `#undef` on a clock
   that orders it against the bodies; every use of `__LINE__` and its kin; and what a body left behind for later
   code (below). Each input file is cut into segments, bodies and the text between them, with a 128-bit hash each.
   The files are all the engine opened (its header cache), which includes those reached by `#include_next`; at
   the end, what the logged directives say about every macro must be what the engine holds, or nothing of the
   unit is ever compiled alone.
2. **Verify.** Every segment is hashed again. Nothing changed: the object is current. Text outside bodies
   changed: compile from scratch. Bodies changed: those are the targets, with every later body of the same file
   that expands `__LINE__` when lines moved.
3. **Reduce.** For each target, the items before it that declare a name it mentions, and theirs, in their order,
   as recorded text; the macros that held where the target stands; `#line`; the body's bytes as they are in the
   file. An earlier body that left something behind for a name the target mentions joins as a *support body*.
4. **Compile and check.** The reduced unit goes through the same engine in the same process, recorded. The
   checks use what the engine did, not what the text looks like: each target compiled to exactly its slice; the
   environment held every name the bodies expanded to (if not, one more try with those names); no branch leaves
   its function; what every unedited body left behind equals the record.
5. **Patch.** The functions' bytes, relocations, strings, static data and symbols replace the old ones in the
   object: section contents shift, symbol and relocation tables are rebuilt in the engine's own order. The index
   is updated in place. The driver alone writes a whole new object beside the old one and swaps the two; a server
   edits the object where it lies (below).

### What a body can leave behind

The engine keeps one record per struct tag for the whole unit and appends the fields of every body a tag is given,
binds enumerators without scope, and keeps one type note per identifier. A function body can therefore change
what later code compiles to. Each such leak is recorded with a kind and a hash that does not depend on the unit
around the body. A target that names a leaked name gets the leaking bodies as support bodies. An edited body may
leave something else behind only where no other item names it.

### What is not patched

The unit is compiled from scratch when: text outside function bodies changed (a declaration, a macro, a header);
a body gains or changes a `#define`, `#undef`, `#include` or unbalanced `#pragma pack`; parentheses do not balance
in every branch of a body's conditionals; a body uses `__COUNTER__`, K&R parameters, a block-scope `extern`, a
name no declaration binds, or a local named like a file-scope typedef; a branch lands outside its function; the
unit has symbol aliases or `-include`; the recompile disagrees with the record anywhere. `--graft-census` counts
the bodies each rule holds back.

Not seen at all: a new header that an existing `#include` would now find earlier on the search path.

## Batches

A manifest per command lists every input file of every unit once, with a hash of the whole file. A build in
which nothing changed reads each file once (or stats it), checks that the objects are in place, and opens no
unit's index.

- A unit is first compiled **plainly**: all such units go through one engine in its batch mode, as
  `buster-wf-cc a.c b.c ...` does (the engine's preamble pool included: a unit whose leading `#include` block an
  earlier unit of the batch had starts from the state that block leaves), and nothing is recorded. Such a unit
  depends on its own file and on every file any unit opened.
- A unit gets an **index** when its own file is edited and nothing else changed for it; the edit after that is a
  patch. Units with an index are compiled in a process of their own, exactly as if named alone. More than eight
  at once are compiled plainly instead.
- A header edit recompiles the units that read it plainly and drops their indexes.
- A command with one unit is a batch of one until the unit has an index; whatever changes first gives it one.

A file written less than 10 ms before a build has no trusted identity: the build after it reads or compiles
once more.

## Gates

```sh
# Edits to one file of a unit: graft's object against the reference driver's, after every edit.
wf_graft_gates --graft build/buster-wf-graft --ref build/buster-wf-cc --work /dev/shm/gate --mutate FILE \
    --trials 400 --seed 7 --reset-every 50 --keep-going -- [flags] -c unit.c
# A batch under edits to its units and headers: every object after every build.
wf_graft_gates --batch-inputs units.txt --batch-headers headers.txt --graft build/buster-wf-graft --ref build/buster-wf-cc \
    --work /dev/shm/bgate --trials 300 --seed 3 --reset-every 15 --keep-going -- [flags]
# The object must not depend on how the engine numbers structs, array types and identifiers.
wf_graft_gates --renumber --graft build/buster-wf-graft --work /dev/shm/rn -- [flags] -c unit.c
# Programs under tests/graft return 0 when compiled right.
wf_graft_gates --run-dir tests/graft --graft build/buster-wf-graft --work /dev/shm/run
```

Two fixtures are for the first two gates. `tests/graft/edits/include_next_macro.c` (with `--mutate`) has bodies
that use macros a file reached by `#include_next` defines; `tests/graft/include_next/` (with `--batch-inputs` on
`area.c` and `edge.c`, `--batch-headers` on `far/shape.h`, and `-I.../near -I.../far`, all as absolute paths) has
a header only `#include_next` reaches. Both fail on a build whose file list leaves such files out.

The mutation gate's edits: a digit, a `;`, a newline, a statement, a statement with a line, a call to a new
function, a string, a deleted line; they also break the source, and then both compilers must fail or produce the
same object. One kind of broken source cannot be judged in a batch, and the batch gate counts it apart
(`reference-unstable`): the engine compiles some broken sources without failing and to bytes that depend on the
units before them (with a line deleted inside a call in Lua's `lua.c`, `buster-wf-cc` gives three different
`lua.o` for the unit alone, with one other unit, and in the full batch). The gate tells by compiling the unit
alone with the reference driver: a unit whose object alone is not its object in the batch is the engine's
disagreement with itself, not graft's with the engine. Every gate runs through the server as well, with
`--graft build/buster-wf-graft-client`. The edited files are restored at the end; run it on a copy of the tree when anything else reads it.
With `SOURCE_DATE_EPOCH` set, RAD's reference is the graft driver itself with `BUSTER_GRAFT_OFF=1`.

`--renumber` exists because a reduced unit numbers everything differently from the full unit: `WFG_STRUCT_BASE`,
`WFG_ARRAY_BASE` and `WFG_IDENT_BASE` start a numbering higher, and the object must stay the same.

## What the gates found in graft

The recorder took its files from the engine's reusable copies, and the engine keeps none for a file reached by
`#include_next` (how a compiler's `stdint.h` and `limits.h` hand over to the C library's). Every `#define` of
such a file was missing from the log, and the file from the unit's inputs. One edit in 6,880 of sqlite3.c showed
it: `powerOfTen` compiled alone had `UINT64_C` unexpanded, and inside a static initializer the engine takes
`UINT64_C(1)` as two elements, so its tables came out twice as long. The manifest of unrecorded units had the
same gap, and a change in such a file left objects stale. Both lists now come from every file the engine
opened, and the two fixtures above hold the cases.

## What the gates found in the engine

Four engine defects showed up as differences between two compiles of the same function or unit that should agree;
each is fixed in the engine and has a gate here:

- `if (p)` on a pointer to a struct depended on the struct's number (the type's struct-id bits were read as the
  i128 and bit-field flags): `--renumber`, `tests/graft/struct_pointer_branch.c`.
- A cached macro expansion plan whose dependency list overflowed stayed valid across `#define` and `#undef` of
  the macros it expands: `tests/graft/macro_list_redefined.c` fails from scratch without the fix.
- A branch to a label that is never placed (a body the parser could not follow) read the offset the label number
  last had in an earlier tile or unit; labels are zeroed when their numbers start over.
- In a process that compiles several units, `sizeof` of a string literal that came from a macro body could double
  or quadruple: the literal is copied into the source arena, lowering looks at the byte before it for an `L`, `u`
  or `U` prefix, and that byte could be what an earlier unit's source had left there. `buster-wf-cc` itself
  compiled Lua's `llex.c` differently after `lfunc.c`, an edited `lgc.c` and `liolib.c` than alone
  (`sizeof(LUA_ENV)` read 10). The byte ahead of a copy is zeroed now. The batch gate found it; the edit that
  shows it is in the measurement record.

Graft uses the engine only in the two ways the production driver does, one unit per process or one batch-mode
pass in a fresh process: recording several units in one engine was tried and dropped while the last defect was
still unexplained.

## Debugging

`WFG_DEBUG=1` prints why a body leaks, why an item cannot stand in an environment, and what a refusal was about;
`WFG_KEEP_MINI=path` keeps the reduced unit; `WFG_GATES_VERBOSE=1` (or `2`) prints each trial;
`WFG_GATES_KEEP=1` leaves a batch gate's edited sources in place after a mismatch.
