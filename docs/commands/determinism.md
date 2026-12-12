# determinism

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Deterministic output tests

`./build/compiler test-diagnostics` checks the buffered diagnostic merge:
the sort against its definition (every record once, ordered by source and
sequence, equal keys in input order) at every count through 319, around the
count sort's cutoff of 512 and past 4,096, guard-page tails, complete 64-bit keys, grouped notes, the earliest
fatal cutoff, and bounded allocation failures. Jobs run in forward and reverse order with delayed
completion at 1, 2, 3 and 8 lanes; the bytes must agree.

`test-preprocessor` (without files), `test-object-writer`, `test-executable`,
`test-dynamic`, `test-static`, `test-files`, `test-check-lanes`,
`test-checker-deferred` and `test-c-testsuite` also check output after changing
opaque identifier assignments. Each accepts `--id-order N` (default 153). The
object test covers both section modes at every lane count; the preprocessor
compares both `-E` text modes and diagnostics through both kernels and both job
orders; the per-file jobs' test primes the shared table before the walk fills
the cache, and compares every translation unit's `-E` text, diagnostics and
locations and every cached file's tokens at every lane count. The C compile's
tests use the driver's `--id-order N` (`check_driver_id_order`, which primes
the unit's table with its own names in another order): `test-check-lanes`
compares objects, executables and diagnostics at 1 and 8 lanes with one lane's
of the plain compile, `test-checker-deferred` the deferred reader with source
order's, and `test-c-testsuite` each scalar build with its vector one;
`test-checker-corpus --id-order N` checks a corpus so. The 9700X workflow runs
these checks as part of the stage commands.

Multi-file commands also accept `--id-order N`. `test-check-units` compares
changed-ID objects, executables and debug information with their original
references, and checks at 1/2/3/8 lanes that a fatal unit suppresses no later
unit's diagnostics, including notes and earlier jobs (#4744). It also compares
the sequential
multi-input `-E` driver's text and diagnostics with each input's standalone
bytes, through both kernels and marker modes. `tests/driver/multicore.c`, in
the same correctness inventory, perturbs IDs for single- and multi-file
mixed-tier compilations at every available lane count through eight and
requires actual team receipts.

`./build/compiler benchmark-diagnostics [--after-scalar MS]` times
`diagnostic_sort` in 21 samples, in ns/key and invariant-TSC ticks/key, and
checks each sample's result against the sort's definition. Run it with and
without `--after-scalar 100`, across several processes pinned to CPU 2 under
the host's lock. [The determinism guide](../../docs/determinism.md) specifies
the caller's source-order and lifetime contracts and the integrated source
driver checks for #151 and #152.
