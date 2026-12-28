# How much of a C compile can disappear?

Independent development experiment for [#4961](https://github.com/buster14a/buster/issues/4961).
The reference tree is `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`. Keep that tree fixed for all
comparisons. Use identical Clang 23.1.4 release flags from `src/buster/app/drivers.flags` and
`BUSTER_HOST_ARCH=vector ./build.sh print-host-flags`.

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
