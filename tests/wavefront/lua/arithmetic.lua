-- SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
-- Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
-- wf_gates' lua gate runs this script under each build of Lua 5.4.8 and compares its output with clang -O0's (#5466);
-- written for buster-performance's tier1-reciprocal-141-2026-11-01 record (9700x/lua/, at 7ff523d4f), unchanged below.
-- Integer and floating arithmetic: digit sums by // and %, and a Mandelbrot set.
local digits = 0
for n = 1, 600000 do
    local m = n
    while m > 0 do
        digits = digits + m % 10
        m = m // 10
    end
end
local inside = 0
local size = 160
for y = 0, size - 1 do
    local ci = 2.0 * y / size - 1.0
    for x = 0, size - 1 do
        local cr = 2.0 * x / size - 1.5
        local zr, zi = 0.0, 0.0
        local escaped = false
        for _ = 1, 50 do
            local zr2, zi2 = zr * zr, zi * zi
            if zr2 + zi2 > 4.0 then
                escaped = true
                break
            end
            zi = 2.0 * zr * zi + ci
            zr = zr2 - zi2 + cr
        end
        if not escaped then
            inside = inside + 1
        end
    end
end
print("arithmetic", digits, inside)
