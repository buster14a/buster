# Ordered forward loops

The optimizer recognizes two ways to write a contiguous range in increasing
address order. Both start at index zero, advance by one and stop before the
bound. The bound and both base pointers must be invariant.

```c
for (int i = 0; i < n; ++i)
{
    dst[i] = src[i];
}

for (size_t i = 0; i < n; ++i)
{
    words[i] = value;
}
```

The first loop copies bytes. The second repeats one integer of 1, 2, 4 or 8
bytes. Either can use a signed or unsigned 32-bit or 64-bit index. There is
no `restrict` requirement. A destination one byte above the source will keep
copying the first byte, even when the count exceeds a vector.

## Proof at the boundary between B1 and B2

[The recognizer](../src/buster/compiler/c_wavefront_opt_forward.c) uses
the opcode column B2 already builds. In each group of 64 rows it finds
integer comparisons immediately followed by conditional branches, including
pairs spanning two groups. Only those pairs get the control-flow checks.

The header tests one home against an invariant bound. One incoming edge
writes zero to that home. The only other incoming edge writes the increment.
Between the test and the increment the body has no alternate entry or exit.
The increment can have its own block. The test can only compute constants
and the comparison. The body and latch may use the approved address and
integer operations, a single store, and, for copy, one byte load feeding that
store. Volatile operations, atomics, extra accesses, calls and other home
writes preclude the rewrite. The shift for a word address has to follow
widening. In particular a 32-bit scaled offset that could wrap before
widening fails the check.

The original guard still executes, so a negative signed bound and a zero
bound cause no access. On its true edge the bound is positive. The last
increment reaches that bound exactly, including at the largest value of
the index type. B2 sees one `copy.fwd` or `fill.fwd` store with a count of
elements. The latch writes the bound. DCE drops the old index arithmetic
and unused load. If the test has any other reader the loop still evaluates
the final false test. Otherwise the latch can go straight to the exit when
that adds no phi input and leaves existing phi edges intact.

B2 and its verifier use the same revised function. The inliner gets the
original rows and control flow back after emission. A function already
rewritten by [period skipping](wavefront-periodic-loops.md) keeps that rewrite.

## Machine code and overlap

K-RA reserves a memory helper's clobbers. On baseline x86-64 K-Emit uses
`rep movsb` for copy and `rep stos` at the element width for fill. The
System V ABI requires the direction flag clear. The instructions advance
after each element.

With AVX-512F, AVX-512BW and BMI2, K-Emit can copy a group of 64 bytes by
loading the entire group and then storing it. The unsigned difference
`dst - src` in machine addresses must be at least 64. If the destination
precedes the source, each store affects at most bytes already read. If it
follows by at least 64, no store can change a later input in the same group.
Each store comes before the next group's load, so a dependence across groups
still works. For shorter forward distances the code takes `rep movsb`.
The fill broadcasts one integer and writes two groups per full iteration.
Both operations mask the final group with the low count bits of an all-ones
word, including the case of 64 bytes. Masked-off lanes never touch memory.

## Checks

`wf_opt_b2_test --self-test` checks the guard, live final index, observable
comparison, refused shapes and restoration. `wf_opt_b2_test --exec` compares
IR, selected operations and native code at both target levels, including
overlap distances 1, 63, 64 and 65 and counts around group boundaries.
`wf_opt_test --ir` covers the new opcodes and their binary and text forms.
