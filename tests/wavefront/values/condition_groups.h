// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The conditions that condition_groups.c takes for each body of F: 1 for the first group, 0 for the other.
#if 0 && F(1)
1,
#else
0,
#endif
#if 0 && F(0)
1,
#else
0,
#endif
#if 1 || F(1)
1,
#else
0,
#endif
#if 1 || F(0)
1,
#else
0,
#endif
#if 0 && F(1) && 0
1,
#else
0,
#endif
#if 1 || F(0) && 0
1,
#else
0,
#endif
#if 0 && F(1) || 0
1,
#else
0,
#endif
#if (0 && F(1))
1,
#else
0,
#endif
#if !(1 || F(0))
1,
#else
0,
#endif
#if 0 && !F(1)
1,
#else
0,
#endif
#if 0 && (F(1))
1,
#else
0,
#endif
#if 0 && 1 + F(1)
1,
#else
0,
#endif
#if 0 && F(1) == 3
1,
#else
0,
#endif
#if 0 && 0 | F(0)
1,
#else
0,
#endif
#if F(0) && 0
1,
#else
0,
#endif
#if F(1) || 0
1,
#else
0,
#endif
#if 1 && F(0)
1,
#else
0,
#endif
#if 0 || F(0)
1,
#else
0,
#endif
#if 0 && F(1) ? 0 : 1
1,
#else
0,
#endif
#if defined F && 0 && F(F(1))
1,
#else
0,
#endif
#undef F
