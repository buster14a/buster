# Peak RSS: compiler address space versus subprocess accounting

Issue #865 separates two useful but different measurements. All `kb`/`KiB`
fields here are kibibytes (1,024 bytes), including Linux's `kB` fields.

The first, the compiler's own post-exec high-water mark (`/proc/self/status`'s
`VmHWM` at the driver's resource marks, which `--time-stages` reported, and
`measure-compile` read, with their regression fixture), went with the C compile
path (#5156); [this document as it was before the
deletion](https://github.com/buster14a/buster/blob/8943d389662ccffbc61e7ff01b5182a67ba7f216/docs/peak-rss.md)
has its contract and measurements. The second remains.

## `time-runs`

`ProfileTimed.peak_kb` remains the raw Linux `wait4` value. `time-runs` labels
its per-run and median numbers **`KiB wait4 peak`**, and states their scope.
These peaks can include the child's pre-exec image and accounting for waited
descendants; they must not be presented as executable-only peaks. No sampling
thread, tracing launcher, or inferred subtraction has been added to the tool,
and it explicitly reports that an executable-only measurement is unavailable.
CPU time and faults retain their existing rusage scope; user-mode hardware
counters retain their separate exec-to-exit scope.

Historical measurements are not rewritten or silently reinterpreted. #865
demonstrated contamination under a large touched launcher, not that every
published run was contaminated.

## Basis

The implementation is original; no kernel implementation is copied. The
relevant Linux contracts are
[getrusage(2)](https://man7.org/linux/man-pages/man2/getrusage.2.html)
(resource accounting is preserved across exec),
[proc_pid_status(5)](https://man7.org/linux/man-pages/man5/proc_pid_status.5.html)
(`VmHWM`, including its documented inaccuracy), and the
[proc filesystem documentation](https://www.kernel.org/doc/html/latest/filesystems/proc.html).
