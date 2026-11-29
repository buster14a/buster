# tier1-certificate

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `tier1_certificate.c` checks a normalized source/machine-stream allocation
  certificate (#939): block-entry facts, sequential edge edits, simultaneous
  phi renames and concrete exchange/XOR recipes against ABI-backed state, with
  `tier1_certificate_oracle.c`'s dense CFG fixpoint as the independent oracle
  and `tier1_certificate_interval.c` as the current interval allocator's
  fragment adapter. `test-tier1-allocation` runs the stream/mutation suites
  and certificate-checks every successful allocation its fixtures make. Its
  multiple-home cases prove register and row facts independently, compare all
  alias orders with the dense oracle, and reject stale rows on edges, joins and
  loops (#1270).
- `tier1_certificate_cfg.c` publishes the certificate of `tier1_cfg.c`'s CFG
  allocations: the source from the input, and the stream, entry facts and edges
  from the allocation, whose shape it bounds before reading through it.
  `test-tier1-cfg` proves every allocation (the oracle every 16th,
  `--oracle-every N`), and its mutants, malformed shapes among them, which
  `tier1_cfg_verify` refuses alike;
  `test-tier1-cfg-source` proves every one of real C.
- `tier1_certificate_emitted.c` certifies the CFG consumer's code: its stream
  decoded from the emitted records (each record's origin, `Tier1Origin`, says
  which decoding applies), each node's records regenerated and compared, the
  control flow walked: wide vectors, machine rows (their templates placed by the
  emitter's claimed `Tier1RowPlacement`), realigned frames and by-value
  aggregates among them (#1284). Shapes it doesn't decode yet (dynamic frames,
  variadic definitions, long doubles, indirect jumps to several labels and
  opaque assembled asm spans) leave
  the code uncertified, by reason; `--tier1-report` counts `code_certified` and
  `code_uncertified`, and `test-checker-driver --executable`'s Tier 1 fixtures
  check those counts. `test-tier1-pipeline` corrupts certified functions'
  records, every prologue and epilogue record among them: a refused mutant
  counts, an accepted one runs natively and must agree with the interpreter.
  `test-tier1-emit`'s call fixture (`tier1_code_certificate_test.c`) leaves an
  argument register stale (a value passed twice) and leaves out saves and
  spills around calls: each must be refused. Its compare-exchange fixture keeps
  a value in rax across a `lock cmpxchg`, which keeps rax in r11, and must be
  certified; the rule that keeps rax (`tier1_cert_emitted_kept`) is checked on
  its own cases too. Its realigned fixture's prologue, its allocation moved
  before its push of rbx and its epilogue matched, must be refused. Its barrier
  fixture (#2963) keeps a value in its call-save row across an asm body's `lock
  or dword [rsp], 0`, and must be certified; the barrier aimed at that row, its
  writes that leave the row as it was must be certified and those that change
  it refused. Its forwarded-destination fixtures (#2820) run a call whose
  aggregate result goes through the hidden pointer to a pointer value, which
  the call's moves put in rdi in place of a frame object's `lea`, natively and
  certified, and refuse that move into rdi left out. `test-tier1-masks` corrupts machine rows and wide vectors'
  moves: borrowed masks' reloads left out, staging copies onto live registers,
  claimed placements of roles sharing a register while both hold values, of k0
  for a numbered opmask register or of a corrupted split (#1283's early
  register), and ymm or zmm moves narrowed to xmm; each must be refused. Its
  asm body fixture's code is certified (#1839), and its masks' reloads after
  the body left out and the body's records changed are refused.
  #2351's general-register body result is an ORIGINAL definition in its
  physical register, followed by a checked copy before live-value restores;
  the result fixture rejects a corrupted copy as well. Whole assembled units
  are explicitly `opaque-asm`: their reserved records are replaced by bytes
  after this proof, so emitted-code certification is unsupported while
  allocation certification still runs. `test-checker-driver --executable`'s
  asm body fixtures check `--verify`'s record-body counts, including goto exit
  results and named labels.
  The carried-call-row fixture proves a value in both its
  register and row, then corrupts the owner, predecessor store and supplied
  assertions, with and without a frame pointer and through both emitter paths;
  it also combines a carried row with a by-value aggregate call. `test-tier1-emit`
  also requires zero repeat stores for a single earlier predecessor, a join
  and a later predecessor, and in a loop whose header calls, whose entry
  stores the rows instead (#2610).
  Its aggregate-copy regression (#1816) runs the real emitter and decoder with
  a rematerialized address, 16 bytes from rsp and at rsp itself (rsp's
  register copy, #3149), and dead, live, owed, expired, spilled or relocated
  rax ownership. The independent value-flow checker proves the live value
  survives or is repaid, and rejects missing or corrupted preservation and a
  saved unknown register. Its frame-copy fixture (#3149,
  `tier1_code_certificate_frame_copy`) decodes one record recomputing a frame
  address into rbx, its recipe 0 or 16 bytes from the frame's base, rsp or
  (under a frame pointer) rbp, and the checker must find the value in rbx: the
  emitter's copy (`mov rbx, base` at 0, a lea at 16) is certified; `mov rbx,
  base` for the recipe at 16, `lea rbx, [base]`, a lea at the other
  displacement and the other register's copy are refused, and so is every
  record of a value without a recipe. The check certifies that a record is
  `tier1_rematerialize`'s copy, not what the copy computes;
  `test-tier1-allocation`'s frame copies check that. `test-checker-driver
  --executable`'s frame fixture runs C functions whose recomputed address is at
  rsp itself through `--tier1 --verify`.
  The full driver's `tier1-shapes` fixture covers the original rematerialization
  failure through compilation, linking and execution.
  The debug-definition fixture (#1114) emits the real call program with source
  metadata and without `certify`, and requires the complete code certificate
  before publishing result claims. A call result begins only after its actual
  return-value copy. Narrowing that copy, changing its source, assigning its
  record to a different node or replacing the call must be refused. A stale
  argument mutation preserves the result kernel but fails value-flow checking,
  proving that kernel matching alone cannot publish a debug value. Disabling
  source metadata must leave the emitted instruction and branch bytes unchanged.
  The phi fixture uses a real critical-edge join with another value live
  beside it, requiring a concrete copy into the phi's register. Swapping the
  predecessor-associated phi operands or removing an actual copy into that
  carrier must be refused. Ordinary definitions receive no phi claims, and
  enabling source metadata must leave instructions and branch targets intact.
  The local-copy fixture (#2818) checks a flagged `v4i32` load's two records
  (`movsd`/`movhps`, or their VEX forms) as one source definition, followed by
  one vector store. At x86-64, x86-64-v3, x86-64-v4 and znver5, with and without
  a frame pointer, it checks both halves' resolved frame displacements and
  executes the complete function against guarded output bytes. Changing either
  load's displacement, base or destination, omitting a half, using the wrong
  VEX merge source, narrowing the store or relabeling the high half as a move
  must be refused.
  The upper-vector fixtures (#3625, `tier1_upper_certificate_test.c`) certify
  real allocations using registers 16 through 31 at 16, 32 and 64 bytes. They
  corrupt full-width caller saves and restores, with and without a frame
  pointer, and phi edge copies: narrowing either side, omitting both sides
  of a save, aliasing a register through four bits, assigning register 32 or
  using a VEX form with an upper register must be refused. The call proof
  kills all 32 vector registers. A row scratch consistently renamed onto a
  distinct live upper value must fail value-flow checking; placing an allocated
  value in a reserved scratch register must fail the allocation certificate.
  Row roles are bounded by each actual form's encoding. The decoder validates
  the original records before VEX canonicalization, so normalization cannot
  erase an illegal unused operand; a mutation of that operand checks this
  boundary too.

- The emitter checks its allocations, and the CFG consumer's code, under
  `Tier1EmitOptions.certify`, which its tests and the driver's `--verify` set. A failure is the emission stage's
  cause `certificate`: a refusal (`TIER1_EMIT_CERTIFICATE`) is internal, and
  the checker's capacity (`TIER1_EMIT_MEMORY`) a resource failure. Either fails
  `--tier1 --verify`'s compile ([the outcomes
  guide](../../docs/tier1-outcomes.md)).
  `Tier1EmitOptions.sources` also runs the CFG emitted-code certificate,
  independently of `certify`, to obtain exact scalar definition locations for
  debug metadata. Candidate definitions are private until the full check
  returns `TIER1_CERT_EMITTED_OK`; unsupported shapes publish no definition
  claims, and refusals or resource failures retain the same transactional
  failure behavior. Debug metadata never substitutes allocator intervals for
  that machine proof.
  Node-indexed phi claims describe only the defining block's checked register
  after its leading edge moves. They remain candidates until the complete
  checker has proved every predecessor's moves and simultaneous renames. The
  final-PC consumer must still account for scheduling, later register writes
  and fresh loop iterations before using a claim as a value location.
  The straight-line emitter's `tier1_debug_straight.c` has a separate bounded
  integer proof for source metadata: no calls, spills, rematerialization,
  fixed-register sequences or transitions, and one register fragment per
  allocated interval. After the allocation certificate, it checks every
  selected operand against the actual register owner, regenerates each kernel
  using the scalar form-choice oracle, and checks the concrete records and
  clobbers. Unsupported straight-line shapes publish no definition claims.
- #938's harness allocates every problem it adapts through
  `tier1_problem_allocate`, by `tier1_allocate`, and reports an allocation
  only past `tier1_problem_certify`:
  - `tests/tier1-problem/report.c` reports problem files;
  - the integration fuzzer certifies every problem it decodes;
  - `tests/tier1-problem/test.c` certifies its fixtures and generated imports.

  The `Tier 1 machine-problem interchange` workflow runs all three.
- [The certificate guide](../../docs/tier1-certificate.md) records the trust
  boundary, supported forms, the CFG producer, why the checker is scalar and the
  emitted code's certificate, with what it doesn't decode yet.

## Decoder scratch and register writes

The emitted decoder keeps each node kernel's metadata before its counted scratch
buffers (`Tier1CertEmittedKernel`, #1337). Resetting a kernel clears the metadata
and restores its sentinels; the instruction, use and result arrays are left
uninitialized outside their published prefixes. Every producer assigns complete
elements before advancing the corresponding count. The reset also runs before
call-step validation, so a refusal cannot expose an uninitialized kernel field.

The decoder computes register and opmask effects for the function's emitted
instruction stream in one pass. Each checked kernel reads its range from that
stream. A return reads the instructions before its epilogue and the final
`ret` separately. One instruction can preserve its own GPR destination through
a plain 64-bit self move. Longer sequences track register and opmask saves
and restores across the checked instructions.

`tier1_cert_emitted_clobbers` compacts the written registers' location IDs from
the effects' bitmasks. Its padded byte table preserves the previous order: each
register number's GPR, vector and opmask locations, where present. It excludes
rsp, ignores opmask reads, and admits xmm0–15 in narrow functions or zmm0–31 in
wide ones. The compacted bytes are widened into bounded batches of at most 16
locations; only the returned prefix is written. Frame clobbers still precede
these register clobbers, with unchanged certificate IDs and chunk boundaries.

`test-tier1-emit` checks frozen clobber lists for each resource bit, mixed and
full masks, narrow/wide boundaries and partial output batches, with canaries
around the written prefix. Its real call fixture regenerates kernels from two
differently poisoned scratch buffers and compares their published contents.
The call, frame, aggregate and wide-vector mutation tests check the complete
certificate. On the Ryzen 7 9700X, five alternating frozen-SQLite pairs gave
107.07 to 99.95 ns per IR instruction for decode and 180.62 to 173.37 ns for
certification. Both builds certified the same 2,109 functions.
[Profiles, timings and native mutation results](https://github.com/buster14a/buster-performance/tree/53dda6d0b334b50129b62467f71476b266258b5d/docs/measurements/scalar-certificate-decode-1337-2026-11-28).

## Benchmark

`benchmark-tier1-certificate [--only VARIANT] [-E's options] file...` times
allocation, publication, check, both, and `tier1_cfg_verify` per IR instruction
on real C's functions, with the certificates' sizes. Run it under the 9700X's
lock on CPU 2. The 9700X job runs it on the frozen `sqlite3.c` where `changes`'
`tier1-certificate` entry says.

`benchmark-tier1-code-certificate [--only emit|decode|check|certify] [-E's
options] file...` times the emitted code's certificate, its decoding, its check
and both, per IR instruction and per record, beside the emission it certifies,
on every function whose code it certifies, with the certificates' sizes and the
uncertified functions by reason. A refusal, or a step out of memory or past a
limit, fails it with no report, naming the function by its index in the corpus
and the emission's cause and error (a code certificate's reason by name,
#2870). The 9700X job runs it on
the frozen `sqlite3.c` where `changes`' `tier1-code-certificate` entry says.
