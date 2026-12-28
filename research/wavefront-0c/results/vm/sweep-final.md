# The final code at eight code placements, on the cloud machine alone

`wf_bench --sweep` in its trial mode with all eight corpora, base `1c4e6c05d`, the prototype's code as at `0d3fa5eb9`. Each build has two arms of two copies a placement, 25 rounds;
times after a run of the same program. Sapphire Rapids VM, one CPU, nothing else running.

| corpus | placements | `main`, ms | prototype, ms | time ratio | lowest to highest | after another program |
|---|---:|---:|---:|---:|---:|---:|
| musl1336 | 8 | 65.235 | 45.092 | 0.6912 | 0.6852 to 0.6985 | 0.6964 |
| lua33 | 8 | 18.296 | 15.520 | 0.8482 | 0.8413 to 0.8558 | 0.8538 |
| ctest220 | 8 | 6.431 | 6.431 | 1.0003 | 0.9888 to 1.0071 | 1.0003 |
| sqlite3 | 8 | 21.490 | 21.387 | 0.9956 | 0.9728 to 1.0040 | 0.9975 |
| shell | 8 | 7.582 | 7.544 | 0.9952 | 0.9893 to 1.0010 | 0.9968 |
| raddbg | 8 | 85.460 | 85.153 | 0.9964 | 0.9852 to 1.0042 | 0.9987 |
| radbin | 8 | 25.406 | 25.356 | 0.9981 | 0.9900 to 1.0068 | 0.9992 |
| lnk | 8 | 32.507 | 32.455 | 0.9985 | 0.9939 to 1.0028 | 1.0039 |
