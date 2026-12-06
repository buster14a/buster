// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2592's operand sink fixtures (tier1_schedule_ir.c's tier1_schedule_ir_sink), in the IR's text form, included after
// ir_optimize_test.c's independent executor. Each is parsed twice and sunk by both paths, which must agree exactly, the
// vector path's permutation checked by tier1_schedule_ir_verify (--verify's reference), the result verified as complete
// SSA, its expressions where the fixture says (each root right after its anchor, its expression's instructions before
// it), and the function executed against its input on every parameter below 256 and a few past it. A join of pc's own
// values (Lua's `l_tforloop`), a join of joins (OP_TFORLOOP's fetch) and a join sharing a phi with pc's (OP_TFORCALL's)
// are of its family, and so are a jump's address with an index of a dispatch's phi (Lua's OP_JMP) and a pointer loaded
// where no phi takes it, for a dispatch's phi (`startfunc`'s pc, #2553). The refusals keep their order: such an address of
// a loop's phi, such a pointer that a phi takes too or for a loop's phi, a list's
// `pp = &p->next` beside `p = p->next`, whose load wants p's register, and an increment whose last reader is a
// comparison its branch takes from right before it.

#include "tier1_schedule_ir.c"

#if BUSTER_IN_UNIT(BUSTER_UNIT_BACKEND)

typedef struct Tier1SinkIrTestFixture Tier1SinkIrTestFixture;
struct Tier1SinkIrTestFixture
{
    const char* name;
    const char* text;
    uint32_t trees;
    uint32_t moved;
    // The moved root and its anchor (its last reader), by their places in the text; BUSTER_IR_NONE where none moves.
    uint32_t root;
    uint32_t anchor;
};

#define BUSTER_TIER1_SINK_TEST_C(n) "0x000000000000000000000000000000" n

static const Tier1SinkIrTestFixture tier1_sink_ir_test_fixtures[] = {
    {
        // for (p = a; p < a + 16; ) s = s * 3 + *p++: p + 4 moves past the load of p.
        .name = "pointer",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = const.i64 " BUSTER_TIER1_SINK_TEST_C("0f") "\n"
                "  %5 = mul.i64 %0, %4\n"
                "  %6 = store.void %3, %5 align=1\n"
                "  %7 = address.ptr %1 offset=16\n"
                "  %8 = ptrtoint.i64 %7\n"
                "  %9 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %10 = br.void b1\n"
                "b1:\n"
                "  %11 = phi.ptr [%1, b0], [%16, b2]\n"
                "  %12 = phi.i64 [%9, b0], [%21, b2]\n"
                "  %13 = ptrtoint.i64 %11\n"
                "  %14 = icmp.i1 %13, %8 ult\n"
                "  %15 = cbr.void %14, b2, b3\n"
                "b2:\n"
                "  %16 = address.ptr %11 offset=4\n"
                "  %17 = load.i32 %11 align=1\n"
                "  %18 = zext.i64 %17\n"
                "  %19 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %20 = mul.i64 %12, %19\n"
                "  %21 = add.i64 %20, %18\n"
                "  %22 = br.void b1\n"
                "b3:\n"
                "  %23 = ret.void %12\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 16,
        .anchor = 17,
    },
    {
        // Lua's dispatch tail, `i = *(pc++)` with pc an integer: the increment's constant, conversions and address move
        // as one expression past the load, which reads pc through a conversion of its own.
        .name = "dispatch",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = ptrtoint.i64 %1\n"
                "  %7 = const.i64 " BUSTER_TIER1_SINK_TEST_C("10") "\n"
                "  %8 = add.i64 %6, %7\n"
                "  %9 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %10 = br.void b1\n"
                "b1:\n"
                "  %11 = phi.i64 [%6, b0], [%19, b2]\n"
                "  %12 = phi.i64 [%9, b0], [%25, b2]\n"
                "  %13 = icmp.i1 %11, %8 ult\n"
                "  %14 = cbr.void %13, b2, b3\n"
                "b2:\n"
                "  %15 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %16 = inttoptr.ptr %11\n"
                "  %17 = address.ptr %16 + %15 * 4 offset=0\n"
                "  %18 = ptrtoint.i64 %17\n"
                "  %19 = copy.i64 %18\n"
                "  %20 = inttoptr.ptr %11\n"
                "  %21 = load.i32 %20 align=1\n"
                "  %22 = const.i32 " BUSTER_TIER1_SINK_TEST_C("7f") "\n"
                "  %23 = and.i32 %21, %22\n"
                "  %24 = zext.i64 %23\n"
                "  %25 = add.i64 %12, %24\n"
                "  %26 = br.void b1\n"
                "b3:\n"
                "  %27 = ret.void %12\n"
                "}\n",
        .trees = 1,
        .moved = 5,
        .root = 19,
        .anchor = 21,
    },
    {
        // A handler's join of pc's paths (a conditional jump skips a word) is of pc's family: its increment moves.
        .name = "join",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = store.void %3, %0 align=1\n"
                "  %5 = address.ptr %1 offset=16\n"
                "  %6 = store.void %5, %0 align=1\n"
                "  %7 = address.ptr %1 offset=24\n"
                "  %8 = ptrtoint.i64 %7\n"
                "  %9 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %10 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %11 = br.void b1\n"
                "b1:\n"
                "  %12 = phi.ptr [%1, b0], [%26, b4]\n"
                "  %13 = phi.i64 [%9, b0], [%30, b4]\n"
                "  %14 = phi.i64 [%0, b0], [%31, b4]\n"
                "  %15 = ptrtoint.i64 %12\n"
                "  %16 = icmp.i1 %15, %8 ult\n"
                "  %17 = cbr.void %16, b2, b5\n"
                "b2:\n"
                "  %18 = and.i64 %14, %10\n"
                "  %19 = icmp.i1 %18, %9 ne\n"
                "  %20 = cbr.void %19, b3, b4\n"
                "b3:\n"
                "  %21 = address.ptr %12 offset=4\n"
                "  %22 = br.void b4\n"
                "b4:\n"
                "  %23 = phi.ptr [%12, b2], [%21, b3]\n"
                "  %24 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %25 = address.ptr %23 + %24 * 4 offset=0\n"
                "  %26 = copy.ptr %25\n"
                "  %27 = load.i32 %23 align=1\n"
                "  %28 = zext.i64 %27\n"
                "  %29 = xor.i64 %13, %28\n"
                "  %30 = add.i64 %29, %10\n"
                "  %31 = lshr.i64 %14, %10\n"
                "  %32 = br.void b1\n"
                "b5:\n"
                "  %33 = ret.void %13\n"
                "}\n",
        .trees = 1,
        .moved = 3,
        .root = 26,
        .anchor = 27,
    },
    {
        // Lua's OP_TFORCALL fetches inside its handler, then joins its `pc + 1` with the dispatch's pc itself at
        // `l_tforloop`: that join is the target, and pc's own next value comes from pc, not from it. The increment moves.
        .name = "rejoin",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = address.ptr %1 offset=32\n"
                "  %11 = store.void %10, %0 align=1\n"
                "  %12 = address.ptr %1 offset=40\n"
                "  %13 = ptrtoint.i64 %12\n"
                "  %14 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %15 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %16 = br.void b1\n"
                "b1:\n"
                "  %17 = phi.ptr [%1, b0], [%37, b4]\n"
                "  %18 = phi.i64 [%14, b0], [%35, b4]\n"
                "  %19 = phi.i64 [%0, b0], [%36, b4]\n"
                "  %20 = ptrtoint.i64 %17\n"
                "  %21 = icmp.i1 %20, %13 ult\n"
                "  %22 = cbr.void %21, b2, b5\n"
                "b2:\n"
                "  %23 = and.i64 %19, %15\n"
                "  %24 = icmp.i1 %23, %14 ne\n"
                "  %25 = cbr.void %24, b3, b4\n"
                "b3:\n"
                "  %26 = address.ptr %17 offset=4\n"
                "  %27 = load.i32 %17 align=1\n"
                "  %28 = zext.i64 %27\n"
                "  %29 = br.void b4\n"
                "b4:\n"
                "  %30 = phi.ptr [%17, b2], [%26, b3]\n"
                "  %31 = phi.i64 [%14, b2], [%28, b3]\n"
                "  %32 = load.i32 %30 align=1\n"
                "  %33 = zext.i64 %32\n"
                "  %34 = xor.i64 %18, %33\n"
                "  %35 = add.i64 %34, %31\n"
                "  %36 = lshr.i64 %19, %15\n"
                "  %37 = address.ptr %17 offset=8\n"
                "  %38 = br.void b1\n"
                "b5:\n"
                "  %39 = ret.void %18\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 26,
        .anchor = 27,
    },
    {
        // Lua's OP_TFORLOOP after OP_TFORCALL's fetch: the dispatch's increment reads a join of a jump's target and a join
        // of pc and `pc + 1`, so a join of joins of the target's values, a variable index away. The increment moves.
        .name = "nested",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = address.ptr %1 offset=32\n"
                "  %11 = store.void %10, %0 align=1\n"
                "  %12 = address.ptr %1 offset=40\n"
                "  %13 = store.void %12, %4 align=1\n"
                "  %14 = ptrtoint.i64 %12\n"
                "  %15 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %16 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %17 = br.void b1\n"
                "b1:\n"
                "  %18 = phi.ptr [%1, b0], [%38, b6]\n"
                "  %19 = phi.i64 [%15, b0], [%42, b6]\n"
                "  %20 = phi.i64 [%0, b0], [%43, b6]\n"
                "  %21 = ptrtoint.i64 %18\n"
                "  %22 = icmp.i1 %21, %14 ult\n"
                "  %23 = cbr.void %22, b2, b7\n"
                "b2:\n"
                "  %24 = and.i64 %20, %16\n"
                "  %25 = icmp.i1 %24, %15 ne\n"
                "  %26 = cbr.void %25, b3, b4\n"
                "b3:\n"
                "  %27 = address.ptr %18 offset=4\n"
                "  %28 = br.void b4\n"
                "b4:\n"
                "  %29 = phi.ptr [%18, b2], [%27, b3]\n"
                "  %30 = lshr.i64 %20, %16\n"
                "  %31 = and.i64 %30, %16\n"
                "  %32 = icmp.i1 %31, %15 ne\n"
                "  %33 = cbr.void %32, b5, b6\n"
                "b5:\n"
                "  %34 = and.i64 %20, %15\n"
                "  %35 = address.ptr %29 + %34 * 4 offset=0\n"
                "  %36 = br.void b6\n"
                "b6:\n"
                "  %37 = phi.ptr [%29, b4], [%35, b5]\n"
                "  %38 = address.ptr %37 offset=4\n"
                "  %39 = load.i32 %37 align=1\n"
                "  %40 = zext.i64 %39\n"
                "  %41 = xor.i64 %19, %40\n"
                "  %42 = add.i64 %41, %16\n"
                "  %43 = lshr.i64 %20, %16\n"
                "  %44 = br.void b1\n"
                "b7:\n"
                "  %45 = ret.void %19\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 38,
        .anchor = 39,
    },
    {
        // Lua's OP_TFORCALL itself: its pc joins the dispatch's pc with OP_TFORPREP's jump, and `l_tforloop` joins its
        // `pc + 1` with the dispatch's pc: the two joins share it, a join of three values. The increment moves.
        .name = "shared",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = address.ptr %1 offset=32\n"
                "  %11 = store.void %10, %0 align=1\n"
                "  %12 = address.ptr %1 offset=40\n"
                "  %13 = store.void %12, %4 align=1\n"
                "  %14 = ptrtoint.i64 %12\n"
                "  %15 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %16 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %17 = br.void b1\n"
                "b1:\n"
                "  %18 = phi.ptr [%1, b0], [%43, b6], [%47, b7]\n"
                "  %19 = phi.i64 [%15, b0], [%41, b6], [%41, b7]\n"
                "  %20 = phi.i64 [%0, b0], [%42, b6], [%42, b7]\n"
                "  %21 = ptrtoint.i64 %18\n"
                "  %22 = icmp.i1 %21, %14 ult\n"
                "  %23 = cbr.void %22, b2, b8\n"
                "b2:\n"
                "  %24 = and.i64 %20, %16\n"
                "  %25 = icmp.i1 %24, %15 ne\n"
                "  %26 = cbr.void %25, b3, b4\n"
                "b3:\n"
                "  %27 = and.i64 %20, %15\n"
                "  %28 = address.ptr %18 + %27 * 4 offset=0\n"
                "  %29 = br.void b4\n"
                "b4:\n"
                "  %30 = phi.ptr [%18, b2], [%28, b3]\n"
                "  %31 = lshr.i64 %20, %16\n"
                "  %32 = and.i64 %31, %16\n"
                "  %33 = icmp.i1 %32, %15 ne\n"
                "  %34 = cbr.void %33, b5, b6\n"
                "b5:\n"
                "  %35 = address.ptr %30 offset=4\n"
                "  %36 = load.i32 %30 align=1\n"
                "  %37 = br.void b6\n"
                "b6:\n"
                "  %38 = phi.ptr [%18, b4], [%35, b5]\n"
                "  %39 = load.i32 %38 align=1\n"
                "  %40 = zext.i64 %39\n"
                "  %41 = xor.i64 %19, %40\n"
                "  %42 = lshr.i64 %20, %16\n"
                "  %43 = address.ptr %30 offset=8\n"
                "  %44 = and.i64 %41, %16\n"
                "  %45 = icmp.i1 %44, %15 ne\n"
                "  %46 = cbr.void %45, b1, b7\n"
                "b7:\n"
                "  %47 = address.ptr %30 offset=12\n"
                "  %48 = br.void b1\n"
                "b8:\n"
                "  %49 = ret.void %19\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 35,
        .anchor = 36,
    },
    {
        // The same shape around a loop's header, which joins two values: the source the joins share is the loop's, not a
        // dispatch's, so nothing moves.
        .name = "loop",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = address.ptr %1 offset=32\n"
                "  %11 = store.void %10, %0 align=1\n"
                "  %12 = address.ptr %1 offset=40\n"
                "  %13 = store.void %12, %4 align=1\n"
                "  %14 = ptrtoint.i64 %12\n"
                "  %15 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %16 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %17 = br.void b1\n"
                "b1:\n"
                "  %18 = phi.ptr [%1, b0], [%43, b6]\n"
                "  %19 = phi.i64 [%15, b0], [%41, b6]\n"
                "  %20 = phi.i64 [%0, b0], [%42, b6]\n"
                "  %21 = ptrtoint.i64 %18\n"
                "  %22 = icmp.i1 %21, %14 ult\n"
                "  %23 = cbr.void %22, b2, b7\n"
                "b2:\n"
                "  %24 = and.i64 %20, %16\n"
                "  %25 = icmp.i1 %24, %15 ne\n"
                "  %26 = cbr.void %25, b3, b4\n"
                "b3:\n"
                "  %27 = and.i64 %20, %15\n"
                "  %28 = address.ptr %18 + %27 * 4 offset=0\n"
                "  %29 = br.void b4\n"
                "b4:\n"
                "  %30 = phi.ptr [%18, b2], [%28, b3]\n"
                "  %31 = lshr.i64 %20, %16\n"
                "  %32 = and.i64 %31, %16\n"
                "  %33 = icmp.i1 %32, %15 ne\n"
                "  %34 = cbr.void %33, b5, b6\n"
                "b5:\n"
                "  %35 = address.ptr %30 offset=4\n"
                "  %36 = load.i32 %30 align=1\n"
                "  %37 = br.void b6\n"
                "b6:\n"
                "  %38 = phi.ptr [%18, b4], [%35, b5]\n"
                "  %39 = load.i32 %38 align=1\n"
                "  %40 = zext.i64 %39\n"
                "  %41 = xor.i64 %19, %40\n"
                "  %42 = lshr.i64 %20, %16\n"
                "  %43 = address.ptr %30 offset=8\n"
                "  %44 = br.void b1\n"
                "b7:\n"
                "  %45 = ret.void %19\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
    {
        // Lua's OP_JMP, `pc += sJ; i = *(pc++)`: the jump's pc is an address with an index of a dispatch's join, here of
        // three values, defined in a block before the fetch's, as OP_JMP's trap test puts it (#2553). It comes from the
        // phi through the address's base: the increment moves past the load.
        .name = "jump",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = ptrtoint.i64 %8\n"
                "  %11 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %12 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %13 = br.void b1\n"
                "b1:\n"
                "  %14 = phi.ptr [%1, b0], [%22, b3], [%31, b5]\n"
                "  %15 = phi.i64 [%11, b0], [%26, b3], [%26, b5]\n"
                "  %16 = ptrtoint.i64 %14\n"
                "  %17 = icmp.i1 %16, %10 ult\n"
                "  %18 = cbr.void %17, b2, b4\n"
                "b2:\n"
                "  %19 = and.i64 %15, %12\n"
                "  %20 = address.ptr %14 + %19 * 4 offset=0\n"
                "  %21 = br.void b3\n"
                "b3:\n"
                "  %22 = address.ptr %20 offset=4\n"
                "  %23 = load.i32 %20 align=1\n"
                "  %24 = zext.i64 %23\n"
                "  %25 = add.i64 %15, %12\n"
                "  %26 = add.i64 %25, %24\n"
                "  %27 = and.i64 %26, %12\n"
                "  %28 = icmp.i1 %27, %11 ne\n"
                "  %29 = cbr.void %28, b1, b5\n"
                "b4:\n"
                "  %30 = ret.void %15\n"
                "b5:\n"
                "  %31 = address.ptr %14 offset=8\n"
                "  %32 = br.void b1\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 22,
        .anchor = 23,
    },
    {
        // A loop's pointer advanced by a variable amount, its phi a join of two values: the address stays its own, and
        // nothing moves (speedtest1's `zHdr` and `bufpt` spilled other values where it did).
        .name = "stride",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = ptrtoint.i64 %8\n"
                "  %11 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %12 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %13 = br.void b1\n"
                "b1:\n"
                "  %14 = phi.ptr [%1, b0], [%22, b3]\n"
                "  %15 = phi.i64 [%11, b0], [%26, b3]\n"
                "  %16 = ptrtoint.i64 %14\n"
                "  %17 = icmp.i1 %16, %10 ult\n"
                "  %18 = cbr.void %17, b2, b4\n"
                "b2:\n"
                "  %19 = and.i64 %15, %12\n"
                "  %20 = address.ptr %14 + %19 * 4 offset=0\n"
                "  %21 = br.void b3\n"
                "b3:\n"
                "  %22 = address.ptr %20 offset=4\n"
                "  %23 = load.i32 %20 align=1\n"
                "  %24 = zext.i64 %23\n"
                "  %25 = add.i64 %15, %12\n"
                "  %26 = add.i64 %25, %24\n"
                "  %27 = br.void b1\n"
                "b4:\n"
                "  %28 = ret.void %15\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
    {
        // Lua's `startfunc`, laid out after the dispatch loop, which it enters: its pc is loaded from the call's frame, no
        // phi takes that pc, and the loop's phi is a dispatch's join, here of three values (#2553). The first fetch's
        // increment moves past the load of i. The loop's own fetch already loads before it adds.
        .name = "frame",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "  slot $1 size=8 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = stack_addr.ptr $1\n"
                "  %11 = store.void %10, %1 align=1\n"
                "  %12 = ptrtoint.i64 %8\n"
                "  %13 = br.void b2\n"
                "b1:\n"
                "  %14 = phi.ptr [%26, b2], [%21, b1], [%34, b4]\n"
                "  %15 = phi.i64 [%28, b2], [%20, b1], [%28, b4]\n"
                "  %16 = load.i32 %14 align=1\n"
                "  %17 = zext.i64 %16\n"
                "  %18 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %19 = mul.i64 %15, %18\n"
                "  %20 = add.i64 %19, %17\n"
                "  %21 = address.ptr %14 offset=4\n"
                "  %22 = ptrtoint.i64 %21\n"
                "  %23 = icmp.i1 %22, %12 ult\n"
                "  %24 = cbr.void %23, b1, b3\n"
                "b2:\n"
                "  %25 = load.ptr %10 align=1\n"
                "  %26 = address.ptr %25 offset=4\n"
                "  %27 = load.i32 %25 align=1\n"
                "  %28 = zext.i64 %27\n"
                "  %29 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %30 = and.i64 %28, %29\n"
                "  %31 = icmp.i1 %30, %29 ne\n"
                "  %32 = cbr.void %31, b1, b4\n"
                "b3:\n"
                "  %33 = ret.void %20\n"
                "b4:\n"
                "  %34 = address.ptr %1 offset=8\n"
                "  %35 = br.void b1\n"
                "}\n",
        .trees = 1,
        .moved = 1,
        .root = 26,
        .anchor = 27,
    },
    {
        // `startfunc`'s shape, but a phi takes the loaded pc too (the loop's start, read at its exit): pc has a successor
        // that wants its register, and nothing moves.
        .name = "passed",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "  slot $1 size=8 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = stack_addr.ptr $1\n"
                "  %11 = store.void %10, %1 align=1\n"
                "  %12 = ptrtoint.i64 %8\n"
                "  %13 = br.void b2\n"
                "b1:\n"
                "  %14 = phi.ptr [%27, b2], [%22, b1], [%38, b4]\n"
                "  %15 = phi.i64 [%29, b2], [%21, b1], [%29, b4]\n"
                "  %16 = phi.ptr [%26, b2], [%16, b1], [%26, b4]\n"
                "  %17 = load.i32 %14 align=1\n"
                "  %18 = zext.i64 %17\n"
                "  %19 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %20 = mul.i64 %15, %19\n"
                "  %21 = add.i64 %20, %18\n"
                "  %22 = address.ptr %14 offset=4\n"
                "  %23 = ptrtoint.i64 %22\n"
                "  %24 = icmp.i1 %23, %12 ult\n"
                "  %25 = cbr.void %24, b1, b3\n"
                "b2:\n"
                "  %26 = load.ptr %10 align=1\n"
                "  %27 = address.ptr %26 offset=4\n"
                "  %28 = load.i32 %26 align=1\n"
                "  %29 = zext.i64 %28\n"
                "  %30 = const.i64 " BUSTER_TIER1_SINK_TEST_C("01") "\n"
                "  %31 = and.i64 %29, %30\n"
                "  %32 = icmp.i1 %31, %30 ne\n"
                "  %33 = cbr.void %32, b1, b4\n"
                "b3:\n"
                "  %34 = load.i32 %16 align=1\n"
                "  %35 = zext.i64 %34\n"
                "  %36 = add.i64 %21, %35\n"
                "  %37 = ret.void %36\n"
                "b4:\n"
                "  %38 = address.ptr %1 offset=8\n"
                "  %39 = br.void b1\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
    {
        // A pointer loaded before a loop whose phi joins two values, no dispatch's: no register of the phi is known where
        // the pointer is defined, and nothing moves (speedtest1's sqlite3GenerateColumnNames swapped a count at its loop's
        // exit).
        .name = "later",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "  slot $1 size=8 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = not.i64 %0\n"
                "  %5 = store.void %3, %4 align=1\n"
                "  %6 = address.ptr %1 offset=16\n"
                "  %7 = store.void %6, %0 align=1\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %4 align=1\n"
                "  %10 = stack_addr.ptr $1\n"
                "  %11 = store.void %10, %1 align=1\n"
                "  %12 = ptrtoint.i64 %8\n"
                "  %13 = load.ptr %10 align=1\n"
                "  %14 = address.ptr %13 offset=4\n"
                "  %15 = load.i32 %13 align=1\n"
                "  %16 = zext.i64 %15\n"
                "  %17 = br.void b1\n"
                "b1:\n"
                "  %18 = phi.ptr [%14, b0], [%27, b2]\n"
                "  %19 = phi.i64 [%16, b0], [%28, b2]\n"
                "  %20 = ptrtoint.i64 %18\n"
                "  %21 = icmp.i1 %20, %12 ult\n"
                "  %22 = cbr.void %21, b2, b3\n"
                "b2:\n"
                "  %23 = load.i32 %18 align=1\n"
                "  %24 = zext.i64 %23\n"
                "  %25 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %26 = mul.i64 %19, %25\n"
                "  %27 = address.ptr %18 offset=4\n"
                "  %28 = add.i64 %26, %24\n"
                "  %29 = br.void b1\n"
                "b3:\n"
                "  %30 = ret.void %19\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
    {
        // A list walked through `pp = &p->next; p = p->next`: pp's next value reads p, but p's own next value, the load,
        // wants p's register, so nothing moves.
        .name = "list",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "  slot $1 size=8 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = stack_addr.ptr $1\n"
                "  %3 = store.void %1, %0 align=1\n"
                "  %4 = address.ptr %1 offset=16\n"
                "  %5 = address.ptr %1 offset=8\n"
                "  %6 = store.void %5, %4 align=1\n"
                "  %7 = address.ptr %1 offset=32\n"
                "  %8 = address.ptr %1 offset=24\n"
                "  %9 = store.void %8, %7 align=1\n"
                "  %10 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %11 = address.ptr %1 offset=40\n"
                "  %12 = store.void %11, %10 align=1\n"
                "  %13 = br.void b1\n"
                "b1:\n"
                "  %14 = phi.ptr [%1, b0], [%22, b2]\n"
                "  %15 = phi.ptr [%2, b0], [%20, b2]\n"
                "  %16 = ptrtoint.i64 %14\n"
                "  %17 = icmp.i1 %16, %10 ne\n"
                "  %18 = cbr.void %17, b2, b3\n"
                "b2:\n"
                "  %19 = store.void %15, %14 align=1\n"
                "  %20 = address.ptr %14 offset=8\n"
                "  %21 = address.ptr %14 offset=8\n"
                "  %22 = load.ptr %21 align=1\n"
                "  %23 = br.void b1\n"
                "b3:\n"
                "  %24 = load.i64 %2 align=1\n"
                "  %25 = ptrtoint.i64 %15\n"
                "  %26 = add.i64 %24, %25\n"
                "  %27 = ret.void %26\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
    {
        // A bottom-tested walk whose increment's last reader is the comparison its branch takes from right before it.
        .name = "truth",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=64 align=8 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = store.void %1, %0 align=1\n"
                "  %3 = address.ptr %1 offset=8\n"
                "  %4 = store.void %3, %0 align=1\n"
                "  %5 = address.ptr %1 offset=8\n"
                "  %6 = ptrtoint.i64 %5\n"
                "  %7 = const.i64 " BUSTER_TIER1_SINK_TEST_C("00") "\n"
                "  %8 = br.void b1\n"
                "b1:\n"
                "  %9 = phi.ptr [%1, b0], [%14, b1]\n"
                "  %10 = phi.i64 [%7, b0], [%13, b1]\n"
                "  %11 = load.i32 %9 align=1\n"
                "  %12 = zext.i64 %11\n"
                "  %13 = add.i64 %10, %12\n"
                "  %14 = address.ptr %9 offset=4\n"
                "  %15 = ptrtoint.i64 %9\n"
                "  %16 = icmp.i1 %15, %6 ult\n"
                "  %17 = cbr.void %16, b1, b2\n"
                "b2:\n"
                "  %18 = ret.void %13\n"
                "}\n",
        .trees = 0,
        .moved = 0,
        .root = BUSTER_IR_NONE,
        .anchor = BUSTER_IR_NONE,
    },
};

static void tier1_sink_ir_test_fixture(IrOptimizeTest* test, const Tier1SinkIrTestFixture* fixture, Arena* input, Arena* copies, Arena* scratch)
{
    const uint64_t im = input->length;
    const uint64_t cm = copies->length;
    const uint64_t tm = scratch->length;
    char message[192] = { 0 };
    IrFunction vector = { 0 };
    const String8 text = {
        .pointer = (char*)fixture->text,
        .length = strlen(fixture->text),
    };
    const bool parsed = ir_parse(text, input, scratch, &vector).error == IR_PARSE_OK;
    snprintf(message, sizeof(message), "operand sink %s: the fixture parses as complete SSA", fixture->name);
    const bool valid = parsed && ir_verify_complete(&vector, scratch).error == IR_OK;
    ir_optimize_test_expect(test, valid, message);
    Tier1ScheduleIrOriginal original = { 0 };
    const uint32_t n = vector.instruction_count;
    uint32_t* vector_order = valid ? BUSTER_ARENA_PUSH_ARRAY(copies, uint32_t, (uint64_t)n + 1) : 0;
    uint32_t* place = valid ? BUSTER_ARENA_PUSH_ARRAY(copies, uint32_t, (uint64_t)n + 1) : 0;
    const bool copied = valid && vector_order != 0 && place != 0 && tier1_schedule_ir_copy(&vector, copies, &original);
    snprintf(message, sizeof(message), "operand sink %s: the original's copy", fixture->name);
    ir_optimize_test_expect(test, !valid || copied, message);
    if (copied)
    {
        const uint64_t before = scratch->length;
        Tier1SinkIrStats v = { 0 };
        const IrError ve = tier1_schedule_ir_sink(&vector, scratch, vector_order, &v);
        snprintf(message, sizeof(message), "operand sink %s: it sinks and restores scratch", fixture->name);
        ir_optimize_test_expect(test, ve == IR_OK && scratch->length == before, message);
        snprintf(message, sizeof(message), "operand sink %s: %u expressions, %u instructions moved", fixture->name, fixture->trees, fixture->moved);
        ir_optimize_test_expect(test, v.trees == fixture->trees && v.moved == fixture->moved, message);
        if (v.trees != fixture->trees || v.moved != fixture->moved)
        {
            fprintf(stderr, "  operand sink %s: %u expressions, %u moved\n", fixture->name, v.trees, v.moved);
        }
        ir_optimize_test_fold_function(&test->sink_digest, &vector);
        ir_optimize_test_fold(&test->sink_digest, v.trees);
        ir_optimize_test_fold(&test->sink_digest, v.moved);
        // The order is written only when an expression moved.
        ir_optimize_test_fold_bytes(&test->sink_digest, vector_order, v.trees != 0 ? (uint64_t)n * 4 : 0);
        snprintf(message, sizeof(message), "operand sink %s: the order passes the preallocation schedule's reference", fixture->name);
        ir_optimize_test_expect(test, v.trees == 0 || tier1_schedule_ir_verify(&original, &vector, vector_order, place), message);
        snprintf(message, sizeof(message), "operand sink %s: a refusal leaves every instruction in place", fixture->name);
        ir_optimize_test_expect(test, v.trees != 0 || ir_optimize_test_equal(&vector, &original.function), message);
        if (fixture->root != BUSTER_IR_NONE && v.trees != 0)
        {
            // place[old] = new, from the vector path's order.
            for (uint32_t i = 0; i < n; i += 1)
            {
                place[vector_order[i]] = i;
            }
            snprintf(message, sizeof(message), "operand sink %s: the root right after its anchor and its expression's other instructions", fixture->name);
            ir_optimize_test_expect(test, place[fixture->root] == place[fixture->anchor] + fixture->moved && place[fixture->anchor] < fixture->anchor, message);
        }
        snprintf(message, sizeof(message), "operand sink %s: the result is complete SSA", fixture->name);
        ir_optimize_test_expect(test, ir_verify_complete(&vector, scratch).error == IR_OK, message);
        for (uint32_t trial = 0; trial < 260; trial += 1)
        {
            const uint64_t parameter = trial < 256 ? trial : trial == 256 ? UINT64_MAX : trial == 257 ? UINT64_C(1) << 63 : ir_optimize_test_random(test);
            const IrOptimizeExecution old = ir_optimize_test_execute(&original.function, scratch, parameter, trial & 1);
            const IrOptimizeExecution sunk = ir_optimize_test_execute(&vector, scratch, parameter, trial & 1);
            snprintf(message, sizeof(message), "operand sink %s: independently executed values and effects preserved", fixture->name);
            ir_optimize_test_expect(test, old.status == 1 && old.status == sunk.status && old.effects == sunk.effects && old.value == sunk.value, message);
        }
    }
    arena_pop_to(scratch, tm);
    arena_pop_to(copies, cm);
    arena_pop_to(input, im);
}

// #2924: the classification and the readers' scan against their definitions, on random columns of every length to 200
// (the classification) and every range of up to 64 rows at several places (the readers).
static void tier1_sink_ir_test_scans(IrOptimizeTest* test)
{
    IrOptimizeTestScan scan;
    uint64_t pure[4];
    uint64_t barriers[4];
    uint64_t phis[4];
    bool classified = true;
    bool readers = true;
    for (uint32_t round = 0; round < 32; round += 1)
    {
        ir_optimize_test_scan_fill(test, &scan);
        IrFunction f = scan.function;
        for (uint32_t length = round; length <= BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS; length += 33)
        {
            f.instruction_count = length;
            memset(pure, 0xa5, sizeof(pure));
            memset(barriers, 0xa5, sizeof(barriers));
            memset(phis, 0xa5, sizeof(phis));
            tier1_sink_ir_classify(&f, pure, barriers, phis);
            for (uint32_t word = 0; word * 64 < length; word += 1)
            {
                uint64_t member = 0;
                uint64_t cut = 0;
                uint64_t join = 0;
                for (uint32_t i = word * 64; i < length && i < word * 64 + 64; i += 1)
                {
                    member |= (uint64_t)(tier1_sink_ir_operations[f.op[i]] != 0 && tier1_sink_ir_types[f.type[i]] != 0) << (i % 64);
                    cut |= (uint64_t)tier1_schedule_ir_barrier(&f, i) << (i % 64);
                    join |= (uint64_t)(f.op[i] == IR_PHI) << (i % 64);
                }
                classified &= pure[word] == member && barriers[word] == cut && phis[word] == join;
            }
        }
        f.instruction_count = BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS;
        for (uint32_t from = round % 11; from < BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS; from += 29)
        {
            for (uint32_t to = from; to <= BUSTER_IR_OPTIMIZE_TEST_SCAN_ROWS && to - from <= 64; to += 1)
            {
                for (uint32_t value = 0; value < 4; value += 1)
                {
                    uint64_t expected = 0;
                    for (uint32_t j = from; j < to; j += 1)
                    {
                        const uint32_t mask = ir_value_mask(&f, j);
                        const bool reads = ((mask & 1) != 0 && f.a[j] == value) || ((mask & 2) != 0 && f.b[j] == value) || ((mask & 4) != 0 && f.c[j] == value);
                        expected |= (uint64_t)reads << (j - from);
                    }
                    readers &= tier1_sink_ir_readers(&f, from, to, value) == expected;
                }
            }
        }
    }
    ir_optimize_test_expect(test, classified, "the operand sink's classification, against its definition");
    ir_optimize_test_expect(test, readers, "the operand sink's readers' scan, against its definition");
    // The readers' scan reads a, b and c alone because every operation with values in extra is a barrier (#4231).
    bool barred = true;
    for (uint32_t op = 0; op < IR_OP_COUNT; op += 1)
    {
        barred &= ir_operand_more[op] == 0 || tier1_schedule_ir_barriers[op] != 0;
    }
    ir_optimize_test_expect(test, barred, "the operand sink: every operation with values in extra is a barrier");
}

// #4231's fixtures: a value an instruction keeps in extra past its direct operands, a ternary intrinsic's third operand
// or a scatter's stored vector and mask, defined in the span a pass permutes. tier1_schedule_ir_permute, which the sink
// and the pre scheduler share, renamed only a, b, c, phis' incomings and calls' arguments, so that such a value kept its
// old number: another vector of the same type (the pre scheduler's vpermi2b, a wrong result) or a value of another type
// (the sink's, a verifier error). Each fixture runs through its pass, which must move `moved` instructions; the order
// must pass tier1_schedule_ir_verify, which reads every operand, the result be complete SSA and the shared interpreter
// (its vectors the lane model's) give the same value before and after on fixed parameters. They are vector programs,
// which the sink fixtures' scalar executor doesn't run, and they stay out of the sink's digest, which pins #2924's twins'
// results; their counts and the reference pin them instead. The pre scheduler's fixtures (tier1_schedule_ir_test.c, which
// ir_optimize_test.c includes after this file) use the same fixture type and runner.
typedef struct Tier1ScheduleIrExtraFixture Tier1ScheduleIrExtraFixture;
struct Tier1ScheduleIrExtraFixture
{
    const char* name;
    const char* text;
    // The operand sink's (its expressions' instructions), or else the pre scheduler's (the instructions that moved).
    bool sink;
    uint32_t moved;
};

static void tier1_schedule_ir_test_extra(IrOptimizeTest* test, const Tier1ScheduleIrExtraFixture* fixture, Arena* input, Arena* copies, Arena* scratch)
{
    static const uint64_t parameters[] = { 0, 1, 0x5a, 0xff, UINT64_C(0x0123456789abcdef), UINT64_C(1) << 63, UINT64_MAX };
    const uint64_t im = input->length;
    const uint64_t cm = copies->length;
    const uint64_t tm = scratch->length;
    char message[192] = { 0 };
    IrFunction f = { 0 };
    const String8 text = {
        .pointer = (char*)fixture->text,
        .length = strlen(fixture->text),
    };
    const bool parsed = ir_parse(text, input, scratch, &f).error == IR_PARSE_OK;
    snprintf(message, sizeof(message), "extra operands %s: the fixture parses as complete SSA", fixture->name);
    const bool valid = parsed && ir_verify_complete(&f, scratch).error == IR_OK;
    ir_optimize_test_expect(test, valid, message);
    Tier1ScheduleIrOriginal original = { 0 };
    const uint32_t n = f.instruction_count;
    uint32_t* order = valid ? BUSTER_ARENA_PUSH_ARRAY(copies, uint32_t, (uint64_t)n + 1) : 0;
    uint32_t* place = valid ? BUSTER_ARENA_PUSH_ARRAY(copies, uint32_t, (uint64_t)n + 1) : 0;
    const bool copied = valid && order != 0 && place != 0 && tier1_schedule_ir_copy(&f, copies, &original);
    snprintf(message, sizeof(message), "extra operands %s: the original's copy", fixture->name);
    ir_optimize_test_expect(test, !valid || copied, message);
    if (copied)
    {
        IrError error = IR_OK;
        uint32_t moved = 0;
        if (fixture->sink)
        {
            Tier1SinkIrStats stats = { 0 };
            error = tier1_schedule_ir_sink(&f, scratch, order, &stats);
            moved = stats.trees != 0 ? stats.moved : 0;
        }
        else
        {
            Tier1ScheduleIrStats stats = { 0 };
            error = tier1_schedule_ir_function(&f, scratch, order, &stats);
            moved = stats.moved;
        }
        snprintf(message, sizeof(message), "extra operands %s: the pass moves %u instructions", fixture->name, fixture->moved);
        ir_optimize_test_expect(test, error == IR_OK && moved == fixture->moved && scratch->length == tm, message);
        snprintf(message, sizeof(message), "extra operands %s: every operand, extra ones included, renamed to its value's new place", fixture->name);
        ir_optimize_test_expect(test, moved != 0 && tier1_schedule_ir_verify(&original, &f, order, place), message);
        snprintf(message, sizeof(message), "extra operands %s: the result is complete SSA", fixture->name);
        ir_optimize_test_expect(test, ir_verify_complete(&f, scratch).error == IR_OK, message);
        bool same = true;
        for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(parameters); k += 1)
        {
            const InterpreterValue argument = { .low = parameters[k] };
            const InterpreterResult before = ir_optimize_test_simd_run(&original.function, &argument, 1, scratch);
            const InterpreterResult after = ir_optimize_test_simd_run(&f, &argument, 1, scratch);
            same &= before.status == INTERPRETER_OK && after.status == INTERPRETER_OK && before.value.low == after.value.low && before.value.high == after.value.high;
        }
        snprintf(message, sizeof(message), "extra operands %s: interpreted results preserved", fixture->name);
        ir_optimize_test_expect(test, same, message);
    }
    arena_pop_to(scratch, tm);
    arena_pop_to(copies, cm);
    arena_pop_to(input, im);
}

// The sink's #4231 fixtures: a loop's pointer increment moves past the load of its row, which a barrier right after it
// reads in extra, sink.c's `*out++ = __builtin_ia32_vpermi2varqi128(a, idx, *src++)` and a scatter of the row.
static const Tier1ScheduleIrExtraFixture tier1_sink_ir_test_extra_fixtures[] = {
    {
        // The vpermi2b's table (third operand) is the load the increment moves past.
        .name = "sink permute2",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=80 align=16 type=void flags=0x01\n"
                "  slot $1 size=16 align=16 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = intrinsic.v4i32 %0 splat\n"
                "  %3 = vconst.v4i32 0x2d2a2724211e1b1815120f0c09060300\n"
                "  %4 = add.v16i8 %2, %3\n"
                "  %5 = store.void %1, %4 align=1\n"
                "  %6 = vconst.v4i32 0x3633302d2a2724211e1b1815120f0c09\n"
                "  %7 = add.v16i8 %2, %6\n"
                "  %8 = address.ptr %1 offset=16\n"
                "  %9 = store.void %8, %7 align=1\n"
                "  %10 = vconst.v4i32 0x3f3c393633302d2a2724211e1b181512\n"
                "  %11 = add.v16i8 %2, %10\n"
                "  %12 = address.ptr %1 offset=32\n"
                "  %13 = store.void %12, %11 align=1\n"
                "  %14 = vconst.v4i32 0x4845423f3c393633302d2a2724211e1b\n"
                "  %15 = add.v16i8 %2, %14\n"
                "  %16 = address.ptr %1 offset=48\n"
                "  %17 = store.void %16, %15 align=1\n"
                "  %18 = vconst.v4i32 0x0e070019120b041d160f08011a130c05\n"
                "  %19 = address.ptr %1 offset=64\n"
                "  %20 = ptrtoint.i64 %19\n"
                "  %21 = vconst.v4i32 0x00000000000000000000000000000000\n"
                "  %22 = br.void b1\n"
                "b1:\n"
                "  %23 = phi.ptr [%1, b0], [%28, b2]\n"
                "  %24 = phi.v4i32 [%21, b0], [%31, b2]\n"
                "  %25 = ptrtoint.i64 %23\n"
                "  %26 = icmp.i1 %25, %20 ult\n"
                "  %27 = cbr.void %26, b2, b3\n"
                "b2:\n"
                "  %28 = address.ptr %23 offset=16\n"
                "  %29 = load.v4i32 %23 align=1\n"
                "  %30 = intrinsic.v4i32 %2, %18, %29 permute2 0\n"
                "  %31 = xor.v4i32 %24, %30\n"
                "  %32 = br.void b1\n"
                "b3:\n"
                "  %33 = stack_addr.ptr $1\n"
                "  %34 = store.void %33, %24 align=16\n"
                "  %35 = load.i64 %33 align=8\n"
                "  %36 = address.ptr %33 offset=8\n"
                "  %37 = load.i64 %36 align=8\n"
                "  %38 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %39 = mul.i64 %37, %38\n"
                "  %40 = xor.i64 %35, %39\n"
                "  %41 = ret.void %40\n"
                "}\n",
        .sink = true,
        .moved = 1,
    },
    {
        // The scatter's stored vector is that load and its mask a comparison between the increment and the load: both of
        // its extra values move down a place.
        .name = "sink scatter",
        .text = "function (i64) -> i64 {\n"
                "  slot $0 size=80 align=16 type=void flags=0x01\n"
                "  slot $1 size=16 align=16 type=void flags=0x01\n"
                "  slot $2 size=16 align=16 type=void flags=0x01\n"
                "b0:\n"
                "  %0 = param.i64 0\n"
                "  %1 = stack_addr.ptr $0\n"
                "  %2 = intrinsic.v4i32 %0 splat\n"
                "  %3 = vconst.v4i32 0xc2b2ae3585ebca6b7f4a7c159e3779b9\n"
                "  %4 = xor.v4i32 %2, %3\n"
                "  %5 = store.void %1, %4 align=1\n"
                "  %6 = vconst.v4i32 0xfd7046c5d3a2646c165667b127d4eb2f\n"
                "  %7 = add.v4i32 %4, %6\n"
                "  %8 = address.ptr %1 offset=16\n"
                "  %9 = store.void %8, %7 align=1\n"
                "  %10 = mul.v4i32 %7, %7\n"
                "  %11 = address.ptr %1 offset=32\n"
                "  %12 = store.void %11, %10 align=1\n"
                "  %13 = sub.v4i32 %10, %4\n"
                "  %14 = address.ptr %1 offset=48\n"
                "  %15 = store.void %14, %13 align=1\n"
                "  %16 = stack_addr.ptr $1\n"
                "  %17 = vconst.v4i32 0x00000000000000000000000000000000\n"
                "  %18 = store.void %16, %17 align=16\n"
                "  %19 = vconst.v4i32 0x00000001000000030000000000000002\n"
                "  %20 = vconst.v4i32 0x20000000c00000008000000040000000\n"
                "  %21 = address.ptr %1 offset=64\n"
                "  %22 = ptrtoint.i64 %21\n"
                "  %23 = br.void b1\n"
                "b1:\n"
                "  %24 = phi.ptr [%1, b0], [%29, b2]\n"
                "  %25 = phi.v4i32 [%3, b0], [%33, b2]\n"
                "  %26 = ptrtoint.i64 %24\n"
                "  %27 = icmp.i1 %26, %22 ult\n"
                "  %28 = cbr.void %27, b2, b3\n"
                "b2:\n"
                "  %29 = address.ptr %24 offset=16\n"
                "  %30 = vcmp.m8 %25, %20 ult lanes=i32\n"
                "  %31 = load.v4i32 %24 align=1\n"
                "  %32 = scatter.void %16, %19, %31, %30 scale=4 lanes=i32\n"
                "  %33 = add.v4i32 %25, %31\n"
                "  %34 = br.void b1\n"
                "b3:\n"
                "  %35 = stack_addr.ptr $2\n"
                "  %36 = store.void %35, %25 align=16\n"
                "  %37 = load.i64 %16 align=8\n"
                "  %38 = address.ptr %16 offset=8\n"
                "  %39 = load.i64 %38 align=8\n"
                "  %40 = load.i64 %35 align=8\n"
                "  %41 = address.ptr %35 offset=8\n"
                "  %42 = load.i64 %41 align=8\n"
                "  %43 = const.i64 " BUSTER_TIER1_SINK_TEST_C("03") "\n"
                "  %44 = mul.i64 %39, %43\n"
                "  %45 = const.i64 " BUSTER_TIER1_SINK_TEST_C("05") "\n"
                "  %46 = mul.i64 %40, %45\n"
                "  %47 = const.i64 " BUSTER_TIER1_SINK_TEST_C("07") "\n"
                "  %48 = mul.i64 %42, %47\n"
                "  %49 = xor.i64 %37, %44\n"
                "  %50 = xor.i64 %49, %46\n"
                "  %51 = xor.i64 %50, %48\n"
                "  %52 = ret.void %51\n"
                "}\n",
        .sink = true,
        .moved = 1,
    },
};

#undef BUSTER_TIER1_SINK_TEST_C

static void tier1_sink_ir_tests(IrOptimizeTest* test)
{
    tier1_sink_ir_test_scans(test);
    Arena input = arena_reserve(4ull << 20);
    Arena copies = arena_reserve(4ull << 20);
    Arena scratch = arena_reserve(16ull << 20);
    const bool ready = input.base != 0 && copies.base != 0 && scratch.base != 0;
    ir_optimize_test_expect(test, ready, "operand sink fixture arenas");
    for (uint32_t k = 0; ready && k < sizeof(tier1_sink_ir_test_fixtures) / sizeof(tier1_sink_ir_test_fixtures[0]); k += 1)
    {
        tier1_sink_ir_test_fixture(test, &tier1_sink_ir_test_fixtures[k], &input, &copies, &scratch);
    }
    for (uint32_t k = 0; ready && k < BUSTER_ARRAY_LENGTH(tier1_sink_ir_test_extra_fixtures); k += 1)
    {
        tier1_schedule_ir_test_extra(test, &tier1_sink_ir_test_extra_fixtures[k], &input, &copies, &scratch);
    }
    arena_release(&scratch);
    arena_release(&copies);
    arena_release(&input);
}

#endif
