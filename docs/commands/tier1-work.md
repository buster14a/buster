# tier1-work

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

Two measurements of what Tier 1's pipeline reads and what it costs, built for
[#4336](https://github.com/buster14a/buster/issues/4336)'s redesign
([#4400](https://github.com/buster14a/buster/issues/4400), its step 0): the
pipeline's instructions by part and by function, and the shape of the typed
streams it compiles. Neither changes generated code.

## Instructions by part and by function

```sh
./build/compiler --tier1 --tier1-work --lanes 1 -c file.c -o file.o
./build/compiler --tier1 --tier1-function-work --lanes 1 -c file.c -o file.o
```

`--tier1-work` implies `--tier1-report` and adds one line to it, on standard
error; `--tier1-function-work` implies `--tier1-work` and adds a line for each
function of the unit, in source order. Both need `--tier1`.

```text
tier1-work  functions=N  uncounted=N  unit=  summaries=  lower=  expand=  passes=  select=  emit=  publish=  front=  back=
tier1-function-work  tier=tier1|tier0|none  entries=  rows=  records=  counted=0|1  unit= ... publish=  front=  back=  name=NAME
```

Each part is the **user-mode instructions the compiling thread retired** in it
(`c_check_tier1_work.c`: one `perf_event_open` counter a lane, read from its
page with `rdpmc` at the part's ends):

| part | what runs in it |
| --- | --- |
| `unit` | the inliner's unit stage (`check_tier1_inline_stage`), on the lane that claims it |
| `summaries` | the function's inline summary (`check_tier1_inline_build`): its lowering, its calls' expansion and its passes, by whichever lane built it |
| `lower` | admission and the lowering to the IR |
| `expand` | the calls' expansion, SROA and the solver before promotion |
| `passes` | promotion to the optimizer's verified result |
| `select` | the selection plan |
| `emit` | liveness, allocation and emission (`tier1_emit_function_cfg`) |
| `publish` | the copies into the output, the frame's events, scheduling and `-g`'s rows |

`front` is `unit` to `passes` and `back` is `select` to `publish`: the halves
#4336's first and its second and third sweeps replace. The totals include the
functions Tier 1 refused and those the inlining left without code, whose
summaries the pipeline still built. They do not include the stages both tiers
share after the records (branch sizing, the encoder, unwind, the object) or
anything before the typed stream.

On a function's line, `entries` is its typed stream's, `rows` its optimized
function's instructions as selection read them, `records` what Tier 1 wrote
for it (0 for Tier 0's and for a function left without code, `tier=none`).

- **Read them at one lane.** A summary's instructions are its own function's
  on every lane count, but a lane that waits for another's summary spins in
  whatever part it is in.
- **`uncounted`** functions' counters could not be opened or read (a host
  that refuses `perf_event_open`, as a container with
  `kernel.perf_event_paranoid` above 2 does): their parts are 0, and
  `counted=0` on their lines. The compile and its object are unaffected.
- **The counts are not a gate's input from another host.** They are
  deterministic to about five digits on one build and one machine; #4336's
  gates read them on the 9700X.
- Nothing is opened or read without the options: a lane's `working.work` is
  null and each part's end is one test.

`test-checker-driver` (`check_test_driver_tier1_work`) checks that both
options need `--tier1`, that the object's bytes are the same with and without
them, that the functions' lines are the unit's functions in order and that
their parts sum to the totals.

## The typed streams' shape

```sh
./build/compiler measure-typed-streams [--functions] [preprocessor options] file...
```

Each file is checked and lowered as `-c` lowers it, and every function's
typed stream is read once (`typed_stream_measure.c`). The report, summed over
the files, on standard output:

| lines | what they count |
| --- | --- |
| `typed-streams`, `-kind`, `-class`, `-sizes`, `-below` | functions and entries; entries by kind and class; functions by size |
| `-locals` | locals, parameters, those whose address is taken or that are objects, the promotable ones and how many of them have one definition, their reads and stores |
| `-blocks` | blocks (runs between leaders), edges, blocks with two predecessors or more, and how many values the stack holds where a block starts |
| `-loops` | loop headers by layout interval, the loops a transfer from outside enters past the header (`irregular`), intervals that cross without nesting, and the promotable locals stored in each interval |
| `-branch` | what a conditional branch tests |
| `-pointer-adds`, `-pointer-add-reader`, `-access-root` | a `PTR_ADD`'s second operand, who reads its result, and what a load's or a store's address is made of |
| `-calls`, `-callee` | calls by target, and what reading each callee the file defines once at every direct call of it would read, by the callee's size |
| `-family`, `-slice` | the functions with each construct #4340's first slice refuses, and the functions with none (`scalar`) or none but jump tables |

A function with an irregular loop always gets a `typed-streams-function`
line; `--functions` prints one for every function, with the families it has
and its name, which `--tier1-function-work`'s lines have too.

- A leader is an entry after a transfer, a transfer's target or a label. An
  indirect jump's edges are its table's labels', or every address-taken
  label's for a `goto *`.
- The model of the stack forgets every value where a block starts, so a root
  counted as "a value from another block" is one an arm of `?:`, `&&` or `||`
  left.
- "Defined in the file" is per file: a call of a function another file of the
  same program defines is not counted, as no unit-level pass could expand it.

`test-checker` (`check_test_typed_stream_census`) checks two fixtures whose
counts the source fixes: a loop, its locals and their definitions, an indexed
access, a call of a function the file defines; and a loop a `goto` enters
past its header.
