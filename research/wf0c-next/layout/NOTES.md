# Code layout from a text profile (WIP)

`-mllvm -fs-profile-file=` gives clang's block placement the exact counts of each block, after inlining and register allocation, so code generation
stays the same. Profile: function, line offset, discriminator, count. `edges.sh` counts, `samples.py` makes the profile, `use.sh` builds with it.
Container, 331 rounds, four copies each: this 1.0168, BOLT 1.0168. Objects identical on all eight corpora.
Ageing on main, container: same tree 1.014, 5 h 1.011, 14 h 1.009, 2 days 1.006, 3 days 1.008, 5 days 1.003.
