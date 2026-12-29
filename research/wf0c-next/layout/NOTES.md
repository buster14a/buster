# Code layout for `buster-cc` from counts in a text file

What it is, how it is made again and how it ages: `docs/commands/wavefront-timing.md`, "Code layout". Here is how it was found. All times are
wall times in a cloud container (Intel, 64 KiB L1I), ten fresh copies of each build, some 300 rounds, against the build without it.

- `edges.sh`, `samples.py`: counts by Pin, and a profile from them (the first experiments). `variant.sh`, `use.sh`: builds. `eval.sh`: exact and
  modelled counts, with a branch table that starts at not taken, as Zen 5 does; the lead's starts at taken, which charges a good layout for
  the branches that a short process sees once. `time.sh`: times. `survive.py`: how much of an old profile still finds its lines.
