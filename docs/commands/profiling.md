# profiling

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/tools/dev/profile.c` is the profiling tools: `ab` (builds of
  several trees run in turn, under the 9700X's lock), `time-runs` (whole
  processes, and builds compared over their code's placements and fresh
  copies of each executable, #509) and the reports of perf's
  and objdump's text, `hot-loops`, `label-spills`, `spill-report` and
  `branch-misses`. `tests/tools/dev/profile.c` holds their tests (`main.c` includes both;
  `./build/compiler test-profile` runs them). [docs/profiling.md](../profiling.md)
  is how the lexer and the encoder were measured and profiled on the 9700X, with
  these tools: read it before tuning a stage. See also [peak RSS
  accounting](../peak-rss.md) and [the performance profile
  notes](../performance/profile.md).
- **Measure Release.** `./build.sh` builds Develop, the edit loop's
  configuration ([the build guide](build.md#configurations)); every tree that
  `ab` or `time-runs` compares, and every executable `perf` profiles, is built
  with `./build.sh --config Release` (`./build.sh shifts` builds Release by
  default).

## Measuring a hand edit

`src/buster/tools/dev/performance/dev.c` measures builds (`build`) and disassembles a
function with its instruction costs (`asm`); its `paths` command, which
compared the C compile paths' objects and programs, went with that path
(#5156). Each command prints its results directory under `build/perf-runs/`.
Use `--out NEW_DIR` before the command to name a run. For editor navigation,
point clangd at the compilation database published by `./build.sh` with
`clangd --compile-commands-dir=build`.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/dev/performance/dev.c -o /tmp/buster-performance-dev
p=/tmp/buster-performance-dev
$p build
```

### Build latency and Clang passes

```sh
$p build --config Develop --jobs 4
$p build --trace --report --config Develop --jobs 4
$p build --trace --report --config Develop --target buster_main_unit_link
```

Keep configuration, job count and timing options fixed between edits. The first
instrumented build starts its own tree. Repeat immediately for a no-op baseline,
then edit and repeat for incremental cost. A plain `build` measures the normal
tree. The underlying build publishes the selected executable and compile
database as usual. Use Release for compiler throughput and generated-code work.

| File | What to read |
| --- | --- |
| `build.log` | End-to-end wall, user and system time inside the host grant. `--report` includes Clang's pass timing reports. |
| `phases.tsv` | Build-driver wall time in microseconds for setup, tree lock, configure check, preparation, previous stage, Ninja, receipt collection and publication when applicable. |
| `edges.tsv` | Start, finish and duration in milliseconds for each Ninja command in this invocation. The first output identifies a multi-output step. Splitting, compiling a part, joining and linking appear when those steps run. Parallel intervals overlap. |
| `traces/` | With `--trace`, verbose Clang time-trace JSON for rebuilt C units and native IR parts. Open one in Perfetto or `chrome://tracing`. A no-op build emits no new traces. |

If Ninja compacts its log during a build, the wrapper reports that the
per-step receipt was unavailable. The build log and phase timings still apply.

### Function disassembly and instruction costs

```sh
cat > build/mix.c <<'C'
unsigned mix(unsigned x) { return x * 33u + 1u; }
C
clang -O2 -c build/mix.c -o build/mix.o
$p asm build/compiler asm_assemble
$p asm build/mix.o mix --mca znver4 --mca znver5
$p asm build/mix.o mix --uops "$HOME/.cache/buster/uops/instructions.xml"
```

Plain disassembly needs GNU binutils. `src/buster/tools/dev/performance/function.c` is a
standalone C tool; `dev.c` builds it into `build/performance/function` when it
is missing or stale, and `src/buster/tools/dev/performance/build.c` builds it with the other
readers. It prints Intel syntax, raw bytes and relocations for one sized ELF
function. Use `nm -nS` to find its emitted name. For duplicate local names,
select the defining object. An inlined function may have code only in its
callers.

`--mca` uses `llvm-mc` to decode the bytes and `llvm-mca` to print each
instruction's modeled µops, latency, reciprocal throughput and resource
pressure. Install LLVM tools with the requested CPU models on PATH or set
`LLVM_MC` and `LLVM_MCA` to versioned binaries. These are LLVM scheduling
estimates, not measurements of the executed paths and loop counts.

For uops.info, build the XED-to-XML Python extension once and download the
measurement XML. The example pins the decoder and its build helper used for
qualification. This optional mode still needs Python 3 for that external
binding; the C tool invokes it only for `--uops`. It is the intentional
exception to #5362's C port of the performance tools; the rest of
`function.c` is native C. The extension build needs a C toolchain, Python
development headers and setuptools. Use the same Python interpreter to build
and run it.

```sh
uops_dir=$HOME/.cache/buster/uops
mkdir -p "$uops_dir"
(
    cd "$uops_dir"
    git clone https://github.com/andreas-abel/XED-to-XML.git
    git -C XED-to-XML checkout 56fe1b1c228c2407fbde6b2de24b7b39d1e8da9a
    git clone https://github.com/intelxed/mbuild.git
    git -C mbuild checkout 1b437e409221a2b5703b4d8896baa20d43e4ba1a
    cd XED-to-XML
    python3 mfile.py --opt=2 --no-encoder pymodule
)
curl -fL https://uops.info/instructions.xml -o "$uops_dir/instructions.xml"
export PYTHONPATH="$uops_dir/XED-to-XML${PYTHONPATH:+:$PYTHONPATH}"
$p asm build/mix.o mix --uops "$uops_dir/instructions.xml"
```

The lookup matches each instruction's bytes, XED form and XML attributes.
It prints the separately published Zen 4 and Zen 5 measurements, available
ports and throughputs, operand-pair latencies and upper bounds. Same-register
and indexed-address measurement variants retain their XML suffixes. Missing
measurements and ambiguous forms are marked unavailable. The script reads the
local XML offline. [uops.info data and attribution](https://uops.info/xml.html) ·
[XED-to-XML](https://github.com/andreas-abel/XED-to-XML)

### Running on the 9700X

Point `--9700x` at your own checkout on benchpress, including the scripts and
the source edits you intend to measure. The checkout path can be absolute or
relative to the remote home. Input paths refer to that checkout.

```sh
checkout=buster-fast-bench/hand/buster
$p --9700x "$checkout" --out build/build-9700x build --jobs 8
```

Each remote build or measurement takes the existing benchpress lock. The
default host target is `znver5` and the measurement CPU is 2. Set
`EXCLUSIVE_OWNER`, `EXCLUSIVE_TITLE` and `EXCLUSIVE_LINK` locally to identify
your run. Benchpress commands have a five-minute timeout (30 minutes for a
build). Set `BUSTER_PERF_TIMEOUT` to change it for a larger workload.
The wrapper uses Tailscale SSH, prints the remote results path and
copies results back to the local output directory. The downloaded objects can
be annotated offline on your workstation. [Benchpress access and host setup](benchpress.md)

## Profiling tools

`./build/compiler test-profile` (about 10 ms) checks `profile.c`. Each tool
runs on texts in objdump's, clang's and perf script's formats, and its report
must be exactly the expected one:

- `hot-loops`: a loop nested in another, an indirect jump, two copies of the
  function (the busiest one taken by the samples' addresses: their offsets in
  the file through its LOAD segments), samples of another function and of
  another file, of a name that only starts with the function's, past the last
  instruction and before the first symbol, and an lld executable, whose
  offsets aren't its addresses; samples without file offsets, a disassembly
  without objdump -p's headers, a missing function and disassembly out of
  order (errors);
- `label-spills` and `spill-report`: spills, reloads and folded reloads
  labeled with the tag in order in the function and in no other (not source
  paths or other comments that hold the words), and nothing else changed;
  their samples by stack slot and source location, the labeled copy found by
  address, without the samples of a static function of the same name in
  another unit (after it too), of the function's static local (`f.counter`),
  of another tag, of a shared library at the same offsets or of another
  tree's file of the same name, and in an lld executable; a label at the
  function's address, from the symbol table (`objdump -t`); labels out of order or of another tag, missing from the disassembly
  or in it twice, samples without file offsets, and an invalid tag (errors);
  and clang's assembly of a program whose static function `function` (also
  an assembler keyword) prints `__func__`, labeled, assembled and run, which
  must print the same;
  and one whose first instruction is a spill, labeled, linked and
  disassembled, whose report must find its labels (clang and objdump);
- `branch-misses`: records mispredicted, predicted and neither, fields that
  aren't records, the load bias and the disassembly's instructions, and
  10,000 branches, which grow its table;
- `start-order`: functions of main.c's units by their `FILE` symbols (one
  unit in two parts), a global past its unit's locals, a parallel split's
  alias, a benchmark's and the C library's functions, a name a unit's static
  shares (left out), two sample files that repeat functions, the second's
  new one listed after the first's, and symbols without functions (an
  error); a file of three traces, its functions by how many of them ran
  each (one that a trace ran twice counted once), alone and after a file
  that ran one of them first;
- `start-trace`: its reader of an executable's functions on an image made
  in the test (an alias, a function outside the instructions, one without a
  size, an undefined one and an object; a file cut short, and bytes that are
  no executable); this executable's own `test-zstd` traced twice into
  one file, without its exit helper, whose two traces must hold the same
  addresses in the same order, each once, `main`'s among them; and a path
  that isn't there (an error). A sanitizer's build leaves the live trace
  out: LeakSanitizer stops its own process with ptrace as it exits, which a
  traced process refuses;
- `ab`: the order of a Williams design (#1311) for 1 to 17 trees, each
  tree at every place and after every other equally often over the period,
  and runs that succeed, fail and can't start, with
  two argument lists, and through a lock (`env`) pinned to an allowed CPU.
- `time-runs`: shell commands that log their order, which must be the
  warm-ups' then each run's row of the design, statuses kept as the first warm-up's
  (0 and 3), one that changes after it (a failure per run), and an executable
  that can't start; copies (#509) of scripts given as two builds of two
  placements, which log their tags and paths: the warm-up in the slots'
  order (placement by placement and build by build, then copy by copy), the
  runs in the design's first two rows, the copies' names, and
  nothing left after the run, nor after a copy that fails; and the builds'
  comparison on values worked out by hand, with placements and copies,
  without either, and with more placements than the reference's; and two
  builds compared with `--uncounted`, whose cycles and instructions print
  and stay 0, with no note of cycles left uncounted.

The commands are `ab [--rounds N] [--cpu N] [--lock PATH] TREE... --
ARGUMENT... [-- ARGUMENT...]...`, `time-runs [--runs N] [--warmups N]
[--after-scalar MS] [--copies N] [--directory PATH] [--uncounted]
[--executable PATH | --build NAME PATH]... --list ARGUMENT... [--list
ARGUMENT...]...` (whole processes of this executable, or of each build's
placements, from fresh copies with `--copies`, in a Williams design's order,
with their wall time, rusage, peak resident set, page faults and user cycles
and instructions, and the builds compared over their placements and copies;
under `ab`; `--uncounted` opens no counters, so that a command that counts
its own processes keeps the 9700X's five free ones), `hot-loops FUNCTION DISASSEMBLY SAMPLES
[--loops N]`, `label-spills FUNCTION TAG INPUT.s OUTPUT.s`, `spill-report
FUNCTION LABELED.s DISASSEMBLY SAMPLES [--slots N]`, `branch-misses BRSTACK [--bias
ADDRESS] [--disassembly FILE] [--branches N]`, `start-trace OUTPUT
COMMAND...` (runs COMMAND, whose first word is its executable's path, with a
breakpoint at the entry of every function of the executable, each removed as
it is reached, and appends to OUTPUT a line `trace` and the address of each
function the command ran, in the order they first ran: what it runs,
exactly; its exit status is the command's) and `start-order SYMBOLS
SAMPLES...` (the functions that `start-trace`'s traces or `perf script -F
ip,brstack` samples ran, by their copies in `readelf -sW` of the executable,
grouped by the first sample file that ran each, smallest command first,
each group in address order, or for a file of several traces by how many of
them ran each, for `cmake/BusterStartOrder.txt`: the build guide's "The
start's code order");
`docs/profiling.md` has the
perf and objdump commands that make their inputs. Run `ab` itself outside the
9700X's lock, with `--lock ~/buster-fast-bench/exclusive.sh`, which takes it
for each run. The 9700X job's test step runs the tests.

## Regression verdicts

The native `build/performance/paired` reader consumes bounded `time-runs`
captures with an identical-base control. Its plan fixes whether a unit is a
matched relative layout or a Williams-ordered block. The JSON report gives
absolute timings, paired effects, uncertainty, the practical budget and the
control result. [Reader, calibration and baseline commands](../performance/readers.md#paired-performance-verdicts)
