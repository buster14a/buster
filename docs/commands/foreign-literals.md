# foreign-literals

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/foreign_literals.c` is `--merge-strings`: a round of the
  link's own lanes between the conversion, or section GC, and the write. The
  debug strings' kernel (`foreign_debug_strings.c`, #4444) merges the loaded
  sections of one-byte strings, a pool for each alignment, and what refers to a
  string moves with it. `test-foreign` runs its tests
  (`foreign_literals_test.c`): programs that check each reference's string, on
  one lane and on several. `--time` has its time as `merge-strings`, and `-Map`
  lists each pool as LLD does. `buster-ld`'s daemon keeps the merge and patches
  a string in its place ([driver](driver.md#the-buster-ld-daemon)). See
  [foreign string merging](../../docs/foreign-string-merging.md) for the rules.
