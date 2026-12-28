# How fast could it be? From the cloud machine alone

Nothing here needs the 9700X. Times: whole cold processes on one CPU of the VM, all variants of a corpus interleaved in one run, medians of paired ratios with 95% intervals
(`research/wavefront-0c/tools/xcold.c`). Instructions: exact, under Pin. Mispredicts: a modelled TAGE predictor at 26 cycles each, in modelled cycles. `main` is pinned `main`, the
prototype `0d3fa5eb9`. The terms are those of `research/wavefront-0c/results/9700x/ceilings.md`.

## Batches, in time

| batch, files that the oracle covers | `main` | unused headers free | each header read once | first bound | prototype |
|---|---:|---:|---:|---:|---:|
| musl, 1,275 | 59.78 ms | 0.517 [0.5121, 0.5198] = 1.93x | 0.084 | 0.601 = **1.66x** | 0.692 [0.6861, 0.6941] = 1.45x |
| Lua, 29 | 14.73 ms | 0.533 [0.5295, 0.5352] = 1.87x | 0.191 | 0.724 = **1.38x** | 0.852 [0.8450, 0.8569] = 1.17x |
| c-testsuite, 220 | 4.93 ms | 0.599 [0.5941, 0.6023] = 1.67x | 0.246 | 0.845 = **1.18x** | 1.001 [0.9973, 1.0033] = 1.00x |

## Batches, in exact instructions

| batch, all files | `main`, M | prototype | of it, header bookkeeping | second bound: bookkeeping free | and no header ever read (not legal) |
|---|---:|---:|---:|---:|---:|
| musl | 284.9 | 173.8 (1.64x) | 34.0 | 139.8 (**2.04x**) | 122.7 (2.32x) |
| Lua | 86.9 | 69.6 (1.25x) | 12.6 | 57.0 (**1.52x**) | 47.7 (1.82x) |
| c-testsuite | 22.2 | 21.7 (1.02x) | 2.9 | 18.7 (**1.18x**) | 13.4 (1.66x) |

**In time no batch reaches 2x, not even with every unused header free** (1.67 to 1.93x). In instructions alone musl could just pass it, at 2.04x, if all bookkeeping were free. Time
doesn't follow, because the instructions that vanish are cheaper than the rest and the kernel's part stays. The 9700X's cycles put the same bound at 1.71x.

## Single files: the speedup if a class of work cost nothing at all

| file | lowering all function bodies (with the encoding of their code) | lexing, interning, directives and expansion together | every mispredict (modelled) | unused headers (oracle, time) |
|---|---:|---:|---:|---:|
| `sqlite3.c` | 1.90x (2.11x) | 1.57x | 1.65x | 0.894 = 1.12x |
| `shell.c` | 1.84x (2.00x) | 1.62x | 1.54x | 0.711 = 1.41x |
| `radbin_main.c` | 1.45x (1.51x) | 1.92x | 1.34x | 0.722 = 1.39x |
| `lnk.c` | 1.63x (1.73x) | 1.71x | 1.38x | 0.768 = 1.30x |
| `raddbg_main.c` | 1.58x (1.66x) | 1.59x | 1.27x | not made |

The first two columns are in exact instructions, the third in modelled cycles, the last in time.
