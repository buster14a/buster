# Executable-copy controls for small performance changes

## Status and scope

This guide covers the November 30 evidence audit for
[#2942](https://github.com/buster14a/buster/issues/2942) and the December 2
follow-up on benchpress. Verified eviction and refault of the same executable
inode reduced the cycle gap on two independent copies on the original musl
workload. The follow-up used reconstructed November builds.

The audit reads the archived records at performance revision
`16010b2e0f7c774d239aa1eacb31f3ff884f388e` and the existing measurement tools
at Buster revision `cde94d260a91220001ff5bc1470f1a5f4feee0eb`.

## What the records establish

The [include-search record][include-record], section 3, compares 1,336 musl
units, a process per unit, from one fresh executable copy per build per job.
Repeated readings of a fixed pair were tight while different jobs moved.
The same-build controls ranged from -0.15% to +0.37% in kernel cycles and
-0.39% to +0.16% in user cycles. A comparison involving two different builds
reported about +0.8%. These are observations from that experiment, not a
universal tolerance for later PRs.

The [original statistics reader][abstat] reports the median and the 25th
and 75th percentiles of paired differences. Its bracketed ranges are
**quartiles, not confidence intervals**. Repeating one fixed pair does not
measure the uncertainty introduced by selecting different executable files.

The [later window record][window-record], section 5, contains an intervention:

| The same `c14` executable bytes | Front-window TSC ticks, millions |
| --- | ---: |
| Original file | 22.5–22.8 |
| Hard link to that file | 22.7 |
| Four fresh copies, two readings each | 16.7–16.8 |
| Original file after page-cache eviction and reload | 16.8, 16.6 |

This identifies that file's page-cache residency as sufficient to change
that window workload's time. It does not identify a particular cache set,
physical-page arrangement or huge-page mechanism. It also does not prove
that #2942's musl differences had the same cause. The subsequent
[shadow runner][turns] creates a fresh copy for each reading; the existing
whole-process runner already supported multiple copies.

## Preserve the measurement boundary

The [original musl harness][ab] runs `perf stat -C 2` from CPU 4 and pins
compiles to CPU 2. Its kernel and user cycles count **the whole CPU**, including
other work on it. [Its `waitall` helper][waitall] is a child subreaper that
waits for the compiler and orphaned descendants, including the exit helper's
address-space teardown. A reading covers an entire pass over the units.

The archived five-unit [counter probe][units] instead uses process counters
and 400 consecutive executions per compiler in a fixed compiler order.
Those counters and the whole-CPU totals have different boundaries.
The existing [`time-runs` interface][profiling-commands] is useful for current
whole-process controls; changing to it is a separate series unless boundary
equivalence is demonstrated. Do not silently substitute per-task
counts for whole-CPU counts through the exit helper.

For any follow-up, preserve the old boundary in a reproduction lane or
explicitly name the new one. Record successful compilation counts, exit
statuses, corpus/argument order, output checks, CPU affinity, actual event
configuration and counter running time. A failed command, missing counter
or multiplexed primary count is not a valid zero or an ordinary outlier.

## Counter semantics

In [Linux v6.18's AMD PMU implementation][kernel-core],
`amd_hw_cache_event_ids_f17h` maps `L1-icache-load-misses` to event `0x81`,
umask `0`; the family selector uses this table for family 17h and later.
The same mapping appears in [stable v6.18.50][kernel-stable]. The preceding
[November 16 census receipt][host-receipt] records `6.18.50-2-lts` and perf
`7.2.9-1`, but the November 17 include-search jobs did not retain the installed
kernel's mapping. The stock sources therefore establish a concrete concern,
not proof of the encoding on the historical installed kernel. Check the actual
host's kernel source before interpreting an archived or newly collected alias.

An [AMD-authored patch][kernel-patch] proposed replacing it with `0x60/0x10`,
but [the maintainer delayed that patch][kernel-delay]. The [author's follow-up][kernel-explanation]
says `0x80/0x81` were removed from the programming reference starting with
Zen 2 and gives a test where `0x81` substantially undercounts relative to
`0x60/0x10`. A tip-branch commit announcement does not establish a released
kernel mapping.

The following documented events can help distinguish observables:

| Event | Event / umask | Observable |
| --- | --- | --- |
| Generic `L1-icache-load-misses` in that kernel | `0x81 / 0` | Legacy count with the qualification above |
| `l2_request_g1.cacheable_ic_read` | `0x60 / 0x10` | Instruction-cache requests to L2, including prefetch |
| `l2_cache_req_stat.ic_fill_miss` | `0x64 / 0x01` | Instruction-cache requests that miss in L2 |
| `ic_cache_fill_l2` | `0x82 / 0` | 64-byte instruction-cache lines filled from L2 |
| `ic_cache_fill_sys` | `0x83 / 0` | Such lines filled from system memory or another cache |
| `ic_tag_hit_miss.instruction_cache_miss` | `0x18e / 0x18` | Named instruction-cache tag-miss count; check model-specific errata |
| `op_cache_hit_miss.op_cache_miss` | `0x28f / 0x04` | Op-cache misses |

These names and encodings come from the pinned [L2 event table][kernel-l2],
[instruction/op-cache table][kernel-ic] and [recommended metrics][kernel-metrics].
They count different operations; equality is not an acceptance criterion,
and the table alone does not establish that a raw event is a reliable oracle.
Record generic and explicit `0x81` together to check the alias, then collect
small raw-event groups without multiplexing. Keep user/kernel filters equal.
The old 2–8% generic-count difference alone does not establish a corresponding
increase in actual L1 instruction-cache misses or explain the cycle gap.

## Verify the page state being claimed

The [archived collapse helper][collapse] reports aggregate `FilePmdMapped`
in its own mapping and exits successfully even when collapse requests fail.
Equal totals, such as 12,288 KB, do not show which executed code ranges have
huge backing or how the compiler process maps them.

For a fixed-page treatment, record ELF executable segments, file offsets,
load addresses and the mapping evidence for each relevant range. Distinguish
huge page-cache backing from PMD mappings in the actual compiler process.
A helper's aligned mapping is not proof of the compiler's mapping. Neither a
request for collapse nor `MADV_NOHUGEPAGE` on a separate mapping proves the
desired treatment. Label unverified or partially covered ranges explicitly.
Perform intrusive mapping inspection as a diagnostic pass, and preserve the
timing boundary when taking the performance readings. Do not claim a huge
versus ordinary-page causal comparison without verified treatment evidence.

## Bounded follow-up

Reuse the existing copy/order controls and readers; this document supplies
an experiment design, not an implemented campaign or an acceptance result.
Freeze binary hashes, corpus, command boundaries, copy filesystem, warm-up,
event groups, ordering, primary metrics and stop limits before collecting.
An executable copy must have the same bytes and a distinct inode; a hard link
is a same-residency control, not a fresh copy. Keep paths and argument and
environment layouts comparable. Preserve a slow instance for diagnosis
before evicting its pages; an ordinary saved copy cannot preserve its residency.
`time-runs` removes its copies on completion, so retain an anomalous live
instance before cleanup if its residency is to be investigated.

Do not run the archived shell harness unchanged as acceptance: its work loop
can return success after a failed compile, and its caller does not propagate
every `perf` failure. A follow-up runner must check every compile and counter
command, retain all samples, and preserve the whole-CPU/exit-helper boundary.
`time-runs` also allows a repeatable nonzero warm-up status, so a successful
compile experiment must require status zero explicitly in its readings.

### Pilot

Use the five archived units: `aio/aio.c`, `aio/aio_suspend.c`,
`complex/__cexp.c`, `conf/sysconf.c` and `ipc/msgctl.c`. Start with three copies
of one build, one warm-up and six Williams-ordered measured rounds per unit.
Run each unit's three-copy schedule separately; that is 105 compiler launches
for one event group. Cap the pilot at ten
minutes; do not extend it to search for a favorable or interesting result.

The pilot passes only if the workload succeeds, byte identities match,
ordering and counters are complete, the requested PMU group does not
multiplex, and any claimed page treatment can be verified. Otherwise stop
with the missing requirement. Use its cost to choose a fixed full-run cap;
the pilot is not evidence that five-copy musl acceptance has been met.

### Five-copy musl experiment

For each page treatment that the pilot can verify, use five fresh copies of
one build, one full-pass warm-up each, and ten measured rounds in the complete
five-slot Williams design. Each slot runs all 1,336 original units with the
original command boundary. This is 55 whole-corpus passes per treatment.
Use a second independently created set to check that the result survives
choosing different files. Freeze a wall-time cap for the entire attempt
before starting; an incomplete campaign is reported as incomplete.
Take the existing host lock per bounded run, not around the campaign; log
each hold and its copy identities. If a full block exceeds the host's run
budget, revise and freeze a shorter design before starting the campaign.

Collect the five unit probes for each copy as a separate diagnostic lane.
For the historical event discrepancy, also recover or reconstruct the archived
`fin` and `finoff` builds and compare one original unit on them with the generic
alias, its explicit raw encoding and the instruction/op-cache event groups.
Verify the source, toolchain and executable identities and the relevant code
addresses; keep copy controls in that comparison too. If those builds cannot
be recovered or reconstructed with recorded identities, mark this historical
comparison unavailable. A comparison on current main does not supply it.

Report every copy's distribution and all ten pairwise effects, identifying
the shared copies: **ten pairs of five files are not ten independent units**.
Repeated executions estimate variation within a copy; they do not increase
the number of independently allocated copies. Report each set separately.

Compare natural state, verified huge-code state and verified non-huge state
only where supported. Failure to establish one treatment leaves that arm
unmeasured. Five quiet copies describe that set; they do not rule out rare
bad placements or establish a universal 0.1% bound.

### Acceptance for the outstanding issue

The measurement result must name the changed state, reproduce the effect on
the original workload, and show that a controlled intervention removes or
restores it while bytes, workload and output stay fixed. Report untreated
controls through the intervention and repeat it on an independent instance.
Unverified page state, legacy-event deltas alone, or a quiet copy set cannot
satisfy that causal claim. If the candidate cause is not reproduced, report
it as unresolved and retain the evidence; do not select a different stopping
point after seeing the results.

The resulting PR-table rule must be checked with matching A/A controls and
state its tested scope.

## December 2 benchpress follow-up

Two independent sets of five byte-identical copies each ran ten balanced
rounds over the original 1,336-unit corpus. The largest paired medians were
0.49% in kernel cycles in the first set and 0.49% in user cycles in the
second. Within those sets, some pairs kept the same direction in every
round. Two targeted same-inode evictions reduced the paired kernel-cycle
gaps from 0.59% to 0.08% and from 0.72% to 0.33%, respectively. The second
target's user-cycle gap fell from 0.48% to 0.02%. The control in each pair
kept its inode and reported the same resident-page count through eviction.
[Measurement record][musl-copy-record]

On the running `6.18.50-2-lts` kernel, the generic instruction-cache alias
matched raw `0x81` exactly in all 160 simultaneous comparisons. On `aio.c`,
the legacy counter changed much more than the named Zen 5 tag-miss and
op-cache events. Verified eviction also changed the high legacy-event count
on one copy while its untreated same-build control stayed near its original
count. These observations establish an executable page-cache state effect for
this workload. The exact November binaries and their original cache state
were unavailable. [Measurement record][musl-copy-record]

A separate tmpfs comparison verified executable mappings inside the compiler.
With base pages on all five copies, the largest paired user-cycle median was
0.66%. Promoting the start and checker sections on two copies reduced their
kernel cycles by 6.8–7.2% and user cycles by 2.2–2.9% relative to the three
base-page controls. This comparison isolated explicit promotion of aligned
code ranges under the tmpfs policy and held the compiler's own executable
collapse requests off throughout. [Measurement record][musl-copy-record]

## Apply the control to PR tables now

For behavior controlled by a setting, prefer interleaved settings of the
same executable file and matched argument/environment layout. For separate
builds, use fresh copy sets in repeated invocations, balanced order and the
same-base control (`main-again`) under the same plan. `time-runs --copies N`
creates copies per invocation; its inner repetitions reuse those copies.
Linked-code placement and executable-copy residency are separate factors.

For a tenth-percent build comparison on the original musl process-per-unit
workload, include a matched same-base lane using two independent sets of
five fresh copies and ten balanced rounds per set, the design used above.
Retain the per-set results and treat differences inside the matched same-base
spread as inconclusive.

Record absolute costs, all copy/session results, the A/A result and the
predeclared practical budget. A difference not resolved against those
controls is **inconclusive**, not proof of improvement or regression.
Do not install 0.8% as a universal regression allowance or read repeated
executions of one pair as proof of tenth-percent precision.
Use the existing [paired reader contract][paired] for supported inputs;
it accepts wall/user/system times, not PMU counters, and its independent-unit
definition must match the plan. Keep PMU attribution separate from its verdict.

[include-record]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/README.md
[musl-copy-record]: https://github.com/buster14a/buster-performance/tree/1b48739086d19f14da8ce7f2405c77b018f34b82/docs/measurements/musl-executable-copies-2942-2026-12-02
[abstat]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/scripts/tools/abstat.c
[window-record]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/window-tests-calls-2850-2026-11-18/README.md
[turns]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/window-tests-calls-2850-2026-11-18/scripts/turns.sh
[ab]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/scripts/ab.sh
[waitall]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/scripts/tools/waitall.c
[units]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/scripts/unit-cost-fin.sh
[collapse]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/include-asks-2873-2026-11-17/scripts/tools/collapse.c
[profiling-commands]: https://github.com/buster14a/buster/blob/cde94d260a91220001ff5bc1470f1a5f4feee0eb/docs/commands/profiling.md
[paired]: https://github.com/buster14a/buster/blob/cde94d260a91220001ff5bc1470f1a5f4feee0eb/docs/performance/readers.md#paired-performance-verdicts
[kernel-core]: https://github.com/torvalds/linux/blob/v6.18/arch/x86/events/amd/core.c
[kernel-stable]: https://github.com/gregkh/linux/blob/v6.18.50/arch/x86/events/amd/core.c
[host-receipt]: https://github.com/buster14a/buster-performance/blob/16010b2e0f7c774d239aa1eacb31f3ff884f388e/docs/measurements/kernel-census-2873-2026-11-16/raw/env.txt
[kernel-patch]: https://lists.openwall.net/linux-kernel/2025/05/07/963
[kernel-delay]: https://lists.openwall.net/linux-kernel/2025/05/17/260
[kernel-explanation]: https://lists.openwall.net/linux-kernel/2025/05/21/232
[kernel-l2]: https://github.com/torvalds/linux/blob/v6.18/tools/perf/pmu-events/arch/x86/amdzen5/l2-cache.json
[kernel-ic]: https://github.com/torvalds/linux/blob/v6.18/tools/perf/pmu-events/arch/x86/amdzen5/inst-cache.json
[kernel-metrics]: https://github.com/torvalds/linux/blob/v6.18/tools/perf/pmu-events/arch/x86/amdzen5/recommended.json
