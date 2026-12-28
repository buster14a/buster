`buster-cc`, head `30687f2b3` over its base `1c4e6c05d` on the AMD Ryzen 7 9700X 8-Core Processor (`wf_bench --sweep`, `dfd20d251ac6bdeb`): after-itself medians in the order main, head, head, main, 4 fresh copies a build, 25 rounds unless marked. Short runs bound the full ratio below 1.0075 and within 0.50 percentage points of the estimate. Controls and spreads use the observed rounds only.

| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| musl1336 | 0.7123 (17 rounds) | 0.7115 (15 rounds) | 0.7122 (15 rounds) | 0.7074 (17 rounds) | 0.7100 (17 rounds) | 0.7103 (17 rounds) | 0.7161 (15 rounds) | 0.7131 (15 rounds) | **0.7116** | 0.7161 | 0.9957 | 1.94% |
| lua33 | 0.8661 (15 rounds) | 0.8606 (15 rounds) | 0.8640 (15 rounds) | 0.8631 (15 rounds) | 0.8646 (15 rounds) | 0.8602 (15 rounds) | 0.8632 (13 rounds) | 0.8714 (15 rounds) | **0.8641** | 0.8714 | 1.0015 | 0.72% |
| ctest220 | 0.9980 (19 rounds) | 0.9966 (19 rounds) | 0.9950 (19 rounds) | 0.9966 (19 rounds) | 0.9940 (21 rounds) | 0.9961 (19 rounds) | 0.9973 (21 rounds) | 0.9989 (19 rounds) | **0.9966** | 0.9989 | 1.0049 | 1.15% |
| sqlite3 | 0.9997 (15 rounds) | 0.9911 (15 rounds) | 1.0042 (17 rounds) | 1.0020 (15 rounds) | 0.9999 (15 rounds) | 0.9958 (17 rounds) | 1.0010 (17 rounds) | 1.0036 (17 rounds) | **0.9997** | 1.0042 | 0.9997 | 2.49% |
| shell | 1.0012 (17 rounds) | 0.9992 (17 rounds) | 0.9979 (17 rounds) | 1.0023 (17 rounds) | 0.9946 (17 rounds) | 0.9954 (15 rounds) | 1.0003 (15 rounds) | 1.0047 (19 rounds) | **0.9994** | 1.0047 | 1.0022 | 1.99% |

Within the 1% gate: the slowest placement reads 1.0047.

Compared: base `1c4e6c05de1031a2c9f0b822fff075fa416a6d90` with the tree `3db1edd385ffb36ab708ee0e2db9ad3453b1a14d`, head `30687f2b36d08173551c30588280b43dac8f4565` with the tree `da9403f8c58076a1cabf2d22ce90a0042292cec5`. The manifest `dfd20d251ac6bdeb` has the hashes of what was compared.

Times behind it (`research/wavefront-0c/tools/sweeptable.py`):

| corpus | placements | `main`, ms | prototype, ms | time ratio | lowest to highest | after another program |
|---|---:|---:|---:|---:|---:|---:|
| musl1336 | 8 | 25.013 | 17.800 | 0.7116 | 0.7074 to 0.7161 | 0.7430 |
| lua33 | 8 | 7.446 | 6.434 | 0.8641 | 0.8602 to 0.8715 | 0.8641 |
| ctest220 | 8 | 2.422 | 2.414 | 0.9966 | 0.9940 to 0.9990 | 0.9957 |
| sqlite3 | 8 | 8.951 | 8.948 | 0.9997 | 0.9911 to 1.0043 | 1.0000 |
| shell | 8 | 3.376 | 3.375 | 0.9995 | 0.9947 to 1.0048 | 0.9997 |
