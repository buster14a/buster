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
| `./build.sh` | | [build](build.md) |
| `wf_bench --build-times` (a change's build times against its base's) | `tools/wavefront/wf_bench_times.c` | [build](build.md#comparing-build-times) |
| `check-call-graph, test-call-graph` | `call_graph.c` | [call-graph](call-graph.md) |
| benchpress (the 9700X) over the tailnet | `.claude/hooks/join-tailnet.sh` | [benchpress](benchpress.md) |
| agent memory in cloud sessions | `.claude/hooks/llm-memory.sh` | [llm-memory](llm-memory.md) |
| hooks of sessions started beside the checkout | `.claude/hooks/parent-folder.sh` | [llm-memory](llm-memory.md#sessions-that-start-beside-the-checkout) |
| Antigravity lifecycle hooks and modular skills | `.agents/hooks.json`, `.agents/skills/` | [antigravity](antigravity.md) |
| `correctness.tests, costs / CI selection` | `tools/ci/correctness.tests`, `tools/ci/costs.c` | [ci](ci.md) |
| `campaign / bounded native measurements` | `tools/ci/campaign.c`, `tools/ci/campaign-worker.c` | [ci](ci.md#campaigns-and-requested-benchmarks), [campaigns](../ci-campaigns.md) |
| `feedback / hosted records and reproductions` | `tools/ci/feedback.c` | [ci](ci.md#early-hosted-feedback-and-reproductions-1427) |
| `rerun / setup failures re-run once` | `tools/ci/rerun.c` | [ci](ci.md#setup-failures-re-run-once) |
| `dco status, audit, compose` | `tools/dco/dco.c` | [dco](dco.md) |
| `single_return list, check` (one return per function) | `tools/ci/single_return.c` | [ci](ci.md) |
| `receipt` (whether a change that only moves code has shown everything) | `tools/ci/receipt.c` | [receipt](receipt.md) |
| `same-code` (two revisions' machine code) | `tools/ci/same-code.c` | [same-code](same-code.md) |
| `inventory check` (every test and check has an entry) | `tools/ci/inventory.c`, `tests/inventory.txt` | [ci](ci.md#the-inventory) |
| `modules check` (what each module may use of the others) | `tools/ci/modules.c`, `tools/ci/modules.txt` | [modules](../modules.md#the-check) |
| `build/compiler COMMAND`, the usage message, `buster-ld`'s response files | `main.c`, `main_response.c` | [driver](driver.md) |
| `test-executable, benchmark-executable` | `executable.c` | [executable](executable.md) |
| `benchmark-floors, test-floors-input` | `floors_benchmark.c` | [floors](floors.md) |
| `test-foreign, benchmark-foreign` | `foreign.c` | [foreign](foreign.md) |
| `test-foreign-corpus` | `foreign_corpus_test.c` | [foreign-corpus](foreign-corpus.md) |
| `link-foreign (DWARF)` | `foreign_debug.c` | [foreign-debug](foreign-debug.md) |
| `test-inflate, test-zstd` | `inflate.c`, `zstd_decompress.c` | [foreign-debug](foreign-debug.md) |
| `link-foreign` | `foreign_driver.c` | [foreign-driver](foreign-driver.md) |
| `foreign-gc` (section GC) | `foreign_gc.c` | [foreign-gc](foreign-gc.md) |
| `--merge-strings` (string literals, constants) | `foreign_literals.c` | [foreign-literals](foreign-literals.md) |
| `foreign-unwind` (COMDAT unwind pruning) | `foreign_unwind.c` | [foreign-unwind](foreign-unwind.md) |
| `test-import, benchmark-import` | `import.c` | [import](import.md) |
| `test-lanes, benchmark-lanes` | `lane.c` | [lanes](lanes.md) |
| `test-link` | `link.c` | [link](link.md) |
| `benchmark-link` | `link_benchmark.c` | [link-benchmark](link-benchmark.md) |
| `wf_bench --linker` (a linker change against its base) | `tools/wavefront/wf_bench_linker.c` | [linker-comparison](linker-comparison.md) |
| `fetch-suite` (the inputs of mold's benchmark suite) | `tools/ci/fetch-suite.c` | [fetch-suite](fetch-suite.md) |
| mold's benchmark suite (a design) | `tools/ci/fetch-suite.c` | [linker-suite](../linker-suite.md) |
| `dev.c build, asm` | `tools/performance/dev.c` | [hand-edit measurements](profiling.md#measuring-a-hand-edit) |
| `parallel, test-parallel` | `parallel.c` | [parallel](parallel.md) |
| `ab, time-runs, start-order, start-trace, test-profile` | `profile.c` | [profiling](profiling.md) |
| `buster-wf, buster-wf-cc, wf_gates, wf_bench, wf_memtrace` | `c_wavefront.c`, `tools/wavefront/` | [wavefront](wavefront.md), which lists its guides by subject |
| register allocation in `buster-wf-opt` (a design) | `c_wavefront_opt_b2_soa.c` | [registers](../wavefront-registers.md) |
| `buster-wf-cxx, wf_cxx_check` (C++) | `cxx.h`, `cxx_*.c`, `tools/wavefront/` | [cxx](cxx.md) |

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
- [Lane tests](lanes.md#lane-tests).
- [Lane benchmark](lanes.md#lane-benchmark).
- [Link representation tests](link.md#link-representation-tests).
- [Import tests](import.md#import-tests).
- [Import benchmark](import.md#import-benchmark).
- [Direct executable tests](executable.md#direct-executable-tests).
- [Executable benchmark](executable.md#executable-benchmark).
- [Link benchmark](link-benchmark.md#link-benchmark).
- [Linker comparison](linker-comparison.md).
- [Floors benchmark](floors.md#floors-benchmark).
- [Foreign tests](foreign.md#foreign-tests).
- [Foreign benchmark](foreign.md#foreign-benchmark).
- [Foreign corpus test](foreign-corpus.md#foreign-corpus-test).
- [DCO sign-off tooling](dco.md#dco-sign-off-tooling).
- [Agent sessions](agent-sessions.md) (repository identity, GitHub attribution, fix-what-you-notice, cores queue).
