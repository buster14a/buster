# Cost by stage, pinned main and the prototype

Exact instructions under Pin; modelled mispredicts and L1I misses; cycles at 0.17 an instruction, 26 a mispredict and 8 an L1I miss. Tokens are those that
the lowering takes. Made with `stages.py`.

## ctest220, main, 87577 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 8.82 | 34 | 3.60 | 100.7 | 0.383 | 41.0 | 41% |
| expansion | 4.41 | 12 | 1.29 | 50.3 | 0.133 | 14.7 | 15% |
| directives | 2.35 | 17 | 1.11 | 26.8 | 0.192 | 12.6 | 13% |
| headers: record | 1.57 | 7 | 0.55 | 17.9 | 0.086 | 6.3 | 6% |
| intern | 1.34 | 6 | 0.52 | 15.4 | 0.064 | 5.9 | 6% |
| unit overhead, copies | 0.93 | 4 | 0.49 | 10.7 | 0.043 | 5.6 | 6% |
| headers: walk, replay, preamble | 1.02 | 5 | 0.44 | 11.6 | 0.059 | 5.1 | 5% |
| encode, ELF | 0.74 | 2 | 0.41 | 8.5 | 0.027 | 4.6 | 5% |
| lex | 0.77 | 4 | 0.33 | 8.7 | 0.043 | 3.8 | 4% |
| structure | 0.21 | 0 | 0.09 | 2.3 | 0.001 | 1.0 | 1% |
| all | 22.16 | 90 | 8.83 | 253.0 | 1.031 | 100.8 | 100% |

## ctest220, head, 69730 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 8.45 | 33 | 3.44 | 121.1 | 0.470 | 49.3 | 39% |
| expansion | 4.44 | 12 | 1.30 | 63.7 | 0.167 | 18.6 | 15% |
| directives | 2.27 | 16 | 1.08 | 32.5 | 0.232 | 15.6 | 12% |
| intern | 1.38 | 6 | 0.54 | 19.7 | 0.081 | 7.7 | 6% |
| headers: record | 1.36 | 7 | 0.53 | 19.4 | 0.106 | 7.6 | 6% |
| unit overhead, copies | 0.78 | 3 | 0.45 | 11.2 | 0.046 | 6.4 | 5% |
| headers: demand | 1.09 | 7 | 0.44 | 15.6 | 0.102 | 6.3 | 5% |
| encode, ELF | 0.74 | 2 | 0.40 | 10.6 | 0.033 | 5.7 | 5% |
| lex | 0.76 | 4 | 0.32 | 10.9 | 0.053 | 4.6 | 4% |
| headers: walk, replay, preamble | 0.26 | 1 | 0.17 | 3.7 | 0.021 | 2.5 | 2% |
| structure | 0.17 | 0 | 0.09 | 2.5 | 0.001 | 1.3 | 1% |
| all | 21.68 | 92 | 8.75 | 310.9 | 1.313 | 125.5 | 100% |

## lua33, main, 558037 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 34.24 | 141 | 11.83 | 61.4 | 0.253 | 21.2 | 39% |
| expansion | 16.36 | 79 | 6.17 | 29.3 | 0.141 | 11.1 | 21% |
| directives | 10.75 | 41 | 3.93 | 19.3 | 0.073 | 7.0 | 13% |
| headers: walk, replay, preamble | 8.01 | 20 | 2.50 | 14.4 | 0.036 | 4.5 | 8% |
| headers: record | 4.30 | 19 | 1.56 | 7.7 | 0.034 | 2.8 | 5% |
| intern | 4.72 | 13 | 1.44 | 8.5 | 0.024 | 2.6 | 5% |
| lex | 3.55 | 15 | 1.20 | 6.4 | 0.027 | 2.1 | 4% |
| unit overhead, copies | 2.07 | 8 | 0.76 | 3.7 | 0.014 | 1.4 | 3% |
| encode, ELF | 1.88 | 5 | 0.50 | 3.4 | 0.010 | 0.9 | 2% |
| structure | 0.98 | 0 | 0.18 | 1.8 | 0.000 | 0.3 | 1% |
| all | 86.86 | 341 | 30.06 | 155.7 | 0.612 | 53.9 | 100% |

## lua33, head, 300998 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 28.74 | 137 | 10.58 | 95.5 | 0.455 | 35.1 | 41% |
| expansion | 15.97 | 79 | 6.00 | 53.1 | 0.261 | 19.9 | 23% |
| headers: demand | 6.56 | 36 | 2.16 | 21.8 | 0.118 | 7.2 | 8% |
| directives | 4.17 | 30 | 2.00 | 13.9 | 0.101 | 6.7 | 8% |
| headers: record | 3.37 | 19 | 1.35 | 11.2 | 0.062 | 4.5 | 5% |
| intern | 4.04 | 13 | 1.25 | 13.4 | 0.043 | 4.2 | 5% |
| lex | 2.48 | 14 | 0.89 | 8.2 | 0.045 | 3.0 | 3% |
| headers: walk, replay, preamble | 1.08 | 5 | 0.51 | 3.6 | 0.018 | 1.7 | 2% |
| encode, ELF | 1.87 | 5 | 0.50 | 6.2 | 0.018 | 1.7 | 2% |
| unit overhead, copies | 1.02 | 6 | 0.48 | 3.4 | 0.020 | 1.6 | 2% |
| structure | 0.54 | 0 | 0.10 | 1.8 | 0.000 | 0.3 | 0% |
| all | 69.84 | 343 | 25.83 | 232.0 | 1.140 | 85.8 | 100% |

## musl1336, main, 2283439 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 126.81 | 381 | 48.28 | 55.5 | 0.167 | 21.1 | 48% |
| headers: walk, replay, preamble | 45.34 | 75 | 13.80 | 19.9 | 0.033 | 6.0 | 14% |
| directives | 35.23 | 70 | 11.42 | 15.4 | 0.031 | 5.0 | 11% |
| unit overhead, copies | 20.24 | 56 | 7.06 | 8.9 | 0.024 | 3.1 | 7% |
| expansion | 11.99 | 59 | 6.18 | 5.2 | 0.026 | 2.7 | 6% |
| intern | 17.15 | 35 | 5.27 | 7.5 | 0.015 | 2.3 | 5% |
| lex | 11.96 | 17 | 3.34 | 5.2 | 0.008 | 1.5 | 3% |
| encode, ELF | 7.24 | 16 | 3.19 | 3.2 | 0.007 | 1.4 | 3% |
| headers: record | 4.30 | 21 | 1.71 | 1.9 | 0.009 | 0.7 | 2% |
| structure | 4.61 | 1 | 1.32 | 2.0 | 0.000 | 0.6 | 1% |
| all | 284.87 | 732 | 101.56 | 124.8 | 0.320 | 44.5 | 100% |

## musl1336, head, 752786 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 93.95 | 345 | 40.19 | 124.8 | 0.458 | 53.4 | 54% |
| headers: demand | 22.98 | 110 | 8.58 | 30.5 | 0.146 | 11.4 | 11% |
| expansion | 11.26 | 51 | 5.56 | 15.0 | 0.068 | 7.4 | 7% |
| directives | 8.70 | 40 | 3.84 | 11.6 | 0.054 | 5.1 | 5% |
| unit overhead, copies | 6.08 | 29 | 3.65 | 8.1 | 0.039 | 4.8 | 5% |
| intern | 8.61 | 31 | 3.33 | 11.4 | 0.042 | 4.4 | 4% |
| encode, ELF | 6.82 | 14 | 2.97 | 9.1 | 0.019 | 3.9 | 4% |
| headers: walk, replay, preamble | 3.77 | 12 | 2.05 | 5.0 | 0.016 | 2.7 | 3% |
| lex | 5.32 | 16 | 1.95 | 7.1 | 0.021 | 2.6 | 3% |
| headers: record | 4.93 | 24 | 1.94 | 6.6 | 0.032 | 2.6 | 3% |
| structure | 1.73 | 1 | 0.72 | 2.3 | 0.001 | 1.0 | 1% |
| all | 174.16 | 675 | 74.80 | 231.4 | 0.896 | 99.4 | 100% |

## sqlite3, main, 687088 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 59.51 | 372 | 22.96 | 86.6 | 0.542 | 33.4 | 61% |
| expansion | 10.24 | 57 | 3.94 | 14.9 | 0.083 | 5.7 | 10% |
| directives | 8.19 | 52 | 3.26 | 11.9 | 0.075 | 4.7 | 9% |
| intern | 10.74 | 31 | 2.94 | 15.6 | 0.046 | 4.3 | 8% |
| lex | 9.19 | 44 | 2.82 | 13.4 | 0.064 | 4.1 | 7% |
| encode, ELF | 5.76 | 14 | 1.38 | 8.4 | 0.021 | 2.0 | 4% |
| structure | 1.29 | 0 | 0.22 | 1.9 | 0.000 | 0.3 | 1% |
| unit overhead, copies | 0.38 | 2 | 0.19 | 0.5 | 0.002 | 0.3 | 0% |
| headers: walk, replay, preamble | 0.14 | 0 | 0.09 | 0.2 | 0.001 | 0.1 | 0% |
| headers: record | 0.00 | 0 | 0.00 | 0.0 | 0.000 | 0.0 | 0% |
| all | 105.44 | 573 | 37.79 | 153.5 | 0.833 | 55.0 | 100% |

## shell, main, 198138 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 21.57 | 103 | 7.70 | 108.9 | 0.521 | 38.8 | 56% |
| directives | 4.88 | 30 | 1.99 | 24.6 | 0.153 | 10.1 | 14% |
| expansion | 3.73 | 16 | 1.38 | 18.8 | 0.082 | 7.0 | 10% |
| intern | 3.35 | 13 | 1.03 | 16.9 | 0.064 | 5.2 | 7% |
| lex | 2.91 | 14 | 0.93 | 14.7 | 0.073 | 4.7 | 7% |
| encode, ELF | 1.83 | 7 | 0.51 | 9.2 | 0.036 | 2.6 | 4% |
| unit overhead, copies | 0.22 | 1 | 0.11 | 1.1 | 0.004 | 0.5 | 1% |
| headers: walk, replay, preamble | 0.18 | 1 | 0.11 | 0.9 | 0.003 | 0.5 | 1% |
| structure | 0.36 | 0 | 0.06 | 1.8 | 0.000 | 0.3 | 0% |
| headers: record | 0.01 | 0 | 0.00 | 0.0 | 0.000 | 0.0 | 0% |
| all | 39.03 | 186 | 13.82 | 197.0 | 0.937 | 69.7 | 100% |

## raddbg, main, 3795070 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 293.38 | 637 | 83.02 | 77.3 | 0.168 | 21.9 | 60% |
| expansion | 67.45 | 153 | 17.84 | 17.8 | 0.040 | 4.7 | 13% |
| intern | 60.67 | 134 | 14.70 | 16.0 | 0.035 | 3.9 | 11% |
| lex | 40.00 | 64 | 8.76 | 10.5 | 0.017 | 2.3 | 6% |
| directives | 22.00 | 99 | 7.49 | 5.8 | 0.026 | 2.0 | 5% |
| encode, ELF | 16.80 | 32 | 3.75 | 4.4 | 0.008 | 1.0 | 3% |
| structure | 11.51 | 1 | 2.33 | 3.0 | 0.000 | 0.6 | 2% |
| unit overhead, copies | 1.71 | 6 | 0.73 | 0.5 | 0.001 | 0.2 | 1% |
| headers: walk, replay, preamble | 0.65 | 2 | 0.40 | 0.2 | 0.000 | 0.1 | 0% |
| headers: record | 0.02 | 0 | 0.01 | 0.0 | 0.000 | 0.0 | 0% |
| all | 514.19 | 1128 | 139.03 | 135.5 | 0.297 | 36.6 | 100% |

## radbin, main, 1018113 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 60.10 | 179 | 19.00 | 59.0 | 0.176 | 18.7 | 48% |
| expansion | 27.86 | 72 | 8.13 | 27.4 | 0.071 | 8.0 | 20% |
| intern | 15.35 | 47 | 4.34 | 15.1 | 0.046 | 4.3 | 11% |
| directives | 9.80 | 53 | 3.87 | 9.6 | 0.052 | 3.8 | 10% |
| lex | 8.86 | 26 | 2.37 | 8.7 | 0.025 | 2.3 | 6% |
| encode, ELF | 3.31 | 6 | 0.74 | 3.3 | 0.006 | 0.7 | 2% |
| structure | 2.72 | 0 | 0.55 | 2.7 | 0.000 | 0.5 | 1% |
| unit overhead, copies | 0.81 | 3 | 0.36 | 0.8 | 0.003 | 0.4 | 1% |
| headers: walk, replay, preamble | 0.44 | 1 | 0.28 | 0.4 | 0.001 | 0.3 | 1% |
| headers: record | 0.01 | 0 | 0.01 | 0.0 | 0.000 | 0.0 | 0% |
| all | 129.26 | 388 | 39.64 | 127.0 | 0.381 | 38.9 | 100% |

## lnk, main, 1192930 tokens

| stage | M instructions | K mispredicts | M cycles | instructions/token | mispredicts/token | cycles/token | share |
|---|---:|---:|---:|---:|---:|---:|---:|
| lowering | 84.31 | 321 | 30.36 | 70.7 | 0.269 | 25.4 | 57% |
| expansion | 28.00 | 86 | 8.47 | 23.5 | 0.072 | 7.1 | 16% |
| intern | 18.18 | 55 | 5.08 | 15.2 | 0.046 | 4.3 | 9% |
| directives | 10.38 | 55 | 4.07 | 8.7 | 0.046 | 3.4 | 8% |
| lex | 10.46 | 31 | 2.78 | 8.8 | 0.026 | 2.3 | 5% |
| encode, ELF | 5.36 | 11 | 1.23 | 4.5 | 0.009 | 1.0 | 2% |
| structure | 3.39 | 0 | 0.81 | 2.8 | 0.000 | 0.7 | 2% |
| unit overhead, copies | 0.86 | 3 | 0.41 | 0.7 | 0.003 | 0.3 | 1% |
| headers: walk, replay, preamble | 0.48 | 1 | 0.31 | 0.4 | 0.001 | 0.3 | 1% |
| headers: record | 0.02 | 0 | 0.01 | 0.0 | 0.000 | 0.0 | 0% |
| all | 161.44 | 564 | 53.52 | 135.3 | 0.473 | 44.9 | 100% |
