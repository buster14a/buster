# How fast could it be? Measured on the Ryzen 7 9700X, 28 December 2026

Whole cold processes on CPU 2 by `perf stat`, user and kernel cycles together, 36 runs a cell for the batches and 24 for the single files, each in one hold of the shared lock, no
pass multiplexed. `main` is pinned `main` (`1c4e6c05d`), the prototype `30687f2b3`. Inputs in memory. Scripts: `research/wavefront-0c/tools/ceiling.sh` and `single.sh`.

- **Unused headers free**: `main` on the oracle's files, whose headers hold only what the file uses. Not a legal design: it never reads the headers.
- **Each header read once**: `main` on one file that includes each header of the batch, less an empty file. Diagnostics require it of any design.
- **First bound**: the sum of both. A design can do a little better, since the oracle reads the declarations that a file needs as text in every file.
- **Second bound**, for that reason: the prototype less every cycle in the functions that manage headers (walks, look-ups, recordings, include lines, the batch's
  macro caches), by a cycle profile of the same day. It never reads a declaration twice.

## Batches

| batch, files that the oracle covers | `main`, M cycles | unused headers free | each header read once | first bound | prototype |
|---|---:|---:|---:|---:|---:|
| musl, 1,275 | 127.77 | 68.32 (1.87x) | 10.06 | 78.39 (**1.63x**) | 90.32 (1.41x) |
| Lua, 29 | 32.67 | 17.69 (1.85x) | 6.01 | 23.70 (**1.38x**) | 28.04 (1.17x) |
| c-testsuite, 220 | 13.65 | 8.11 (1.68x) | 3.19 | 11.30 (**1.21x**) | 13.58 (1.00x) |

| batch, all files | `main`, M cycles | prototype | of it, header bookkeeping | second bound: bookkeeping free | and no header ever read (not legal) |
|---|---:|---:|---:|---:|---:|
| musl | 137.98 | 98.40 (1.40x) | 17.88 | 80.52 (**1.71x**) | 70.46 (1.96x) |
| Lua | 41.31 | 35.62 (1.16x) | 6.76 | 28.85 (**1.43x**) | 22.84 (1.81x) |
| c-testsuite | 13.91 | 13.58 (1.02x) | 1.57 | 12.01 (**1.16x**) | 8.82 (1.58x) |

**No batch reaches 2x by either bound, not even if no header were ever read.** The prototype has 69 to 76% of the legal gain on musl, about half on Lua, and little on c-testsuite,
where 220 small files share 84 headers and most of the header work is the first reading.

| batch, all files | `main`: user, kernel | prototype: user, kernel | the files' I/O alone |
|---|---:|---:|---:|
| musl | 112.74, 25.23 | 79.07, 19.34 | 11.70 |
| Lua | 37.63, 3.68 | 32.16, 3.46 | 0.87 |
| c-testsuite | 9.87, 4.04 | 9.77, 3.82 | 1.18 |

## Single files, pinned `main`

Counters by stage from `buster-wf --perf-stages 5` (warm passes in one process).

| file | tokens | M cycles | bodies | lex | intern, preprocess | file scope | rest | mispredicts | slots without an instruction |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `sqlite3.c` | 669727 | 45.1 | 49% | 19% | 20% | 5% | 7% | 626 K | 47% |
| `shell.c` | 162501 | 15.5 | 42% | 28% | 18% | 5% | 7% | 200 K | 48% |
| `radbin_main.c` | 611438 | 46.1 | 30% | 22% | 35% | 8% | 4% | 470 K | 41% |
| `lnk.c` | 763718 | 59.0 | 41% | 18% | 29% | 7% | 5% | 648 K | 45% |
| `raddbg_main.c` | 2932329 | 157.7 | 38% | 16% | 28% | 11% | 7% | 1277 K | 34% |

The speedup if a class of work cost nothing at all. A mispredict is priced at 25.6 to 35 cycles, the range of the records.

| file | all function bodies | lexing, interning and preprocessing together | every mispredict | unused headers (oracle, cold) |
|---|---:|---:|---:|---:|
| `sqlite3.c` | 1.97x | 1.65x | 1.55 to 1.94x | 50.15 to 43.55 M, 1.15x |
| `shell.c` | 1.71x | 1.86x | 1.50 to 1.83x | 18.85 to 12.96 M, 1.45x |
| `radbin_main.c` | 1.44x | 2.33x | 1.35 to 1.55x | 54.73 to 38.78 M, 1.41x |
| `lnk.c` | 1.70x | 1.88x | 1.39 to 1.63x | 70.43 to 54.11 M, 1.30x |
| `raddbg_main.c` | 1.62x | 1.79x | 1.26 to 1.40x | not made |
