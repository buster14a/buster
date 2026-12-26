# foreign-gc

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/foreign_gc.c` returns stable live atom/symbol/fixup
  maps, and `foreign_gc_link.c` composes COMDAT and FDE/CIE reachability into
  a fresh foreign link. Use `foreign_link_build_for_gc` to defer undefined
  references until collection; ordinary conversion remains eager. The
  adapter remaps external identities and retains explicit, init/fini,
  dynamic-export and GNU-retain roots. An `SHF_LINK_ORDER` section and its
  `sh_link` section are edges of each other (#4305): the metadata is no root
  and lives exactly when its code does, as lld keeps it. `test-foreign --cross-check` includes
  independent closure models, guarded tails, rollback, unwind-aware output
  and GNU ld/lld runtime checks. Run tests under the shared 9700X lock. The
  linker guide's "Foreign section garbage collection" documents borrowed
  lifetimes, terminal-pooling order and complete measurement boundaries.

## Identical code folding (#6369)

`foreign_icf.c` uses the marked graph and its virtual unwind records. With
`--icf=all`, the driver and daemon run the same lane collective. A change to
one input can split a whole group, so the daemon relinks changed inputs.
No folding pass runs by default. See the [driver contract](../foreign-driver.md#transformation-and-ownership-contract).

`test-foreign` runs the grouping algorithm on 1, 2, 3 and 8 lanes, including
three rings where a difference must travel around one ring. It also forces a
hash collision. The driver tests under `tests/foreign/icf` check identical
output and reports across lane requests, mutual and self recursion, GC,
different relocation targets and addends, symbol versions, preemption,
address-significant data, debug tombstones and the remaining FDE count.
A separately compiled consumer compares the addresses of exported constants
while an identical pair of hidden constants in the same library folds.
`--cross-check` compares the executable cases with lld. Buster keeps different
personalities separate even when lld folds the two bodies.
