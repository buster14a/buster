`buster-cc`, head `56de30ac8` over its base `1c4e6c05d` on the AMD Ryzen 7 9700X 8-Core Processor (`wf_bench --sweep`, `d17b4bd83ae692ed`): after-itself medians in the order main, head, head, main, 4 fresh copies a build, 25 rounds unless marked. Short runs bound the full ratio below 1.0075 and within 0.50 percentage points of the estimate. Controls and spreads use the observed rounds only.

| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| musl1336 | 0.7519 (15 rounds) | 0.7463 (17 rounds) | 0.7486 (15 rounds) | 0.7483 (15 rounds) | 0.7533 (15 rounds) | 0.7482 (15 rounds) | 0.7498 (15 rounds) | 0.7532 (15 rounds) | **0.7499** | 0.7533 | 0.9982 | 0.84% |
| lua33 | 0.9144 (17 rounds) | 0.9084 (17 rounds) | 0.9169 (17 rounds) | 0.9126 (17 rounds) | 0.9153 (17 rounds) | 0.9120 (19 rounds) | 0.9142 (17 rounds) | 0.9206 (17 rounds) | **0.9143** | 0.9206 | 1.0059 | 1.03% |
| ctest220 | 1.1020 (first 1.1005) | 1.0961 (first 1.1020) | 1.0960 (first 1.1007) | 1.0972 (first 1.1024) | 1.1011 (first 1.0991) | 1.0993 (first 1.1030) | 1.1011 (first 1.1037) | 1.1051 (first 1.1051) | **1.0997** | 1.1051 | 1.0200 | 3.02% |

Timed again with twice the copies:

| cell | ratio | main again | main copies' spread |
| --- | --- | --- | --- |
| ctest220 at p0 | 1.1020 | 1.0212 | 2.36% |
| ctest220 at p528 | 1.0961 | 1.0198 | 2.44% |
| ctest220 at p1056 | 1.0960 | 1.0212 | 2.68% |
| ctest220 at p1584 | 1.0972 | 1.0194 | 2.51% |
| ctest220 at p2112 | 1.1011 | 1.0180 | 2.28% |
| ctest220 at p2640 | 1.0993 | 1.0195 | 2.41% |
| ctest220 at p3168 | 1.1011 | 1.0195 | 2.34% |
| ctest220 at p3696 | 1.1051 | 1.0196 | 2.34% |

**Over the 1% gate**: the slowest placement reads 1.1051.

Compared: base `1c4e6c05de1031a2c9f0b822fff075fa416a6d90` with the tree `3db1edd385ffb36ab708ee0e2db9ad3453b1a14d`, head `56de30ac816b9e96dc66792bc18a46ad7eaccbde` with the tree `8e238a781ddb79d7983e1742a319788add3b1ffd`. The manifest `d17b4bd83ae692ed` has the hashes of what was compared.

Times behind it (`research/wavefront-0c/tools/sweeptable.py`):

| corpus | placements | `main`, ms | prototype, ms | time ratio | lowest to highest | after another program |
|---|---:|---:|---:|---:|---:|---:|
| musl1336 | 8 | 24.959 | 18.718 | 0.7499 | 0.7463 to 0.7533 | 0.7660 |
| lua33 | 8 | 7.477 | 6.837 | 0.9143 | 0.9085 to 0.9206 | 0.9118 |
| ctest220 | 8 | 2.447 | 2.691 | 1.0997 | 1.0960 to 1.1051 | 1.0845 |
