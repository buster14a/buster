# foreign-unwind

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/foreign_unwind.c` and `foreign_unwind_link.c` prune
  losing COMDAT FDEs, the FDEs `ld.lld -r` leaves without their function
  (#5987) and unused CIEs before canonical foreign symbols hide
  their original ownership. They retain matching CFI/personality/LSDA
  records and map symbols into compact unwind bytes; the writer
  pools compatible live CIEs ("Pooling CIEs" in the linker guide).
  `test-foreign --cross-check` includes their malformed/rollback tests and an
  original C++ throw/catch/cleanup fixture, linked as two objects and as the
  one `ld.lld -r` makes of them. The
  linker guide's "Foreign COMDAT unwind pruning" documents the supported
  encodings, incoming-reference restrictions and measurement boundaries.
