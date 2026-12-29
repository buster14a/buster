# Wavefront real-project qualification

**Plan for [#5630], under [#4961].** Start with [Lua 5.4.8](#lua-first-pass). Compile 33 units singly and in a
batch with the same production compiler, then link the same objects in three orders with two linkers. Require
**33 production byte matches, 33 separate cross-driver matches, 12 links and 60 verified executions**.
A missing result prevents qualification.

All new profiles are unverified. The [tracker baseline `06f4a85b3`][base] and [later musl revision][musl] describe
the harness. This plan changes no CI checks. The [Wavefront guide](commands/wavefront.md#wf_gates) covers the
commands available today.

## Order of work

| Priority | Start with | First decision |
| --- | --- | --- |
| 1 | [Q01] Lua expectations | Reject an omission hidden by a duplicate. Give Q02 the reviewed Lua keys and checker fixtures. |
| 2 | [Q02] Lua compiler, linker and order | Verify objects, then the four alphabetical cells, then reverse and shuffle. Give Q04 all 12 executable identities. |
| 3 | [Q03] M0 selection, alongside Q02 | Show that a successful subset fails full reconciliation. |
| 4 | [Q05] SQLite, [Q06] diagnostics, [Q09] state reuse | Check persistence, required diagnostics and engine restoration independently. |
| 5 | [Q04] upstream Lua, [Q07] torture cases, [Q08] generated C | Replay each frozen selection and its oracle offline before expanding it. |
| 6 | [Q11] static zlib, then [Q13] libpng | Verify reciprocal decoding. Give Q13 the two qualified archives and matching headers for pixel checks. |
| 7 | [Q12] selected musl calls and [Q14] static PCRE2 | Prove which definitions and features actually ran. |

Only **Q01 → Q02**, **Q02 → Q04** and **Q11 → Q13** require another issue's artifacts. Use Q01's report fields
throughout. Input review, reference builds and fixture design can proceed independently, including musl and PCRE2.
[Q10] is an independent advisory calibration proposal. Use the [project ranking](#choose-the-next-project) for
breadth and the [promotion criteria](#independent-checks-and-promotion) for deciding when to expand.

## What passes independently

For each admitted Linux x86-64 configuration, first establish the oracle with **C** (pinned Clang `-O0`) and
**E** (the independent external linker). Compile the same C sources with **W** (default `buster-cc`), then reuse
both producers' objects with **B** (the tested `buster-ld`). Run the named oracle in every claimed cell.

| Cell or comparison | Claim it can support | Required evidence |
| --- | --- | --- |
| C-E | Reference is reproducible | The declared fixture, upstream assertions or reviewed expected output agree with the reference. Stop the affected comparisons on reference drift. |
| W-E against C-E | Default compiler | Fresh objects from the declared units, promised diagnostics and determinism, then the same defined observations through E. Identify both sides of any mixed ABI call. |
| C-B against C-E | Linker on independent objects | Reuse the identical Clang object digests in the same order. Check selected definitions, relocations, ABI, runtime dependencies and output. |
| W-B against W-E | Linker on Wavefront objects and integration | Change only the linker. Require the same resolution checks and observed behaviour. A joint success alone cannot isolate either component. |

Keep [foreign-corpus](commands/foreign-corpus.md) evidence with its actual compiler, linkers and output kind.
Its SQLite and Lua profiles test the linker. Buster's compressed-debug readers give no upstream library build credit.

**Optimized native code is a separate claim.** The [default CLI](../src/buster/compiler/cli.c) ignores ordinary
`-O` levels. Record actual [`--wf-opt` dispatch](../src/buster/app/cc.c), capture, covered/total functions and
body tokens, B1 IR verification, interpreter results, B2 certificates, native emission, link and observed execution
separately. Record [fallback](../src/buster/compiler/opt/capture.c) counts, reasons and the first unsupported
function. Compatibility output and expected `--opt-strict` refusals verify their respective contracts. Require
strict zero fallback, proven native code and matching output per claimed case before counting `-O1+` execution.
If only a subset qualifies, list its IDs. Report runtime, size and stack use separately from compile cost. See
[#5520], [#5521], [#5523], [#5524] and the [correctness architecture](correctness-architecture.md).

## Freeze the contract before the candidate runs

1. **Admit inputs.** Pin the source revision and digests, notices and redistribution rights for source, fixtures
   and generated data, generators, headers, feature probes, tool paths and hashes, target ABI, ordered flags,
   environment, limits, cases, oracle and permitted normalization. Record external helpers and every excluded
   feature. Reuse the [hosted bundle](ci.md#wavefront-gates-on-hosted-runners) where available. Replay offline in
   fresh directories. Missing rights, tools or inputs block admission. Reject network fetches during replay,
   cached results, undeclared system libraries and substitutions for the tested program or compiler.
2. **Freeze expected keys independently.** Review the source inventory and expand the declared axes before looking
   at runner output. Directory discovery, successful commands and surviving artifacts cannot define expectations.
   Each key names profile revision, suite, unit or case, configuration, producer and effective mode, stage and,
   where applicable, linker, order and variant. Bind parents, applicability, required outcome and oracle to each.
3. **Record one attempt.** Bind the tested and harness commits, schema, profile and input digests to a fresh attempt
   ID. Save actual argv, process status or signal, timeout, both streams and comparison verdict for each key.
   Preserve evidence before log reuse or cleanup. Follow parent IDs and hashes from source to object, archive
   member, executable and run. For [manifest batches](commands/wavefront.md#batch-manifest-5307), join `WFREP001`
   by request ID and ordinal. Check requested depfiles and cleanup. Mark positional batch results missing
   where there is no evidence for the unit.
4. **Reconcile before counting.** Require exactly one final record per expected key, no extras, every required
   outcome met, valid parents and no undeclared fallback. A missing report, silent skip, cancellation or empty
   applicable set cannot pass. A retry is a new attempt. Preserve the first failure and mark dependent keys
   blocked with the specific parent. Retain independent results.

Report raw distinct cases, predeclared exclusions, applicable, attempted, verified, failed, unsupported, blocked,
unstarted, cancelled, missing and fallback counts per stage. Keep process outcome separate from verdict, especially
for expected diagnostics. Exclusions need a predicate, evidence, owner and review date. In-scope unsupported cases
and known failures stay in the denominator. Count a case once at its highest verified stage. Aliases, controls,
repeats and matrix cells do not add unique cases or projects.

## Lua first pass

At the [baseline][lua-gate], `wf_gate_lua` discovers files and compares a **`buster-wf` batch** with
**`buster-cc` singles**. By default it links Clang and the test driver batch alphabetically through `clang -no-pie`,
then links only the test driver batch in reverse and shuffled order through Buster. That gives four links and up
to 20 executions. Linker and order change together. The new profile adds eight combinations and explicitly uses
the production batch for W. Rerun all twelve.

### Q01 · Independent inventory

For `lua548-matrix-v1`, take `src/<ID>.c` in the following bytewise order (A), excluding `luac.c`. Check against
the [pinned archive][lua-input] and [M0's explicit list][m0]. Reject drift.

```text
lapi lauxlib lbaselib lcode lcorolib lctype ldblib ldebug ldo ldump lfunc
lgc linit liolib llex lmathlib lmem loadlib lobject lopcodes loslib lparser
lstate lstring lstrlib ltable ltablib ltm lua lundump lutf8lib lvm lzio
```

| Input | SHA-256 |
| --- | --- |
| `lua-5.4.8.tar.gz` | `4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae` |
| List of 33 source and 27 header digests, paths relative to the extracted root | `c0f8a343fa05e72b73ab05f702d05c33e35a914fc49dc08889f823da782e4859` |
| List of digests for the five [local scripts](../src/samples/compiler/lua), paths relative to the repo root | `d3dabad941681937d4a5bf91d6f51de5c41210ded60357a0a926ae550b07da6c` |

Hash each list as GNU `sha256sum` output in `LC_ALL=C` path order (lowercase hex, two spaces, path, LF).
Use the selected C files and all `src/*.h` together for the first list, `src/samples/compiler/lua/*.lua` for the second.

| Required keys | Expansion | Verdict |
| --- | --- | --- |
| 132 objects | 33 × (production single, production batch, `buster-wf` batch, Clang single) | Fresh object per unit and route, even when one process serves many units |
| 33 production comparisons | Each `buster-cc` single vs its `buster-cc` batch object | Byte-identical |
| 33 cross-driver comparisons | Each production single vs its `buster-wf` batch object | Byte-identical |
| 12 links | Two producers × two linkers × three orders | Exact inputs and fresh executable per cell |
| 60 runs | Each executable × five script IDs below | Verified status and both streams, reference included |

**270 required keys.** First reconcile a complete synthetic attempt. Then replace `W-B-R/calls` with a second
`W-B-R/tables`. Require both the missing and duplicate IDs even though the total is still 270. Separately reject
a changed producer, flags or stream, stale object, truncated batch, extra ID and cancelled attempt. Checker fixtures
earn no project credit.

### Q02 · Change one axis at a time

Use `-w -std=gnu99 -DLUA_COMPAT_5_3 -DLUA_USE_LINUX -c` with identical paths and headers. Pin [Clang 23.1.4][tools]
at `-O0`. Verify both parity families first. Freeze two unit-to-object digest lists, W from production batch and C
from Clang singles. Never rebuild between cells. Complete the alphabetical column first, then reverse, then shuffle.

| Producer and linker | A | R | S |
| --- | --- | --- | --- |
| Clang, external | C-E-A | C-E-R | C-E-S |
| Wavefront, external | W-E-A | W-E-R | W-E-S |
| Clang, Buster | C-B-A | C-B-R | C-B-S |
| Wavefront, Buster | W-B-A | W-B-R | W-B-S |

R reverses A. S is the gate's Fisher–Yates shuffle with seed `20261212`, expanded here as one-based A positions.

```text
18 19 5 28 4 22 7 9 23 20 33 16 13 1 6 3 29 12 11 15 2 31 10 8 30 27 32 17 25 14 21 24 26
```

Permute only the 33 object slots. Save the full non-PIE link argv even on [cached command shapes][link].
Resolve E from Clang's actual invocation before testing. Pin both linker paths, versions and hashes, sysroot,
search order, startup and end objects, `-lm -ldl`, runtime libraries, scripts and loader. Verify maps, member
selection and dynamic bindings. Reject an aliased linker, `--linker clang` override, mixed set or substituted CRT.

Run each script by absolute path in a clean directory with empty stdin, C locale, UTC, no Lua startup overrides
or host modules and a 30 s limit. Require exit 0, empty stderr and exactly the stdout below (`\t` is one tab and
`\n` one LF). The [archived Clang 23.1.1 runs][outputs] of the same script bodies recorded these bytes with
streams combined. Verify **C-E-A** with 23.1.4 and separate streams first. Reference drift blocks comparison.

```text
arithmetic\t15000006\t10206\n
calls\t589254\n
closures\t599997\t1000000\t1359996400009\t45000150000\t5000050000\n
strings\t804482\t65000\t229985\t804482\t9829\n
tables\t33860\t2147465837\t31950\t997\n
```

Compare W/C at fixed linker and order, B/E on the same ordered objects, and A/R/S at fixed producer and linker.
As separate checker fixtures, omit and then fail `W-B-R`. Each must block exactly its five children, leave 11
successful links and 55 verified runs in an otherwise complete attempt, and prevent qualification. Reject swapped
linkers even if every byte matches. Keep the existing `lvm.c` B1 minimum 90% coverage with `luaV_execute` required,
B2 verification and strict refusal checks separate from the 270 keys.

## Extend the existing workloads

Use the [frozen SQLite and musl inputs][corpus] and [pinned c-testsuite and RAD trees][pins]. Record a separate
verdict for each section below. Keep the existing gates intact while collecting the new observations.

### Q03 · M0 selection

`wf_opt_bench --check-m0` names the suites that didn't run on its last line, and `--profile full` fails unless all four
ran ([#5633](https://github.com/buster14a/buster/issues/5633)); [until then][selection] it could return success without them.
Declare the selection independently of command construction. Reconcile starts and verified completions on a compatible vector host
before scratch cleanup. Preserve failed, blocked and unstarted selections.

| Profile | Required evidence, in execution order | Reject |
| --- | --- | --- |
| `m0-core` | Array loops (28 named digest rows against Clang x86-64 `-O0`), then Track 2 (T1–T5, legality, static bounds and guard probes). Each has six Clang configurations (`-O0/-O2/-O3` × x86-64/host) plus default W. | Missing group, changed digest or summary without the claimed per-case evidence. |
| `m0-full` | Core, then SQLite `speedtest1` (one valid nonempty matching verification field per configuration), then Lua (33 singles, 3 orders × 5 scripts). Each extra suite drops only host Clang `-O0`, giving 6 configurations, 18 Lua links and 90 Lua runs including 5 references. | A zero-exit subset, either missing half of `--sqlite` and `--speedtest`, absent `--lua` even with `--lua-scripts`, or an invalid reference. |

These are external links only. Report them separately from Q02 and optimized execution. A missing `speedtest1.c`
blocks full M0 independently of SQLite persistence.

### Q05 · SQLite persistence

`commit` and `wal` on `sys0` are in the `sqlite` gate (`src/tests/compiler/gates_sqlite.c`,
[guide](commands/wavefront.md#wf_gates)). The rest below is the first proposal, left out until something finds a defect
there.

The [existing shell gate][sqlite] compares `:memory:` stdout while changing both producer and linker.
Use SQLite 3.53.2's `sqlite3.c`, `shell.c`, headers and the gate's exact `sys0` and `cli14` macro lists.
Verify the effective options. Both disable threading and extension loading. Link both producers through E with
`-lm -ldl -lpthread`. Use a fresh directory per scenario, configuration and producer. Compare status and both
streams with frozen expectations and Clang. Use `-batch -bail -noheader -list -init /dev/null` and a second
process with `-readonly` for reopens so a missing database cannot be created silently.

For the proposed fixture, select DELETE or WAL as specified, then commit the following setup. On reopen require
the same table definition in `sqlite_schema` and both result lines below.

```sql
BEGIN;
CREATE TABLE t(k INTEGER PRIMARY KEY, v TEXT UNIQUE);
INSERT INTO t VALUES (1,'a'),(2,'b');
COMMIT;
SELECT k,v,typeof(k),typeof(v) FROM t ORDER BY k;
```

```text
1|a|integer|text
2|b|integer|text
```

| Scenario | Required observation | Rejection fixture |
| --- | --- | --- |
| `commit` | In DELETE mode, committed indexed rows and schema survive close and reopen. | Alter a stored value. |
| `rollback` | In DELETE mode, change key 1's value to `x` and add `(3,'c')` in a transaction. Roll back and reopen with the original rows. | Keep one rolled-back change. |
| `constraint` | In DELETE mode, insert `(3,'a')` via stdin. Require exit 1, empty stdout and `UNIQUE constraint failed: t.v` on stderr. Reopen with both original rows. | Skip the reopen or accept the duplicate. |
| `wal` | Confirm `wal` and set `wal_autocheckpoint=0` **before** setup. After commit, a fresh reader must see both rows while the writer stays open. Close the reader, require `wal_checkpoint(FULL)` to return zero busy and equal positive log and checkpointed frame counts. Reopen and require both rows and `integrity_check` = `ok`. | Downgrade the journal or skip the reader. |

Synchronize connections explicitly. Avoid sleeps, fixed frame counts and raw database byte comparisons. Require
**16** results (4 scenarios × 2 configurations × 2 producers). Crossing the same objects with B adds a separate
16. Preserve the `sqlite3.c` B1 minimum 90% coverage including `sqlite3VdbeExec` and `yy_reduce`, and B2 checks.

### Q04 · Upstream Lua

Pin a compatible test distribution separately, including rights, prelude, order, modules and assertion markers.
Check a stack/call case and a coroutine case twice on C-E-A before freezing them. Require **24** verified runs
(2 × the 12 Q02 executables) with a 60 s limit per case. Reject missing setup, skipped assertions, changed output
or a substitute interpreter. A rebuilt interpreter needs another profile. A later 20-case claim needs **240** runs
including the pilot cases, excluding repeats and the local 60.

### Q12 · Selected musl

The `musl` gate compiles musl 1.2.5's 1,336 units, the 68 of `src/complex` included
([#5562](https://github.com/buster14a/buster/issues/5562)); [the original gate][old-musl] accepted any 1,300. Its
collector takes `src/*/x86_64/*.c` first, then `src/*/*.c`, each in C locale path order, and keeps the first
occurrence of each basename.

| Inventory | Required evidence | Check |
| --- | --- | --- |
| 1,336 units | Fresh object for each batch unit | The exact count, and SHA-256 `7572aa039a4d9107b5d6336e6fc2443db84406a76e34de9019d50eab98fed22d` of the names below `libc/musl`, sorted by byte, a newline behind each. The `skip` and sanitizer gates check it too. |
| 67 sampled | Batch equals single | The names in `wf_musl_sample` (`src/tests/compiler/gates.c`), so the sample doesn't move with the count. |
| 9 functions of the run set | Defined in every executable, not imported | `wf_musl_calls` (`src/tests/compiler/gates_opt.c`), which must be just what the gate's program calls beside the host's functions. glibc gives the same answers to `strverscmp` and `bsearch`. |

Retain the three-routine Clang-driver comparison. Separately, with one external C driver, test
`strverscmp("v1.10","v1.2") > 0` and `bsearch` finding 31 in the gate's sorted array across C-E, W-E, C-B and
W-B. Require **8** observations. Trace each executed call through its relocation, selected definition, final
address and runtime binding to the expected object. Reject host resolution, inlining or a dead call even with
the right answer. Pin libc-test separately.

### Remaining gate inventories

* **[c-testsuite][ctest].** Reconcile all 220 single-exec IDs and their `.expected` files. Require per-unit object
  parity, link, exit 0 and matching stdout. Keep the B1 verification and interpreter results separate. Reject a
  duplicate path hiding a missing program.
* **[RAD Debugger][rad].** Track the five unity programs (`metagen`, `raddbg_server`, `radbin`, `radlink`,
  `raddbg`) and eight distinct Clang comparisons (metagen output, five conversions, reproducible link and PDB
  conversion). Check the specified output bytes. Identify generated assets, Clang assembly and COFF fixtures,
  header set and host GUI libraries. Missing outputs or unrecorded helpers invalidate this mixed build.

## New static libraries

Use all four producer/linker cells with one fixed order per profile. Pin generated configuration, ordered members,
archiver and indexer. Use explicit archive paths and matching headers. Verify extracted members, call-site
bindings and dynamic dependencies. Static applies to the selected library. Declare CRT and runtime inputs
separately. All three builds are proposals pending source, fixture and rights review.

### Q11 · zlib first

Treat 1.3.1 as a candidate. Build two portable C archives, then `example` and `minigzip` in each cell
(8 executables). Require four successful `example` assertion runs. Per linker, compress with W and decode with C,
then reverse direction. Require both statuses and original bytes for **40 round trips** (10 fixtures × 2 directions
× 2 linkers). Compressed bytes may differ.

For a reproducible ten-fixture set, use byte `i mod 256` starting at offset 0 for lengths 0, 1, 7, 256, 16383,
16384, 16385, 65537 and 131073, plus 65537 copies of `0x61`. Bind pattern, length and digest. Reject a changed
decoded byte, missing direction, wrong archive or host libz.

### Q13 · libpng with the qualified zlib builds

After a clean Q11 replay, use each producer's exact zlib archive and headers. A changed producer, flags, archive
or header requires requalification. Proceed without waiting for 100 fixtures or PCRE2. Require **4** `pngtest`
results on a compatible reference image and **16** caller decodes (grayscale, transparent palette, RGB, RGBA
× 4 cells). Freeze expansion, alpha, row order and gamma policy. Check source format, bit depth, dimensions,
stride and every top-to-bottom packed RGBA8 byte against independent pixels and Clang. Reject a rebuilt dependency,
system libpng/libz or one altered channel. Identify the cell, image, coordinate and channel of a pixel mismatch.

### Q14 · PCRE2 independently

Pin 8-bit static C, Unicode tables, locale and limits. Check JIT disabled at build and runtime. Drive the built
`pcre2test` with eight individually observable upstream `RunTest` cases, two each for captures, nonmatches, Unicode
and pattern errors. Require **32** results against upstream and Clang, including offsets, captures, error codes
and positions. Reject an installed tool, enabled JIT, altered capture, missing case or wrong error offset.
A harness failure cannot satisfy an expected error.

## Choose the next project

The 36 projects in [#5630] are candidates for investigation. The breadth order starts with **01 zlib** and
**02 SQLite** above. Take **03 GNU Make** as the first independent build-system probe. Use one small, offline
fixture at a time. These proposed observations still need a reviewed source pin, build configuration, test data,
permissions and reproducible reference. Apply the same four cells to the chosen C scope. Reject a host tool or
library doing the tested work even when its output agrees.

| Rank | Selected scope | Freeze as the first observable result | First dependency to isolate |
| --- | --- | --- | --- |
| 03 | GNU Make, serial without Guile | Exact target files on first build, zero recipes on repeat, only dependents rebuilt after one input changes | Bootstrap make and generated headers |
| 04 | dash | Exact exit and both streams for quoting, expansion, builtins and a pipeline | Host generators for syntax tables |
| 05 | mawk | Exact record, field, regex and arithmetic results in the C locale | Generated parser and numeric configuration |
| 06 | libevent without TLS | Pipe payload bytes and prescribed read and completion callback counts | Selected event backend |
| 07 | libuv Unix loop | File bytes, one completion, successful close and clean loop shutdown | pthread features, no assumed order for independent callbacks |
| 08 | static libcurl and C caller | Offline `file:` transfer, exact return code, byte count and payload | Protocol selection and implicit libraries |
| 09 | Git C builtins | `check-ignore` returns the expected paths and status on a fixed local tree | Generated command table, helpers and zlib provider |
| 10 | nginx configuration | Isolated `-t` and `-T` status and normalized directive list, no daemon | Generated module table, rewrite, compression and TLS |

Ranks 11–15 (libpng, musl, PCRE2, Lua and RAD Debugger) already have dedicated work above. Their ranks impose no
wait. For the reserve, select a distinct build, ABI or language demand with a cheap deterministic observation.

| Rank | Candidate and bounded oracle |
| --- | --- |
| 16–20 | Redis dictionary and string update transcript, Expat ordered element and attribute events, cJSON typed round trip, json-c typed lookups and array updates, LibYAML ordered event types and values |
| 21–24 | bzip2 crossed text and binary decodes, LZ4 block sizes and crossed bytes, Zstandard single-thread frame bytes, XZ Utils liblzma stream bytes and end status |
| 25–29 | libjpeg-turbo integer-path RGB, giflib palette and indexed pixels, libwebp lossless RGBA, LibTIFF uncompressed tags and scanlines, FreeType unhinted outline and advance on a licensed font |
| 30–34 | libxml2 local traversal names and text, jq compact output and status without regex, GNU grep fixed lines and no-match status, GNU sed edited bytes, GNU Diffutils `cmp` exit and first difference |
| 35–36 | BusyBox built-in `cat` and `wc` streams and counts, Vim noninteractive Ex edit with exact saved bytes and no user configuration |

## Independent checks and promotion

| Work | Smallest reviewable result | Withhold acceptance when |
| --- | --- | --- |
| [Q06] C17 | Six clause-specific diagnostic IDs and six valid controls. Check the required diagnostic separately from promised refusal and cleanup. | A targeted diagnostic is missing or a control fails. Never execute invalid units. |
| [Q07] GCC torture | Freeze the first eight eligible compile and eight execute cases in bytewise path order. Require upstream directives and observed outcomes through E for execute cases. | An unsupported directive becomes success, a run is missing or a failing path was replaced. |
| [Q08] Generated C | Fix Csmith seeds 1001–1016, source bytes and runtime. Compare the full defined output of default W with Clang and GCC at `-O0` and `-O2` through E. | No cases qualify, generation drifts or references disagree. Resolve against the C rule before assigning fault. |
| [Q09] State reuse | Under ASan/UBSan/LSan compare `A,B,A` and `B,A,B` with fresh units `a_1.c` and `a_2.c` that share their headers. Require six request, object, diagnostic and depfile checks, evidence that recorded headers served them (`--demand-stats`) and clean child audits. | A result is swapped, stale or missing, or reuse is unproved. |
| [Q10] Wall time | Exercise pass, regression, inconclusive and incomplete verdicts offline for the proposed 1% rule. Native calibration and enforcement require separate decisions. | Layouts fail to move, samples are missing, A/A is noisy or orders disagree. Timing cannot qualify correctness. |

**Hold only the affected scope.** Preserve the first command, diagnostic and artifacts. Reproduce on the unchanged
base and vary one axis. Separate language, compiler, linker, runtime, oracle and infrastructure causes. Require
human review, a minimal defined case and a before/after regression for a confirmed defect. Record owner and review
date for unresolved failures. Keep raw receipts in [buster-performance][receipts] and link them from the report.

**Start advisory.** Measure added and total PR time on eligible hosted vector runners against the two-minute
budget. Move excess work to scheduled runs. Preserve [PR and merge-queue coverage](commands/ci.md#the-merge-queue),
including `w1` to `w3`, `m1`, `t1` and independent `fw1` and `fl1` fuzz budgets (10,000 inputs each per merge candidate,
100,000 each scheduled or manual) and replay proofs. Keep qualification out of production. Preserve the static
driver's glibc allowlist and `WfEngine`'s 64-byte hot header.

At weeks 1, 4, 8 and 12 review frozen profiles, denominators, blockers, cost and the next decision. Scheduled
readiness requires **seven consecutive complete clean runs** under one contract with each revision recorded.
A gap, failure, cancellation, changed profile or unapproved exclusion resets that profile's streak. Pilot acceptance,
scheduled readiness and a reviewed CI gate change are separate decisions.

[#5630]: https://github.com/buster14a/buster/issues/5630
[#4961]: https://github.com/buster14a/buster/issues/4961
[#5520]: https://github.com/buster14a/buster/issues/5520
[#5521]: https://github.com/buster14a/buster/issues/5521
[#5523]: https://github.com/buster14a/buster/issues/5523
[#5524]: https://github.com/buster14a/buster/issues/5524
[Q01]: https://github.com/buster14a/buster/issues/5631
[Q02]: https://github.com/buster14a/buster/issues/5632
[Q03]: https://github.com/buster14a/buster/issues/5633
[Q04]: https://github.com/buster14a/buster/issues/5634
[Q05]: https://github.com/buster14a/buster/issues/5635
[Q06]: https://github.com/buster14a/buster/issues/5636
[Q07]: https://github.com/buster14a/buster/issues/5637
[Q08]: https://github.com/buster14a/buster/issues/5638
[Q09]: https://github.com/buster14a/buster/issues/5639
[Q10]: https://github.com/buster14a/buster/issues/5640
[Q11]: https://github.com/buster14a/buster/issues/5641
[Q12]: https://github.com/buster14a/buster/issues/5642
[Q13]: https://github.com/buster14a/buster/issues/5643
[Q14]: https://github.com/buster14a/buster/issues/5644
[base]: https://github.com/buster14a/buster/tree/06f4a85b3ed637143b7860df55eda1ab4b957476
[lua-input]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/ci/fetch-wavefront.sh#L27-L38
[tools]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/ci/hosted-tools.lock#L5
[corpus]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/ci/fetch-corpus.sh
[pins]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/ci/fetch-pinned.c#L53-L71
[link]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L563-L645
[lua-gate]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L2566-L2810
[ctest]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L2233-L2387
[sqlite]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L2394-L2558
[old-musl]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L2923-L3088
[musl]: https://github.com/buster14a/buster/blob/52cba9610ffd399abc2d340242c846fd73b4e10b/tools/wavefront/wf_gates.c#L3101-L3453
[rad]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_gates.c#L3097-L3496
[m0]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_opt_bench.c#L1387-L1416
[selection]: https://github.com/buster14a/buster/blob/06f4a85b3ed637143b7860df55eda1ab4b957476/tools/wavefront/wf_opt_bench.c#L1574-L1600
[receipts]: https://github.com/buster14a/buster-performance/tree/main/docs/measurements
[outputs]: https://github.com/buster14a/buster-performance/tree/70a6b824ba7917e62968b0baabed847dd7d9fd0c/docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/corpora-1ea8b02/lua
