# Arena address space and commit admission

`lane.c` owns the arena allocator. `arena_reserve` and `arena_reserve_small`
reserve anonymous **inaccessible** mappings. They do not make the advertised
capacity writable. `arena_push` checks alignment, multiplication and bounds,
then makes the necessary prefix writable before publishing the new length and
peak. Pages are still physically allocated on first touch. Protection changes
are amortized geometrically; after the small prefix they follow huge-page
boundaries. Failed commitment leaves the allocation descriptor unchanged.

The Linux kernel accounts writable private anonymous mappings against commit;
`MAP_NORESERVE` is ignored in overcommit mode 2. Inaccessible reservations avoid
that charge. See the kernel's [overcommit accounting](https://docs.kernel.org/mm/overcommit-accounting.html).
A reservation and a successful push are therefore distinct operations that can
both fail. The driver reports the failed operation and requested byte count.
The early C-driver checks from #852 remain in place.

## Tables committed whole (#1521)

An arena of tables (below) is pushed full as it is reserved, so its commit is
its tables' whole size, while a unit writes a few pages of most of them: the
preprocessor's tables are about 10 GB in their full shape, the output's token
columns 2.5 GB, a history table that outgrows its slice up to 2 GB. Under the
kernel's default heuristic overcommit (`vm.overcommit_memory` 0) a single
commit larger than the host's RAM and swap is refused, whatever is touched, so
on a host of 7 GB every unit's preprocessor started with a refused 10 GB
`mprotect`. That refusal used to switch the thread to compact reservations,
which capped every later arena at 64 MB: units of a few hundred thousand tokens
then failed as `can't reserve type table` or `checker input capacity
exhausted`, though they needed far less memory than the host had.

So an arena of tables is mapped `MAP_NORESERVE`. Under heuristic or unlimited
overcommit (modes 0 and 1) its commit is then charged nothing and never
refused, and its pages are allocated as they are first written, as every
arena's are. Where commit charge is bounded nothing changes: the kernel ignores
`MAP_NORESERVE` under strict overcommit (mode 2), and a finite `RLIMIT_DATA`
counts the writable mapping whatever its flags. The other fixed arrays the
preprocessor pushed whole into arenas of their own are tables too: the
arguments' links (256 MB), a history table's full reservation and a shared
file cache's four arrays (568 MiB, one arena of four tables now, where they
took four mappings and four commits).

A refused commit no longer switches the thread to compact reservations: a
smaller reservation charges nothing less, since an ordinary arena commits only
what its pushes reach. It sets `arena_commit_refused` instead, the thread's
from then on, after which `arena_capacity_shift` gives the compact shape to the
tables committed whole (the preprocessor's and its file caches'), and the
thread's other reservations keep their capacities. Compact reservations remain
what a refused mapping (the address space) switches a thread to.

A stage that fails because a push was refused reports its own capacity, as
`checker input capacity exhausted` or `can't reserve type table` do, which
says nothing about memory. So a C-driver unit that fails, without having
reported a memory failure itself, ends with a note where memory may explain
it: that its thread's arenas held 64 MiB each, on a thread in compact
reservations, and that the system refused to commit so many bytes, with the
error, where a commit was refused since the unit started. On the 9700X, the
large unit below under an `RLIMIT_DATA` of 1.75 to 2.5 GiB failed as `can't
reserve type table`, `checker input capacity exhausted` and `code output
capacity exhausted` without saying so; it compiles under 3 GiB.

## Page sizes

An arena's first `small` bytes (`BUSTER_ARENA_SMALL_BYTES`, 64 KB, or
`arena_reserve_small`'s, or a thread's `arena_small_floor`) are base pages and
the rest huge pages. In an arena with huge pages, `base + small` falls on a 2 MB
boundary, and `base` a page or more past the mapping's start. Since the kernel
takes a transparent huge page only where one writable mapping covers its whole
2 MB from such a boundary, the layout itself keeps the base pages base pages
(#652): below `base + small` the writable bytes start past inaccessible ones and
end at the boundary, where the huge pages' differently advised mapping starts,
so fewer than 2 MB of them hold no huge page, nor join a writable neighbour's
mapping, with any setting of transparent huge pages. An arena of 64 KB or less,
base pages alone, has an inaccessible page on each side for the same reason. So
the advice is only where the layout doesn't decide:

- `MADV_NOHUGEPAGE` at the reservation for base pages of 2 MB or more (a units
  lane's 16 MB floor, the tables reserved in base pages throughout, such as
  the preprocessor's arena of tables, the deferred checker's slices);
- `MADV_HUGEPAGE` from `base + small` to the mapping's end at the first commit
  that reaches past `base + small` (`Arena.huge`, which the pool keeps), which a
  host whose transparent huge pages are `madvise` needs, and which makes the
  kernel compact for them where they are `always` (not a compile's there:
  below).

A busy host that gives pages of 64 KB (#2536, `arena_pages_medium`,
[the units' design](translation-units.md#medium-pages-on-a-busy-host-2536))
adds one advice to those: as a commit reaches past `base + small`, the first
page of each 2 MB it reaches is advised `MADV_NOHUGEPAGE`
(`arena_medium_split`). That page becomes a mapping of its own, so no mapping
covers a whole 2 MB there and the largest page the kernel gives the other
2 MB - 4 KB is the next size it has enabled. The reservation past the commits
stays one mapping. A process makes at most `BUSTER_ARENA_MEDIUM_SPLITS` of them
(8,192, 16 GB of arenas): each leaves two mappings where there was one, and the
kernel refuses a commit past `vm.max_map_count` of them. Past that budget an
arena's further bytes take 2 MB pages. An arena of tables stays base pages, as
on a busy host without those pages.

On Linux 6.7 and later, whose `MAP_STACK` maps a region `VM_NOHUGEPAGE`, the
reservations of the first kind, and a busy host's arenas (#672, base pages
throughout), are mapped `MAP_STACK` rather than advised by a call of their own (#1444,
`arena_stack_base_pages`, which `arena_page_policy` sets from the kernel's
release once at the process's start): the whole mapping is then base pages
until the first commit past `base + small` advises its huge pages, as before,
and no advice call splits the reservation or takes the address space's lock.
The pages are the same either way; on an older kernel, or in a process that
doesn't set the page policy, the reservations advise as before. `test-lanes`
reads both back.

A compile on a host whose transparent huge pages are `always` gives no
`MADV_HUGEPAGE` at all (#1213, `arena_pages_unadvised`, which
`arena_page_policy` sets once for the commands that compile a source, those
`main_driver` advises `.bss` for, on an idle host). The kernel gives an
unadvised mapping a huge page where a free 2 MB block is at hand and a base
page at once where none is; an advised mapping's fault may first reclaim and
compact the host's memory (`defrag` `madvise`, its default). On the 9700X with
3.6 to 5.9 GB free, an 8-lane command stalled in compaction 56 to 171 times,
nearly always in vain, and each page it moved was a TLB shootdown to the lanes.
Without the advice, musl's units on eight lanes took 14.7% less wall time,
synth's 11.6% and Lua's link 26.1%, with no compaction stall and 2% to 4% less
peak RSS, while one-lane `sqlite3.c` took 1.7% more: the huge pages that direct
reclaim, which the advice allows too, found for it
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/lane-acceptance-1213-2026-12-01)).
So the region's upper half isn't advised and commits advise nothing. A
reservation with base pages of 2 MB or more and huge pages past them isn't
mapped `MAP_STACK`, whose `VM_NOHUGEPAGE` only `MADV_HUGEPAGE` lifts; its base
pages are advised by a call instead. An arena of tables of a thread without a
pool (a compile of one source, a link) advises the base pages around its
tables' huge pages, a call for each stretch, and is carved from the region's
upper half. The lower half is mapped `MAP_STACK`, and so `VM_NOHUGEPAGE` whole,
which only `MADV_HUGEPAGE` lifts for a part of it. Left there, `sqlite3.c`'s
compile took 11 huge pages fewer and 1.6% more time on the 9700X. A units lane's
arena of tables stays base pages, in the lower half, as on a busy host: a
lane's tables are written sparsely and given back after each unit, and 2 MB
pages for them cost musl's units 0.2% to 0.8% more time and 2% to 5% more peak
RSS. The base pages are the same as before. Tests and benchmarks keep the
advice, whose flags `test-lanes` and `test-checker-deferred` read;
`BUSTER_TEST_HUGE_ADVICE` (`0` or `1`) decides instead of the host's knob, and
`test-lanes` checks an arena and an arena of tables in the unadvised mode, and,
in a process of its own, a compile's reservations from a region mapped
unadvised, a lane's and those of a thread without a pool.

An arena that stays in its base pages, as most of a small unit's do, takes one
`mmap` and one `mprotect` and no advice. An empty file's `-fsyntax-only` made
146 `madvise` calls before, 48 since, and 12 once the preprocessor's tables
were base pages throughout in one arena of tables (below); 11 on `main` at
`92da7275` and 6 with `MAP_STACK` (#1444).

Fewer arenas save more than less advice: on the 9700X an arena costs 2 to 3.4
µs with its teardown, by its size, though it holds a page or none, in its
mapping, its protection change and, once touched, its own page tables (the
measurements in `docs/c-preprocessor.md`'s "Tables of a fixed size"). A unit's
tables that are pushed whole as it starts therefore share an arena of tables
(below).

The compile commands (the C driver and `-E`, `check`, `parse`) also advise the
executable's `.bss` `MADV_NOHUGEPAGE` first (`arena_static_base_pages`). It is
220 MB of statics, mostly the tests' and benchmarks', of which any compile, an
empty file's or sqlite3.c's, writes 11 pages in three 2 MB stretches; with
transparent huge pages `always`, as on the 9700X, two of them took a huge page
each, 4 MB cleared for 44 KB of statics. Tests and benchmarks keep their
`.bss` as the kernel gives it. The advice comes before the process reads or
writes any of `.bss` (`main_driver`), because it doesn't undo a touch before
it: a read maps the huge zero page over its 2 MB, and a write there, even after
the advice, then takes a huge page of its own. Until #1444, `arena_page_policy`'s
statics were written first, and that page took one of an empty file's two huge
pages. `main_driver` advises for a first argument that is an option, as a
compile's usually is, or that holds a byte no command's name has, such as a file
first (`hello.c -o hello`, `main_source_first`), and for `check`, `parse` and
`measure-attested`. A first argument of a name's bytes alone (a file named `a`)
is a source command's only once no command has taken it, and is advised then.

## Finite address spaces

`PROT_NONE` still counts toward `RLIMIT_AS`. With a finite limit, each ordinary
arena's reservation admits at most one 128th of it, rounded down to a page, its
share (`arena_reservation_limit`). This leaves room for the compiler's many
simultaneously live arenas instead of letting the first 64 GiB request greedily
consume the available space. A valid large mapping refused with `ENOMEM` or
`EINVAL` also activates a 64 MiB share for that thread (compact reservations).
Valgrind's address manager can report `EINVAL` for a layout it cannot represent.

A share alone held a modest unit's largest arenas short (#1118): a 130-line
program that includes 45 libc and POSIX headers (450 KB of `-E` output) needed
5 GB of address space where clang needs less than 1 GB, failing below that as
its parser's columns outgrew 8 MB, its type table 16 MB and its reader's input
32 MB, while most of the compile's 30 or so such arenas use a few kilobytes.
So a reservation its share would cut short grows instead
(`arena_reserve_growing`): it claims a slot of the address space of its own,
16 GiB from 17 TiB, and maps there its first page, inaccessible, below its base.
Each commit then maps its pages writable in place past the mapping
(`MAP_FIXED_NOREPLACE`, `arena_grow`), a quarter more than it maps or 64 KB,
whichever is more, or only what the push needs once that is refused, and once
more after the thread's pool is unmapped. It isn't doubled, as `arena_commit`'s
commits are: what an arena maps past its pushes is address space the limit then
denies the others, and a quarter takes a unit's largest arena, 126 MiB, in
about 34 extensions. The base never moves, so no published pointer does,
and the limit is shared by what the arenas use, not by how many there are. The
slot records how far its mapping reaches, since a copy of the arena may have
grown it, and the arena finds that rather than mapping over it. A growing arena
is never pooled: its release unmaps it and frees its slot. Its capacity is its
request, up to its slot.

The slots are past a non-PIE executable and its heap, and ASan's shadow (to
16 TiB), below a PIE executable (85 TiB), and far below the mappings the kernel
places unasked, which take the highest free addresses below the stack (127
TiB): none reaches them while a finite limit holds. A slot something else holds
(`EEXIST`) stays claimed and the next is tried; a kernel that takes the address
only as a hint (before Linux 4.17), or a runtime that refuses it, ends growth
for the process, whose reservations then take their shares. A sanitizer's
runtime lays out the address space itself, so those builds, which inject
resource failures instead (`BUSTER_SANITIZER_RESOURCES`), take their shares.

A lane's arenas grow too, and its emission maps its writer's columns whole,
each with room for any of the unit's bodies, so each lane maps tens of
megabytes: a generated unit of 2,000 functions (500 KB) compiled in 700 MiB on
one lane, 800 on two and 1 GiB on four. Under a finite limit the C driver's
default lanes are therefore at most one, and one more for each 512 MiB the
limit leaves past what the process maps as it starts
(`check_driver_address_lanes`); `--lanes N` still takes N.

With both, the issue's program compiles and links from 448 MiB, of which the
executable's own image (its `.bss` the tests' and benchmarks' arrays) is 279
MiB, and maps 207 MiB at its peak under a 1 GiB limit; before, it needed 4 to
5 GiB. Below what it needs, each command fails with a fatal error that names what ran out,
followed by a note that names the limit (`RLIMIT_AS`, `ulimit -v`) and the
bytes it refused; an arena's failure to reserve (`arena_report_failure`) names
the limit itself. A stage's failure for memory is never reported at a token of
the source, though Tier 0's per-function limits still are at their function's
(#622). Below the image itself the kernel refuses the executable before it
runs. These are admission rules, not guarantees that an arbitrary workload or
number of threads will fit: a table committed whole as it is reserved
(`arena_reserve_tables`) maps its whole size at once, and those whose sizes the
share decides (`arena_capacity_shift`) keep that shape.

A compile's commands (the driver's, `check` and `parse`) read the limit once,
before they start any thread (`arena_limits_fix`, #652): they never change it,
and without a pool each reservation read it again, about 30 `getrlimit` calls
for an empty file's `-fsyntax-only`. A later `setrlimit` in such a process
changes no reservation's share. Every other process, the tests that lower
`RLIMIT_AS` in-process or in a forked child among them, still reads it at each
reservation, or once per pool.

**The returned `Arena.capacity` is authoritative**, and can be less than the
requested ceiling. Allocations exceeding it fail; no data is truncated and no
published pointer moves. Fixed-size tables whose producer has already published
an index range use `arena_reserve_exact`, which refuses rather than shortening
that range. Ordinary unbounded processes retain the existing maximum shapes
until the operating system refuses an allocation.

The preprocessor and file cache freeze a power-of-two capacity reduction at
initialization, applying it to both allocations and all their producers' bound
checks. Include-depth and macro-parameter language limits do not change. The
intern table freezes an id ceiling at initialization too; macro-id and bitset
consumers allocate that same range, including when the table later grows. A
cache's record ids retain their complete indexing range in each unit's
`record_data`, independently of the unit's own file capacity.

When a full preprocessor shape is refused, by commit accounting
(`arena_commit_refused`) or by the address space (compact reservations),
initialization releases it without pooling and retries the compact shape once;
the thread's later units start in the compact shape. A successful retry leaves
the caller's last recorded failure as it was. This preserves
the intern producer's existing id range; it never narrows a live table behind
another consumer. Consequently this is not a minimal-memory implementation of
the preprocessor: an intern table initialized before fallback can still require
its full fixed id-indexed arrays. The compact path is bounded admission, not a
new unlimited-growth representation. Its existing capacity diagnostics report
exhaustion rather than corrupting memory.

The deferred checker retains its contiguous per-lane layout, but reserves it
inaccessible and bounds each slice by the same admission policy. Each slice
tracks its own writable prefix. The complete original mapping is unmapped once
at teardown, rather than passing a parent with stale commitment metadata through
the arena pool.

## Reservations taken together (#2873)

A compile reserves about 33 arenas, and each reservation, commit, advice and
release was a system call of its own: a `hello.c` compile made 36 `mmap`, 51
`mprotect`, 10 `madvise` and 6 `munmap` calls for them, and #2873's census
gave a unit of musl's compiled by a process of its own 0.58 M kernel cycles
for these calls, of 3.86 M. A command (`arena_limits_fix`) with an unlimited
address space now makes about half of them (5, 35, 7 and 2 for `hello.c`):

- **One stretch for the reservations** (`arena_reservation_map`): the first
  reservation maps 16 TiB, inaccessible, and each one takes its mapping from
  it, carved from the middle: upwards for the mappings that take huge pages
  past their base pages, downwards for those mapped base pages throughout
  (`MAP_STACK`) and the tables'. What a reservation gets is what its own
  `mmap` gave it: inaccessible bytes, which its commits make writable and its
  release unmaps or its pool keeps. Carving from the middle keeps a process's
  arenas in one span, as its own mappings were, which the kernel placed one
  below the other: four stretches, one for each set of `mmap` flags and each
  carved from its start, put a small unit's arenas under seven of the
  kernel's third-level page tables where they had been under three, and every
  exit and unmap, which scan those, took 24,000 cycles more on the 9700X, a
  third of what the fewer calls saved.
- **Both halves are `MAP_NORESERVE`.** Where commit is charged this changes
  nothing: strict overcommit ignores the flag, and `RLIMIT_DATA` counts
  writable pages whatever their flags. Elsewhere it spares a commit the
  kernel's refusal of a single one larger than its memory, as #1521 spared
  the tables'.
- **One advice for the huge pages.** The upper half is advised
  `MADV_HUGEPAGE` whole as it is mapped, where each arena's first commit past
  its base pages advised its own. An arena's base pages stay base pages there
  by the layout above ("Page sizes").
- **Larger commits where none is charged** (`arena_commit`,
  `arena_limits.commit_unbounded`, read once with the limits): the first
  commit takes all of the arena's base pages, up to 16 MiB, and later ones
  four times what is committed, where a commit took 64 KB, then what its push
  needed, then doubled (six calls for an arena that used 800 KB of its 2.8 MiB
  of base pages). A core dump walks a written mapping whole, so what is
  committed stays a small multiple of what is used; that is also why a
  reservation is not simply mapped writable from the start, which would need
  no commit at all: 1.1 TiB of reservations, once written anywhere, would be
  walked page by page at every crash. Where commit is charged, or the limits
  aren't fixed, commits are as before (#1521's bound: within twice the use).
  And on a thread with a pool: the pool keeps what its arenas committed, so
  their commits are few (0.15 a unit of musl's as one command), and its
  releases discard each arena's pages, which frees the page tables of every
  whole 2 MB they cover (Linux 6.13). With larger commits each unit built
  them again: 37,000 kernel cycles a unit, 5.0% of that command's.
- **A process's first small releases leave their arenas to its exit**
  (`arena_release_keeps`): a release without a pool unmapped its arena, a
  call that splits the stretch's mapping twice and frees the arena's pages
  apart from the exit's. The first 32 releases of a process whose arena was
  taken from the stretch and pushed no more than 1 MiB leave it mapped
  instead, 32 MiB at the very most, which the exit frees with everything
  else. A larger arena's release gives its pages back at once, as before, and
  so does every release after those, and every release where commit is
  charged, which returns its charge. With one executable on the 9700X,
  leaving every such arena mapped took 2.25% of the kernel cycles off
  musl's units compiled a process each (9 rounds of 9) and nothing off
  `sqlite3.c`, whose releases are its large arenas' pages.
- **Where not:** a finite `RLIMIT_AS` (its reservations take shares or grow
  in slots, above), a thread switched to compact reservations, a sanitizer's
  build, which lays the address space out itself, a stretch the kernel
  refuses or a half that is full, and a pool that makes its arenas
  inaccessible again as it takes them (bounded commit charge: an
  inaccessible part that was once written would join its neighbours in the
  stretch, and a core dump walk all of them). Each then maps its own, as
  before.

On the 9700X, #2885's head against this, from fresh copies of each executable
after warm-up runs, in ABBA order, every compile on CPU 2 counted as a whole
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/arena-calls-2873-2026-11-16)).
Medians, and the paired difference's median:

| | kernel cycles | | user cycles | |
| --- | ---: | ---: | ---: | ---: |
| `-c sqlite3.c`, 21 rounds | 83.95 → 83.25 M | −0.6%, 14 of 21 | 593.3 → 595.1 M | +0.3%, 5 of 21 lower |
| musl's 1,336 units, a process each, 5 rounds | 5,429 → 5,185 M | −4.5%, 5 of 5 | 5,073 → 5,066 M | −0.1% |
| the same units as one command | 994.1 → 997.8 M | +0.8%, 0 of 5 | 2,801 → 2,787 M | −0.5%, 5 of 5 |
| an empty file's `-fsyntax-only`, 100 runs a count | 204.5 → 197.8 M | −3.4% | 58.6 → 58.4 M | −0.6% |
| an empty file's `-E -P` | 169.5 → 168.2 M | −0.6% | 46.3 → 46.5 M | +0.8% |
| `tiny.c`'s `-c` | 247.5 → 238.6 M | −4.8% | 81.2 → 80.6 M | −0.8% |
| `hello.c`'s `-c` | 372.6 → 362.7 M | −2.8% | 357.7 → 356.9 M | −0.4% |

The objects are the same bytes, and the peaks are too (`-c sqlite3.c` 241,592
KB against 241,656, an empty file's `-c` 13,864 against 13,780).
`sqlite3.c`'s instructions are the same; its user cycles read 0.3% more in 16
of those 21 rounds and 0.3% fewer in 13 of 21 by the compile's own counters:
the two builds' code is placed differently. Its calls are few beside its
pages: the gain is a small unit's, 183,000 kernel cycles of its 4.06 M.


## Ownership, reuse and tests

`mapping_bytes` records the actual owned mapping independently of logical
capacity; `committed` is an offset from its original mapping address. A zero
`mapping_bytes` denotes borrowed writable memory, including the measuring
arena. Such views do not change protections or unmap their owner's storage.

A pooled arena (`arena_pool`, which only the C driver's units lanes set) is
discarded with `MADV_DONTNEED`, and its committed prefix stays writable for the
next reservation that takes it (#1128): every `mprotect` takes the address
space's lock for writing, which the other lanes' reservations, commits and
page faults then wait for, while the discard takes it only for reading. The
discard covers the writable prefix of the mapping alone (#3070,
`arena_pool_writable`): there, and nowhere else, the arena or a copy of it
committed, and the prefix only grows while commit isn't charged. The arena's
own commit bounds it unless a copy committed further, which one
`PROCMAP_QUERY` of `/proc/self/maps` (Linux 6.11) from the commit on answers,
from the kernel's tree of mappings rather than its page tables; a kernel
without it discards the whole mapping. A discard of a whole mapping, up to
64 GB, made the kernel walk the page tables of each gigabyte of it that had
been touched a 2 MB entry at a time: `unmap_page_range` was a fifth of the
cycles of 1,336 empty units in one command on the 9700X, about 5,500 TSC
ticks a release, where 16 MB take 2,400 and the query 340. Where commit charge
is bounded, under strict overcommit (`vm.overcommit_memory` 2) or a finite
`RLIMIT_DATA`, release reprotects the prefix inaccessible first, returning its
charge, and discards the whole mapping.

At the end of a translation unit, the lane collects up to 16 of these writable
ranges in its pool. Fully committed reservations already bound every copy's
writes. Other reservations still need the writable-prefix query. The pool
excludes the inaccessible leading guard and submits at most 2 GiB minus a
page to a self `process_madvise(MADV_DONTNEED)` call. Larger individual
ranges use ordinary `madvise`. The pending mappings enter the reusable set
only after the reset completes. A short result repeats the first incomplete
range and all remaining ranges with ordinary advice. A failed reset unmaps
the original mapping. Reservations and the end of unit teardown flush the
batch before reuse or memory admission. Before opening its pidfd the lane
checks its seccomp mode in `/proc/thread-self/status`. A filtered lane, a lane
that cannot read its mode, or a kernel that declines the vector call uses
ordinary advice for the rest of the pool's lifetime.

Clearing a released arena's pages in place and keeping them, rather than
discarding them, was measured and rejected (#3070). Found by `PAGEMAP_SCAN`,
the pages that hold anything are exact for a private anonymous mapping, but
once kept they are present whether or not the next unit writes them, so each
release cleared every page any earlier unit had touched, not those the last
one wrote: musl's command took 9% more cycles on one lane and 15% more on four,
most of it `memset`. An arena of tables, touched a few pages in each of its
gigabytes, costs a scan more than its discard (124 against 89 thousand ticks
for ten gigabytes). The record is
[pool-discard-3070-2026-11-22](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/pool-discard-3070-2026-11-22). The pool reads both once, with the `RLIMIT_AS` share its
thread's reservations admit (`arena_pool_limits`), and again after
`arena_pool_release`. A reservation takes the pooled arena with the smallest
mapping that holds its capacity with the same base pages and page layout (huge
pages past `small`, or none; `Arena.reserved` is what the mapping was laid out
for), and gets the capacity it asked for, as from a fresh mapping. Reuse starts
with zero length and peak and zero-filled pages. A failed reprotection or
discard unmaps the arena instead.

An arena of tables (`arena_reserve_tables`, #1128) holds several fixed-size
tables that are reserved and released together in one mapping: a unit's
preprocessor tables, with its three stacks' token columns and its own file
cache (#652), the output's four token columns, and the parser's token, tree
and postorder columns. Each table starts on a page and is laid out as an
arena of its own of its size would be: base pages up to its `small` (with
`arena_reserve_small`'s minimum and the thread's floor) and, past them, huge
pages from a huge-page boundary. The next table starts at its end, or where its
own base pages end on a boundary; the first table with huge pages sets where in
a huge page the arena's base is, so that it needs no gap. So the mapping is no
larger than the tables' own arenas' (their bytes and a huge page each) for two
tables or more, which a finite `RLIMIT_AS` bounds: rounding each table's end to
a boundary, as the first version did, outgrew a 512 MB limit on a small unit's
replay for its expansion history (#1203's review). A mapping refused for its
size past 64 MB switches the thread to compact reservations, as an arena's does,
and a refused commit sets `arena_commit_refused`, so that the preprocessor
retries with smaller tables. The mapping is `MAP_NORESERVE` (#1521, above),
advised `MADV_NOHUGEPAGE` once, each table's huge pages `MADV_HUGEPAGE`, and one
`mprotect` commits it whole.
So a lane's first unit reserves the preprocessor's 27 tables of records, its
stacks' 12 columns and its file cache, all of them base pages (#652), with one
`mmap`, one `mprotect` and one advice call, where they took up to four calls
each, every one of which takes the address space's lock for writing; and each
unit discards them with one `MADV_DONTNEED`, one TLB flush sent to the other
lanes rather than one for each table. The pool matches it by
`Arena.layout`, a hash of its tables' sizes and base pages: only a reservation
of the same tables takes it, and no ordinary reservation does. The parser's
columns follow their unit's token count, so where the address space is
unbounded the parser rounds each to a power of two, which units of similar sizes
then share; under a finite `RLIMIT_AS` or compact reservations each keeps its
own size. A power of two of bytes, past 64 KB of base pages, ends 64 KB short of
a huge-page boundary, so a column's last huge page is base pages: rounding to the
base pages and a power of two past them instead took back 632 of `sqlite3.c`'s
faults, but no time measurable on the 9700X, and was not kept (#1203's review).
`test-lanes` checks the tables' zero, writable and separate bytes, their pages'
advice against an arena of their own's, the pool's reuse for the same tables
alone, not for another layout, the floor's or an ordinary reservation; for 4,096
random sets of tables a layout in order, aligned and no larger than their own
arenas; in a child under `RLIMIT_AS`, tables refused for their size, which
past 64 MB switch the thread to compact reservations; in a child, 2 TiB of
tables, past any host's RAM and swap, committed and writable at both ends,
`nr` in their `VmFlags`, where commit charge isn't bounded, or refused with
`arena_commit_refused` where it is, neither switching the thread; and, in a
child under an `RLIMIT_DATA` of 64 MB more than its data, 96 MB of tables and
an ordinary arena's push of 96 MB refused without switching it, a reservation
of 64 GiB after them keeping its capacity and its pushes within the limit, and
`arena_capacity_shift` giving the compact shape.

Tests that deliberately
poison unused logical capacity explicitly commit that test memory first; a raw
`base` pointer no longer authorizes touching an owned reservation.

`tests/arena/resources.c` checks inaccessible tails, growth and stable pointers,
zero-filled pool reuse (its prefix writable, and inaccessible again in a child
under a finite `RLIMIT_DATA`), the pool's choice of mapping by base pages,
layout and room, the smallest first and the latest released of equal ones,
borrowed/measuring arenas, overflow rollback, a real
`mprotect` refusal injected with a child-only seccomp filter, and 32 simultaneous
64 GiB requests under a 2 GiB address-space limit, each growing to 32 MiB past
its 16 MiB share with its base fixed, a push past the limit refused as a
reservation without changing the arena or its bytes, and room a release gives
back taken by the next growth (#1118). Another isolated child
refuses large inaccessible mappings with `EINVAL`, exercising the compact retry
without relying on Valgrind's current address layout.

With a compiler path and output directory it runs `-E`, `parse`,
`-fsyntax-only`, object compilation and executable linking, then executes the
result. It also compiles a unit of about 540,000 tokens (100,000 declarations
and a function of 30,000 statements) to an object under a 4 GiB `RLIMIT_DATA`,
or with `--strict` under strict overcommit's headroom (#1521): commit charge
below the preprocessor's full tables, which it must take in with their compact
shape while the unit's other arenas keep their capacities. Each command is
also refused by child-only seccomp rules for inaccessible reservations and
writable commits, with a fatal byte-count diagnostic and without usage text.
The large unit runs once more where the address space refuses the
preprocessor's tables' mapping, which switches the thread to compact
reservations, and under a 2 GiB `RLIMIT_DATA`: each must compile, or fail with
the note that its arenas held 64 MiB each, or with a commit's refusal (the
note, or a fatal `can't commit memory`). The loader is allowed to map its ELF
segments and make RELRO read-only; the test does not assume that a small fixed
address-space limit must always fail.

The baseline unsanitized hosted CI job runs those commands under 2 GiB,
separately under Callgrind, and without `RLIMIT_AS` under strict overcommit with
4 GiB of additional commit headroom. The sysctls are changed only on that
disposable VM and restored before the ordinary suite. Sanitizer shadow mappings
are not subjected to these artificial limits. CI artifacts retain diagnostics;
no throughput improvement is asserted by this change.

Complete IR verification and SSA analysis borrow only output already pushed
through the owner; temporary work also pushes through that owner. They never
write an uncommitted tail or commit half a large reservation just to split it.

## Warm arenas (#2850)

The kernel clears every page a process touches for the first time, and a
compile's memory is new to it each time: of sqlite3.c's 114 ms on the 9700X the
kernel's clearing is the first single cost. A file of a tmpfs keeps its pages
after the process that wrote them has gone, and the next process maps them as
they are. On the 9700X, 256 MB touched for the first time took 11.4 ms as fresh
huge pages, 9.5 ms in a file of `/dev/shm` (base pages), and 0.68 ms in a file
of a tmpfs mounted `huge=always` that a previous process had written.

A warm arena (`arena_reserve_warm`) is an arena whose memory is a part of such
a file, mapped shared. It is off unless the command names a directory:

```sh
sudo mount -t tmpfs -o huge=always,size=2G,mode=0700,uid=$(id -u) tmpfs /path/to/pool
BUSTER_ARENA_POOL=/path/to/pool ./build/compiler -c unit.c
```

- **The claim.** `arena_warm_begin` takes the first file of the directory,
  `buster-arena-N` from N = 0, that no other process holds: a lock that does
  not wait (`flock`), on up to 64 files. Compiles that run at once so take a
  file each, and one that runs alone finds the file the last one left. A file
  is taken only if it is a regular file of the user's own, closed to every
  other user, on a tmpfs that gives it huge pages, which its
  block size says (2 MB under `huge=always`): a disk's file system would write
  the pages back, another user's file would show them the compile's memory,
  and a file's base pages cost more to map than the process's own huge pages
  cost to clear (sqlite3.c's compile was a sixth slower in a file of a plain
  `/dev/shm` on a virtual machine). Where no file can be claimed, a warm
  reservation is an ordinary arena. The claim is the command's that made it
  (`arena_warm_begin` returns whether it did): once its warm arenas are
  released, `arena_warm_end` closes the file, so that a process that runs
  several commands claims for each by its own environment. A process ends its
  lock as it exits, or at `arena_warm_unlock`, which `lane_exit_helper_start`
  calls: the exit helper shares the address space, whose mapping of the file
  would hold the lock until the helper had torn it down, after the next
  compile had started. A process that a claimant forked has the descriptor
  and not the claim: its warm reservations are ordinary arenas, since the
  file's pages are its parent's arenas (a shared mapping is not copied on
  write).
- **Slots.** Each warm arena takes a slot of the file, 1 TB of offsets of its
  own (`BUSTER_ARENA_WARM_SLOT_BYTES`; the file is sparse and holds only the
  pages that were written), and the caller gives each of its arenas the same
  slot in every process, so that an arena finds the pages its own last use
  left: the reader's tokens where the reader wrote tokens. The mapping starts
  at a huge page's boundary, as its slot does in the file, which is what the
  kernel needs to map the file's huge pages as such. A slot holds one arena at
  a time; a second reservation of it is an ordinary arena.
- **Not zero.** What a warm arena holds past its length is what an earlier
  process wrote. `arena_untouched` is false of it, so the code that takes an
  untouched arena's bytes for zero clears for itself there (the reader's
  columns, `check_input_run`; the run's output, `CheckOptions.fresh_output`),
  and no other code may read a byte of a warm arena before writing it. That
  costs sqlite3.c 10.1 million instructions, about 1 ms, less than the pages
  save (below). The compiler's output depends on none of those bytes:
  `BUSTER_TEST_ARENA_FILL=1` writes 0xA5 over each warm arena's memory as it is
  committed, with or without a directory, and the object must be the same.
- **Commits.** A commit allocates its pages in the file first (`fallocate`,
  which finds the pages a previous process left and takes the others from the
  file system) and then makes them writable, in whole huge pages, growing by a
  quarter where an ordinary arena's commits quadruple: what it allocates stays
  in the file. A tmpfs without room refuses the allocation, where the first
  touch of an unallocated page would kill the process with `SIGBUS`; the
  arena's memory past what the file holds of it is then the process's own, as
  an ordinary arena's, for the rest of its use, and takes the pages an ordinary
  arena's would: on a busy host that gives medium pages (#2536), its commits
  are split as theirs are (`arena_medium_split`); the file's pages stay the
  mount's. The slot, not the arena, keeps
  how far the file is allocated and how far a fill has written, so that a
  commit through a copy of the arena counts.
- **Release and discards.** `arena_release` unmaps a warm arena and leaves its
  pages in the file; it is never put in a thread's pool. `arena_discard` does
  nothing to it, and `arena_clear` clears its bytes in place: `MADV_DONTNEED`
  on a shared mapping drops the page table's entries and leaves the file's
  pages as they were.
- **What it holds.** A file only grows, to the most its slots' arenas have
  committed, which is more than they wrote: sqlite3.c's command's arena and
  its output's commit 432 MB and write 130, since the reader pushes columns it
  fills in part, and with the scratch the file is 528 MB. An ordinary
  arena's committed pages cost nothing until they are written; a warm arena's
  are allocated, so that no later touch can fail, and the second compile into
  a file clears the ones the first left unwritten, once. The mount's `size=`
  bounds the pool, and removing the files frees it. The files hold the memory
  of the user's last compiles, readable by that user alone.

The C driver's command reserves its three arenas warm
(`check_driver_command`). On the 9700X, sqlite3.c's fresh `-c` on one lane,
seven rounds a hold, every round lower:

| the command's arenas | elapsed | against main | kernel cycles |
| --- | ---: | ---: | ---: |
| ordinary (main `939732da`) | 112.93 ms | | 74.9 M |
| its arena and its output's warm | 109.40 ms | -3.74 ms | 50.7 M |
| and its scratch | 105.76 ms | -7.34 ms | 32.7 M |

The arena and the output's hold what the reader and the expressions' run
write, 130 MB, and their stages' own clearing is 10.1 million instructions of
the compile. The scratch costs nothing in instructions: no code takes it for
zero past its first pushes, and the driver gives its pages back between the
stages (`check_driver_discard_scratch`, #628), which the next stage then
takes cleared again. Warm, the discards do nothing and the pages stay, so the
command's peak resident set is 28 MB more (282 MB against 254). The first
compile into an empty file takes 142 ms and the second 125; Lua's 34 files,
each a process, take 28% fewer kernel cycles on the pages sqlite3.c left.
`--time-stages` reports how many of the command's arenas are warm
(`warm-arenas`).

The tests' switches: `BUSTER_TEST_ARENA_FILL=1` fills the command's warm
arenas, with or without a directory, and `BUSTER_TEST_ARENA_BASE_PAGES=1`
takes a directory on a tmpfs of base pages, such as `/dev/shm`, which a test
on a host without a `huge=always` mount needs.

`tools/ci/correctness.tests` compiles the frozen sqlite3.c and c-testsuite's
programs plain and filled and compares status, diagnostics and object.
`test-lanes` checks the claim and its refusals, the slots, the commits and a
refused allocation, the clears and discards, another process's claim and the
fill, each case in a process of its own ([lanes guide](commands/lanes.md));
`test-checker-driver` compiles a unit with its arenas filled, in a pool's file
and after another compile's bytes, and compares the objects.

## Initial qualification

[Hosted qualification run 41196519751](https://github.com/buster14a/buster/actions/runs/41196519751)
built implementation `7be2d8432d12d46c223fa7bd575aa8019707a901` with official
Clang 23.1.4 for baseline x86-64. All five command modes and the linked executable
passed in each of the three environments above. All ten injected command failures
reported a fatal byte-count diagnostic without usage text. Allocator, mapping
layout, SSA, IR verification, IR metamorphic execution and IR reducer regressions
also passed. This focused qualification does not stand in for the full repository
correctness matrix or the approved-host performance measurements.
