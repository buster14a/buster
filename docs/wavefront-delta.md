# How much of a C compile can disappear?

Independent development experiment for [#4961](https://github.com/buster14a/buster/issues/4961).
The reference tree is `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`. Keep that tree fixed for all
comparisons. Use identical Clang 23.1.4 release flags from `src/buster/app/drivers.flags` and
`BUSTER_HOST_ARCH=vector ./build.sh print-host-flags`.

The [experiment archive](https://github.com/buster14a/buster-performance/tree/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166)
contains independent source patches for 235 trials through `post3`,
the build script, launch and counter samples, input identities, replay
commands, analysis and differential tests. Later measurements follow on
the [matching evidence branch](https://github.com/buster14a/buster-performance/tree/codex/wf4961-delta-cad166/docs/measurements/wf4961-delta-cad166).
Use `shelf10` for the current prototype, `harbor2` for the earlier
integrated timed comparison and `ledger4` to
replay the subsequent deferred-definition experiment. I rebuilt both
and the reference from the archive and matched all three executable
digests. The rebuilt `ledger4` matched all 1,593 objects and diagnostics.

## Recommendation and cold result

Keep **`shelf10`** for the owner's comparison. This is the compiler
on this branch. It falls well short of 2×. The most useful change for
small sources is to schedule one working set across stages. For larger
sources, eliminate work in several passes together. A 64-byte source
window resolves punctuation and lexical events, a bit matrix orders
preprocessor reductions, a checked field map packs initializer rows,
and the body reader derives several indexes from the tokens when
needed. The encoder still writes native x86-64 ELF with the existing
branch patches and relocations. There is no input reuse across runs.

These are two development comparisons of the same binaries on one
hardware thread. Each row totals fresh processes for the entire project.
Source files are resident. Wall time runs from spawn to wait, including
writing a new regular object in tmpfs. The hardware counters measure
user instructions in the compiler from exec through exit. Reference
divided by prototype gives each paired speedup. Absolute values are
independent medians. Time and counts come from separate runs.

| Project | Pin ms | Branch ms | Speedup | Repeat | Pin M insn | Branch M insn |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.236 | 9.138 | 1.0104× | 1.0065× | 106.337 | 103.389 |
| Lua | 25.822 | 24.905 | 1.0378× | 1.0364× | 188.922 | 177.365 |
| musl | 306.598 | 268.121 | 1.1438× | 1.1469× | 1777.313 | 1450.160 |
| c-testsuite | 31.926 | 29.257 | 1.0889× | 1.0965× | 125.114 | 107.499 |
| RAD Debugger | 36.058 | 35.337 | 1.0211× | 1.0162× | 502.936 | 458.662 |
| radbin | 10.168 | 10.044 | 1.0117× | 1.0044× | 129.781 | 127.416 |
| lnk | 13.057 | 12.920 | 1.0113× | 1.0060× | 161.656 | 158.574 |

The equal-project geometric means were **1.0454×** and **1.0435×**.
Adding the seven projects by round before pairing gives **1.1111×**
and **1.1120×**. In the first run musl alone accounts for 71% of
the reference time. Counting all 1,593 sources once, the medians are
432.87 and 389.74 ms and 2,992.06 and 2,583.06 million instructions.
All four archived counter comparisons with this compiler give the
same aggregate instruction ratio to four decimals, 1.1583×.
This is much more work saved than time saved.

Reproduce with [the build and input guide](https://github.com/buster14a/buster-performance/tree/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166) and
[the compiler identities](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/arms.tsv).
Use sides 0 and 3 of [port-time](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/port-time.tsv)
and [shapes-count](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/shapes-count.tsv)
for the first estimates. The repeat is sides 0 and 1 of
[hull-time](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/hull-time.tsv). Sides 0 and 1 in
[beam-count](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/beam-count.tsv),
[quiver-count](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/quiver-count.tsv) and
[hulls-count](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/runs/hulls-count.tsv) repeat the counters.
Discard round zero, take the geometric mean of the two ratios in
each adjacent reversed pair, then the median across pairs. The
[wall detail](#save-space-by-scheduling-storage) gives uncertainty
within one comparison. This is a screen. Repeated measurements of
the same binaries do not remove code-placement effects.

For correctness, compare the ordinary compiler and the instrumented
compiler separately with the pin. Both matched all 1,593 complete
objects and diagnostic streams. This checks emitted bytes, symbols
and relocation records on the chosen inputs. The additional generated
tests include rejected programs. This evidence does not establish
language equivalence for untested inputs.

**What would change the recommendation?** Under the measured
[phase budget](#account-for-each-invocation-from-entry-to-exit),
halving the combined front and body time still misses 2× on SQLite
and RAD. On musl and c-testsuite even erasing both leaves over half
the compile. The process controls alone cost over one tenth of the
c-testsuite wall time. These bounds hold with the other costs fixed.
They are not a proof against a new architecture. A credible 2×
proposal must price the remaining work, including diagnostics,
first touch and header resolution, simultaneously with the new parser
and emitter. I would take the working-set design to comparison and
decline a rewrite based on parser or encoder kernels in isolation.

### How much more would have to disappear?

I reconstructed each child interval from the
[54,162 phase records](https://github.com/buster14a/buster-performance/blob/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/queries/profile-chrono.txt)
and matched all 364 reported medians to six decimal places. For the
following calculations keep all 16 nonzero rounds separate. The pool
is lexing, interning, macro processing and body lowering. The include
handler, file scope, structural scan, encoding, startup and output
remain charged. The
[totals and formulas](https://github.com/buster14a/buster-performance/tree/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/analysis/whole)
give both the project budgets and the cost of one traversal.

| Project | Pool share | Halve its cost | Make it free | Sensitivity | Needed for 2× | Needed for 10× |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite | 80.6% | 1.675× | 5.160× | 5.786× | 62.0% | 111.6% |
| Lua | 59.4% | 1.423× | 2.465× | 2.616× | 84.1% | 151.4% |
| musl | 36.6% | 1.224× | 1.578× | 1.616× | 136.5% | 245.7% |
| c-testsuite | 34.5% | 1.208× | 1.527× | 1.554× | 145.0% | 260.9% |
| RAD Debugger | 68.4% | 1.520× | 3.167× | 3.253× | 73.1% | 131.5% |
| radbin | 71.2% | 1.553× | 3.472× | 3.736× | 70.2% | 126.4% |
| lnk | 73.0% | 1.575× | 3.700× | 3.952× | 68.5% | 123.3% |
| All source files | 43.2% | 1.275× | 1.760× | 1.812× | 115.8% | 208.4% |

The sensitivity column credits the entire measured pool against
the ordinary compile time in the same round. Even with this allowance,
the traversal would need another 22.34 ms of savings to reach 2×.
The last two columns use the probe's own total. Values above 100%
require changes outside the pool. Reaching 2× on the equal-project
metric is a different target from reaching it on each of seven
projects. These estimates concern the reference compiler. Changing
one phase may change what later phases have to do too.

## Price the target first

The 22 December budget in #4961 puts SQLite at 153.4 user instructions per expanded token, 0.961
branch misses per token, 2.30 IPC and about 70 cycles per token including a cold start. Its body
stage owned 22.1 M of 47.2 M cold cycles. Erasing those cycles would yield 1.88×. Erasing lexing,
interning and preprocessing together would yield 1.61×. Even cutting **both** of those pools in
half leaves 27.25 M cycles, or 1.73×. A 2× design retaining the rest would have to remove 59%
of the combined cost. A 10× design would have to replace some of the remaining stages as well.

At eight dispatch slots per cycle, a stream with one operation per instruction and no stalls
would still cost 19.2 cycles per token. This is a conditional budget for the old instruction
stream. Fusion, instructions with several operations, dependencies, instruction supply and memory
traffic all matter. At 25.6–35 cycles per miss, today's misses alone expose 24.6–33.6 cycles per
token. That cost overlaps other stalls. It must not be added to measured stage time. The old
profile also predates work on C diagnostics. Measure this pin before using the figures to decide.

## Experiment

Investigate whether the one-byte kinds can drive **several** grammar steps per lookup. The key
question is how much binding, stack state and emitter state can stay implicit until a consumer
actually needs it. Price construction, misses, rare cases and all code still needed for diagnostics.
On the input side, test consuming lexical masks at the producer instead of classifying a second
materialized token stream. Check the cost of those boundaries against the full byte and instruction
budget. Do not count the same misprediction or data movement twice.

Use a new process per source, one thread, resident source files, a new regular tmpfs ELF object and
no compiler state from another invocation. Sum over every translation unit for a project. Separate
native timing and instruction counting. Compare objects and diagnostics independently of timing.
Census and stage builds are for attribution only. Preserve the existing C driver, diagnostic and
object contracts, including the contents of emitted functions and relocations. Leave qualification
to the owner.

## Reprice on the pin

For this screening run on CPU 2 of the 9700X, the production driver starts from exec for each
source. Each cold row below uses medians of four complete counter rounds on the reference side
of the `pp2` comparison. Groups ran 100% of enabled time. The denominators and stage attributions
come from separate reference `buster-wf --perf-stages` runs, seven iterations of SQLite and five
of RAD Debugger. Driver construction, tracing code placement and process lifetime differ. Use
stage costs as estimates and leave the residual unassigned. No stage is charged twice.

| Measured reference | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Expanded tokens | 671,742 | 2,935,264 |
| User instructions per token | 158.30 | 171.34 |
| User branch misses per token | 0.950 | 0.441 |
| User IPC | 2.29 | 3.02 |
| Child cycles per token, including kernel | 74.70 | 66.33 |
| Kernel cycles per token | 5.65 | 9.52 |
| Cold user cycles, M | 46.38 | 166.77 |
| Cold kernel cycles, M | 3.79 | 27.93 |
| Warm lex + intern + preprocess cycles, M | 8.86 + 3.82 + 5.36 | 26.46 + 21.79 + 22.03 |
| Warm body cycles, M | 22.20 | 60.32 |
| Warm structure + file scope cycles, M | 0.69 + 2.22 | 3.87 + 17.29 |
| Warm encoding + ELF cycles, M | 1.85 + 0.40 | 5.12 + 1.93 |
| Warm stage sum / uninstrumented user cycles, M | 45.48 / 45.37 | 158.81 / 163.39 |
| Warm retired ops, M | 99.1 | 460.6 |

A child-cycle budget excludes the parent's launch work. Holding kernel cost constant, doubling
throughput would leave **31.70 and 23.65 user cycles per token**. Keeping the instruction streams
would take 4.99 and 7.25 IPC. Even perfect use of eight dispatch slots with today's measured
retired operations would consume about 18.44 and 19.62 cycles per token. This conditional floor
ignores wrong-path work. At constant miss counts, 25.6–35 cycles per miss expose 24.33–33.27
and 11.30–15.44 cycles per token. Don't sum these two bounds. At 10×, SQLite would have just
1.82 user cycles per token and RAD's kernel work alone would exceed its budget.

| Counterfactual with all other cycles fixed | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Erase all body work | 1.79× | 1.45× |
| Erase lexing, interning and preprocessing | 1.56× | 1.57× |
| Halve both pools | 1.67× | 1.50× |
| Fraction to remove from both pools for 2× | 62.4% | 74.5% |

Each speedup divides cold child cycles by those cycles less the estimated saving. The last row
divides half the child cycles by the sum of those two stage pools. A different algorithm
can change these costs. For musl, the same cold sample gave 747 M
user and 699 M kernel cycles, and for c-testsuite 65 M and 76 M. Preserving those kernel costs
puts 2× close to the limit for musl and beyond it for c-testsuite before any launch overhead.

The body is the primary instruction delivery problem. With 32 KiB of L1 instruction cache, the body
accounts for 221 K of 374 K measured L1I misses and 3.89 M of 6.69 M op-cache misses on SQLite.
On RAD the corresponding counts are 859 K of 1,290 K and 12.60 M of 20.93 M. For data access,
SQLite's interner has 140 K L1D misses versus the body's 181 K, and RAD's has 888 K versus 839 K.
Those misses include L2 hits. Counts do not assign separate cycles to memory stalls. This motivates
attempts to remove control transfers in the body and to avoid dependent address construction in name
handling. The actual savings have to survive a complete source-to-object comparison.

## Where the stalls are

Five more cold reference runs for each event group on CPU 2 gave the following means.
These are unmultiplexed user events. The L2 data miss estimate subtracts hits from requests.

| Mean count | SQLite | RAD Debugger |
| --- | ---: | ---: |
| `l2_cache_req_stat.dc_access_in_l2` | 1,199,570 | 5,879,508 |
| `l2_cache_req_stat.dc_hit_in_l2` | 1,056,161 | 5,172,787 |
| Estimated L2 data misses | 143,409 | 706,721 |
| `l2_cache_req_stat.ic_fill_miss` | 132,631 | 312,584 |
| `ls_dmnd_fills_from_sys.local_ccx` | 95,275 | 365,189 |
| `ls_dmnd_fills_from_sys.dram_io_all` | 684 | 59,229 |

About 88% of the reported data requests hit in L2 in both workloads. Nor does every L2 miss go
to DRAM. The events have different scopes, and in particular the SQLite DRAM/IO event had 37%
reported variation. A bandwidth model that charges every L1 miss as a DRAM access would grossly
overstate the return from eliminating a token buffer.

To locate expensive branches I sampled user cycles at period 30,109 with the taken-branch stack
enabled, using 55 fresh SQLite and 16 RAD compiles. I filtered to addresses in the compiler and
excluded the newest stack entry per sample. SQLite showed 7,376 recorded mispredicted transfers
in the expression evaluator, 4,554 in the body walker and 4,309 in the encoder. The encoder's
rare-format guard and extra relocation loop accounted for 1,468 and 1,569 entries. On RAD the
same two branches accounted for 651 and 1,047 entries. These stacks overrepresent expensive
windows and miss untaken branches. They identify candidates but cannot price the savings. In
particular, **all** of encoding was only about 1.85 M warm SQLite cycles.

## First integrated experiment

The common idea is to move a proof of what to do to a boundary where it covers several values.
Keep addresses relative to that boundary, use a mask or permutation for placement and leave
unsupported input for the ordinary compiler. Nothing survives from one source invocation to
the next.

* The lexer consumes byte events in 64-byte windows. Short hexadecimal integers can be
  converted as a group when interning resolves the remaining token payloads.
* The expander can handle calls separated by punctuation in one window. Slot masks and
  permutations splice arguments, including runs of several tokens. Expansion stops before
  a call that needs a different macro rule.
* An initializer can derive its destination map while checking the first ordinary row.
  Every later row must match the complete syntax and the designator names. Revalidate
  the new values and enum bindings before **any** write. Accumulate into four words and
  preserve bits outside the stores, including padding. A nested aggregate clear is an
  ordered effect too. Refuse the map on overlap or an unsupported operation.
* For flat rows, encode width and absolute bit position together. Prefix counts of commas
  produce a lane-to-field map even through bitwise OR chains. The same vector loop now
  handles both fixed and variable rows and deposits carries across the 64-bit boundary.
* The native encoder assigns each register its REX and ModRM contributions together and
  transposes relocation lanes into records in object order. The original slot counts and
  width selection remain visible to the branch patcher, prologue patcher and object writer.
* Per-tile interning scratch and downstream structural masks have disjoint lifetimes.
  Overlap their storage and keep the warm working set small on short translation units.

For triage I counted dynamic basic blocks under Intel Pin on the cloud VM. The counts below
are instructions in the static executable, with a repeat instruction counted once. These numbers
exclude the kernel and differ from the hardware instruction events. Each row is a separate build
against the pin. Code placement and effects in common callees make summing the rows unreliable.

| Independent build | SQLite M instructions | RAD Debugger M instructions |
| --- | ---: | ---: |
| Reference | 105.560 | 502.484 |
| Lexical byte events (`stride2`) | 104.707 | 501.328 |
| Deferred hexadecimal values (`num2`) | 105.514 | 489.827 |
| Macro substitutions (`mesh1`) | 105.438 | 492.490 |
| Typed nested row map (`map3`) | 105.652 | 493.666 |
| Common flat row packer (`flat1`) | 105.559 | 498.392 |
| Register roles and side records (`press4`) | 104.759 | 499.602 |
| Scratch overlap (`mat3`) | 105.559 | 502.389 |
| Combined (`strip1`) | 103.832 | 462.869 |

This removes 7.9% of the traced instructions on RAD and only 1.6% on SQLite. All 1,593
source invocations had identical object bytes and diagnostic output on the cloud VM.
The shared shape of these savings matters. Large batches of fields, names and substitutions
exist in generated data. They are much less common in control flow, where a new mechanism
must address binding, decisions and emission together. An instruction reduction on one large
unit is insufficient evidence of an overall win.

## Do ordinary operators need a parser stack?

For a flat sequence of eight operands, a single 8×8 comparison contains the entire
reduction order. Give incoming operator `r` the key `2 * precedence + right_associative`.
Give a pending operator `j` the even part of its key. Append a zero terminator.
In each row, keep the first column with `r > j` whose incoming key is at most the pending
key. This is exactly where `j` reduces. Any operator still above it at that point has
at least its precedence, so it too must reduce. Equal keys on entry use the ordinary
left or right association rule. Short circuiting and conditional expressions stay in
the general parser.

Isolate the low bit in each row with byte subtraction and AND. A GFNI transpose with
unit vectors reverses each column. Compress a constant matrix of byte pairs `(r << 3) | j`
under that mask. The low word now holds postorder, with the most recently pushed member
of a tie first. There are no precedence decisions in the reduction loop. Each pair joins
the adjacent intervals ending at `j` and `r`, replacing the latter. At step `k` (zero based)
the destination slot is `r - k - 1`. Leaf reads that can emit code and moves of waiting
values still take place in source order. The ordinary member and binary emitters are
shared. A prototype also keeps all eight mutable values in one ZMM register.

The independent stack oracle compared the complete order for all 5,380,840 sequences
of zero through seven operators drawn from the nine precedence and associativity classes.
All agreed. On SQLite, 17,459 of 50,674 expressions passed the full grammar and binding
checks, yet **only 889** needed more than one binary operator. On RAD it was 776 out of
137,752 invocations. Even after bypassing matrix construction for the trivial groups, the
register version (`tree3`) used 107.032 M and 506.485 M traced instructions vs 105.560 M
and 502.484 M. Removing work on a parser stack does little for the common cost of deciding
what kind of expression this is, reading a name, choosing the operand conversions and
emitting the result. A useful vector group would need to span many independent operations.

## Filling lanes across statements

Adjacent compatible statements give little more room. At each of the 74,601 statement
visits in the SQLite trace I tested a local assignment from a local or integer, allowing
one field on either operand, before checking types. Only 1,970 such statements participated
in runs of at least two in the 32-token windows, and 410 in runs of four or more. For
RAD the corresponding figures were 2,828 and 533 at 113,390 visits.

I tried doing the syntax work for **all possible starts** in parallel, even though
the decisions about where to enter the walk have to stay sequential. After preprocessing,
the length byte of each token in the current function is available. The first variant
propagates terminal bits backwards across fields and operators. The second uses a nibble
per operand. A permutation by each operand's end reads its operator, and another permutation
reads a possible complete right operand. Windows advance by 56 tokens so that a form of
eight tokens can straddle the boundary. Truncating a nested expression still takes precedence.
Bindings and the evaluation of accesses stay on the original timeline.

The second variant (`ribbon2`) dispatched 15,657 of 50,674 SQLite calls to the new reader.
It used 104.918 M and 503.146 M traced instructions, including the cost of the new pass.
Inlining the reader into the ordinary walk increased the evaluator's code size to 6,416
bytes and lost almost all the SQLite saving. Sharing the typed reduction as a separate
function instead increased dynamic saves and restores.

A further experiment (`ribbon6`) put declaration shapes in the same bytes. An even nonzero
descriptor points to a declarator's name. Only a typedef binding or the keyword `int` may
activate one. The binding itself carries the type reader's eligibility check across uses,
including scope restoration. An ambiguous `a * b` still takes its meaning from the binding at
the point of use. This used 105.735 M and 505.118 M instructions. Testing 12,288 generated
translation units with typedefs, shadowing, pointers, alignment, scope exits and invalid
declarations yielded 10,419 accepted and 1,869 diagnosed, all matching the reference.
Paying to check positions the reader never visits consumed the savings in the type reader.

## One place where the matrix can replace whole passes

I counted instructions in every translation unit, including all 33 Lua inputs and all
220 c-testsuite inputs. The functions that handle directives, scan inactive branches,
read conditions, look up lazy names and register, parse and compile definitions account
for 37.6% of traced Lua instructions and 43.6% of traced c-testsuite instructions. On
SQLite and RAD they account for about 9.4% and 5.7%. These are disjoint function bodies
in the traced binary, excluding their callees unless the callee is itself in the set.

A preprocessor condition containing a function-like macro can visit four representations.
It reads the arguments into expanded-expression tokens, substitutes them into a temporary
array, joins pasted tokens, rescans the result into another array and invokes a precedence
parser. The surrounding expression often only needs a number.

In `logic3` the replacement list itself is the expression. Check a flat numeric argument
list, classify the replacement tokens in one vector and form masks of parentheses,
operands and operators. The positions needing an operand are the start and the positions
right after an opening parenthesis or operator. They must be exactly the positions of
operands and opening parentheses. Reject anything left unclassified. The opening and
closing counts must agree. These tests imply that the number of operands is one more
than the number of binary operators.

For each operator, count the parentheses of either kind among earlier positions. A run
of closing parentheses can end only at an operator or the end. Thus checking positive
depth at the operators also proves the whole expression is a single parenthesized
operand, as required at this entry to the preprocessor. Use the depth as the high nibble
of a comparison key and ordinary precedence as the low nibble. A depth outside 1–15
at an operator or more than seven binary operators goes to the ordinary reader.
The matrix gives postorder directly. Resolve each leaf against the **current** macro
definitions. Apply the same `wf_pp_binary` including unsigned conversions and suppression
of division by zero in unevaluated operands. No definition from a previous invocation
enters the calculation.

A second form joins raw identifier fragments into a single name, preserving the cumulative
space limit for intermediate pastes. Both forms decline before changing any compiler
state if a required proof fails. The general expander still handles rescanning, dynamic
and recursive definitions, conditionals, recorded dependencies and diagnostics.

The independent parenthesis stack agreed on 11,111,111 operator sequences of lengths
zero to seven and 2,000,000 more with varied nesting. The production compiler matched
all seven projects. Two additional differential sets of 6,144 translation units each
tested conditions and pasted names, with 2,723 and 3,783 accepted respectively.
The other cases matched the reference's failure status and diagnostic text.

## Cold results from the first integrations

These are development comparisons on CPU 2. `strip1` is commit `3d44306e4e`.
Each timing is the median of 20 complete project compiles in milliseconds. Alternate
which executable goes first, combine adjacent log ratios, then exponentiate their
median for speedup. This controls for order, so dividing the two column medians
can give a slightly different answer. Brackets give the middle 95% of 4,096 resamples
of those ten pairs. They describe run-to-run variation at this placement. They do
not account for selecting among designs or variation between linked executables.
The last two columns use a separate 14-round experiment with user instruction counters.

| Project | Pin ms | strip1 ms | Speedup [interval] | Pin M insn | strip1 M insn |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.108 | 9.118 | 1.0009 [0.9995, 1.0023] | 106.337 | 104.599 |
| Lua | 25.674 | 25.506 | 1.0074 [1.0032, 1.0086] | 188.922 | 187.988 |
| musl | 305.411 | 299.123 | 1.0213 [1.0187, 1.0236] | 1777.313 | 1774.627 |
| c-testsuite | 31.764 | 31.018 | 1.0189 [1.0130, 1.0313] | 125.114 | 124.520 |
| RAD Debugger | 36.033 | 35.606 | 1.0125 [1.0099, 1.0139] | 502.936 | 463.050 |
| radbin | 9.886 | 9.862 | 1.0030 [1.0024, 1.0048] | 129.782 | 128.618 |
| lnk | 12.898 | 12.876 | 1.0013 [1.0003, 1.0033] | 161.656 | 160.065 |

The geometric mean speedup is 1.0093×. The project that saved the most instructions
didn't save the most time. On musl, median minor faults fell from 142,111 to 121,503
and kernel cycles from 683.6 M to 660.1 M. Reducing the number of pages that must
exist just to start compilation is valuable even with almost no instruction savings.

The independent `logic3` build at `a5b5794232` had a different profile. In a six-way,
12-round counter experiment it reduced user instructions from 125.1 M to 110.0 M on
c-testsuite and from 188.9 M to 180.1 M on Lua. User cycle speedups were 1.059×
and 1.021× respectively. The other five projects were within 0.5% of the reference
in user cycles. Both statement classifiers (`ribbon2` and `ribbon6`) increased user
cycles on all seven projects, by about 2% on SQLite. Drop those classifiers.

## Can skipped groups stay in registers?

A false condition is enough to skip the ordinary tokens, but the compiler must
still account for nesting, alternate arms, malformed expressions, comments, line
splicing and header state. For a sequence of tests of macro existence, prove the
grammar and compute the truth value straight from source. Keep a running conjunction
and whether an earlier disjunct succeeded. Check the grammar in short-circuited
operands too. Read the current definition bitmap on any possible Bloom hit.
Decline speculation during header dependency tracking.

In parallel with the test, look for bytes that could change the end of the group.
Require an unambiguous line containing only the closing directive as the first such
event. An earlier slash, backslash, digraph or ambiguous marker forces the ordinary
skip scanner. After a successful close, the next test can follow directly.
The cursor advances past a test only on success. A failure to recognize the next
one leaves it for the ordinary reader.

In `wave6`, four vector scans produce up to eight byte offsets relative to the same
base. Compress each mask against a ramp, combine the results in one register and
consume two offsets each time a group and the following opener both check out.
A refilled register needs no carry across reads. On the sampled musl file this took
517,431 traced instructions against 651,722 for the reference. The three-vector
lookahead for a single group (`wave2`) used 512,801 and validating a whole condition
with bit equations (`wave3`) used 536,581. The register stream matched all project
objects and 12,288 generated cases of grouped tests in repeated headers, including
1,979 diagnosed cases. This is a feasibility result pending hardware measurements.

## Install declarations by interval

An instruction trace of all 1,336 musl invocations gave 1,774 M instructions.
Handling definitions consumed 409 M in `wf_define_streak_batch`,
`wf_register_define_prehashed`, the full definition reader and the body and
template builders. Name resolution is an additional cost. The medium-key
insertion helper alone used 104 M, and searching for predefined names used 75 M.
The same definition routines took only 3.8% of SQLite. The search for speedup
has to account for very different mixes of work.

Of 763,431 definitions in the streak reader on musl, 700,040 arrived in full
groups of eight and 704,870 created a new name in a simple definition. That
is enough density to try a different representation for a declaration. Use
an interval of new identifiers and a parallel interval of macro numbers.
Insert names into the hash table in source order so the next key sees exactly
the right table. On a conflict, an existing key or a nontrivial definition,
publish the completed prefix and let ordinary processing handle the suffix.
Contiguous intervals allow vector stores for forward and reverse bindings,
identifier lengths, versions and expansion data. The two membership bitmaps
need one or two word updates regardless of how many names were inserted.

There is one more constraint. In a short compilation, compiler-defined
identifiers don't all have entries in the live hash table yet. Probing that
table alone cannot prove a name is new. Give the compiler's existing 1,024
predefined-name slots a 7-bit fingerprint and a 9-bit ID. Any insertion
collision saturates the fingerprint at the **original** slot. A mismatch in
a nonsaturated slot excludes every predefined name. A possible hit still
goes through full spelling comparison. Preserve the exceptional short
spellings and the separate snapshot format. The generator and reader both
check the size limit. These constants depend only on compiler-defined names.

In a third experiment a parser transposes eight physical lines into columns.
Four scans compress newline positions, then the register containing each
column holds eight independent 64-bit pieces of source. Combine the word
masks, count trailing name bytes and use the lengths to gather the values.
A pair of multiply-adds reduces four digits at a time. A second pair of
columns produces eight ordinary identifier hashes. An unsupported byte
cuts off the accepted prefix. No header or other source data is reused.

| Build against pin | musl aio.c | musl getpid.c | musl strlen.c |
| --- | ---: | ---: | ---: |
| Pin | 6,398,297 | 1,291,928 | 651,722 |
| Empty initial slot (`seed1`) | 6,089,300 | 1,176,319 | 632,571 |
| Fingerprint (`seed2`) | 5,923,809 | 1,119,046 | 623,153 |
| Also install intervals (`seed4`) | 5,806,511 | 1,034,982 | 616,976 |
| Also transpose definitions (`seed6`) | 5,797,685 | 1,038,827 | 618,644 |

These are traced instructions. The examples include the largest definition
streak cost in the full musl trace (`aio.c`) and two smaller units. Most of
the savings come before transposition. Two million source windows of varied
line widths and mutated bytes checked every accepted column against a scalar
grammar, value converter and the ordinary identifier hash.
The compiled reader matched all 1,593 project outputs and 24,576 additional
translation units with varying names, replacements, redefinitions and headers.
The pin accepted 19,129 and diagnosed 5,447. Rebuilding the compiler's predefined
table with the modified generator reproduced the committed bytes.

For the conditional-group experiments, 16 hardware counter rounds on all seven
projects favored simple lookahead. On musl the user cycle ratios were 1.039× for
`wave1`, 1.040× for `wave4`, 1.007× for the memory queue and 1.022× for the
register queue. The latter also cost 1.4–2.0% on Lua and c-testsuite. Keep
`wave1` for the next integration. It uses ordinary name lookups and also accepts
the form without parentheses.

## Integrating the three header changes

The definition fingerprint alone saved 6.5% of musl user instructions and
5.5% of user cycles across 14 interleaved counter rounds. Adding interval
installation saved 9.5% and 5.6% respectively. The transposed reader gave
back about two points of the cycle saving. A medium-sized name table is
already very efficient. The important part is avoiding the lookup entirely.
Drop the transpose and compare both other forms when linked with the rest of
the changes.

`crest1` combines `strip1`, `logic3`, `wave1` and the fingerprint from
`seed2`. `crest2` also installs intervals as in `seed4`. Both matched all
1,593 objects and diagnostic streams. Traced counts help price the change
before native timing. The last three rows are individual musl translation units.

| Source | Pin M insn | crest1 M insn | crest2 M insn |
| --- | ---: | ---: | ---: |
| SQLite | 105.560 | 103.377 | 103.238 |
| RAD Debugger | 502.484 | 462.661 | 462.340 |
| radbin | 129.103 | 127.616 | 127.445 |
| lnk | 160.990 | 159.048 | 158.875 |
| aio.c | 6.398 | 5.342 | 5.225 |
| getpid.c | 1.292 | 1.076 | 0.992 |
| strlen.c | 0.652 | 0.488 | 0.481 |

A second instrumented build of the pin recorded expression entries by caller.
For SQLite only 2,629 of 50,674 invocations were single, ordinary leaves.
Zero of the 21,734 expression statement entries were in that group. The
corresponding total on RAD was 6,239 of 137,752. A leaf recognizer around the
entry point misses most of the opportunity. Look inside the 112,458 and
380,944 operand dispatches instead.

In a 16-round, four-way hardware counter comparison, `crest2` at
`4b3a7f8305` reduced instructions across all seven. Direction and magnitude
depend on the project. These counts cover whole projects including all
compiler invocations. Cycle ratios omit kernel time and the parent.

| Project | Pin M user insn | crest2 M user insn | User cycle speedup |
| --- | ---: | ---: | ---: |
| SQLite | 106.337 | 103.969 | 1.005× |
| Lua | 188.922 | 177.228 | 1.035× |
| musl | 1,777.313 | 1,398.380 | 1.129× |
| c-testsuite | 125.114 | 107.504 | 1.088× |
| RAD Debugger | 502.936 | 462.479 | 1.013× |
| radbin | 129.782 | 128.077 | 1.005× |
| lnk | 161.656 | 159.523 | 1.004× |

## Remove one expression stack pointer

Can we recover every pending value's position directly from its operator?
Use a single cursor into two arrays. A record holds the current left operand
and the preceding 32-bit operator. A prefix operator contributes a placeholder
that saves no register. A zero predecessor ends the expression, so pushing
and popping always transfer a record. In the native operator, six bits
normally spent on an arithmetic shortcut now give the number of waiting
values. Binary tokens recover that shortcut from the same operator table used
for parsing. Unary token bytes split around the prefix bit. Branch operators
carry a three-bit branch kind. Both the known and unknown paths through
short circuit and conditional expressions use this representation.

Nested calls must start at precisely the old stack boundary. For V values and
O operators, reserve max(V + 1, O) slots, exactly as with O − 1 predecessors
under the previous register top. The backing store has headroom for prefix
chains near the recursion limit. The rejection thresholds stay fixed.

A pending operator always has a nonzero payload below the associativity bit.
The incoming precedence threshold has all these bits clear. A single
comparison can therefore distinguish three actions. Greater reduces, equal
finishes, less shifts or resumes postfix processing. The equality case is
possible only with an empty stack and a terminating token.

| Change against pin | Traced SQLite M insn | Conditional branches in evaluator, M |
| --- | ---: | ---: |
| Pin | 105.560 | 2.063 |
| Save even a null predecessor (`heel2`) | 106.069 | 1.978 |
| One cursor, 16-byte records (`heel3`) | 107.229 | 1.975 |
| Same cursor, parallel arrays (`heel4`) | 105.877 | 1.975 |
| Absolute position (`heel5`) | 108.071 | 1.975 |
| Embed the value count (`heel8`) | 105.532 | 1.975 |
| Also use three-way precedence (`heel9`) | 105.354 | 1.876 |
| Preassign each nonterminal destination (`heel11`) | 106.115 | 1.826 |

The 16-byte record needs extra address arithmetic. With parallel arrays the
four- and eight-byte scales are directly usable. Moving the register choice
earlier removed even more branches but increased the work of every shift.
The variant with the smallest instruction count matched all 1,593 objects
and diagnostics and 24,576 additional nesting tests, including 4,909 errors.
Another 24,576 units combining binary operators, calls, differently typed
members and pointers also agreed. Of those the pin diagnosed 7,964.

## End-to-end test of the header work

Four executables in one timing run, 24 rounds of each project after round zero.
Use the same balanced pairs and intervals as for `strip1`, with twelve pairs
here. Rotate the first compiler every two rounds. Counts for `crest1` are from
the same counter run as `crest2`. These are development results on CPU 2.

| Project | Pin ms | crest1 ms | crest1 speedup [interval] | crest1 M user insn | crest2 ms | crest2 speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.227 | 9.167 | 1.0052 [1.0007, 1.0092] | 104.119 | 9.204 | 1.0032 |
| Lua | 25.693 | 24.961 | 1.0305 [1.0276, 1.0336] | 177.739 | 25.029 | 1.0269 |
| musl | 306.067 | 285.374 | 1.0728 [1.0719, 1.0737] | 1,451.901 | 285.017 | 1.0752 |
| c-testsuite | 31.990 | 30.333 | 1.0566 [1.0463, 1.0605] | 107.608 | 30.298 | 1.0566 |
| RAD Debugger | 36.034 | 35.681 | 1.0100 [1.0088, 1.0111] | 462.810 | 35.659 | 1.0101 |
| radbin | 9.959 | 9.927 | 1.0061 [0.9985, 1.0084] | 128.264 | 9.915 | 1.0041 |
| lnk | 13.033 | 13.041 | 1.0027 [0.9967, 1.0048] | 159.712 | 12.983 | 1.0043 |

The seven-project geometric means are 1.0092× for `strip1`, 1.0259× for
`crest1` and 1.0254× for `crest2`. The latter two are effectively tied.
Use the simpler `crest1` as the starting point for the next integration.
The extra interval logic saves nearly 53 M more instructions on musl, yet
the difference in median compile time is under half a millisecond across
the entire library.

## Lex comments and literals as intervals

Form bit maps O and C with a bit at the slash of a block opener and closer.
For nonoverlapping delimiters, the borrow into bit i of C − O gives the state
before byte i. An opener sets it, a closer clears it, every other byte passes
it on. Thus `((C - O) ^ C) | O` covers comments including both slashes.
Clip at the last close, abandon ambiguous overlaps, and stop at the first
other event. A second subtraction from a newline map handles complete line
comments when the intervals are disjoint and free of escapes. The scalar
reader handles the rest, including splices.

A quoted token can be an operator with many bytes. Deposit alternating bits
at quote positions to get L, then R is the remaining quotes. R − L marks
the internal boundaries to erase when compressing token starts and ends.
Use the first byte for the kind and keep the original position and length.
Literal prefixes, unmatched pairs, newlines and special characters still
take the existing paths. A single-quoted pair must be exactly two positions
apart and have a valid middle byte.

Two adversarial cases caught mistakes missed by all seven projects.

* If a later delimiter shares a byte and disables the parallel mask, a valid
  early close can remain in the block. The slow scan must start just past the
  opener. Skipping to byte 63 lost both declarations in
  `/*x*/ int a; /*/y*/ int b;` followed by a long block comment.
* Shifting a left single quote in lane 62 by two silently drops it. With a
  double quote in lane 63 the compiler could then report the wrong error.
  Check the high bits explicitly before accepting any character constant.

With both fixes, the prefix scanner plus literal edges (`tide7`) matched
all seven projects, 8,192 randomized comment cases and 16,384 literal cases.
For SQLite it used 105.085 M traced instructions vs 104.707 M for the
simpler prefix scanner. Extra parallel recognition has to pay for itself
on the many windows where there is nothing to recognize.
The variant combining both subtractions and both kinds of literal
(`tide10`) also matched the seven projects, the two adversarial inputs and
8,192 randomized literal cases. Its implementation is kept in this
experiment's checkpoint for study.

On CPU 2, 18 interleaved counter rounds of the four single-source projects
gave SQLite user-cycle ratios of 0.9961× for `tide10`, 1.0060× for
`tide7` and 1.0062× for `stride2`. Reading four vectors per long
comment in `tide8` reached 1.0070×. Keep `stride2` for simplicity.
The single-cursor expression experiment (`heel9`, 20 rounds) gave
1.0032×, 1.0104×, 1.0042× and 1.0035× for SQLite, RAD, radbin and lnk
respectively. The extra stack headroom also moves other engine members,
so test a storage-only control before attributing that effect.

## Keep the spelling alongside the token reference

One interning block is 2,048 tokens. For names of 1–24 bytes, a 16-bit
queue entry can hold both the position from the aligned block start and
the spelling length. The position takes bits 5–15. This removes a second
dependent lookup through the original token number. For short names,
shifting the reference by three puts the bit count in the low byte, which
is all that BZHI uses. For longer names, load four references together.
Permute each low byte across half a vector and compare against 0–31 to
get two pairs of length masks without crossing into integer registers.

`band6` goes further. Compress the original source positions with the
same lane masks and keep them available for miss recovery, even when the
lookup has already written a provisional identifier ID. This can share
storage with the long-name key buffer because the long-name queue drains
after both short queues. The order of names within each class, insertion,
rehashing, full-key equality, macro handling and dynamic builtins stay
with the existing implementation.

| RAD on the cloud, dynamic trace, M | Total instructions | Loads | Stores | 9–24 byte loop instructions | Block scan instructions |
| --- | ---: | ---: | ---: | ---: | ---: |
| Pin | 502.484 | 100.906 | 53.241 | 24.145 | 5.455 |
| Packed references (`band4`) | 502.587 | 98.245 | 52.787 | 23.863 | 5.894 |
| Vector lengths (`band5`) | 501.856 | 98.513 | 53.260 | 23.133 | 5.894 |
| Source positions (`band6`) | 500.931 | 99.126 | 52.755 | 21.234 | 6.867 |

The scan gets more expensive for all tokens. On SQLite the change costs
107 K instructions across the entire compile. `band6` matched all
1,593 objects and diagnostic streams plus 12,288 generated identifier
cases, including 2,759 diagnosed inputs. Check native counters before
choosing any of these representations.

A later alternative (`band7`) gathers locations only for 9–24 byte names,
sixteen at a time, retaining a maximum of 64 between checks. It drops the
RAD trace to 500.303 M instructions. Here are the hardware results for
the same pin, 30 rounds. Larger ratios are better.

| Representation | SQLite user cycles | RAD user cycles | RAD user instructions |
| --- | ---: | ---: | ---: |
| `band4` | 0.9949× | 0.9885× | 0.9998× |
| `band5` | 0.9579× | 0.9840× | 1.0013× |
| `band6` | 0.9956× | 0.9964× | 1.0031× |
| `band7` | 0.9991× | 0.9952× | 1.0044× |

Drop all four. Scattered loads can already run independently. Putting a
new dependency in front of them or paying to produce a separate stream
has a visible cost. The storage-only control for `heel9` also counsels
against adoption. Over 14 more rounds, the single-cursor walker relative
to the control managed 1.0008× on SQLite, 1.0012× on RAD and 0.9929×
on c-testsuite. The earlier gains did not repeat.

## Choose conversions and operations together

A scalar expression rarely has enough independent operators for a vector.
One binary operator can still have many **rules** evaluated in parallel.
Use eight bits for simultaneous tests. Each left and right operand
contributes a mask, and so does the incoming operation. A bit survives
the intersection if and only if all three require the same exception.
For example, widening needs special treatment when the left is 64 bits,
the right is smaller and isn't a signed integer immediate, and the
operation checks that direction. An assignment can ignore narrowing
only for an unused result going to memory. Compare and arithmetic have
different pointer rules.

A 2 KiB table takes two storage bits, the three size and signedness bits
and three pointer depth bits. Each word contains both masks, a mask
against the original type, load opcode, promoted type, store width and
immediate extension flag. A pointer to a floating type must ignore the
floating bit, while an array must still fail the test. The complete
types and register conflicts are available to the existing general
reducer. A second 256-byte table adds the operation mask, native
instruction and both condition codes. This representation also selects
the flags passed directly into a following branch.

| Variant | SQLite M instructions | RAD M instructions |
| --- | ---: | ---: |
| Pin | 105.560 | 502.484 |
| Operand masks only (`weft1`) | 105.096 | 501.501 |
| Also operation masks and flags (`weft2`) | 104.978 | 501.050 |
| Merge assignment and arithmetic checks (`weft3`) | 106.146 | 504.136 |
| Compress load, ALU and condition in one vector store (`weft4`) | 105.174 | 502.048 |
| Reuse the operand masks for simple statements (`weft5`) | 105.294 | 501.454 |

A separate enumeration checked the exception decisions and selected
load, promoted types and width against the reference over 21,233,664
cases. It covered all 128 low type codes, three storage forms and six
examples of high type bits per operand under four policies. All
matched. All five builds matched the seven projects. `weft2` also
matched 24,576 generated source inputs varying the operand types,
storage, operators and uses, including 12,904 diagnostic cases. The
table is a prototype. Its size, key extraction and dependency length
still need to earn their cost on the target processor.

The first 36-round hardware test of `weft2` gave user cycle ratios
1.0274×, 1.0175×, 1.0172× and 1.0221× across the four single-source
projects. But the unchanged SQLite reference took 47.54 M user cycles
here, about a million more than in the other tests. It ran at 46.38 M
in the original budget. I repeated with four separate copies of each
binary, in the order ABBA BAAB before rotation and reversal. Take
the geometric mean of the four copies of each binary per round, then
the usual paired median over 32 rounds. The reference now took
46.58 M cycles on SQLite and the ratios were **1.0054×, 1.0030×,
1.0006× and 1.0025×**. Retain the instruction count result. Discard
the earlier cycle estimate. Recreating the executable can matter
about as much as the code change in a small comparison.

## How many pages does a literal need?

A small input with headers can start with 20 wide integers and 15
floating constants before a single one from source. The compiler's own
predefined macros supply them. Eight separate columns hold the values,
spelling locations, integer types, suffixes, floating representations
and high bits of extended values. Booking virtual address space is cheap,
but committing a page for each column on every invocation isn't.

The `pocket1` experiment carves a single record for the first 96 entries
of each pool out of the hot slab used for header processing. Its 3,888
bytes include six pointers to the original backing arrays. The compiler
always reserves full capacity. All twelve producers append through the
same operation. At the first crossing of either limit, copy all columns
to the original arrays and use those directly from then on. Existing
indices keep their values. No reader has a two-part address calculation.
The transformation is confined to single-unit static fronts with headers.
The upper bound on the predefined count is asserted at compile time.

Three additional experiments change which region owns a piece of memory.

* In `pocket2` the first read goes directly into the source head of the
  driver's static arena. If the engine selects another layout it still
  copies into the chosen arena. The same padding and source frame apply.
* In `pocket3` the reservation for the overflow of the header arena also
  supplies the working slab. Both subranges remain page aligned with
  their own lifetime and limits. If no combined range is free, try the
  ordinary separate reservations.
* `pocket4` also shares the interning queues and structure masks as
  in `mat3`. All of the above matched every project object and diagnostic.
  I also compared 8,192 generated sources with mixed literal pools,
  macro pastes and stringification against `pocket1`, and 4,096 cases
  around input-size boundaries up to 64 KiB against `pocket4`.
  The respective 432 and 791 diagnosed cases matched too.

In four cloud rounds of musl the median minor fault counts were 142,153
on the pin, 122,947 with just `mat3`, 124,883 with `pocket1` and 104,471
with `pocket4`. Turning off the medium front's huge page (`pocket5`)
raised that to 521,357. Even with smaller growable name tables
(`pocket6`) it was 422,376. The cloud has highly variable scheduling
and page allocation times. The effect on faults is measurable there,
but determine elapsed time separately.

## Can an entire tile fit on one huge page?

The maximum tile contains 262,144 tokens plus vector padding. With the
seven overlaid queues in `mat3`, the masks and the four byte columns
still leave too little room for the four-byte data column on a single
2 MiB page. I tried putting a second set of short columns in the hot
header slab and switching to the full columns when the structure scan
needs more than 8,192 entries. The addresses became runtime values.
That added 0.20 M instructions on SQLite and 0.99 M on RAD even
though those inputs started with the full columns.

In `shuttle2` the final preprocessor fill ends the lifetime of the
spelling lengths. The structure scan writes brace depths in the same
bytes, including the last partial block. In `shuttle3` the raw
preprocessor window's kinds also become the parenthesis depths.
Only the expanded kind and payload arrays remain live across that
transition. The raw payload **cannot** share the seven masks. The
interner has work queues there while the raw payload is still live.
The pipe's producer has separate storage. Deferred bodies and lazy
prototypes still have their ordinary separate token storage.

The two changes save 262,208 bytes each, the first within the tile
and the second outside it. Both scans keep their compile-time offsets.
The complete default tile now fits in 2 MiB. Whether all of it lies
on a single huge page depends on the other users of the slab. The
three variants all passed the seven-project object and diagnostic
comparison. I tested the fixed variants with 8,192 generated reads
around input-size boundaries on `shuttle2`, then 2,048 sources with
macro expansions and partial final blocks across 14 sizes up to
524,288 tokens on `shuttle3`. All matched, including 1,635 and 872
diagnosed cases respectively. In two further cloud rounds on musl
the minor fault medians were 142,116 on the pin, 107,298 for
`pocket4`, 101,221 for the dynamic layout, 102,239 for `shuttle2`
and 100,908 for `shuttle3`.

## Integrating tile storage and operand masks

In 14 counter rounds with the seven storage variants, the median musl
kernel cycles were 693.27 M on the pin and 648.45 M for `pocket4`.
The corresponding user numbers were 746.31 and 730.73 M. Compared with
the queue overlap alone the additional changes gave 1.035× in paired
kernel cycles. On c-testsuite the kernel medians were 75.57 and 72.43 M.
On Lua they were 34.44 and 33.24 M. Reducing the initial hash table
and losing the medium huge page more than erased the gains. The
SQLite reference took 47.81 M user cycles in this run and **every**
storage variant ran faster, including edits that barely affect this
source. Use independent placements before attributing a gain there.

The first new integration, `harbor1`, combines `crest1` with
`shuttle3`. The second, `harbor2`, adds operand and operation masks
from `weft2`. Both matched all 1,593 objects and diagnostics. The
second also matched with address, undefined behaviour and bounds
instrumentation, with the compiler's label check enabled. For that
test build use the driver's ordinary libc entry and the sanitizer's
memory and string interceptors in place of its custom startup routines.
Use the normal release binary for all measurements.

| Cloud instruction trace, millions | SQLite | RAD Debugger | radbin | lnk |
| --- | ---: | ---: | ---: | ---: |
| Pin | 105.560 | 502.484 | 129.103 | 160.990 |
| `crest1` | 103.377 | 462.661 | 127.616 | 159.048 |
| `harbor1` | 103.378 | 462.666 | 127.617 | 159.049 |
| `harbor2` | 102.796 | 461.232 | 127.297 | 158.562 |

On the 9700X, 24 reversed and rotated rounds of four executables
(`main`, `crest1`, `harbor1`, `harbor2`) gave these development results.
The times and instruction counts below are separate raw medians. The
speedup uses within-pair wall-time ratios. Brackets give the bootstrap
interval over twelve pairs, conditional on this machine and placement.
The instruction medians use 16 separate eight-arm counter rounds.

| Project | Pin ms | `harbor2` ms | Paired speedup | Pin M user insns | `harbor2` M user insns |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.188 | 9.095 | 1.0110 [1.0068, 1.0117] | 106.337 | 103.538 |
| Lua | 25.739 | 24.703 | 1.0413 [1.0397, 1.0431] | 188.922 | 177.505 |
| musl | 306.110 | 278.840 | 1.0978 [1.0966, 1.0985] | 1777.313 | 1451.558 |
| c-testsuite | 31.757 | 29.935 | 1.0595 [1.0579, 1.0627] | 125.114 | 107.570 |
| RAD Debugger | 36.055 | 35.565 | 1.0135 [1.0131, 1.0150] | 502.936 | 461.382 |
| radbin | 10.122 | 10.057 | 1.0077 [1.0032, 1.0121] | 129.782 | 127.946 |
| lnk | 13.008 | 12.937 | 1.0072 [1.0026, 1.0092] | 161.656 | 159.227 |

With the same reference, `harbor1` gave 1.0066, 1.0402, 1.0956,
1.0619, 1.0132, 1.0078 and 1.0067. The incremental evidence for
operand masks is concentrated in SQLite. In particular, RAD user
instructions fell 8.3% overall but user cycles only fell 2.2% and
kernel cycles barely moved. The lower IPC consumes most of the saving.

## Charge instructions to the expression that spent them

I instrumented the entry and return of the production reference's
expression walker, keeping a stack of dynamic invocations. Charge
each block to the innermost active walk. Attribute the walk's own
blocks and those in other functions separately. The former reproduce
the independent block counts exactly, 19,362,032 and 54,511,420.
The latter include 17.04 M and 100.78 M more instructions respectively.
This includes work triggered by evaluating arguments, preparing calls,
resolving deferred declarations and even flushing the encoder. The
extra instructions already have a stage. Don't charge them again.

In SQLite, 43.8% of the walker's own instructions come from its main
statement-expression call site, and another 33.3% from the condition
emitter. Three-token and five-token walks cost 2.46 and 3.29 M. Walks
of 13 tokens or more cost 5.38 M. A top-level expression can have
subexpressions charged separately, so a long outer span needn't be
expensive. In RAD Debugger, a single shape of parenthesized unary
operator with selectors on both sides of the closing parenthesis
consumed 8.37 M of the walker's instructions. That is still only 1.7%
of total instructions. Specializing for one shape wouldn't change
the budget much. A general design has to handle composition and
account for *every* new check at unmatched positions.

## Measure the part of launch that survives an empty program

Kernel cost includes memory management and file I/O. It overstates the cost
of starting a new process. I kept the ordinary spawn and wait, argv,
directory, core and timer. I measured three interleaved arms over 30
rounds. The pin compiled every file to a fresh checked ELF as before. Two
separate **process controls** just entered the executable, set EAX to
60, cleared EDI and executed `syscall`. The first was a minimal static
executable. The other linked this entry with the pin's production object.
The controls read no source and produced no file. They never enter a
compiler throughput comparison.

| Project | Pin ms | Minimal launch ms | Launch with driver image ms |
| --- | ---: | ---: | ---: |
| SQLite | 9.102 | 0.038 | 0.028 |
| Lua | 25.839 | 0.546 | 0.617 |
| musl | 312.309 | 24.213 | 26.502 |
| c-testsuite | 32.950 | 3.779 | 4.211 |
| RAD Debugger | 35.995 | 0.054 | 0.031 |
| radbin | 9.911 | 0.041 | 0.029 |
| lnk | 12.822 | 0.042 | 0.030 |

Those are independent medians. A single tiny launch is noisy. Over
1,336 and 220 units the two controls account for 7.8–8.5% and 11.5–12.8%
respectively. This is a practical estimate on this machine, not a proof
of a universal bound. It rules out blaming most of the measured kernel
cycles on launch. A design for 2× on these projects must change what
the compiler maps, touches, reads and writes too. For c-testsuite the
launch alone is already bigger than the 10× target time.

## Pair both sides of a member expression in registers

Consider one identifier or integer with field selections, nested grouping
and up to one unary operator at each nesting depth. Prefix operators
reduce inside out. Selections execute in source order. The entire merged
order can be formed with bit operations, even when there are selections
on both sides of several closing parentheses.

1. Classify 32 tokens in parallel. Find the first atom and the first end
   of a suffix of selector-name pairs and closing parentheses. Deposit
   bit D into the close mask to locate the first unmatched close when
   there were D opens. Use the earlier boundary and check the number of
   closes, terminal, expression slice, stack and emission space.
2. Extract the unary-presence bits just after the opens. Reverse those D
   bits. Deposit them at the closes. A prefix outside all groups reduces
   at the end. Merge that bit and the selector bits by OR.
3. Walk the set bits in order. A reduction takes the highest remaining
   prefix bit. A selector uses the original name position. Read current
   bindings and use the same emission and address rules as the ordinary
   walk. A type name can still start a cast.

An independent enumeration compared stop and reduction masks and the
merged order with a stack on 1,318,602 windows through depth eight.
The generator tried zero to three fields at each level, with and without
a unary operator, leaving space for a trailing unmatched close. Both
versions of the compiler matched 32,768 generated programs, including
2,715 diagnosed cases, and the 1,593 project objects.

In `arc1` the loop can abandon the uncommitted micro-ops on a table
miss. That limited coverage. In `arc2` complete the syntax checks before
any effect. Then use all the ordinary lookup and conversion facilities
in order. This raised the number of completed RAD walks from 15,591
to 34,037 of 137,752, but cost 504.716 M instructions against 502.484 M
on the pin. SQLite cost 106.620 M against 105.560 M. Even in the better
version, it costs a vector classification and several dependent bit
operations to discover a single chain. The alternative is to prove
several starts in the same vector.

In `arc3` each byte lane is one potential expression start. First
recognize selector-name pairs. Double their reach twice by looking up
the length again at the end of the current run with VPERMB. This proves
up to four fields per run. Compose an optional group, optional unary,
atom, fields, checked close and another run of fields. Carry the proof
as two flags and two three-bit lengths in a byte freed by preprocessing.
Produce 44 usable starts per 64 lanes to allow the full 21-token window.
Limit every read of the proof to the current function. Type, scope and
operator semantics remain live. This scratch byte conflicts with the
storage overlap in `shuttle2`.

In `arc4` use the zero-prefix case to join two operands, each with
up to four fields. Accept one ordinary binary operator. Check the
terminal, slice, comma context, bases, stack space and emission capacity
before committing. Of 16,384 path, 16,384 pair and 8,192 generated tree
tests, 1,376, 8,597 and 2,744 respectively were diagnosed. Both
diagnostics and objects matched, including all 1,593 project TUs.

| Traced user instructions (M) | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Pin | 105.560 | 502.484 |
| Paths in parallel (`arc3`) | 106.787 | 502.156 |
| With joins (`arc4`) | 105.328 | 500.931 |
| Inline wrapper throughout (`arc6`) | 105.430 | 501.092 |

In SQLite the general evaluator fell from 19.362 M to 13.037 M, but
joins took 4.148 M, paths 0.500 M, dispatch 0.511 M and function entry
grew by 0.936 M. In RAD the evaluator fell from 54.511 M to 35.724 M,
with 7.804 M in paths, 5.855 M in joins, 1.387 M in dispatch and
2.19 M more at entry. The gain is too small to justify another
representation of expression syntax while the rest of the walker and
micro-op emission still run.

## Transpose the name table while reading it

The short-name dictionary has four full 64-bit spellings and four
payloads in each line. Keep all eight bytes of the key, including
padding. Hash collisions, table growth and dynamic macros still go
through the original resolver.

* `stamp1` loads a whole row and moves the match bits over to the
  payload half before compression. This saved 203 K SQLite loads but
  left instructions essentially flat.
* `stamp2` searches eight independent rows per vector. The loads for
  later ways are masked by the misses so far. The last gather brings
  back the eight results. Only hits get to scatter IDs. `stamp8`
  issues the four ways independently. A slot number is the sum of
  predicates for odd ways and twice the predicates for high ways.
* `stamp3` carries a compact vector of lengths and one target bit per
  token out of classification. It can expand the kinds directly
  into the original positions. Resolved misses and the tail already
  have kinds, so their replies are zero and skipped. `stamp4` uses
  independent loads in this version.
* `stamp5` replaces **all** the indices with the column of selected
  source offsets and the original selection masks. Each offset becomes
  a resolved ID in place. On a miss, walk the group populations in
  order, deposit a bit at the corresponding rank and select the token
  number with a trailing-zero count. Expand both IDs and kinds through
  the saved masks. Neither output needs scatter.
* `stamp6` takes the same stream but transposes pairs of rows into
  keys and payloads in registers. Mask off every non-match. At most one
  way per key has a result. Two stages of shuffles and OR now produce
  eight answers. Pairing keys 0 and 2, 1 and 3, 4 and 6, 5 and 7 makes
  the last shuffle produce them in order. `stamp7` tests this
  reduction with the original 16-bit index stream.

Lookup never creates a symbol speculatively. Every set of simultaneous
misses resolves from low to high, including repeated uses of a new
name. Recompute the set at each such step because a previous insertion
may have doubled the dictionary and unmapped its old storage. Hits
retain their payload across growth and promotion. A dynamic line
mark in a key prevents an early hit. The batch-persistent path with
macros retains its own kind handling.

| Traced user instructions (M) | SQLite | RAD Debugger |
| --- | ---: | ---: |
| Pin | 105.560 | 502.484 |
| `stamp1` | 105.564 | 502.490 |
| `stamp2` | 102.926 | 497.597 |
| `stamp3` | 102.826 | 497.687 |
| `stamp4` | 103.013 | 498.034 |
| `stamp5` | 103.702 | 499.903 |
| `stamp6` | 104.079 | 500.622 |
| `stamp7` | 103.450 | 498.568 |
| `stamp8` | 103.111 | 497.939 |

All matched the 1,593 objects and diagnostic streams. For the register
transpose and stream together, a further 8,192 generated units used
sets of 48 distinct eight-byte names sharing the top eleven bits of
their bucket index. Cases included dictionary growth, repeated uses,
macro redefinitions, pastes and line directives. All agreed, including
630 diagnosed cases. Another 16,384 identifier cases and 1,024 large
tile cases agreed with 3,711 and 439 diagnosed respectively. Gathers
and scatters each count as one instruction in this trace. The native
counters are the critical comparison.

In 36 counter rounds on CPU 2 the user cycle ratios on SQLite and
RAD were 0.9966× and 0.9992× for `stamp1`, 0.9042× and 0.9474× for
`stamp2`, 0.9030× and 0.9447× for `stamp3`, 0.9580× and 0.9758× for
`stamp5`, and 0.9568× and 0.9757× for `stamp6`. Reject all eight.
The scalar loop can overlap probes for different names. The vector
gathers block on the last lane, and even the register reduction needs
to transfer the eight indices out of the vector. The expression joins
also lost on cycles in a separate 36-round comparison. For `arc4`
SQLite took 2.7% more user cycles and 2.5% more branch misses.

## Suspend definitions until a name escapes

An object-like definition can reserve its identifier and macro numbers
and publish the name and membership bits without immediately making
a 48-byte macro record, two fast records and reverse bindings. Store
the macro index, class, replacement extent and value in one 64-bit
word in the ID table. Mark the dictionary entry with a zero kind and
the bit that forces a slow lookup. Dynamic builtins retain their
nonzero kinds. No preexisting token can have the newly allocated ID.
The first lookup to expose this ID publishes the remaining fields
before returning, even on a definition test, a redefinition or an
undefinition. A table move carries the marker with its key.

The first version, `ledger1`, tried this for new 9–24 byte names in
the simple definition reader in `harbor2`. Counts from an instrumented
build over the full projects follow. Each number is per project,
without the duplicate measurement round. No definition is reused
between units.

| Project | Reservations | Published on demand |
| --- | ---: | ---: |
| SQLite | 2,168 | 1,386 |
| Lua | 14,898 | 5,308 |
| musl | 651,972 | 56,766 |
| c-testsuite | 8,639 | 4,599 |
| RAD Debugger | 9,785 | 1,609 |
| radbin | 2,764 | 1,018 |
| lnk | 2,798 | 1,074 |

In `ledger2` the interval allocator forms eight compact records at
once, including short names. In `ledger3` it reserves the spelling
space but copies from the full key only on publication. In `ledger4`
an ordinary one-to-eight digit unsigned spelling without an octal
prefix can travel as a checked source offset and length until needed.
All four matched 1,593 objects and diagnostic streams. The fourth also
matched 32,768 generated cases covering publication order, definitions,
guards and spelling, including 12,838 diagnosed inputs.

The first 20-round hardware comparison, `ledger-count`, tested the
first three designs against the pin and `harbor2`. On musl the ratios
of reference to `ledger2` were 1.285× in user instructions and 1.140×
in user cycles, up from 1.224× and 1.125× for `harbor2`. Lua moved from
1.036× to 1.028× in user cycles. The other five projects moved by less
than 0.3 percentage points each in that metric. These counters include
the work in each fresh compiler process. They do not measure launch or
kernel cost. The next decision needs independent elapsed times.

## Timing the deferred definitions

The [four-arm comparison](https://github.com/buster14a/buster-performance/blob/ddcf57b134253059dcccf6bd8ae8d844b9ff7a7b/docs/measurements/wf4961-delta-cad166/runs/ledger-time.tsv)
has 16 rotated, reversed rounds after round zero. These paired ratios
compare wall time with the same reference. Each invocation started
a process and finished a fresh ELF object.

| Project | `harbor2` | `ledger2` | `ledger4` |
| --- | ---: | ---: | ---: |
| SQLite | 1.0101× | 1.0087× | 1.0109× |
| Lua | 1.0418× | 1.0371× | 1.0341× |
| musl | 1.0999× | 1.1072× | 1.0955× |
| c-testsuite | 1.0556× | 1.0712× | 1.0601× |
| RAD Debugger | 1.0179× | 1.0169× | 1.0138× |
| radbin | 1.0094× | 1.0080× | 1.0098× |
| lnk | 1.0103× | 1.0060× | 1.0073× |

The best musl difference against `harbor2` was 1.72 ms across 1,336
processes in the raw medians. A new interpretation of two name-table
markers and new publication points across the compiler buy little on
the other projects. Leave this out of the next integration.

I also tried classifying adjacent definitions in one 64-byte register.
Within each line, a name followed by a single unbroken word can have
only one hole in the mask of identifier bytes. Its position gives the
name length. An empty right side needs no payload. Otherwise, a second
mask selects decimal spans or aliases. Unexpected characters, padding,
line joins and complex bodies need the ordinary reader. This `ledger5`
version matched all 1,593 objects and the same 32,768 generated cases as
`ledger4`. Its new test duplicated work too often. Against `ledger4`
it raised traced instructions from 5.146 M to 5.184 M on musl source 18,
0.966 M to 0.975 M on source 1,285 and 461.193 M to 461.325 M on RAD.
Reject it.

## Keep the unresolved source address in its destination

A 9–24 byte name uses a four-lane software pipeline. Each lane needs
a 64-byte line with two full spellings, generation tags and two
eight-byte replies. A hit returns an ID and a token kind. A miss needs
the original source address for the ordered resolver. The current
pipeline copies every source address to a second stream before storing
provisional answers, and reads the selected replies again after
comparing the keys.

In `barge1` the four loaded lines survive the comparison. Two permutes
and a shuffle bring the eight replies into a register. Select four,
then scatter just the matching IDs. The source addresses of misses
remain in their original slots. Each kind byte can be written
unconditionally because the miss resolver replaces it before a
consumer can read it. Dynamic names miss the generation test as before.
The resolver still visits them in order, even after a table move.
The batch-persistent path retains its separate source addresses.

The RAD trace of the medium-name loop dropped from 24.145 M to 21.716 M
instructions. Executed load instructions fell from 5.896 M to 4.551 M
and stores from 2.088 M to 0.926 M. A scatter counts as a single vector
instruction in this trace, and can still write four locations. Across
the full compile the change was 461.232 M to 459.094 M on RAD and
102.796 M to 102.644 M on SQLite. Establish the price in cycles before
deciding whether to keep this representation.

In `barge2` keep the high 128-bit halves of both ways in two registers.
A byte selects one of two 64-bit replies within its four-word group.
The four bytes start at 1, 5, 9 and 13. A failed first-way comparison
adds two. A single two-source permute reads all four replies. The
RAD medium loop had 4.377 M loads and 0.926 M stores but its instruction
count went back up to 21.888 M. Both implementations matched the 1,593
project objects and diagnostic streams. The first matched 16,384
generated name and macro cases including 2,533 diagnosed inputs.

## Cost of the in-register replies

In `barge3` a group whose successful replies are all ordinary
identifiers need not store the kind bytes. That extra decision raised
the RAD loop's statically less frequent branch outcomes from 49,946 to
88,415. In `barge4` use the empty high half of the 128-bit bucket vector
widened to 256 bits for the four original source offsets. Blend offsets
and replies in registers and store unconditionally in ordinary order.
Every implementation matched the seven-project differential. The
second and fourth versions also matched 20,480 generated inputs apiece,
including 5,385 diagnosed inputs.

Here are the reference-to-trial user cycle ratios from 36 fresh
counter rounds (`barge-count`). No candidate won on all four sources.

| Project | `harbor2` | `barge1` | `barge2` | `barge3` | `barge4` |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 1.0085 | 1.0135 | 1.0139 | 1.0053 | 1.0125 |
| RAD Debugger | 1.0185 | 1.0163 | 1.0190 | 1.0106 | 1.0201 |
| radbin | 1.0110 | 1.0099 | 1.0097 | 1.0014 | 1.0101 |
| lnk | 1.0096 | 1.0077 | 1.0085 | 0.9979 | 1.0077 |

The greatest reduction in traced load and store instructions produces
little gain even in the program doing the most of this work. Drop
the conditional kind stores. Leave the address stream alone while
testing structural representations.

## Remove punctuation indexes and store just the cuts

The token stream already says which lanes are commas and right
parentheses. Its two depth columns describe nesting. The structure
pass was also storing those two predicates as bitmaps and another
bitmap for parentheses closing at depth zero. Each one occupied
32 KiB plus padding per tile. The first experiment (`wake1`) derived
semicolons and commas when queried. The statement machinery can hide
a semicolon temporarily at a call that cannot return, so keep its
stable bitmap while testing the other predicates.

The second experiment (`wake2`) reads kinds and parenthesis depths at
the query position. Select the first close with smaller inclusive
depth. The formula holds for all starting positions and includes
synthetic closing tokens in lazy prototypes. The third (`wake3`) also
handles depth zero this way. In the file-scope declaration reader
the 32 kinds already in a register can detect forbidden parameters
and find the end in the same window. The upper bound on this form is
31 tokens.

In `wake4` filter separators in parallel by both depths. For a call,
compress the selected offsets against a byte ramp and store groups of
up to sixteen absolute delimiter positions. The left parenthesis is
the initial delimiter. Argument *i* starts just after delimiter *i*
and ends at delimiter *i+1*. The same sequence serves the two orders
of argument traversal. A trailing comma suppresses the extra end
entry. An opening bracket anywhere in the range still requires the
ordinary subscript-aware scan, including when there appears to be
an overflow before that bracket. Preserve the existing single-word
rule on malformed input. No argument evaluation or ABI decisions move.

| Cloud, M instructions | SQLite | RAD Debugger | RAD structure only |
| --- | ---: | ---: | ---: |
| `harbor2` | 102.796 | 461.232 | 11.055 |
| `wake1` | 102.792 | 461.050 | 10.763 |
| `wake2` | 102.757 | 460.597 | 10.957 |
| `wake3` | 102.740 | 460.293 | 10.656 |
| `wake4` | 102.736 | 460.084 | 10.462 |

All four matched 1,593 objects and diagnostic streams. The last also
matched 16,384 generated calls, including 7,247 diagnosed inputs.
The cases cover varying token alignment, empty and oversized argument
lists, nested calls, depth limits, compound literals, subscript commas,
inline calls, strings and both kinds of call targets. These counts
establish feasibility. The decision still needs elapsed time.

## Keep address-taking local to a body

The structure pass used to compute a carry across 64-token windows
just to remove likely binary ampersands. It also checked the following
token. The address-taken pass repeats these checks since a word can
end with `&`. Instead, read each vector of kinds once in the body
that needs this information. A direct scan of the open interval
between braces needs no cross-vector carry. Mask off the final
position where an operand would already be outside the body. Preserve
the old exclusion of strings in the direct front and the captured
front's different rule. Each candidate still checks enclosing
parentheses and distinguishes a variable from its pointee.

In `wake5`, the tile still indicates the presence of ampersands. In
`wake6`, even this information disappears. The body scan starts at
the first possible operator. It visits only a function that actually
undergoes lowering. The final partial load is masked. There is no
bit string to spill, combine over tile boundaries, reload or search
twice. The interner still needs its own queue in that storage.

| Cloud, M instructions | SQLite | RAD Debugger | RAD structure | RAD address scan |
| --- | ---: | ---: | ---: | ---: |
| `wake4` | 102.736 | 460.084 | 10.462 | 1.624 |
| `wake5` | 102.699 | 458.219 | 8.439 | 1.812 |
| `wake6` | 102.573 | 457.800 | 8.131 | 1.696 |

Both builds matched the seven project comparisons. The sixth build
also matched 33,792 generated units including 16,384 specifically
testing address-taking, binary `&`, malformed input, alignment, casts,
subscripts, pointer and member combinations, scopes and more than
64 address-taken names. In this last group 1,594 led to diagnostics.

## Account for each invocation from entry to exit

The [phase probe](https://github.com/buster14a/buster-performance/tree/7a1d38a0138685519f01bf35dc933efb9e8d2bf9/docs/measurements/wf4961-delta-cad166/probes)
tracks exclusive elapsed intervals inside the actual driver. Both the
pin and `harbor2` have instrumented and ordinary arms. Each round visits
all four arms and each project once in rotated and reversed order.
There are 54,162 child records including round zero. The first clock
read precedes BSS advice. The last precedes the reporting write and
exit. Interior markers read the TSC, including around nested work.
Within each child the sum of those ticks scales to its elapsed time.
The outer clock still runs from spawn through wait. Stage time includes
system calls, faults, interruptions and instrumentation. The ordinary
arm measures the perturbation in the same round.

Here are the reference medians across 16 rounds, in milliseconds.
The [full table](https://github.com/buster14a/buster-performance/blob/7a1d38a0138685519f01bf35dc933efb9e8d2bf9/docs/measurements/wf4961-delta-cad166/analysis/phases.tsv)
includes the remaining phases and both compilers. Columns have independent
medians. The grouped entries below sum their constituent medians.

| Project | Ordinary | Probe | Outside | Init | Include | Front | Body | Structure | Probe cost |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.19 | 9.42 | 0.17 | 0.15 | 0.22 | 3.36 | 4.21 | 0.13 | 2.6% |
| Lua | 25.67 | 26.70 | 2.74 | 1.33 | 3.78 | 13.59 | 2.24 | 0.15 | 4.1% |
| musl | 306.64 | 319.42 | 73.02 | 39.87 | 39.35 | 103.87 | 13.08 | 2.79 | 4.2% |
| c-testsuite | 31.83 | 32.90 | 9.51 | 3.22 | 3.09 | 9.82 | 1.51 | 0.58 | 3.4% |
| RAD Debugger | 36.05 | 36.49 | 1.13 | 0.37 | 2.14 | 13.69 | 11.25 | 0.70 | 1.2% |
| radbin | 9.93 | 10.18 | 0.24 | 0.19 | 0.89 | 4.61 | 2.63 | 0.14 | 2.8% |
| lnk | 13.02 | 13.33 | 0.29 | 0.21 | 1.00 | 5.11 | 4.60 | 0.15 | 2.5% |

* Outside includes launch, early startup, the probe's one 352-byte
  write, exit, address space destruction and reaping. Compare the
  73.02 ms for musl with the 24–27 ms empty process controls above.
  Only a fraction is fixed.
* Init includes the engine's first write and allocation. The initial
  advice and first engine touch alone take 21.52 ms over musl.
  Turning off large pages makes the compiler pay elsewhere.
* Include covers resolving and reading headers in the include handler.
  Subsequent compilation of their contents appears in ordinary stages.
  Front adds lexing, including other directives, interning and expansion.

The 2× budget would consume 62% of front plus body for SQLite and
73% for RAD, holding everything else fixed. Even erasing these two
groups on musl or c-testsuite would fall short. Erasing structure
alone frees at most about 2% here. For musl, the biggest changes in
`harbor2` are lexical processing including directives (74.57 to
58.05 ms) and allocation after first touch (18.35 to 13.26 ms).
The include handler still takes 38.52 ms. These are useful bounds on
what to tackle next, conditional on the rest of the design and this
fresh-process measurement protocol.

## Price the missing bitmaps

The [eight-arm run](https://github.com/buster14a/buster-performance/blob/03f05e5160c22971c1f1dd139e8b2285fed99da0/docs/measurements/wf4961-delta-cad166/runs/wake-count.tsv)
has 16 counter rounds after round zero. The first pair of columns uses
the pin as the reference. The second pair compares the two candidates
directly in the same round. All columns are reference divided by
`wake6`, with larger better. These are user events.

| Project | Pin insns | Pin cycles | `harbor2` insns | `harbor2` cycles |
| --- | ---: | ---: | ---: | ---: |
| SQLite | 1.02945× | 1.01755× | 1.00236× | 1.00522× |
| Lua | 1.06605× | 1.04541× | 1.00163× | 1.00224× |
| musl | 1.22665× | 1.15119× | 1.00182× | 1.00150× |
| c-testsuite | 1.16484× | 1.10488× | 1.00150× | 1.01367× |
| RAD Debugger | 1.09812× | 1.01922× | 1.00739× | 1.00174× |
| radbin | 1.02053× | 1.01295× | 1.00610× | 0.99958× |
| lnk | 1.02132× | 1.01176× | 1.00597× | 1.00208× |

The work saved shows up on every input. Some extra cycles appear
where consumers must recreate a mask. Measure the isolated
address-taking change as `wake7` alongside the four missing masks
before deciding how much of this to include.

## Put grammar context in the operator word

An incoming binary operator needs its precedence, associativity,
token number and emission index. The waiting operator loses its
associativity bit. Its low fifteen bits are always nonzero. The
parser already keeps relative parenthesis depth in its high byte
and permission for a comma at bit 6. Give the incoming operator
a second job in the unused bits of its key.

* Ordinary operators carry bit 23. Include that bit in the accept
  mask unconditionally.
* Colon accepts any nonzero depth. Comma accepts a nonzero depth
  or comma permission. The descriptor has ones at those positions.
* A postfix token resumes immediately, unless it comes just after a
  closing parenthesis. In that case a key of precedence 15 at the
  remaining depth drains the inner group. A low byte of 128 and
  no other low payload marks the restart.

A single nonzero intersection selects the new key with depth
or a stop key of zero. Compare the waiting operator with the high
part of this key. Greater reduces, equal finishes, less processes
the incoming action. The native walk advances the cursor only at
a shift. The IR reader retains its precise cursor on refusal.
Both readers still perform checks, binding and emission in order.

I tested seven builds on top of `harbor2`. First use the operator
table for postfix classification too. Next try keeping the cursor
on the boundary, then the three-way comparison, and then the original
cursor convention with that comparison. The last three builds use
the new context bits. `eddy6` keeps the cursor at the boundary and
`eddy7` also tests an empty stack and zero action earlier. Here is the
instruction and branch cost of the expression walker itself, in millions
of dynamic executions from the cloud trace. The last column of each
group counts less-frequent outcomes per conditional branch. It cannot
predict the cost of the corresponding hardware misses.

| Build | SQL insns | SQL conditional | SQL minority | RAD insns | RAD conditional | RAD minority |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `harbor2` | 18.781 | 2.010 | 0.359 | 53.078 | 6.233 | 1.388 |
| `eddy1` | 18.867 | 2.002 | 0.357 | 53.163 | 6.158 | 1.366 |
| `eddy2` | 18.496 | 2.031 | 0.387 | 52.382 | 6.264 | 1.421 |
| `eddy3` | 18.353 | 1.987 | 0.390 | 52.054 | 6.168 | 1.462 |
| `eddy4` | 18.898 | 1.903 | 0.349 | 53.722 | 5.976 | 1.363 |
| `eddy5` | 19.214 | 1.792 | 0.341 | 54.536 | 5.583 | 1.276 |
| `eddy6` | 18.660 | 1.792 | 0.341 | 53.047 | 5.583 | 1.276 |
| `eddy7` | 18.714 | 1.850 | 0.349 | 53.369 | 5.717 | 1.292 |

The [enumeration](https://github.com/buster14a/buster-performance/blob/03f05e5160c22971c1f1dd139e8b2285fed99da0/docs/measurements/wf4961-delta-cad166/oracle/actiontest.c)
checks all 131,072 combinations after removing closing parentheses.
Every build agreed on the 1,593 objects and diagnostics. The sixth
also matched 49,152 generated expression units with 8,384 diagnoses.
I ran 5,120 additional comparisons on the optimizing driver at
`-O1` and 2,048 on that driver for `wake6`. These check compatibility
at the other consumer of the same expression grammar. The reader,
compiler sources and secondary driver build commands are in the
[archive](https://github.com/buster14a/buster-performance/tree/03f05e5160c22971c1f1dd139e8b2285fed99da0/docs/measurements/wf4961-delta-cad166).

## Which state has to exist during a cold compile?

On the hardware counters, taking branches out of the expression loop
did little to change the full compilation. In 36 rounds of
`eddy-count`, user cycle ratios against the pin were as follows.

| Build | SQLite | RAD Debugger | radbin | lnk |
| --- | ---: | ---: | ---: | ---: |
| `harbor2` | 1.0114 | 1.0190 | 1.0121 | 1.0097 |
| `eddy6` | 1.0120 | 1.0168 | 1.0089 | 1.0094 |
| `eddy7` | 1.0119 | 1.0210 | 1.0134 | 1.0123 |

The sixth saved a few more misses on SQLite and lost ground on
RAD. The third cut instructions on all four and took more cycles
than the incumbent on all four. I dropped this family. I kept the
smaller structural index. Here are the paired wall ratios from 24
rounds of `wake-time`. The last column directly pairs the second
and first contenders using the same round bootstrap as above.

| Group | harbor2 | wake6 | wake7 | harbor2 / wake6 [95%] |
| --- | ---: | ---: | ---: | --- |
| SQLite | 1.0078 | 1.0087 | 1.0108 | 0.9977 [0.9942, 1.0039] |
| Lua | 1.0354 | 1.0388 | 1.0349 | 1.0030 [1.0006, 1.0042] |
| musl | 1.0944 | 1.0959 | 1.0938 | 1.0015 [1.0000, 1.0026] |
| c-testsuite | 1.0641 | 1.0742 | 1.0642 | 1.0130 [1.0052, 1.0175] |
| RAD Debugger | 1.0173 | 1.0168 | 1.0147 | 1.0005 [0.9986, 1.0014] |
| radbin | 1.0055 | 1.0088 | 1.0080 | 1.0004 [0.9973, 1.0066] |
| lnk | 1.0071 | 1.0107 | 1.0066 | 1.0021 [0.9984, 1.0075] |

I added a separate cloud probe that calls mincore just before exit.
Each cell gives the total number of resident 4 KiB pages in the
general work mapping across the project, followed by the subset
attributed to the scratch tile for deferred declarations. The probe
includes prepopulation. A page crossing an allocation boundary goes
to the last overlapping allocation. This excludes separate mappings
for headers, stacks and code. Neither figure measures faults or time.

| Group | harbor2 | wake6 | shelf2 | shelf3 |
| --- | ---: | ---: | ---: | ---: |
| Lua | 1553 / 281 | 1505 / 188 | 1466 / 140 | 1426 / 96 |
| musl | 53154 / 10568 | 50792 / 7106 | 47656 / 3649 | 46257 / 1343 |
| c-testsuite | 9403 / 924 | 8819 / 660 | 8555 / 396 | 8536 / 220 |

The short-lived tile used for replay never interns names. `shelf1`
uses its idle long-name work queue for four short columns. `shelf2`
eliminates the close-brace index. A top-level boundary is a closing
brace precisely when it is absent from the semicolon set. The two
immutable sets also survive temporary parser sentinels. Both the
ordinary and optimizing front ends use that rule. `shelf3` fits all
six columns next to the control words on the first page.

The cursor counts the 64-slot sentinel and retains two more vectors
of slack. Requests above 384 use the original full tile with the
same limit and diagnostic. On a nested crossing, copy the active
prefix so an inline expansion can read its earlier body and the new
parameter slice together. Restore the short view on return. The
first three implementations each matched all 1,593 objects and
diagnostics. The third also matched 29,696 generated cases, including
12,288 focused on nesting and crossing the short-window boundary.
The residency result justifies measuring the design. It does not
establish a throughput improvement.

## Share a page across lexing, indexing and lookup

The largest remaining tile costs in the musl page census come from
the queues, the raw side of preprocessing and the expanded payloads.
A small translation unit can give all three space in the same 2 MiB
page that it already uses for header text and hot tables. That saves
faults only if the displaced headers don't cost just as much.
The following counts are over 1,336 separate compiler invocations.
The last column counts units whose final header cursor crosses the
2 MiB boundary. Header spill pages fall outside the general slab.

| Change, cumulative | General slab pages | Header spills |
| --- | ---: | ---: |
| `shelf3` | 46,257 | 1 |
| `shelf4` share index and queue storage | 34,893 | 1 |
| `shelf5` keep short raw tokens on this page | 31,024 | 191 |
| `shelf6` trim advance page population | 28,940 | 191 |
| `shelf7` place payloads across the page boundary | 23,421 | 200 |
| `shelf8` reduce short-column and index reservations | 23,976 | 58 |

The index overwrites the drained queues at the end of preprocessing.
The raw kind bytes become the parenthesis depths. At an unfinished
lexer boundary, move the live raw prefix to full storage if the next
step won't fit. Detachment and depth scanning need no such copy as
they write their output from the beginning. An oversized index uses
the original full capacity. Expose a full payload array of which
only the first 20 KiB lie in the large page. The remaining zero-fill
storage fits in the virtual address gap before the header spill.
The source locator, header allocator and deferred inline reader must
all agree about these addresses. The added virtual reservation for
header spill space compensates for the newly occupied part of the
page. This experiment uses no data from another translation unit.

In the 14-round hardware screen of the first four changes,
`shelf4` took 1,450 M user instructions on musl, against 1,777 M
on the pin and 1,449 M on `wake6`. The gain in memory footprint
is not an instruction-count win. These are development results
from a single placement.

All eight implementations matched the seven projects. The eighth
also matched 20,952 generated programs with 8,813 diagnostics and
3,164 further programs in the optimizing driver. The seventh and
eighth both matched all project objects and diagnostics with address,
undefined behavior and bounds sanitizers enabled. Rebuilding the
eighth compiler from the independent patch reproduced its executable
digest. A fresh sanitizer build from the same replay matched 660
additional programs using oversized headers, macro expansion across
tile boundaries and payloads spanning the end of the page. See the
[replay, all 188 trial patches and raw data](https://github.com/buster14a/buster-performance/tree/f51b98df053b9127e4261abf363f1c0b50b44f4d/docs/measurements/wf4961-delta-cad166).

## Cold timing and header search

The [eight-arm run](https://github.com/buster14a/buster-performance/blob/42bef504126e5d8a82b7f352e016723e3a93d7c9/docs/measurements/wf4961-delta-cad166/runs/shelf-time.tsv)
covers the entire source-to-ELF path. Here are the raw wall medians in
ms and the paired wall ratios over 16 rotated, reversed rounds. The
interval resamples adjacent pairs. It excludes relinking, placement
and between-run variation.

| Project | Pin | shelf8 | Paired speedup [95%] | Minor faults, pin | Minor faults, shelf8 |
| --- | ---: | ---: | ---: | ---: | ---: |
| SQLite | 9.221 | 9.083 | 1.0139 [1.0112, 1.0162] | 275 | 270 |
| Lua | 25.775 | 24.876 | 1.0359 [1.0344, 1.0374] | 5,429 | 5,246 |
| musl | 305.714 | 267.666 | 1.1427 [1.1391, 1.1433] | 142,100 | 80,163.5 |
| c-testsuite | 32.239 | 29.366 | 1.0836 [1.0722, 1.0990] | 24,708 | 21,021 |
| RAD Debugger | 36.094 | 35.458 | 1.0180 [1.0169, 1.0200] | 3,199 | 3,145 |
| radbin | 10.149 | 10.028 | 1.0137 [1.0082, 1.0201] | 702.5 | 686 |
| lnk | 13.056 | 12.939 | 1.0107 [1.0080, 1.0141] | 917 | 900 |

The equal-project geometric mean is 1.0445×. Relative to `wake6`,
sharing the page raised musl throughput by 4.07%, while
Lua paid about 0.5% and incurred 778 more minor faults per traversal.
The estimator for c-testsuite gives 0.9998× despite slightly lower
unpaired medians. Header displacement is real. Two further layouts
give some space back. `shelf9` keeps raw data in the otherwise idle
constant-expression stack. `shelf10` also uses the micro-op buffer
as interner queues only when it is empty, with separate masks needed
through lowering. The number of musl units crossing the end of the
page drops to two, then one.

### Search a set of directories in one operation

A separate cloud syscall trace of all 1,593 children in each arm found
42,004 failed directory-relative file opens in musl, including 14,357
with a slash in the name. The driver also read 17,754 directory entries.
Transpose the 64 per-directory filters to one 64-bit search mask
for each of 1,024 possible hash bits. Hash the first component once,
intersect three rows and OR in every unscanned directory. Dot names
still pass. Clear directories before the search start, including for
`#include_next`. Take surviving bits from low to high and open and
check the descriptor as usual. A quoted search can recover an individual
column using vector bit tests.

This version (`port1`) preserved the syscall counts of `shelf8` per
unit. `port2` builds the index at the first user directory miss for a
short input. Musl's failed anchored opens drop to 14,278 but it now
calls getdents64 15,664 times instead of 4,278 and reads 91,794
entries. The next two viable designs try a negative query on directories
that have had only misses. Both keep descriptor-based identity checks.
`port3` failed at the first missing file because the libc failure
path needs thread-local storage before the driver starts libc. Discard
it. The raw system calls in `port4` (status) and `port5` (existence)
replace 20,027 failed opens with 23,357 probes.

The four viable designs matched all 1,593 objects and diagnostics.
Each also matched 1,088 cases including dependency files and 195
diagnostics. See the [replay and raw counts](https://github.com/buster14a/buster-performance/tree/42bef504126e5d8a82b7f352e016723e3a93d7c9/docs/measurements/wf4961-delta-cad166).
A change to the number of calls alone doesn't establish a speedup.

## Save space by scheduling storage

Use `shelf10` for the integrated version at this checkpoint. The cold
medium driver places the short kind stream and both structure indexes
next to the headers. The raw payload occupies the constant evaluator's
storage. Its last read precedes lowering. The interner has exclusive
use of an empty native micro-op queue until preprocessing ends. A tile
continuation with outstanding operations uses separate storage. Long
streams transfer the live token prefix to the full tile and select
full-size indexes before indexing. The limits are unchanged.

The [replay archive](https://github.com/buster14a/buster-performance/tree/70788e97a3fd3e089d87c13dc37d42f643911729/docs/measurements/wf4961-delta-cad166)
includes 198 trials, the eight-arm `port-time` comparison and the new
`live` cases that repeatedly switch owners. In the cloud all 1,593
objects and diagnostics agreed in both ordinary and sanitized builds.
The 27,096 ordinary generated comparisons included 5,607 rejected
programs. A further 2,480 comparisons used the optimizing driver and
1,160 used the sanitized compiler. All matched.

| Project | Pin ms | shelf10 ms | Paired speedup [95%] |
| --- | ---: | ---: | ---: |
| SQLite | 9.236 | 9.138 | 1.0104 [1.0052, 1.0172] |
| Lua | 25.822 | 24.905 | 1.0378 [1.0331, 1.0416] |
| musl | 306.598 | 268.121 | 1.1438 [1.1428, 1.1448] |
| c-testsuite | 31.926 | 29.257 | 1.0889 [1.0855, 1.1023] |
| RAD Debugger | 36.058 | 35.337 | 1.0211 [1.0193, 1.0218] |
| radbin | 10.168 | 10.043 | 1.0117 [1.0093, 1.0152] |
| lnk | 13.057 | 12.921 | 1.0113 [1.0085, 1.0154] |

Geometric mean 1.0454× over the seven paired estimates. On Lua
the new distribution of storage restores most of the displaced header
capacity, with 4,563 median minor faults compared with 5,246 for
`shelf8` in its preceding run. The two new layouts are essentially
tied in aggregate. The extra queue reuse in `shelf10` helped musl by
0.29% against `shelf9` in the same run and hurt the SQLite point estimate
by 0.39% with an interval spanning zero. Keep both in the archive.

Retain the upstream directory filter. Compared to the transposed
filter in `port1`, building the index earlier lost 1.27% on musl
and replacing failed opens with cheaper probes lost about 0.37%
for either probe. The corresponding `port1` and `shelf8` seven-project
means were 1.0434× and 1.0425× against the pin. That difference is
too small to justify another index representation.

### Feed a primary directly into a reduction

On top of `shelf10`, look two tokens ahead at a shift. A terminal
primary can pass its value to the reduction immediately if its
binding is ready and the pending operator would reduce next.
`lap1` recognizes only a stop. `lap2` also orders the incoming
operator by associativity and precedence. `lap3` shares the actual
register choice, spill and capacity checks with an ordinary shift.
All three matched the entire corpus. Traced SQLite instructions rose
from 102.668 M to 102.729 M, 102.967 M and 103.211 M respectively.
Even sharing the eligibility checks increases the number of paths
through the main loop, where a register spill can affect every atom.
Reject these three versions.

### Hardware counts of the shared storage compiler

The [counter run](https://github.com/buster14a/buster-performance/blob/d9dcf1f13829e728d79ec2af12fb463bc74f295d/docs/measurements/wf4961-delta-cad166/runs/shapes-count.tsv)
has the same eight arms and 16 rotated rounds as `port-time`. All groups
ran for 100% of enabled time. These are medians of full project sums
from exec to exit, including the native writer, in millions. Time the
same compiles from spawn to wait in the separate wall run above.

| Project | Pin user insn | shelf10 user insn | Pin user cycles | shelf10 user cycles | Pin kernel cycles | shelf10 kernel cycles |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite | 106.337 | 103.389 | 46.642 | 46.159 | 3.776 | 3.714 |
| Lua | 188.922 | 177.365 | 96.917 | 93.172 | 34.181 | 32.668 |
| musl | 1,777.313 | 1,450.160 | 746.391 | 650.504 | 695.027 | 602.762 |
| c-testsuite | 125.114 | 107.499 | 65.646 | 59.224 | 75.224 | 68.693 |
| RAD Debugger | 502.936 | 458.662 | 166.106 | 162.550 | 27.914 | 27.733 |
| radbin | 129.782 | 127.416 | 47.194 | 46.582 | 7.786 | 7.745 |
| lnk | 161.656 | 158.574 | 61.667 | 61.052 | 9.083 | 9.031 |

The user instruction ratio is 1.226× for musl and 1.097× for RAD.
On RAD the corresponding IPC falls from 3.03 to 2.82. Many of the
operations we removed could issue together. Pricing them at average
cost would predict much too large a gain.

## Keep whole operands or grammar rules in registers

For the pending left operands of binary expressions I tried three
representations. Keep just the innermost waiting value, keep the first
eight in a vector addressed by the cursor, or shift the same vector so
the lowest lane always holds the next value. The latter two keep the
tail in the regular stack. Publish the live values to the ordinary
stack before an operation that needs them, including a direct call
that computes the live registers. Short-circuiting can change that
stack. Import the new values after it returns. These costs, plus the
register pressure on the whole walker, outweighed the ordinary saves.

A different use of a register fits an expression of up to seven tokens
and the following delimiter into one word. Project two bits from each
of the first three odd positions into a 64-way table. Each candidate
rule accepts a primary followed by selections, optionally an operator
and a second primary with selections. A single byte permutation gives
eight sets of allowed roles. The rule tests every required role at once.
This rejects names missing after selectors, a second operator, every
out-of-range token and invalid endings even on projection collisions.
In the second encoding the low two bytes carry the operator and stop
positions as well. Choose the role map for the caller's comma context.

The [independent parser](https://github.com/buster14a/buster-performance/blob/92814e3b99f3fc3a085a03accc1436a1d01e2cbd/docs/measurements/wf4961-delta-cad166/oracle/beamtest.c)
checks all 256 byte values at each position to form equivalence classes
for both readers. Their decisions, operator and terminal agreed across
590,490 representative windows. Every variant matched the seven
project builds. In `beam5`, 26,624 additional programs agreed including
6,584 diagnostic comparisons.

| Variant on shelf10 | Traced SQLite M insn | Traced RAD M insn |
| --- | ---: | ---: |
| Control | 102.668 | 458.461 |
| Hold one waiting value, `spindle1` | 103.937 | 462.319 |
| Eight addressable lanes, `spindle2` | 105.448 | 466.235 |
| Shift eight lanes, `spindle3` | 106.861 | 469.962 |
| Check a rule at entry, `beam1` | 103.504 | 464.150 |
| Include operand positions, `beam2` | 103.725 | 464.747 |
| Dispatch with tail calls, `beam3` | 102.299 | 460.070 |
| Check only statements and conditions, `beam4` | 102.143 | 458.861 |
| Move the check to those callers, `beam5` | 102.122 | 458.476 |
| Inline the emitter as well, `beam6` | 102.262 | 458.723 |

In `beam3` the general evaluator handled 35,419 of 50,674 SQLite
walks and 117,265 of 137,752 RAD walks. Its dispatcher alone spent
1.090 M and 2.876 M instructions. Move the decision into two callers
and the price of unmatched inputs falls sharply, but SQLite saves
only 546 K instructions and RAD is flat. The inlined emitter enlarged
the body loop from 2,976 to 8,431 bytes. Do not select by instruction
count alone.

The hardware [counter run](https://github.com/buster14a/buster-performance/blob/a9afde59caab1e08c24ecb1e4805474c6ce7141e/docs/measurements/wf4961-delta-cad166/runs/beam-count.tsv)
confirms the risk. In order, `spindle2`, `lap1`, `beam3`, `beam4`,
`beam5` and `beam6` scored 0.9929×, 0.9973×, 0.9864×, 0.9917×,
0.9886× and 0.9949× against `shelf10` in user cycles. Each figure
is the geometric mean across seven projects of a paired ratio in
16 measured rounds. Treat the close ones as unresolved. Keep the
existing evaluator.

## Emit a call as one vector

For an ordinary register call the position of each argument already
names its destination register. Can a call consist of the instruction
words themselves? First I changed leaf classification to construct the
move instruction on the spot. Keep it until any non-leaf argument has
been evaluated. Use spare bits for cases such as a widening, an operand
already in place or a string. This avoids rereading the operand when
emitting the move but duplicates part of the selection logic.

Next I kept the original argument admission and evaluation and built
all six moves together. Compute the register numbers by lane position.
A lookup indexed by operand form selects an opcode. Interleave moves
and optional extensions with two permutations. Deposit the two masks
in even and odd bit positions and compress-store the surviving words.
The last version adds the call itself in lane six and records its
relocation. The ordinary paths handle signatures and operands outside
the rule. A separate [generator](https://github.com/buster14a/buster-performance/blob/a9afde59caab1e08c24ecb1e4805474c6ce7141e/docs/measurements/wf4961-delta-cad166/checks/args.inc)
varies prototypes, conversions, nested calls, argument counts and
errors. All six builds matched 1,593 objects and diagnostics. The
last also matched 43,008 generated cases including 9,454 rejections.

| Change on shelf10 | SQLite user instructions | Seven-project user instructions | Seven-project user cycles |
| --- | ---: | ---: | ---: |
| Emit a leaf plan, `quiver1` | 0.9960× | 0.9991× | 0.9892× |
| Store extension in operand form, `quiver2` | 1.0001× | 1.0000× | 0.9974× |
| Compress single moves, `quiver3` | 1.0006× | 1.0000× | 0.9926× |
| Transpose all moves, `quiver4` | 1.0033× | 1.0004× | 0.9932× |
| Share one byte permutation, `quiver5` | 1.0045× | 1.0009× | 0.9886× |
| Include the call, `quiver6` | 1.0050× | 1.0010× | 0.9974× |

Use [the second run](https://github.com/buster14a/buster-performance/blob/a9afde59caab1e08c24ecb1e4805474c6ce7141e/docs/measurements/wf4961-delta-cad166/runs/quiver-count.tsv)
with arm 1 as the numerator. The last encoder gained 1.0043× in
SQLite user cycles but fell to 0.9859× in musl and 0.9868× in
c-testsuite. A six-lane encoding pays a fixed cost even with one
argument. Leave it out.

## Follow the last reader through ELF emission

The [active tile trial](https://github.com/buster14a/buster-performance/blob/156ee3bbb16302faa48f45d7c03a64e39f596084/docs/measurements/wf4961-delta-cad166/variants/hull1.patch)
decouples the tile control block and a small lazy declaration slice
from the full columns behind them. Allocate the two active views in
the shared header page in a medium one-shot compile. The pipe and
other tiers retain full frames. Now late readers can refer to the same
tile independently of where each column lives.

The first limit is the lifetime of a deferred function. I tried
sharing a byte column between the lexer and brace depths in a
short unit. Restoring the full buffer after lowering broke musl
`src/math/exp.c` at line 41. Waiting for the next refill **still**
failed. A probe showed 5,565 tokens consumed, an empty refill at EOF,
then late emission of functions at 4,172 and 4,908. These readers use
the depths in place. The second body saw zero depth at token 4,971
and rejected a valid statement. Case 1 of the [regression generator](https://github.com/buster14a/buster-performance/blob/156ee3bbb16302faa48f45d7c03a64e39f596084/docs/measurements/wf4961-delta-cad166/checks/hull.inc)
reproduces the problem. Keep the final depths through late emission
and limit the short depth column to a final tile with no deferred tail.
Both lexer paths can use the space before then. A crossing copies the
lengths the interner still needs and retains the original capacity.

| Cumulative trial | Lua | musl | c-testsuite |
| --- | ---: | ---: | ---: |
| Control, `shelf10` | 986 | 24,548 | 7,652 |
| Separate active tile views, `hull1` | 946 | 21,914 | 7,508 |
| Also borrow raw lengths, `hull4` | 946 | 21,914 | 7,508 |
| Keep final depths there, `hull6` | 944 | 21,844 | 7,505 |
| Prefix of 64 header entries, `hull7` | 940 | 20,515 | 7,440 |
| Also cover direct lexing, `hull8` | 936 | 19,390 | 7,381 |
| Keep only needed linkage history, `hull9` | 896 | 17,287 | 7,381 |
| Start the native object here, `hull10` | 867 | 15,853 | 7,312 |

These are resident 4 KiB pages in the general arena summed over the
project in pass 0 of each [page probe](https://github.com/buster14a/buster-performance/tree/156ee3bbb16302faa48f45d7c03a64e39f596084/docs/measurements/wf4961-delta-cad166/cloud).
They exclude the shared page. The `hull8x` subrange probe attributes
1,153 musl pages to a log of linkage changes and 1,161 to the current
linkage byte of each name. Outside preamble reuse only weak labels
need the historical entries. Preserve their order and the full change
count for diagnostics. Keep the current bytes beside the identifier
table until the table grows. The native writer can similarly start a
16 KiB object in place. Use the existing capacity check at a flush to
move live code if needed. Before writing ELF records, bound the whole
string table by the name lengths and choose the full output slab for
any alternate spelling or possible overflow.

The [wall run](https://github.com/buster14a/buster-performance/blob/156ee3bbb16302faa48f45d7c03a64e39f596084/docs/measurements/wf4961-delta-cad166/runs/hull-time.tsv)
covers the first five successful alternatives after the control,
14 rotated and reversed rounds. `hull8` reduced median musl minor faults
from 79,681 to 74,534. Median elapsed time went from 268.02 to
268.73 ms. The seven-project paired wall ratio was 0.9998×. Reducing
resident pages does not establish a speedup.

`hull10` matched all 1,593 builds, 24,576 generated programs and
1,088 [header fixtures](https://github.com/buster14a/buster-performance/blob/156ee3bbb16302faa48f45d7c03a64e39f596084/docs/measurements/wf4961-delta-cad166/checks/vfsroll.c)
including exact dependency output. Its sanitizer build matched the
full projects and 2,688 more cases. Both auxiliary drivers built and
the optimizing driver matched another 2,064 generated programs.
Keep these as separate experiments pending the hardware results.

## Transfer the entire expression continuation

The walker exchanges six scratch words with callees. A call needs the
location and result, a reduction needs the condition and depth, and a
parenthesis may consume an expression or start a cast. Give each
operation a specific return type small enough to fit in two registers.
A branch returns a new cursor including the pending operator. The
cursor's impossible depth marks failure. This removes the shared array.

The first version to change reductions, `courier3`, lost the answer
from the constant short-circuit helper. SQLite caught it, as did
case 1 of [the focused test](https://github.com/buster14a/buster-performance/blob/869ef21702d21bf5af4db0eea04dcade596a9429/docs/measurements/wf4961-delta-cad166/checks/truth.inc).
Both compilers succeeded and the objects differed. `courier4`
returns a known immediate directly and uses zero for unknown. In
`courier6` all 1,593 builds and 104,448 generated cases matched.

Now give the walker itself one signature for its entire live state.
Use a private calling convention with no preserved registers and
required tail calls. The atom jumps to the postfix and operator
handler. That handler jumps to the next atom or the exit. In a third
stage, separate the reduction from the postfix scan. Both versions
built the seven projects identically and each matched another 8,192
programs. The hot transfers compiled to jumps. However, the extra
register assignments and spills are visible in the
[SQLite trace](https://github.com/buster14a/buster-performance/blob/869ef21702d21bf5af4db0eea04dcade596a9429/docs/measurements/wf4961-delta-cad166/pin/trace.tsv). Counts in millions.

| Exchange | Instructions | Loads | Stores |
| --- | ---: | ---: | ---: |
| Shared area, `shelf10` | 102.668 | 20.461 | 10.352 |
| Through reductions, `courier4` | 102.294 | 20.223 | 9.977 |
| Through parentheses, `courier5` | 102.037 | 20.345 | 10.213 |
| Everything, `courier6` | 102.243 | 20.577 | 10.265 |
| Two stages, `post1` | 106.952 | 21.947 | 11.108 |
| Three stages, `post2` | 108.602 | 21.758 | 11.355 |
| One loop and regcall helpers, `post3` | 102.798 | 20.607 | 10.482 |

Reject the split at this frequency. Removing storage from the C
source does not imply less memory traffic in the host binary.
The largest instruction reduction here amounts to 0.62% of the
traced compile. The actual dependency cost needs hardware counters.

In the separate [ELF counter run](https://github.com/buster14a/buster-performance/blob/869ef21702d21bf5af4db0eea04dcade596a9429/docs/measurements/wf4961-delta-cad166/runs/hulls-count.tsv),
the equal-project geometric means of paired user-cycle ratios against
`shelf10` were 0.9908× for `hull8`, 1.0051× for `hull9` and 1.0018× for
`hull10`. All three increased instructions by about 0.05%.

## Encode the lexical transition as a token change

[Four supplemental builds](https://github.com/buster14a/buster-performance/tree/4c224d00b53f52b06ae29eb23ccb278c00a86042/docs/measurements/wf4961-delta-cad166/edges)
test a direct table and an additive index into a sparse table. The
second uses eight offsets, one per possible second operator byte.
Each of 19 accepting positions contains the XOR difference between
the plain token and the combined kind. Every other reachable position
is zero. Thus one lookup gives both the merge predicate and the
change to the token. The result on an overlapping pair suppressed
by longest match is immaterial because its first byte is inside a
token already taken. A table check compared all 65,536 byte pairs
against the reference in both C and C++ modes.

Two builds additionally restart at a word touching the end of the
window. This avoids publishing an incomplete length and repairing
it later. The SQLite lexer loop in `edge3` executed 7.058 M traced
instructions versus 8.098 M in `shelf10`. All four builds matched
all seven projects. The overlapping windows need more tests near
tile limits and none of these kernel results is a cold speedup.
Leave them out of the selected compiler.
