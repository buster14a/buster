# Code layout for `buster-cc` from counts in a text file

What it is, how it is made again and how it ages: `docs/commands/wavefront-timing.md`, "Code layout". Here is how it was found. All times are
wall times in a cloud container (Intel, 64 KiB L1I), ten fresh copies of each build, some 300 rounds, against the build without it.

- `edges.sh`, `samples.py`: counts by Pin, and a profile from them (the first experiments). `variant.sh`, `use.sh`: builds. `eval.sh`: exact and
  modelled counts, with a branch table that starts at not taken, as Zen 5 does; the lead's starts at taken, which charges a good layout for
  the branches that a short process sees once. `time.sh`: times. `survive.py`: how much of an old profile still finds its lines.

## Results (speedup over B, geometric mean; two runs of ten or eleven rows)

| build | time | what differs from B |
| --- | --- | --- |
| BOLT 23, exact edge counts | 1.015, 1.012 | block and function order, cold blocks split off |
| **this branch** | **1.020, 1.019** | block order alone; with `-g0` it is B's file, byte for byte |
| without `-mllvm -disable-ra-fsprofile-loader` | 1.025, 1.024 | register allocation too |
| this branch without the hand-placed sections | 1.023, 1.019 | |

Trained on c-testsuite, musl, Lua, shell.c and sqlite3.c; raddbg, radbin and lnk are held out.

Rejected: `-fprofile-sample-use` before inlining (1.006 to 1.008, and more with its inlining, but other code); `-fprofile-instr-use` and
`-fbasic-block-sections=list` (need llvm-profdata, or block numbers that any edit changes; not built); `-fsplit-machine-functions` (needs the
profile before inlining, and small processes got up to 4% slower); a function order by lld (0.1 to 0.2%); no
`-fdebug-info-for-profiling` (12% fewer taken branches instead of 31%); all places of a block instead of one (twice the file, no gain).
