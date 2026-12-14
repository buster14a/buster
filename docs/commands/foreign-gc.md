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
