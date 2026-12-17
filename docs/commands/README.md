# Command and module guides

Read only the guide for the area you are working on. [AGENTS.md](../../AGENTS.md)
contains the shared rules, build entry point, host-use requirements and smoke
commands. These guides hold the detailed command contracts and module status
previously embedded there; existing design documents remain authoritative for
design. Edit the owning guide when adding flags, tests or benchmarks. Do not
append another repository-wide inventory to the root agent instructions.

Commands run from the repository root. Source entry points below are relative
to `src/buster/compiler/`, except paths beginning with `tools/`. A guide also
names its command-specific test and benchmark files. The commands in this
table are entry points, not an exhaustive list of every subtest or flag.

## By module

| Commands / area | Source entry point | Guide |
| --- | --- | --- |
| `assemble, test-assembler, benchmark-assembler` | `assembler.c` | [assembler](assembler.md) |
| `test-branch-sizing, benchmark-branch-sizing` | `branch_sizing.c` | [branch-sizing](branch-sizing.md) |
| `./build.sh, bake-tables, test-baked-tables` | `baked.c` | [build](build.md) |
| `check-call-graph, test-call-graph` | `call_graph.c` | [call-graph](call-graph.md) |
| benchpress (the 9700X) over the tailnet | `.claude/hooks/join-tailnet.sh` | [benchpress](benchpress.md) |
| agent memory in cloud sessions | `.claude/hooks/llm-memory.sh` | [llm-memory](llm-memory.md) |
| hooks of sessions started beside the checkout | `.claude/hooks/parent-folder.sh` | [llm-memory](llm-memory.md#sessions-that-start-beside-the-checkout) |
| `correctness.tests, costs / CI selection` | `tools/ci/correctness.tests`, `tools/ci/costs.c` | [ci](ci.md) |
| `campaign / bounded native measurements` | `tools/ci/campaign.c`, `tools/ci/campaign.sh` | [ci](ci.md#campaigns-and-requested-benchmarks), [campaigns](../ci-campaigns.md) |
| `feedback / hosted records and reproductions` | `tools/ci/feedback.sh` | [ci](ci.md#early-hosted-feedback-and-reproductions-1427) |
| `rerun / setup failures re-run once` | `tools/ci/rerun.c`, `tools/ci/rerun.sh` | [ci](ci.md#setup-failures-re-run-once) |
| `dco status, audit, compose` | `tools/dco/dco.c` | [dco](dco.md) |
| `single_return list, check` (one return per function) | `tools/ci/single_return.c` | [ci](ci.md) |
| `test-debug, benchmark-debug` | `debug.c` | [debug](debug.md) |
| `build/compiler COMMAND`, the usage message, `buster-ld`'s response files | `main.c`, `main_response.c` | [driver](driver.md) |
| `test-executable, benchmark-executable` | `executable.c` | [executable](executable.md) |
| `benchmark-floors, test-floors-input` | `floors_benchmark.c` | [floors](floors.md) |
| `test-foreign, benchmark-foreign` | `foreign.c` | [foreign](foreign.md) |
| `test-foreign-corpus` | `foreign_corpus_test.c` | [foreign-corpus](foreign-corpus.md) |
| `link-foreign (DWARF)` | `foreign_debug.c` | [foreign-debug](foreign-debug.md) |
| `test-inflate, test-zstd` | `inflate.c`, `zstd_decompress.c` | [foreign-debug](foreign-debug.md) |
| `link-foreign` | `foreign_driver.c` | [foreign-driver](foreign-driver.md) |
| `foreign-gc` (section GC) | `foreign_gc.c` | [foreign-gc](foreign-gc.md) |
| `benchmark-foreign-strings` | `foreign_strings.c` | [foreign-strings](foreign-strings.md) |
| `foreign-unwind` (COMDAT unwind pruning) | `foreign_unwind.c` | [foreign-unwind](foreign-unwind.md) |
| `foreign-unwind-dedup` (terminal CIE pooling) | `foreign_unwind_dedup.c` | [foreign-unwind-dedup](foreign-unwind-dedup.md) |
| `test-import, benchmark-import` | `import.c` | [import](import.md) |
| `test-lanes, benchmark-lanes` | `lane.c` | [lanes](lanes.md) |
| `test-link` | `link.c` | [link](link.md) |
| `benchmark-link` | `link_benchmark.c` | [link-benchmark](link-benchmark.md) |
| `dev.sh build, asm` | `tools/performance/dev.sh` | [hand-edit measurements](profiling.md#measuring-a-hand-edit) |
| `test-object-writer, benchmark-object-writer` | `object_writer.c` | [object-writer](object-writer.md) |
| `test-oracle-cache, BUSTER_ORACLE_CACHE` | `oracle_cache.c` | [oracle-cache](oracle-cache.md) |
| `parallel, test-parallel, test-tool` | `parallel.c`, `test_tool.c` | [parallel](parallel.md) |
| `ab, time-runs, start-order, start-trace, test-profile` | `profile.c` | [profiling](profiling.md) |
| `buster-wf, buster-wf-cc, wf_gates, wf_bench` | `c_wavefront.c`, `tools/wavefront/` | [wavefront](wavefront.md) |
| `disassemble, test-x86-disassembler, benchmark-x86-disassembler` | `x86_64_disassembler.c` | [x86-disassembler](x86-disassembler.md) |
| `test-x86-encoder, benchmark-x86-encoder` | `x86_64_encoder.c` | [x86-encoder](x86-encoder.md) |
| `test-x86-semantics, benchmark-x86-semantics` | `x86_semantics.c` | [x86-semantics](x86-semantics.md) |
| `test-x86-target` | `x86_target.c` | [x86-target](x86-target.md) |

## Detailed sections

The original section titles are retained in their owning guides.

- [Early hosted feedback and reproductions (#1427)](ci.md#early-hosted-feedback-and-reproductions-1427).
- [The merge queue](ci.md#the-merge-queue).
- [Sharing the 9700X](ci.md#sharing-the-9700x).
- [Shard costs](ci.md#shard-costs).
- [Setup failures re-run once](ci.md#setup-failures-re-run-once).
- [Reuse and the nightly backlog](ci.md#reuse-and-the-nightly-backlog).
- [Call graph check](call-graph.md#call-graph-check).
- [Profiling tools](profiling.md#profiling-tools).
- [The parallel runner](parallel.md#the-parallel-runner).
- [Test tool probing](parallel.md#test-tool-probing).
- [The oracle cache](oracle-cache.md#the-oracle-cache).
- [x86-64 disassembler](x86-disassembler.md#x86-64-disassembler).
- [x86-64 encoder tests](x86-encoder.md#x86-64-encoder-tests).
- [x86-64 encoder benchmark](x86-encoder.md#x86-64-encoder-benchmark).
- [Branch sizing tests](branch-sizing.md#branch-sizing-tests).
- [Branch sizing benchmark](branch-sizing.md#branch-sizing-benchmark).
- [x86 semantics tests](x86-semantics.md#x86-semantics-tests).
- [x86 semantics benchmark](x86-semantics.md#x86-semantics-benchmark).
- [Lane tests](lanes.md#lane-tests).
- [Lane benchmark](lanes.md#lane-benchmark).
- [Link representation tests](link.md#link-representation-tests).
- [Object writer tests](object-writer.md#object-writer-tests).
- [Object writer benchmark](object-writer.md#object-writer-benchmark).
- [Import tests](import.md#import-tests).
- [Import benchmark](import.md#import-benchmark).
- [Direct executable tests](executable.md#direct-executable-tests).
- [Executable benchmark](executable.md#executable-benchmark).
- [Link benchmark](link-benchmark.md#link-benchmark).
- [Floors benchmark](floors.md#floors-benchmark).
- [Foreign tests](foreign.md#foreign-tests).
- [Foreign benchmark](foreign.md#foreign-benchmark).
- [Foreign corpus test](foreign-corpus.md#foreign-corpus-test).
- [DCO sign-off tooling](dco.md#dco-sign-off-tooling).
