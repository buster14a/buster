# c-testsuite

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/c_testsuite.c` is #145's harness: `test-c-testsuite
  [--subset FILE] [--jobs N] [--timeout SECONDS] [--compiler PATH]
  [--clang PATH] [--id-order N] [--tier1 [--tier1-sweeps]] [--cross-check] [--code-size]
  [--check-code-size] [--keep] DIR` compiles each of
  c-testsuite's single-exec programs by the direct path, by both paths, the
  scalar one with its identifiers' ids in another order (#153's `--id-order`),
  into the same bytes, and runs it against its expected output;
  `--cross-check` also links its `-c` object with `clang`, and compares the
  functions and objects it defines with `clang -O0 -c`'s (#129,
  `c_lowering_symbols.c`); with `--tier1`, clang's may also have local
  functions that inlining left without code (#2541 step 2), as many as the
  compile's `--tier1-report` counts `dead` at most. `--tier1-sweeps` (#4410)
  compiles with `--tier1-sweeps=back` in `--verify`'s place and fails where the
  sweeps took no function or failed on one ([tier1-sweeps](tier1-sweeps.md)).
  `--code-size` requires `--tier1`, implies
  `--cross-check`, and compares the corpus's sum of all emitted Tier 1 function
  bytes with the matching Clang `-O0` functions' sum. `--check-code-size`
  enables that measurement and requires the first sum not to exceed the
  second. A Tier 1 body without a Clang counterpart stays in the first sum
  and contributes no reference bytes, making the bound stricter. After a
  passing cross-check it compiles the test once more, with `-c`,
  `--tier1-no-inline` and the explicit `--tier1-function-sizes` report (#2646):
  the bound compares each function with Clang's same function, as
  `measure-tier1-programs` measures SQLite and Lua, which the cross-check's
  object, whose callers hold their inlined callees' bodies, can't give (it
  measured 62,350 bytes against 45,748 at `d876a5e0`, 48,365 against 47,293
  without inlining). That object must link with `clang` and run as the
  cross-check's does; its report is read against it and the symbol
  comparison's Clang object. The cross-check's own object keeps the driver's
  inlining. Unpaired counts and bytes show the portion
  already included in the Tier 1 total; fallback and whole executable-section
  bytes are separate. Both modes reject empty comparisons, missing or invalid
  evidence, and inconsistent matched/unmatched counts. `--code-size` reports
  the bound's `gate=pass|fail` with `enforced=0`, so an otherwise valid size
  excess does not fail the command. `--check-code-size` records `enforced=1`
  and makes that excess fail. The independent symbol cross-check still applies.
  `--self-test` checks the harness with a stand-in
  compiler, in seven scenarios that run at once, each in a process of its own
  (each changes the directory and environment, and its results' shared mapping
  is its own), including a working object whose requested size report is
  absent, which fails even in report-only mode; the stand-in fails any compile
  that asks for the report without `--tier1-no-inline`, or for that without the
  report. It also checks the size reader,
  the enforced and report-only aggregate thresholds, conservative unpaired-body
  accounting, invalid and empty evidence, disabled measurement, and the
  command's invalid size-option combinations.
  `tests/c-testsuite/subset.txt` declares the programs of c-testsuite's commit
  `5c72756` that must pass, all 220 of them; the 9700X job fetches that commit
  and runs both, and the subset again with `--tier1`, which compiles them by the
  driver's `--tier1` and runs both paths' programs. Hosted and native
  correctness use `--check-code-size` on that Tier 1 run (#2646), as
  `measure-tier1-programs --check-code-size` enforces the bound on SQLite and
  on #1116's 34-file Lua corpus.
  [The c-testsuite guide](../../docs/c-testsuite.md) has the details.

## SQLite's tests (#146)

`src/buster/compiler/sqlite_test.c` builds SQLite's programs from the frozen
corpus's SQLite 3.53.2 (`$BUSTER_CORPUS/sqlite`) and runs SQLite's own tests
by them. `tools/ci/fetch-sqlite.sh DIR` fetches the
SQLite tree at 3.53.2's commit (`ccc132c`), whose amalgamation and shell are
the corpus's, as the c-testsuite fetch does; CI puts it in `build/sqlite`.
The owner chose all of SQLite's tests as #146's criterion: speedtest1
(`measure-tier1-programs`), the shell's own checks (below) and the Tcl suite
through `testfixture` (below).

- `test-sqlite --clang PATH --sqlite DIR --tests DIR --scripts DIR
  [--directory DIR] [--keep]` builds the `sqlite3` shell (`shell.c` and
  `sqlite3.c`, with configure's shell options and math functions) by clang -O0,
  Tier 0 (`--no-tape`), `--tier1` and the tape path. The tape path's build is
  the one command the others are, with `--tape` (#3817: a command that links
  compiles its units by that path and links their objects from memory). It
  must be that path's: `BUSTER_TEST_TAPE_BAILS` must not list `sqlite3.c` or
  `shell.c`, nor a link of the path's objects that failed (a unit that path
  leaves is the full pipeline's, which Tier 0's build already is; `shell.c`
  was left until the path kept clang's quiet same-width bit patterns,
  `zCtrlPik[0] = 0xe2`, and again, for `-Wconstant-conversion`, until #4252
  held const reads' folds to clang's). Each unit is then compiled alone
  by `-c --tape` and by `-c --tape-pipe` (#3743, the front on a thread of its
  own), which must write the same bytes; its line says so and whether it
  piped (`--tape-pipe's sqlite3.c: --tape's object, piped (49 windows)`), and
  an object that differs fails the tape path's build. The inventory's negative
  case gives a stand-in `sqlite3.c` a variable under `#ifdef
  BUSTER_PIPE_FAULT`, which `BUSTER_TEST_PIPE_FAULT` defines in the piped
  compiles alone. Each
  build runs SQLite's CLI tests (the nine `.sql`
  files `test/shellB.test` runs, in `--tests`, each as `sqlite3 :memory:
  ".read FILE"`), which must end "N tests run with 0 errors", and the scripts
  in `--scripts` (`tests/sqlite`: the SQL engine, the bundled extensions, the
  output modes and dot-commands, on-disk databases with `.selftest`), each in
  an empty directory, with 120 s (a build 600 s). Every script must be a
  readable regular file, checked before any build; each run reads a copy of
  it that ends with a `.print` of a sentinel line. Every run's output and exit
  status must be clang's shell's, byte for byte, and clang's shell must have
  read the script to its end (status 0 or 1, and the sentinel's line). The hosted rows and native correctness run it
  (`correctness.tests`); it takes a few seconds.
- `test-sqlite-testfixture --clang PATH --tree DIR --tcl DIR
  [--amalgamation FILE] [--subset FILE] [--jobs N] [--timeout SECONDS]
  [--directory DIR] [--keep]` (`sqlite_testfixture.c`) builds `testfixture`
  (Tcl, `tclsqlite.c`, SQLite's test sources and the amalgamation) four
  times by SQLite's own `configure --with-tcl=DIR` and `make testfixture`,
  each in a directory of its own: by clang -O0, Tier 0, `--tier1` and the
  tape path. The Makefile compiles and links `testfixture` in one command, so
  the tape path's `CC` is a script the harness writes (`tape-cc`): a command
  that links has each `.c` file compiled by `-c --tape` first and then runs
  with the objects in the files' places. That build's line says how many of
  the units' objects the tape path wrote, and `sqlite3.c`'s must be one
  (SQLite's test sources may be the full pipeline's where the path leaves
  them; it writes 85 of the 86 today, all but `tclsqlite-ex.c`). `tape-cc`
  compiles each object the tape path wrote again by `-c --tape-pipe`, and a
  second line says for how many the piped object is the same and whether the
  compiles piped (`the same as --tape's for 85 of the tape path's 85 units,
  piped (289 windows)`); one that differs fails that build, before any run.
  The inventory's row first runs the command on a stand-in tree that needs
  no Tcl (`tests/sqlite/testfixture-stand-in`, whose `configure` writes a
  Makefile that compiles and links as SQLite's does): the tape path's `CC`
  must split the command and count both units as that path's, and with a
  `sqlite3.c` the path leaves (a case range of more than 64 values) the command must fail at that
  build, before any run; so must a third tree's, whose `sqlite3.c` gains a
  variable in the piped compiles alone (`BUSTER_TEST_PIPE_FAULT`).
  `--tree` is `fetch-sqlite.sh`'s tree and `--tcl` the directory of Tcl 8.6's
  `tclConfig.sh` (`tools/ci/tcl-config.sh` finds it). The Makefile's
  `CFLAGS.core=` drops `-fPIC`, which the driver refused until #2101:
  `make testfixture` is one link of the sources (`main.mk`'s
  `T.link.tcl`), which takes `-fPIC` since, and `-c -fPIC` makes
  shared-library code since #2101's full policy, but the override stays until
  a run with Tcl builds testfixture without it. Its `-rpath DIR` is accepted
  since #1854. With `--amalgamation`, each build's
  generated `sqlite3.c` must be that file (the frozen corpus's is). Each
  build then runs `testfixture test/testrunner.tcl --jobs N full` in an empty
  directory: SQLite's `full` permutation is every Tcl script of `test/` and
  `ext/` (1,451 of them; only the 13 `test/*.test` that run other scripts,
  such as `all.test`, `veryquick.test` and `permutations.test`, are left
  out), or with `--subset` the scripts its file names. clang's testfixture
  reads each run's `testrunner.db`; clang's run must have run every script
  once (at least one: a run of no script fails) and passed them all, and each
  of the others' scripts must have clang's
  state, error count and test count (`crash.test`'s count is random and
  isn't compared). Run it as a user other than root: as root, eleven of
  SQLite's scripts that test read-only files and directories fail for every
  build.
  - **Every row (pull requests and main pushes too):** `correctness.tests`
    runs it with `tests/sqlite/testfixture-subset.txt`, the 1,215 scripts
    that took under 100 ms each in Tier 0's full run, about a minute in all.
    The fixture uses a private directory under `/tmp` because SQLite's
    `dbstatus.test` checks pager allocation sizes that depend on the absolute
    database path. Native campaign checkouts include the request digest in
    their path.
  - **Nightly and dispatched runs:** `hosted-correctness.yml`'s `sqlite-full`
    job runs the whole permutation by a compiler it builds for its own drawn
    AVX-512 runner (`drawn.yml`'s `sqlite-full` row, #2924), beside the native
    plain row, about 9 minutes a build on a 4-CPU runner. Main's pushes skip it (#2334):
    it took 27 to 41 runner-minutes of each push run.
  - **Tcl's pin:** the distribution's package. Hosted: Ubuntu 26.04's
    `tcl8.6-dev` 8.6.17+dfsg-1build1 (`setup-hosted.sh` installs it;
    `tcl-config.sh` fails a hosted run on another version, to be pinned
    again). The 9700X: Arch's `tcl` 8.6.16-1 (`/usr/lib64/tclConfig.sh`),
    installed by the owner on 2026-11-11, so native correctness runs the
    subset too. Elsewhere `tcl-config.sh` prints the version it found, and a
    host without the package skips the heading.
  - **Results (2026-11-11, main `d43c37e` with #2100, a 4-CPU cloud
    container, as a non-root user):** the full permutation, 1,451 scripts and
    1,031,345 tests, passed by all three builds, every script with clang's
    state, errors and count; the per-PR subset took 47 s. SQLite's own `SQLITE_DEBUG` isn't
    in testfixture's flags, so #1360's slow `-c` doesn't apply.

## The RAD Debugger's programs (#3880)

`src/buster/compiler/raddebugger_test.c` builds the RAD Debugger's Linux
programs by clang and by this compiler and compares what they do, as
`test-sqlite` does SQLite's shell. `tools/ci/fetch-raddebugger.sh DIR` fetches
[EpicGamesExt/raddebugger `5b0d5f6`](https://github.com/EpicGamesExt/raddebugger/tree/5b0d5f67a46af5fffa52322e95a116dabf393103),
the commit [the tape path's RAD work](../tape-path.md#the-rad-debugger-3743)
was checked against (its generated sources are checked in), as
`fetch-sqlite.sh` fetches SQLite's: the 9700X's mirror cache and the hosted
offline bundle alike. CI puts it in `build/raddebugger`.

- `test-raddebugger --clang PATH --tree DIR [--builds tier0,tier1,tape]
  [--directory DIR] [--keep]` compiles the five unity units, `metagen_main.c`,
  `raddbg_server_main.c`, `radbin_main.c`, `lnk.c` and `raddbg_main.c`, each
  to an object with `build.sh`'s debug options (`-O0 -g`, its definitions and
  search directories, and for `raddbg` its icon and `pkg-config --cflags
  freetype2`) but its `-W` options, which `-w` replaces in every build: the
  tape path takes no other `-W` option, and no output depends on a warning.
  Each build compiles its five units at once. clang links each program as
  `build.sh` does: with BLAKE3's assembly, which clang assembles once for
  every build, `-latomic`, `-lpthread -lm -lrt -ldl`, and for `raddbg`
  `pkg-config --libs x11 xext xfixes xrandr gl egl freetype2`.
- clang `-O0` builds the reference. `--builds` names the others: `tier0`
  (`-c --no-tape`), `tier1` (`-c --no-tape --tier1`) and `tape` (`-c
  --tape`, the default since #4262 with `-g` too), `tape` by default. On 2026-12-01 the full pipeline compiled none of
  the units (AVX-512 intrinsics at AVX-512F without AVX512VL; GNU's 16-byte
  compare-exchange in `lnk.c`; `offsetof` with a runtime index in
  `linux_demon.c`). #3880's fixes make Tier 0 and `--tier1` compile all five,
  and their builds agree with clang's in every run. CI requests all three
  explicitly with `--builds tier0,tier1,tape`.
- The tape path's build must be that path's: each unit's object's `.comment`
  must say "buster tape". A unit the path leaves is another path's, and its
  line says why: `--tape's lnk.c: the tape path left it (FAILED: REASON; the
  compile exited N)`, the reason `BUSTER_TEST_TAPE_BAILS` gives.
- Each unit is compiled by `-c --tape-pipe` too (#3743), beside its `--tape`
  compile, and the tape path's object must be the same bytes: `--tape-pipe's
  lnk.c: --tape's object, piped (65 windows)`. `lnk.c` embeds `__TIME__`
  (`lnk_config.c`) and every unit `__DATE__`, and the path's string merging
  keeps one copy of another string or two depending on them, so two compiles
  a second apart differ by more than the stamps: where the objects differ and
  so do the clocks they read, both are compiled again at once, up to three
  times, and the line says how many (`compiled again 1 time: the clocks
  __TIME__ and __DATE__ read differed`). Objects of one clock that differ fail
  the build. The piped compiles add about 2.5 s of CPU to the build, beside the
  `--tape` ones.
- Each build then runs eight commands, every one in the same directory
  (`DIR/run`, with `HOME` there too: `metagen` and `radlink` print the
  directory they work in), on a copy of its inputs:
  - `metagen` over a copy of the tree's sources without their generated files,
    from its `build` directory, where `build.sh` runs it (it finds the sources
    from its own path, so each build's `metagen` is copied there, and removed
    after the run): its 50 generated files;
  - `radbin --rdi` of clang's `radbin`, `raddbg_server` and `raddbg` (DWARF
    to RAD's debug information), and `radbin --breakpad` of `raddbg_server`;
  - `raddbg --bin --rdi` of `raddbg_server`, the debugger's own copy of the
    converters (no window, no display);
  - `radlink /BREPRO` of a Windows program of seven objects, and `radbin
    --rdi` of clang's run's PDB.
- Each build's run must exit as clang's build's run did and leave the same
  output and files, byte for byte (`diff -r`). clang's run must have exited 0
  and written the run's own outputs, so that two failures can't agree. A
  compile and a link have 600 s, a run 120 s. `DIR` is a new directory under
  `--directory` (`$TMPDIR`, or `/tmp`), kept on a failure or with `--keep`.
- **Every run that writes an RDI is pinned to one worker** (`radbin` and
  `raddbg --bin` get `--thread_count:1`, `radlink` `/RAD_WORKERS:1`; the PDB
  conversion too). At their defaults the worker count is the processor count
  (`get_nprocs()`) and the RDI's lane-numbered records differ with it — the
  same clang `radbin` writes three different RDIs at 4, 16 and 96 faked
  processors, one file at one thread, as does `raddbg --bin` (`--breakpad`'s
  bytes never move) — and with the lanes' finish order where they truly run
  in parallel. That is #4468's hosted 96-core failure, where every RDI run of
  the tape build differed while Tier 0's and `--tier1`'s agreed: no build
  decides it. One thread numbers the records in sequence, so the comparison
  still catches a build whose program converts differently.
- **`radlink` is not reproducible run to run** under load, whoever built it:
  its threads print their "File ... written" lines in the order they finish,
  and its PDB numbers two modules' streams in that order too. The merge queue's
  ASan row found the PDB's (#3885's first candidate); a 4-CPU container with
  four busy loops changed the lines' order in about half of 20 links, with
  `/RAD_WORKERS:1` too. So its lines are compared sorted, and its PDB as
  clang's build's `radbin --rdi` of it, made in the run's directory after each
  build's link (`diff -r` skips the PDB itself). Its PE and RDI are still
  compared byte for byte. Planted faults: a changed line, a changed PE, a
  truncated PDB and PDB bytes that the conversion reads all fail the run; PDB
  bytes it doesn't read (the free-page map, some pages past its streams'
  records) don't.
- **The Windows program** is original to the harness (`rad_test_windows`):
  five files of a record type, a table of strings and 48 functions each, an
  entry that calls them, and `memset` and `_fltused` for what clang's code asks
  of a C runtime the link doesn't have. clang compiles them for
  `x86_64-pc-windows-msvc`, `-O0` with CodeView, at test time; nothing of it
  runs. The [manual check's](../tape-path.md#the-rad-debugger-3743) program
  was a Python script's of the same shape.
- **System packages:** `raddbg` needs X11's, Xext's, Xfixes', Xrandr's, GL's,
  EGL's and FreeType's development packages and `pkg-config`, the list
  `build.sh` names. Hosted, they are in `hosted-offline.sh`'s list, and
  `tools/ci/raddebugger-packages.sh` requires each at its pinned Ubuntu 26.04
  version (`pkg-config` 2.5.1-4, `libfreetype-dev`
  2.14.2+dfsg-1ubuntu0.2, `libx11-dev` 2:1.8.13-1ubuntu0.1, `libxext-dev`
  2:1.3.4-1build3, `libxfixes-dev` 1:6.0.0-2build2, `libxrandr-dev`
  2:1.5.4-1build1, `libgl-dev` and `libegl-dev` 1.7.0-3): another version
  fails the row, to be pinned again. Elsewhere it prints what it found, and a
  host without them skips the heading. The 9700X: Arch's `libx11 libxext
  libxfixes libxrandr libglvnd freetype2`, which the owner installs.
- Every correctness row first runs the tape build on a stand-in tree whose
  `lnk.c` the tape path leaves (a case range of more than 64 values, which clang and the path's
  fallback compile): it must fail at the tape path's build, on that unit's own
  line, with clang's build built and no run started. A second stand-in's
  `lnk.c` gains a variable in the piped compiles alone
  (`BUSTER_TEST_PIPE_FAULT=BUSTER_PIPE_FAULT`): its five units are the tape
  path's, four piped objects are `--tape`'s, `lnk.c`'s isn't, and the build
  fails there (0.5 s). The real tree must build
  all five units at each tier, write five objects with the tape marker, and
  match clang's on all eight runs in each mode.
  [The record](https://github.com/buster14a/buster-performance/tree/853e1edf849e72bf8b8d1dd241aaeccfff500259/docs/measurements/raddebugger-ci-3880-2026-12-01)
  has the runs, the stand-in's and the planted faults' logs, and `radlink`'s race.

```sh
bash tools/ci/fetch-raddebugger.sh build/raddebugger
bash tools/ci/raddebugger-packages.sh
BUSTER_CLANG_RESOURCE_DIR="$(clang -print-resource-dir)" \
  ./build/compiler test-raddebugger --clang clang --builds tier0,tier1,tape --tree build/raddebugger --directory build
```
