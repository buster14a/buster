// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Cancellation across two turns in the same lane distinguishes a fused product
// from a separately rounded one. A temporary keeps its rounding in 'on' mode.
float together(const float* x, const float* y, int n)
{
    float s = 0.0f;
    _Foreach (int i = 0; i < n; ++i) _Gang(16) _Reduce(+ : s)
    {
        s += x[i] * y[i];
    }
    return s;
}

float apart(const float* x, const float* y, int n)
{
    float s = 0.0f;
    _Foreach (int i = 0; i < n; ++i) _Reduce(+ : s) _Gang(16)
    {
        const float product = x[i] * y[i];
        s += product;
    }
    return s;
}

int main(void)
{
    const float x[17] = { [0] = -1.0f, [16] = 0x1.000002p0f };
    const float y[17] = { [0] = 1.0f, [16] = 0x1.fffffcp-1f };
    const float want = BUSTER_FUSE ? -0x1p-46f : 0.0f;
    return together(x, y, 17) != want || apart(x, y, 17) != 0.0f;
}
