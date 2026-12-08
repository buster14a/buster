// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void f(void);

void run(int a, int x)
{
    if (a)
        switch (x) ; else f();
}
