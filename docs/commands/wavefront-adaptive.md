# Choosing optimization work per function (#5520)

Keep the current `-O2` behavior. A cheap rule can save compile time,
but on six whole programs the useful savings came with slower code.
The [measurements, frontier and experimental patch](https://github.com/buster14a/buster-performance/tree/5f76c1aa241e5bf8257b6e6037288b0fb989c9b4/docs/measurements/wavefront-adaptive-5520-2026-12-27)
cover this part of [#5520](https://github.com/buster14a/buster/issues/5520).
The experiment adds no supported compiler options.

## The decision at capture time

While copying each vector of 64 body tokens, check for `for`, `while`
(including the end of `do`) or `goto`. A forward jump can give a false
positive. Protect these bodies, `always_inline` definitions and direct
builtin calls. Optimized headers can expose operations the plain path
refuses, as happened with `__builtin_constant_p` in Lua during preflight.

For the other functions, keep full optimization up to a token budget
and send larger bodies down the existing function bisector's `-O0`
path. This needs one decision per function before building IR. It uses
the existing token count and identifier mask, with a lookahead and name
checks for possible builtins. The control that collects the features and
optimizes everything added 0.16% to compiler instruction count. Its
48 executables matched stock byte for byte.

## What paid for itself

The [six-program comparison](https://github.com/buster14a/buster-performance/tree/5f76c1aa241e5bf8257b6e6037288b0fb989c9b4/docs/measurements/wavefront-adaptive-5520-2026-12-27/results.tsv)
used a fresh stock `-O2` at `e03e5b4b8` on benchpress's Ryzen 7 9700X.
It counts SQLite, Lua, bzip2, zlib, radbin and radlink once each.
The percentages are changes in geometric mean elapsed time relative
to stock. Negative means faster. Builds include all 61 C files through
object emission. Runs use eight executable layouts with output checks.

| Choice | Build time | Program time | Largest program loss |
| --- | ---: | ---: | ---: |
| Protect only the bodies above | −10.43% | +14.11% | radbin +35.21% |
| Also optimize up to 64 tokens | −5.99% | +7.26% | radbin +15.31% |
| Up to 160 | −3.04% | +2.26% | SQLite +6.55% |
| Up to 352 | −1.44% | +1.005% | SQLite +3.44% |
| Optimize all, restrict ordinary inlining to callers with a repeat marker | −0.61% | +3.23% | radbin +10.86% |

At 352 tokens, the [ordinary inliner](wavefront-inlining.md#ordinary-functions)
can still consider small helpers. SQLite saved 0.80 ms building and
lost 9.30 ms on one speedtest1 run. The rule protects `sqlite3VdbeExec`
but misses helpers such as `sqlite3GetVarint` that can be called repeatedly
without containing a loop. The measurements do not isolate the cost of
each helper. Inlining also changes the amount of work left. Across the
suite the rule sent 177 standalone bodies to `-O0` yet optimized 57 more
standalone bodies than stock. Restricting only ordinary inlining lost
on both axes to the 160- and 352-token choices.

A [follow-up](https://github.com/buster14a/buster-performance/tree/5f76c1aa241e5bf8257b6e6037288b0fb989c9b4/docs/measurements/wavefront-adaptive-5520-2026-12-27/follow/results.tsv)
at `560d650c9` kept everything below 1,024 tokens and skipped just 18
standalone bodies. It met the experiment's 1% maximum slowdown per
program. Compilation fell 0.22%, runtime rose 0.17% and `.text` grew
0.76%. Leaving out one build round at a time moved the compile result
from −0.54% to +0.08%. That gives little reason to pay for a new check
in the default path. This screen varied generated program layouts and
did not qualify a compiler change under the [placement gate](wavefront-timing.md).

A more useful signal to test next is whether a loop calls the function.
Reusing call-site information could protect frequently called helpers
without keeping every large body. The decision would have to save enough
work to cover gathering that information and pass the same whole-program
checks.
