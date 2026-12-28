# Headers on demand: a Wavefront 0C redesign (blind entry for #4961)

Research branch for [#4961](https://github.com/buster14a/buster/issues/4961), measured against `main` at `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`.
No issue was claimed, no pull request opened, and no other participant's branch read.

## Result

A working prototype, on by default for batches in `buster-cc`. It does not reach 2x. It is **1.41x** faster on musl and **1.16x** on Lua, level
on c-testsuite, and changes nothing for a single file.

On the Ryzen 7 9700X, with the repository's `wf_bench --sweep`: cold processes, one thread, one process a corpus, eight code placements of each program, `main` at
the pinned revision, the prototype at `30687f2b3`. The slowest single placement of any corpus reads 1.0047, within the 1% gate. Instructions are exact counts under Pin.

| corpus | files | `main` | prototype | time ratio, lowest to highest placement | speedup | instructions, `main` to prototype | ratio |
|---|---:|---:|---:|---|---:|---:|---:|
| musl | 1,336 | 25.01 ms | 17.80 ms | 0.712 (0.707 to 0.716) | **1.41x** | 284.9 M to 174.2 M | 0.611 |
| Lua | 33 | 7.45 ms | 6.43 ms | 0.864 (0.860 to 0.871) | **1.16x** | 86.9 M to 69.8 M | 0.804 |
| c-testsuite | 220 | 2.42 ms | 2.41 ms | 0.997 (0.994 to 0.999) | level | 22.16 M to 21.68 M | 0.978 |
| `sqlite3.c` | 1 | 8.95 ms | 8.95 ms | 1.000 (0.991 to 1.004) | no change | 105.44 M to 105.50 M | 1.001 |
| `shell.c` | 1 | 3.38 ms | 3.38 ms | 0.999 (0.995 to 1.005) | no change | 39.03 M to 39.07 M | 1.001 |

These are times after a run of the same program. After another program's run musl reads 0.743, the others the same as above.

The RAD Debugger's three programs are left for the owner's qualification. The design is not active for a single file, and on a cloud VM (Sapphire Rapids, paired cold runs with
95% intervals) nothing moved:

| file | `main` | prototype | time ratio | instructions, `main` to prototype | ratio |
|---|---:|---:|---|---:|---:|
| `raddbg_main.c` | 84.94 ms | 84.60 ms | 0.993 [0.990, 1.001] | 514.2 M to 514.4 M | 1.000 |
| `radbin_main.c` | 24.17 ms | 24.12 ms | 0.998 [0.994, 1.001] | 129.3 M to 129.4 M | 1.001 |
| `lnk.c` | 30.99 ms | 30.93 ms | 0.998 [0.994, 1.003] | 161.4 M to 161.6 M | 1.001 |

**The first sweep found a regression.** At `56de30ac8` c-testsuite was 10% *slower* on the 9700X (1.100), Lua read 0.914 and musl 0.750. The VM had shown c-testsuite level. The 9700X's
kernel gives 2 MiB pages to every mapping unless told otherwise. `main` opts its tables out, and the new tables weren't: a run touched about fifty of their pages and cleared 12 MiB
for that. One `madvise` fixed it (`dc8b8cc07`). The numbers above are from after the fix.

The reuse is within one invocation, as `main`'s own batch mode has it: nothing is read from or written to a cache.

**Recommendation:** take the design for batches, and let it replace the preamble pool. Do not expect 2x from any one idea on the single files; the
arithmetic below says why.

## Where the time goes, and the ceiling

Costs per lowered token on pinned `main`. Instructions are exact. Mispredicts come from a modelled TAGE predictor (573 K on `sqlite3.c`, where the
9700X reads 649 K). Cycles use the records' price: 0.17 an instruction, 26 a mispredict, 8 an L1I miss.

| stage | `sqlite3.c`: instructions, mispredicts, cycles | `raddbg_main.c` | musl |
|---|---|---|---|
| lowering the bodies and declarations | 86.6, 0.542, 33.4 | 77.3, 0.168, 21.9 | 55.5, 0.167, 21.1 |
| macro expansion | 14.9, 0.083, 5.7 | 17.8, 0.040, 4.7 | 5.2, 0.026, 2.7 |
| directives | 11.9, 0.075, 4.7 | 5.8, 0.026, 2.0 | 15.4, 0.031, 5.0 |
| interning | 15.6, 0.046, 4.3 | 16.0, 0.035, 3.9 | 7.5, 0.015, 2.3 |
| lexing | 13.4, 0.064, 4.1 | 10.5, 0.017, 2.3 | 5.2, 0.008, 1.5 |
| encoding, ELF, structure | 10.3, 0.021, 2.3 | 7.4, 0.008, 1.6 | 5.2, 0.007, 2.0 |
| header replay, preamble pool, recording | 0.2, 0.001, 0.1 | 0.2, 0.000, 0.1 | 21.8, 0.042, 6.7 |
| resets, copies | 0.5, 0.002, 0.3 | 0.5, 0.001, 0.2 | 8.9, 0.024, 3.1 |
| **all** | **153.5, 0.833, 55.0** | **135.5, 0.297, 36.6** | **124.8, 0.320, 44.5** |

**A single file has no class of work worth 2x.** On `sqlite3.c`, 2x means removing 27.5 of 55.0 cycles a token. Every mispredict in the compiler
together is 21.7 (1.65x if free). Everything before lowering together is 18.9 (1.52x if free). Header declarations and macros that the file never
uses are 9.5% (1.10x if free). `raddbg_main.c` is flatter still: after `wf_eval_expr` (10%) and the lexer's core (6%), no function has more than 3.3%.

**On Zen 5 both builds mostly wait for instructions.** By the 9700X's counters, 47 to 54% of `main`'s dispatch slots get no instruction from the front end in the three
batches, and 51 to 55% of the prototype's. The back end holds up 11 to 17%. The prototype removes the work, not that share.

**In a batch the largest class is headers that a file doesn't use.** Counting what each file's own text names, transitively:

| corpus | header items needed, of those seen | header macros needed |
|---|---:|---:|
| c-testsuite | 143 of 12,873 | 8 of 18,109 |
| Lua | 2,807 of 18,893 | 2,649 of 37,562 |
| musl | 11,078 of 294,066 | 8,740 of 933,411 |

**The ceiling of the idea** is an oracle that leaves each file's text alone and cuts its headers down to what that text names. It is not a legal
design, since it skips reading the headers at all. In a few files the reduced headers changed the code; those are left out:

| corpus, same files in each column | `main` | prototype | oracle | share of the possible taken |
|---|---:|---:|---:|---:|
| musl, 1,275 files | 264.7 M | 162.2 M | 140.3 M | 82% |
| Lua, 29 files | 64.0 M | 50.0 M | 36.2 M | 51% |
| c-testsuite | 22.2 M | 21.7 M | 13.2 M | 5% |

The rest is mostly the first full reading of each header. The rules require it, because `main` diagnoses headers in full. With 33 or 220 files it
weighs a lot; with 1,336 it is spread thin. So this idea is bounded at 1.9x (musl), 1.8x (Lua) and 1.7x (c-testsuite) in instructions, and in
practice by how often a header comes back.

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

The code is `src/buster/compiler/demand.c` (2,141 lines) and the walk in `src/buster/compiler/pp.c`. The guide is
`docs/commands/wavefront-throughput.md`, "Headers on demand".

**What each step gave**, musl in millions of instructions: replay alone (`main --no-preamble-pool`) 402.2; with the preamble pool (`main`) 284.9;
declarations and macros on demand with the walk 188.7; kept includes 180.2; cheaper indexing 178.8; equal definitions shared 174.2. The prototype doesn't
use the pool. It also needs less memory (17.7 MiB in place of 31.6 on musl), but takes more page faults: 1,222 in place of 493 on the
9700X. Its kernel time there is still 22% lower.

## Checks

| check | result |
|---|---|
| Objects of all eight corpora, byte for byte | 1,593 of 1,594 equal |
| Random orders and random subsets of the three batches (120 batches, 36,502 objects) | equal but for `iconv.o`, 25 times |
| Generated headers and files, compared with `main` in objects, messages and exit codes: 3,600 batches on the final build, 26,172 objects, 293 batches with errors | no difference. Nor in 6,100 batches on the builds before it, since the one bug below |
| The three batches under 19 sets of options each, forced includes among them (19,247 objects) | no difference; two failing batches stop at another file, as explained below |
| The generator again, with very small tables, so that every limit is hit, and with all identifiers dropped every 23 files (1,400 batches) | no difference |
| `wf_gates`, all fifteen default gates, ASan, UBSan and LSan included | all pass. After the one-line page fix: build, self, ctest, lua and musl again |
| `wf_gates --only msan,equiv,tsan` | all pass |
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
| Other page sizes for `main`'s own tables | On the VM, a bare process that touches as much memory needs 1.2 to 1.4 of c-testsuite's 6 ms. 4 KiB pages in place of 2 MiB ones changed nothing |
| A profile-guided build or layout | Already measured: 0.6% from clang's (#5248), 1.3% from BOLT (`wavefront-5822-multi-token-lowerer-2026-12-22`) |
| Remove one overhead that all code shares | There is none. Pushes and pops are 5 to 7% of instructions, stack loads 5 to 6%, register moves about 10%, loads of engine pointers 1 to 2% |

## Recommendation

1. **Qualify this branch on the 9700X** with `wf_bench --sweep` over all eight corpora. Five of them are measured above; the RAD Debugger's three are not.
2. **If it holds, finish it as a replacement of the preamble pool.** That pool is 31 functions and 3,218 lines, about what this
   change adds. What is missing for that: note each entered header for `-MD`, turn the mode on in `buster-wf` and `buster-opt`, and port the fuzzer to C as a
   `wf_gates` fixture.
3. **Look for the next gain in the instruction cache, not in tokens.** Half of the dispatch slots are empty for want of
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
- `pmu`: the software counters, a Pin tool. `spmu.py`, `pm.sh`: run it and compare two builds by function. `stages.py`: the table by stage.
- `oracle_env.py`, `oracle_bodies.py`: the source trees behind the bounds.

Results, in `research/wavefront-0c/results`: `9700x` has both sweeps' tables, their manifests and the counters; `vm` has the VM's raw samples and placements;
`stages.md` has the costs by stage for all corpora. The second sweep's raw samples are on the 9700X, in
`~/buster-fast-bench/claude-4961-sweep-dfd20d251ac6bdeb`.

Records read before designing, all in `buster-performance`: those of #4961 up to 26 December 2026, among them `wavefront-4961-strict-10x-2026-12-26` (its best
complete design gave 1.044x) and `wavefront-arch-10x-search-2026-12-26`.
