`buster-cc`, head `0d3fa5eb9` over its base `1c4e6c05d` on the AMD Ryzen 7 9700X 8-Core Processor (`wf_bench --sweep`, `8d45e677d3ed3f62`): after-itself medians in the order main, head, head, main, 4 fresh copies a build, 25 rounds unless marked. Short runs bound the full ratio below 1.0075 and within 0.50 percentage points of the estimate. Controls and spreads use the observed rounds only.

| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again | main copies' spread |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| musl1336 | 0.7143 (19 rounds) | 0.7136 (15 rounds) | 0.7157 (19 rounds) | 0.7133 (17 rounds) | 0.7131 (17 rounds) | 0.7110 (17 rounds) | 0.7126 (15 rounds) | 0.7121 (15 rounds) | **0.7132** | 0.7157 | 0.9975 | 1.21% |
| lua33 | 0.8575 (17 rounds) | 0.8567 (17 rounds) | 0.8600 (17 rounds) | 0.8600 (17 rounds) | 0.8599 (17 rounds) | 0.8581 (19 rounds) | 0.8580 (17 rounds) | 0.8605 (15 rounds) | **0.8588** | 0.8605 | 0.9997 | 0.44% |
| ctest220 | 0.9965 (19 rounds) | 0.9896 (23 rounds) | 0.9992 (21 rounds) | 0.9949 (21 rounds) | 0.9993 (21 rounds) | 0.9981 (21 rounds) | 0.9953 (21 rounds) | 0.9990 (19 rounds) | **0.9965** | 0.9993 | 1.0067 | 1.95% |
| sqlite3 | 0.9956 (17 rounds) | 0.9980 (21 rounds) | 1.0024 (17 rounds) | 1.0018 (19 rounds) | 1.0010 (17 rounds) | 0.9998 (17 rounds) | 1.0020 (21 rounds) | 1.0003 (15 rounds) | **1.0001** | 1.0024 | 1.0003 | 1.61% |
| shell | 0.9987 (19 rounds) | 0.9985 (19 rounds) | 0.9958 (19 rounds) | 1.0045 (19 rounds) | 0.9988 (21 rounds) | 0.9951 (19 rounds) | 0.9996 (19 rounds) | 1.0049 (21 rounds) | **0.9995** | 1.0049 | 1.0000 | 1.50% |

Within the 1% gate: the slowest placement reads 1.0049.

Compared: base `1c4e6c05de1031a2c9f0b822fff075fa416a6d90` with the tree `3db1edd385ffb36ab708ee0e2db9ad3453b1a14d`, head `0d3fa5eb9eeb8d1740c9016fb162894f07beca04` with the tree `7ad8da03abfb9ea2721312ae8f0b4dc60933976d`. The manifest `8d45e677d3ed3f62` has the hashes of what was compared.

Times behind it (`research/wavefront-0c/tools/sweeptable.py`):

| corpus | placements | `main`, ms | prototype, ms | time ratio | lowest to highest | after another program |
|---|---:|---:|---:|---:|---:|---:|
| musl1336 | 8 | 25.080 | 17.887 | 0.7132 | 0.7110 to 0.7157 | 0.7441 |
| lua33 | 8 | 7.460 | 6.407 | 0.8588 | 0.8567 to 0.8605 | 0.8598 |
| ctest220 | 8 | 2.430 | 2.421 | 0.9964 | 0.9898 to 0.9992 | 0.9982 |
| sqlite3 | 8 | 8.990 | 8.991 | 1.0001 | 0.9956 to 1.0023 | 1.0007 |
| shell | 8 | 3.382 | 3.380 | 0.9995 | 0.9951 to 1.0051 | 1.0002 |
