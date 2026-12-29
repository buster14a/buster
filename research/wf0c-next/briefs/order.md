# The order of the functions, found by simulation

`src/buster/tools/dev/layout.c` writes `src/buster/app/cc.order`: first the functions that most small processes use, then the rest, hottest first. It doesn't look at which functions evict each other from the 32 KiB L1I, whose
misses are 15 to 19% of the user cycles of the large units. With the same rule the misses of a new layout vary by 3 to 9%, and each merge draws a new one.

**What a prototype showed.** `research/wf0c-next/tools/pin/place.c` takes traces of the code that ran (`itrace.cpp`, a Pin tool: address and size of each block, in order), models the L1I for any order of the functions (64 sets, 8 ways, least recently
used) and moves functions about while the misses fall. After 7 minutes on four cores, trained on sqlite3.c, shell.c, Lua and the c-testsuite: 19% fewer misses than the present order on those, 16 to 18% fewer on radbin, lnk and raddbg, which it had not
seen. On the 9700X (`h30`): radbin 1.015, ctest220 1.014, lnk 1.013, sqlite3 1.012, shell 1.011, lua33 1.007, raddbg 1.005, musl one process a file 0.995. The last is one more page fault a process: the prototype only kept functions within 64 KiB of
their old place.

**Your job.** Build this into `layout.c`, as short as it can be, in the style of that file, without Pin:

1. After the counts are written, compile with them again and find where each block lies in its function (labels, or `-fbasic-block-address-map`).
2. Take the sequence of blocks of the training runs from a driver whose blocks write their number into a buffer, in the way the counters are added now. A trace of SQLite has 11 million blocks. Keep out what hits in any order: a piece whose lines are all
   among the last seven lines that ran (`place.c` does it).
3. The objective is in cycles, relative to each training row's own time: 10.5 for a miss, and for the small processes what each 64 KiB window of the image that they touch costs (about 2,500 cycles; the kernel maps 16 aligned pages a fault). Use the
   windows that a process touches with the order that is tried. So nothing has to limit how far a function goes.
4. Search from today's order. The result has to be the same on each run and each machine: a fixed number of steps and fixed seeds, chains that don't depend on the number of threads. At most three minutes on four cores. A local move (a function or a
   short run of them, by a few places) and a far one, both.
5. The RAD Debugger's programs stay out of the training, as the file says; report them as the check.
6. The guide: `docs/commands/wavefront-timing.md`, "Code layout".

**Pass condition**: with the head that you start from, at least 15% fewer L1I misses than today's rule on the training rows and 13% on the RAD programs in the model (`cnt9.sh`-style runs of `pmu.cpp`), no more 64 KiB windows for the small processes
than now, the same file on two runs, `style` and `single_return` clean. Then send me the SHA: I time it.

Branch: `wf0c-next/opus-order`, from the lead's newest head. Files: `src/buster/tools/dev/layout.c`, `src/buster/app/cc.order`, `cc.layout`, the guide. The layout is made again at the very end, so keep the tool quick to run.
