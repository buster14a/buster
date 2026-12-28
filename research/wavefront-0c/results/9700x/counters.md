# Counters on the Ryzen 7 9700X, whole cold batches

`research/wavefront-0c/tools/counters.sh`, 30 runs each on CPU 2, one hold of the shared lock, 28 December 2026. No pass was multiplexed. "main" is pinned `main`, "before" the prototype at
`56de30ac8`, "now" the same with its tables kept out of huge pages (`dc8b8cc07`). One code placement each.

## musl1336

| event | main | before | now | before / main | now / main |
|---|---:|---:|---:|---:|---:|
| **all cycles, M** | 139.84 | 104.06 | 99.46 | 0.744 | **0.711** |
| user cycles, M | 113.93 | 79.55 | 79.16 | 0.698 | 0.695 |
| kernel cycles, M | 25.91 | 24.51 | 20.29 | 0.946 | 0.783 |
| user instructions, M | 285.53 | 174.13 | 174.13 | 0.610 | 0.610 |
| kernel instructions, M | 26.59 | 27.69 | 28.30 | 1.041 | 1.064 |
| branch mispredicts, K | 1035.49 | 910.96 | 912.03 | 0.880 | 0.881 |
| L1I misses, K | 1782.90 | 1234.86 | 1262.50 | 0.693 | 0.708 |
| L1D misses, K | 6179.26 | 2372.10 | 2361.02 | 0.384 | 0.382 |
| op cache misses, M | 24.09 | 18.34 | 18.53 | 0.761 | 0.769 |
| dispatch slots without an instruction, M | 431.10 | 337.05 | 338.54 | 0.782 | 0.785 |
| dispatch slots held by the back end, M | 150.45 | 78.58 | 74.03 | 0.522 | 0.492 |
| retired micro-ops, M | 264.55 | 161.99 | 162.08 | 0.612 | 0.613 |
| instruction fetches missing L2, K | 745.94 | 360.48 | 381.10 | 0.483 | 0.511 |
| data reads missing L2, K | 1006.77 | 344.20 | 341.60 | 0.342 | 0.339 |
| page faults | 493 | 960 | 1222 | 1.947 | 2.478 |

## lua33

| event | main | before | now | before / main | now / main |
|---|---:|---:|---:|---:|---:|
| **all cycles, M** | 41.69 | 38.52 | 36.32 | 0.924 | **0.871** |
| user cycles, M | 38.17 | 32.71 | 32.65 | 0.857 | 0.855 |
| kernel cycles, M | 3.51 | 5.81 | 3.68 | 1.653 | 1.046 |
| user instructions, M | 87.95 | 70.58 | 70.58 | 0.802 | 0.802 |
| kernel instructions, M | 4.07 | 4.14 | 4.35 | 1.019 | 1.069 |
| branch mispredicts, K | 471.77 | 444.15 | 445.34 | 0.941 | 0.944 |
| L1I misses, K | 441.91 | 346.40 | 366.08 | 0.784 | 0.828 |
| L1D misses, K | 978.09 | 686.59 | 685.27 | 0.702 | 0.701 |
| op cache misses, M | 7.08 | 5.82 | 5.85 | 0.823 | 0.827 |
| dispatch slots without an instruction, M | 152.11 | 133.04 | 133.83 | 0.875 | 0.880 |
| dispatch slots held by the back end, M | 38.51 | 31.74 | 30.75 | 0.824 | 0.799 |
| retired micro-ops, M | 79.97 | 64.27 | 64.31 | 0.804 | 0.804 |
| instruction fetches missing L2, K | 184.64 | 146.66 | 146.68 | 0.794 | 0.794 |
| data reads missing L2, K | 241.15 | 170.63 | 167.30 | 0.708 | 0.694 |
| page faults | 350 | 344 | 458 | 0.983 | 1.312 |

## ctest220

| event | main | before | now | before / main | now / main |
|---|---:|---:|---:|---:|---:|
| **all cycles, M** | 13.84 | 15.61 | 13.85 | 1.128 | **1.001** |
| user cycles, M | 9.97 | 9.83 | 9.82 | 0.986 | 0.985 |
| kernel cycles, M | 3.87 | 5.78 | 4.03 | 1.494 | 1.042 |
| user instructions, M | 22.47 | 21.97 | 21.97 | 0.978 | 0.978 |
| kernel instructions, M | 6.09 | 6.15 | 6.22 | 1.011 | 1.022 |
| branch mispredicts, K | 107.24 | 109.20 | 109.55 | 1.018 | 1.022 |
| L1I misses, K | 151.39 | 132.77 | 141.59 | 0.877 | 0.935 |
| L1D misses, K | 241.99 | 198.45 | 195.81 | 0.820 | 0.809 |
| op cache misses, M | 2.22 | 2.17 | 2.17 | 0.978 | 0.980 |
| dispatch slots without an instruction, M | 42.98 | 42.56 | 42.90 | 0.990 | 0.998 |
| dispatch slots held by the back end, M | 8.89 | 8.75 | 8.71 | 0.985 | 0.980 |
| retired micro-ops, M | 20.73 | 20.23 | 20.26 | 0.976 | 0.977 |
| instruction fetches missing L2, K | 62.90 | 57.25 | 56.18 | 0.910 | 0.893 |
| data reads missing L2, K | 43.66 | 38.81 | 37.15 | 0.889 | 0.851 |
| page faults | 346 | 338 | 402 | 0.978 | 1.162 |

