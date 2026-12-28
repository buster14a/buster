# Headers on demand: a Wavefront 0C redesign (blind entry for #4961)

Research branch for [#4961](https://github.com/buster14a/buster/issues/4961), measured against `main` at `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`.
No issue was claimed, no pull request opened, and no other participant's work read. The 9700X's queue shows who holds the lock, by title; one title was another entry's, and nothing of
it was opened.

## Result

A working prototype, on by default for batches in `buster-cc`. It is **1.4x** faster on musl and **1.16x** on Lua, level on c-testsuite, and changes
nothing for a single file. It does not reach 2x, and the measured ceilings below say that no design of its kind can.

**On the cloud machine, all eight corpora.** The repository's own `wf_bench --sweep` in its trial mode: cold processes, one thread, one process a corpus, `main` at the pinned revision, the
final code (`0d3fa5eb9`) at eight code placements. Instructions are exact counts under Pin. The result, the ceilings and the recommendation
stand on this machine alone; the few side findings that rest on the 9700X say so.

| corpus | files | `main` | prototype | time ratio, lowest to highest placement | speedup | instructions, `main` to prototype | ratio |
|---|---:|---:|---:|---|---:|---:|---:|
| musl | 1,336 | 65.24 ms | 45.09 ms | 0.691 (0.685 to 0.699) | **1.45x** | 284.9 M to 173.8 M | 0.610 |
| Lua | 33 | 18.30 ms | 15.52 ms | 0.848 (0.841 to 0.856) | **1.18x** | 86.9 M to 69.6 M | 0.801 |
| c-testsuite | 220 | 6.43 ms | 6.43 ms | 1.000 (0.989 to 1.007) | level | 22.16 M to 21.68 M | 0.978 |
| `sqlite3.c` | 1 | 21.49 ms | 21.39 ms | 0.996 (0.973 to 1.004) | no change | 105.44 M to 105.50 M | 1.001 |
| `shell.c` | 1 | 7.58 ms | 7.54 ms | 0.995 (0.989 to 1.001) | no change | 39.03 M to 39.07 M | 1.001 |
| `raddbg_main.c` | 1 | 85.46 ms | 85.15 ms | 0.996 (0.985 to 1.004) | no change | 514.2 M to 514.4 M | 1.000 |
| `radbin_main.c` | 1 | 25.41 ms | 25.36 ms | 0.998 (0.990 to 1.007) | no change | 129.3 M to 129.4 M | 1.001 |
| `lnk.c` | 1 | 32.51 ms | 32.46 ms | 0.999 (0.994 to 1.003) | no change | 161.4 M to 161.6 M | 1.001 |

**On the Ryzen 7 9700X, in addition.** The goal ruled that machine out; the owner lifted this during the session and decided that these results stay. The same harness, five corpora, every run under the shared lock. The slowest
single placement reads 1.0049, within the 1% gate.

| corpus | `main` | prototype | time ratio, lowest to highest placement | speedup |
|---|---:|---:|---|---:|
| musl | 25.08 ms | 17.89 ms | 0.713 (0.711 to 0.716) | **1.40x** |
| Lua | 7.46 ms | 6.41 ms | 0.859 (0.857 to 0.861) | **1.16x** |
| c-testsuite | 2.43 ms | 2.42 ms | 0.997 (0.990 to 0.999) | level |
| `sqlite3.c` | 8.99 ms | 8.99 ms | 1.000 (0.996 to 1.002) | no change |
| `shell.c` | 3.38 ms | 3.38 ms | 1.000 (0.995 to 1.005) | no change |

After another program's run musl reads 0.744 there, the others the same. The RAD Debugger's three programs are left for the owner's qualification; by counters at one placement their
cycles read 0.983 to 0.988 of `main`'s.

**The first sweep found a regression.** At `56de30ac8` c-testsuite was 10% *slower* on the 9700X (1.100), Lua read 0.914 and musl 0.750. The VM had shown c-testsuite level. The 9700X's
kernel gives 2 MiB pages to every mapping unless told otherwise; with the same setting the VM shows it too. `main` opts its tables out, and the new tables weren't: a run touched about fifty of their pages and cleared 12 MiB
for that. One `madvise` fixed it (`dc8b8cc07`). The numbers above are from after the fix.

The reuse is within one invocation, as `main`'s own batch mode has it: nothing is read from or written to a cache.

**Recommendation:** take the design for batches, and let it replace the preamble pool. Do not expect 2x from any one idea on the single files; the
arithmetic below says why.

## The ceiling, measured

Measured twice, with the same outcome: in time and exact instructions on the cloud machine alone (`research/wavefront-0c/results/vm/ceilings.md`), and in total cycles, user and
kernel, on the 9700X (`research/wavefront-0c/results/9700x/ceilings.md`).

**Batches: 2x is out of reach for any design that attacks headers, and headers are the largest class.**

| batch | where | prototype | bound by an oracle | bound by the prototype's own profile | if unused headers cost nothing (not legal) |
|---|---|---:|---:|---:|---:|
| musl | cloud, time | 1.45x | **1.66x** | | 1.93x |
| | 9700X, cycles | 1.40x | **1.63x** | **1.71x** | 1.87 to 1.96x |
| Lua | cloud, time | 1.17x | **1.38x** | | 1.87x |
| | 9700X, cycles | 1.16x | **1.38x** | **1.43x** | 1.81 to 1.85x |
| c-testsuite | cloud, time | level | **1.18x** | | 1.67x |
| | 9700X, cycles | level | **1.21x** | **1.16x** | 1.58 to 1.68x |

- **The oracle** cuts each file's headers down to what the file's text names, transitively, and leaves the text alone. `main` compiles that, and reading each header of the batch
  once is added, which diagnostics require of any design. In a few files the reduced headers changed the code; those are left out.
- **The second bound** takes the prototype and removes every cycle that it spends on managing headers. It has none of the oracle's own cost, which reads the needed
  declarations as text in every file.
- **The last column** is an imaginary compiler that gets all headers for nothing. Even that one stays below 2x on every batch.
- **By instructions alone** musl could just pass 2x: 2.04x if all bookkeeping were free. Time doesn't follow, because the instructions that vanish are cheaper than the rest and the
  kernel's part stays.
- **Reading a header once has no single waste to remove.** On the 9700X it costs 10.1 M cycles for musl's headers, 6.0 M for Lua's and 3.2 M for c-testsuite's. In Lua's, the largest of its
  functions has 9% of it and the third largest 6%.

To double musl, a design would have to reach the first bound *and* cut a quarter of the work on the files' own text. For Lua it is half, for c-testsuite 85%.

**Single files: no class of work is worth 2x, even at no cost at all.** The first figure of each pair is from the cloud machine: exact instructions for the first two columns, modelled for the
third, time for the last. The second is from pinned `main`'s own cycle counters by stage on the 9700X.

| file | all function bodies free | lexing, interning and preprocessing all free | no branch ever mispredicted | unused headers free (not legal) |
|---|---:|---:|---:|---:|
| `sqlite3.c` | 1.90x, 1.97x | 1.57x, 1.65x | 1.65x, 1.55 to 1.94x | 1.12x, 1.15x |
| `shell.c` | 1.84x, 1.71x | 1.62x, 1.86x | 1.54x, 1.50 to 1.83x | 1.41x, 1.45x |
| `radbin_main.c` | 1.45x, 1.44x | 1.92x, 2.33x | 1.34x, 1.35 to 1.55x | 1.39x, 1.41x |
| `lnk.c` | 1.63x, 1.70x | 1.71x, 1.88x | 1.38x, 1.39 to 1.63x | 1.30x, 1.30x |
| `raddbg_main.c` | 1.58x, 1.62x | 1.59x, 1.79x | 1.27x, 1.26 to 1.40x | not made |

With the encoding of their code free as well, the bodies of `sqlite3.c` would give 2.11x and those of `shell.c` 2.00x in instructions: a compiler that turns functions into machine code
for nothing. A single file reads each header once already, so it has nothing to share. The one entry above 2x needs `radbin_main.c` to be compiled without lexing, interning or
preprocessing it. The best complete design in the earlier records gave 1.044x.

**Why headers are the class to attack.** Counting what each file's own text names, transitively:

| corpus | header items needed, of those seen | header macros needed |
|---|---:|---:|
| c-testsuite | 143 of 12,873 | 8 of 18,109 |
| Lua | 2,807 of 18,893 | 2,649 of 37,562 |
| musl | 11,078 of 294,066 | 8,740 of 933,411 |

**On Zen 5 both builds mostly wait for instructions** (9700X only). 47 to 54% of `main`'s dispatch slots get no instruction from the front end in the three batches, 34 to 48% in the single
files, and 51 to 55% of the prototype's. The back end holds up 11 to 17%. The prototype removes work, not that share.

Costs by stage and per token for every corpus, exact in instructions and modelled in mispredicts, are in `research/wavefront-0c/results/stages.md`.

## The design

`main` handles a header in a batch by replaying it: it copies the header's tokens and macros into each file that includes it, then structures, types
and binds all of it again, or restores a snapshot of that state (the preamble pool). Both cost in proportion to the header, not to its use.

The prototype turns that around. A header is read in full once, with every check that `main` makes. After that its declarations and macros stay in the
process as entities, and a later `#include` only switches them on.

1. **Declarations wait.** A header's tokens are split into *items*, one declaration each, and indexed by the names that they declare. Before a tile is
   lowered, a vector scan collects the names in it that some active item declares, follows what those items mention in turn, and inserts these
   items where the header had them. The lowering sees `main`'s token stream without the declarations that nothing names. On musl it lowers 0.75 M
   tokens in place of 2.28 M, on Lua 0.30 M in place of 0.56 M.
2. **Macros wait.** An `#include` sets bits that say which names are macros, a few words at a time. Every test of a name is exact. The definition
   itself is filled in at the first use, through one accessor.
3. **An `#include` runs as a small program**, not as text: test the words of names that the header's conditions read, set its macros' words, mark its
   items active, skip a nested header whose guard is defined. musl's `alltypes.h`, which hands out types by request, is one mask operation.
4. **A whole `#include` is kept by state.** The preprocessor's state after a file's own `#include` depends only on the state before it. States are
   numbered by a hash over the file's own macro lines and headers. The second walk from one state is kept as one merged effect.

It is safe for the same reason in each case: what can't be proved harmless doesn't wait. A stretch of header with a `#pragma`, an attribute that acts
without a mention, or a declaration whose types aren't all known is replayed in full, as before. That is exactly what `main` diagnoses in a declaration that
nothing uses. A file that fails is compiled again the ordinary way, so its messages are `main`'s.

The code is `src/buster/compiler/demand.c` (2,243 lines) and the walk in `src/buster/compiler/pp.c`. The guide is
`docs/commands/wavefront-throughput.md`, "Headers on demand".

**What each step gave**, musl in millions of instructions: replay alone (`main --no-preamble-pool`) 402.2; with the preamble pool (`main`) 284.9;
declarations and macros on demand with the walk 188.7; kept includes 180.2; cheaper indexing 178.8; equal definitions shared 174.2; each item's names looked up once 173.8. The prototype doesn't
use the pool. It also needs less memory (17.7 MiB in place of 31.6 on musl), but takes more page faults: 1,222 in place of 493 on the
9700X. Its kernel time there is still 22% lower.

## Checks

| check | result |
|---|---|
| Objects of all eight corpora, byte for byte | 1,593 of 1,594 equal |
| Random orders and random subsets of the three batches (156 batches, 46,808 objects) | equal but for `iconv.o`, 31 times |
| Generated headers and files, compared with `main` in objects, messages and exit codes: 2,000 batches on the final code, 14,427 objects, 171 batches with errors | no difference. Nor in 9,700 batches on the builds before it, since the one bug below |
| The three batches under 19 sets of options each, forced includes among them (19,247 objects) | no difference; two failing batches stop at another file, as explained below |
| The generator again, with very small tables, so that every limit is hit, and with all identifiers dropped every 23 files (2,150 batches) | no difference |
| `wf_gates`, all fifteen default gates, ASan, UBSan and LSan included | all pass on the final code |
| `wf_gates --only msan,equiv,tsan` | all pass on the final code |
| `wf_gates --arch v3`, the AVX2 version: build, self, ctest, lua, musl, san | all pass |
| The rules for returns, inventory and the vector layer; the module table | pass; the table has the same 3 findings as `main` here |

**The one different object** is musl's `iconv.o`. The file spans two tiles, and its second tile is the first to name some header functions. Their
symbols are created later, so the string table lists them in another order. Code, data, symbols and relocations are the same.

**One difference in errors:** in a batch of 256 files or more, `main` sorts the files by their includes, so the first error reported can be a later file's. The prototype
keeps the given order, as `main --no-preamble-pool` does. With that option both write the same objects and messages.

The fuzzer found one real bug during the work, a waiting macro that did not replace a different definition from the file's own text. It is fixed, and the
generator now covers that case.

## What it does not do

- **One process a file gains nothing.** Every header is then read for the first time. This is how most build systems call a compiler, and it is far
  slower to begin with: on the VM, musl takes 870 ms that way and 50 ms as one batch on `main`. Compiling a project in one invocation is the one lever here
  worth more than 2x, and `main` has it already.
- **Small batches gain little.** On random musl files, in instructions: 8 files, 1.01; 32 files, 0.89; 128 files, 0.71; 400 files, 0.61. The order
  doesn't matter to it, as it does to the preamble pool: with musl shuffled the ratio is 0.56.
- It is off with depfiles (`-MD`), with a manifest and in `buster-wf` and `buster-opt`. Those still use the preamble pool.

## Rejected alternatives

| idea | why not |
|---|---|
| Skip function bodies that nothing calls | 39% of `radbin_main.c`'s tokens are such bodies, but they cost 22 instructions each, not 130. Blanking them in the source saves 5.5%, 4.4% on `lnk.c`, 2.1% on `raddbg_main.c` |
| Leave header declarations of a single file unlowered at first sight | Lowering them is 4.6% of `radbin_main.c`, 3.8% of `lnk.c`, 2.3% of `shell.c`, 1.1% of `sqlite3.c`. The rest of a header's cost is reading it, which diagnostics require |
| The same for the file's own declarations | All work at file scope, needed or not, is 7 to 11% of the single files |
| One shared environment of lowered bindings for all files | Cheaper still, but a later header can complete a struct or merge a redeclaration, and that would leak between files |
| Record the exact trace of each `#include` | musl's 2,749 includes gave 694 different traces. It was built, measured and replaced by the walk |
| A trie over `#include` prefixes | 1,478 of musl's 3,181 steps are new, and all 358 of Lua's |
| Reuse the lowering of repeated statements | Already refuted: 27 to 36% of `sqlite3.c`'s body tokens repeat, worth 1 to 3% (`wavefront-4961-unit-template-census-2026-12-21`) |
| Process several files a phase at a time, for the instruction cache | An instruction of musl takes 5 to 17% longer than one of `sqlite3.c` on the VM, file I/O taken out, which bounds it there. Not tried on Zen 5, where half of the dispatch slots wait for instructions |
| 4 KiB pages in place of 2 MiB ones everywhere | On the 9700X 1 to 6% slower on all five corpora tried |
| Keep lowered header declarations between files | Lowering them again is 5.5 of musl's 174 M instructions |
| Many small files in one tile | An empty file costs 3,600 instructions, 3% of what a file of musl costs |
| Number include states by the set of active headers, not their order | musl 1,402 includes taken whole in place of 1,386, Lua and c-testsuite none more |
| A profile-guided build or layout | Already measured: 0.6% from clang's (#5248), 1.3% from BOLT (`wavefront-5822-multi-token-lowerer-2026-12-22`) |
| Remove one overhead that all code shares | There is none. Pushes and pops are 5 to 7% of instructions, stack loads 5 to 6%, register moves about 10%, loads of engine pointers 1 to 2% |

## Recommendation

1. **Qualify this branch on the 9700X** with `wf_bench --sweep` over all eight corpora. Five of them are measured above; the RAD Debugger's three are not.
2. **If it holds, finish it as a replacement of the preamble pool.** That pool is 31 functions and 3,218 lines, about what this
   change adds. What is missing for that: note each entered header for `-MD`, turn the mode on in `buster-wf` and `buster-opt`, and port the fuzzer to C as a
   `wf_gates` fixture.
3. **Finish the bookkeeping only as far as it pays.** It is 18% of the prototype's cycles on musl and 19% on Lua. The largest known waste is the recorder's table of name strings, which
   persistent identifiers make unnecessary: about 1% on c-testsuite and less on the others.
4. **Look for the next gain in the instruction cache, not in tokens.** Half of the dispatch slots are empty for want of
   instructions, in `main` and in the prototype. That is where a design for single files has to start. The architecture search of 26 December came to the same conclusion.

## Reproduce

In a checkout of this branch, on any host with AVX-512 and network access (about 100 seconds; `PIN_KIT` adds the instruction counts):

```sh
CL=/path/to/clang-23.1.4/bin/clang PIN_KIT=/path/to/pin research/wavefront-0c/tools/reproduce.sh /tmp/wf0c 30 1
```

It builds pinned `main` and the head with the production flags, fetches the pinned inputs, compares all objects and times both cold. Tools, all in
`research/wavefront-0c/tools`:

- `xcold.c`: the cold timer. `objcmp.py`: objects against `main`. `shufcmp.py`: random orders and subsets. `flagcmp.py`: other options.
  `fuzz_headers.py`: the generator of headers.
- `counters.sh`: Zen 5's counters for whole batches. `sweeptable.py`: the times behind a sweep's table.
- `localceiling.py`: the ceilings of the cloud machine. `pmu/inside.cpp`: a Pin tool that counts what runs inside given functions.
- `pmu`: the software counters, a Pin tool. `spmu.py`, `pm.sh`: run it and compare two builds by function. `stages.py`: the table by stage.
- `oracle_env.py`, `oracle_bodies.py`: the source trees behind the bounds.

Results, in `research/wavefront-0c/results`: `vm` has the cloud machine's final sweep, ceilings and raw samples; `9700x` has its three sweeps, the counters and the ceilings;
`stages.md` has the costs by stage for all corpora. The final sweep's raw samples are on the 9700X, in
`~/buster-fast-bench/claude-4961-sweep-8d45e677d3ed3f62`.

Records read before designing, all in `buster-performance`: those of #4961 up to 26 December 2026, among them `wavefront-4961-strict-10x-2026-12-26` (its best
complete design gave 1.044x) and `wavefront-arch-10x-search-2026-12-26`.
