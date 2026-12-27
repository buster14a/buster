-- SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
-- Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
-- wf_gates' lua gate runs this script under each build of Lua 5.4.8 and compares its output with clang -O0's (#5466);
-- written for buster-performance's tier1-reciprocal-141-2026-11-01 record (9700x/lua/, at 7ff523d4f), unchanged below.
-- Recursive calls and integer additions: the interpreter's call path.
local function fib(n)
    if n < 2 then
        return n
    end
    return fib(n - 1) + fib(n - 2)
end
local total = 0
for i = 1, 3 do
    total = total + fib(27)
end
print("calls", total)
