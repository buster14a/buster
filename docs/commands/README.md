# Command and module guides

Read only the guide for the area you are working on. [AGENTS.md](../../AGENTS.md)
contains the shared rules, build entry point, host-use requirements and smoke
commands. These guides hold the detailed command contracts and module status
previously embedded there; existing design documents remain authoritative for
design. Edit the owning guide when adding flags, tests or benchmarks. Do not
append another repository-wide inventory to the root agent instructions.

Commands run from the repository root. Source entry points below are relative
to `src/buster/`, those of tests to `src/`. A guide also
names its command-specific test and benchmark files. The commands in this
table are entry points, not an exhaustive list of every subtest or flag.

## By module

| Commands / area | Source entry point | Guide |
| --- | --- | --- |
| `./build.sh` | | [build](build.md) |
| `wf_bench --build-times` (a change's build times against its base's) | `src/buster/tools/dev/bench_times.c` | [build](build.md#comparing-build-times) |
| `check-call-graph, test-call-graph` | `call_graph.c` | [call-graph](call-graph.md) |
| benchpress (the 9700X) over the tailnet | `.claude/hooks/join-tailnet.sh` | [benchpress](benchpress.md) |
| agent memory in cloud sessions | `.claude/hooks/llm-memory.sh` | [llm-memory](llm-memory.md) |
| hooks of sessions started beside the checkout | `.claude/hooks/parent-folder.sh` | [llm-memory](llm-memory.md#sessions-that-start-beside-the-checkout) |
| Antigravity lifecycle hooks and modular skills | `.agents/hooks.json`, `.agents/skills/` | [antigravity](antigravity.md) |
| `correctness.tests, costs / CI selection` | `src/buster/tools/ci/correctness.tests`, `src/buster/tools/ci/costs.c` | [ci](ci.md) |
| `campaign / bounded native measurements` | `src/buster/tools/ci/campaign.c`, `src/buster/tools/ci/campaign-worker.c` | [ci](ci.md#campaigns-and-requested-benchmarks), [campaigns](../ci-campaigns.md) |
| `feedback / hosted records and reproductions` | `src/buster/tools/ci/feedback.c` | [ci](ci.md#early-hosted-feedback-and-reproductions-1427) |
| `rerun / setup failures re-run once` | `src/buster/tools/ci/rerun.c` | [ci](ci.md#setup-failures-re-run-once) |
| `dco status, audit, compose` | `src/buster/tools/ci/dco.c` | [dco](dco.md) |
| `single_return list, check` (one return per function) | `src/buster/tools/ci/single_return.c` | [ci](ci.md) |
| `receipt` (whether a change that only moves code has shown everything) | `src/buster/tools/ci/receipt.c` | [receipt](receipt.md) |
| `same-code` (two revisions' machine code) | `src/buster/tools/ci/same-code.c` | [same-code](same-code.md) |
| `inventory check` (every test and check has an entry) | `src/buster/tools/ci/inventory.c`, `src/tests/inventory.txt` | [ci](ci.md#the-inventory) |
| `modules check` (what each module may use of the others) | `src/buster/tools/ci/modules.c`, `src/buster/tools/ci/modules.txt` | [modules](../modules.md#the-check) |
| `restructure merge, check` (a branch from before the files moved) | `src/buster/tools/ci/restructure.c`, `src/buster/tools/ci/restructure.map` | [restructure](restructure.md) |
| `build/compiler COMMAND`, the usage message, `buster-ld`'s response files | `main.c`, `linker/response.c` | [driver](driver.md) |
| `test-executable, benchmark-executable` | `linker/write.c` | [executable](executable.md) |
| `benchmark-floors, test-floors-input` | `floors_benchmark.c` | [floors](floors.md) |
| `test-foreign, benchmark-foreign` | `linker/resolve.c` | [foreign](foreign.md) |
| `test-foreign-corpus` | `tests/linker/corpus.c` | [foreign-corpus](foreign-corpus.md) |
| `link-foreign (DWARF)` | `linker/debug.c` | [foreign-debug](foreign-debug.md) |
| `test-inflate, test-zstd` | `inflate.c`, `linker/zstd.c` | [foreign-debug](foreign-debug.md) |
| `link-foreign` | `linker/driver.c` | [foreign-driver](foreign-driver.md) |
| `foreign-gc` (section GC) | `linker/gc.c` | [foreign-gc](foreign-gc.md) |
| `--merge-strings` (string literals, constants) | `linker/literals.c` | [foreign-literals](foreign-literals.md) |
| `foreign-unwind` (COMDAT unwind pruning) | `linker/unwind.c` | [foreign-unwind](foreign-unwind.md) |
| `test-import, benchmark-import` | `import.c` | [import](import.md) |
| `test-lanes, benchmark-lanes` | `lane.c`, `arena.c`, `exit_helper.c` | [lanes](lanes.md) |
| `module-tests` | `src/buster/tools/ci/module-tests.c` | [modules](../modules.md#their-tests) |
| `test-link` | `link.c` | [link](link.md) |
| `benchmark-link` | `link_benchmark.c` | [link-benchmark](link-benchmark.md) |
| `wf_bench --linker` (a linker change against its base) | `src/buster/tools/dev/bench_linker.c` | [linker-comparison](linker-comparison.md) |
| `fetch-suite` (the inputs of mold's benchmark suite) | `src/buster/tools/ci/fetch-suite.c` | [fetch-suite](fetch-suite.md) |
| `gcc-torture` (pinned GCC torture execute slice, original versus patched, both drivers) | `src/buster/tools/ci/gcc-torture.c`, `src/buster/tools/ci/gcc_torture_pin.h` | [gcc-torture](gcc-torture.md) |
| `bend-exec` (opt-in Bend pinned C execution across Clang and both drivers, #7183) | `src/buster/tools/ci/bend-exec.c`, `src/buster/tools/ci/bend-exec.tsv` | [bend-exec](bend-exec.md) |
| `check-linked` (whether an output of that suite is right) | `src/buster/tools/ci/check-linked.c`, `src/buster/tools/ci/sandbox.c` | [check-linked](check-linked.md) |
| mold's benchmark suite (a design) | `src/buster/tools/ci/fetch-suite.c` | [linker-suite](../linker-suite.md) |
| `dev.c build, asm` | `src/buster/tools/dev/performance/dev.c` | [hand-edit measurements](profiling.md#measuring-a-hand-edit) |
| `parallel, test-parallel` | `parallel.c` | [parallel](parallel.md) |
| `ab, time-runs, start-order, start-trace, test-profile` | `profile.c` | [profiling](profiling.md) |
| `buster-wf, buster-cc, wf_gates, wf_bench, wf_memtrace` | `compiler/unit.c`, `tests/compiler/gates.c`, `tools/dev/` | [wavefront](wavefront.md), which lists its guides by subject |
| `search` (hosted version-0 compiler search, #5715 G1) | `src/buster/tools/ci/search.c`, `src/samples/compiler/search/` | [search](search.md) |
| what the generated tests have checked, and how their versions are compared (a design) | `tests/compiler/gen.c` | [coverage model](../coverage-model.md) |
| register allocation in `buster-opt` (a design) | `compiler/opt/b2_soa.c` | [registers](../wavefront-registers.md) |
| the most used locals next to `rbp` in `buster-opt` | `compiler/opt/b2_soa.c` | [frame distance](../wavefront-frame-distance.md) |
| `buster-cxx, wf_cxx_check` (C++) | `compiler/cxx/`, `tests/compiler/cxx/check.c` | [cxx](cxx.md) |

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
- [Agent sessions](agent-sessions.md) (repository identity, GitHub attribution, fix-what-you-notice, queueing, checkpoints, cores queue).
