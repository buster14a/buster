# x86-target

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/x86_target.c` defines generated-code ISA profiles, with
  x86-64 baseline as the default, independently of the compiler host.
  `x86_target_forms.c` supplies explicit, fail-closed form eligibility and
  its AVX-512 table builder, whose tests check it against the table's
  definition (the full-width requirement map, `x86_target_requirement`). `test-x86-target` checks the policy, and
  the six profiles' features against the feature macros Clang and GCC 15 or
  later predefine for the same `-march` (16.2.1
  is the qualified 9700X version); GCC is probed once, and when it is missing
  or older the GCC checks print `skipped: needs gcc >= 15, found 13.3.0` and
  are left out, while Clang's and a present GCC's wrong macros still fail.
  GNU as 2.46 or later is probed the same way for the GAS architecture gate,
  which is left out when it is missing or older (2.47 is the qualified 9700X
  version; both it and the hosted 2.46 pass this check).
  `docs/x86-target.md` records the API, current catalogue coverage and the
  acceptance still pending for #180. The preprocessor's target macros,
  `benchmark-x86-target`, `test-x86-target-selection` and the C driver's
  per-function target attributes went with the C compile path (#5156).
