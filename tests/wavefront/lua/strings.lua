-- SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
-- Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
-- wf_gates' lua gate runs this script under each build of Lua 5.4.8 and compares its output with clang -O0's (#5466);
-- written for buster-performance's tier1-reciprocal-141-2026-11-01 record (9700x/lua/, at 7ff523d4f), unchanged below.
-- Strings: formatting, concatenation through a buffer, patterns and substitution.
local parts = {}
for i = 1, 40000 do
    parts[#parts + 1] = string.format("%d:%x:%.3f;", i, i * 7, i / 13)
end
local text = table.concat(parts)
local words = 0
for _ in text:gmatch("%d+:") do
    words = words + 1
end
local replaced, count = text:gsub("(%d)(%d)", "%2%1")
local upper = text:upper()
local found = 0
local position = 1
while true do
    local first = upper:find("A", position, true)
    if not first then
        break
    end
    found = found + 1
    position = first + 1
end
print("strings", #text, words, count, #replaced, found)
