// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unit, negative, complexity & interpreter test suite for Wavefront M1a (#5520, #5523 Opt-2.1, #5524 Opt-3.1/3.2).
// Part of tests/compiler/opt/opt.c, which includes the engine, with BUSTER_WF_OPT_TEST_METRICS, and this file (#5966).
#include <cpuid.h>
#include <time.h>
#include <buster/compiler/opt/ir_text.c>
#include <buster/compiler/opt/interp.c>
#include <buster/compiler/opt/promote.c>
#include <buster/compiler/opt/choose.c>
#include <buster/compiler/opt/hoist.c>

static WfEngine ir_t_eng;
static WfOptCtx ir_t_opt;

static uint64_t wf_test_thread_cpu_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static bool wf_test_parse_verify_and_run(const char* ir_text, const char* entry, const WfInterpVal* args,
                                         uint32_t argc, WfOptInterpResult* out_res, bool expect_verify_ok)
{
    bool ok = false;
    if (out_res != NULL)
    {
        memset(out_res, 0, sizeof(*out_res));
    }
    WfOptModule mod;
    WfOptIrArena vscratch;
    if (wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&vscratch, UINT64_C(4) << 20))
    {
        char perr[256];
        if (!wf_opt_parse_ir(ir_text, strlen(ir_text), &mod, perr, sizeof(perr)))
        {
            fprintf(stderr, "  parse failed: %s\n", perr);
        }
        else
        {
            const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
            if (vr.ok != expect_verify_ok)
            {
                fprintf(stderr, "  verify mismatch: got ok=%d err=%u (%s) expected=%d\n",
                        vr.ok ? 1 : 0, (unsigned)vr.err, vr.msg, expect_verify_ok ? 1 : 0);
            }
            else if (expect_verify_ok && entry != NULL && out_res != NULL)
            {
                (void)wf_opt_interp_run(&mod, entry, args, argc, UINT64_C(2000000), out_res);
                ok = true;
            }
            else
            {
                ok = true;
            }
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static bool wf_test_expect_verify_err(const char* label, const char* ir_text, uint8_t expected_err)
{
    bool ok = false;
    WfOptModule mod;
    WfOptIrArena vscratch;
    if (wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&vscratch, UINT64_C(4) << 20))
    {
        char perr[256];
        if (!wf_opt_parse_ir(ir_text, strlen(ir_text), &mod, perr, sizeof(perr)))
        {
            fprintf(stderr, "FAIL [neg/%s]: parse failed unexpectedly: %s\n", label, perr);
        }
        else
        {
            const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
            if (!vr.ok && vr.err == expected_err)
            {
                ok = true;
            }
            else
            {
                fprintf(stderr, "FAIL [neg/%s]: expected err=%u, got ok=%d err=%u (%s)\n",
                        label, (unsigned)expected_err, vr.ok ? 1 : 0, (unsigned)vr.err, vr.msg);
            }
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static bool wf_test_expect_interp_err(const char* label, const char* ir_text, uint8_t expected_err)
{
    bool ok = false;
    WfOptModule mod;
    WfOptIrArena vscratch;
    if (wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&vscratch, UINT64_C(4) << 20))
    {
        char perr[256];
        if (!wf_opt_parse_ir(ir_text, strlen(ir_text), &mod, perr, sizeof(perr)))
        {
            fprintf(stderr, "FAIL [neg/%s]: parse failed unexpectedly: %s\n", label, perr);
        }
        else
        {
            const WfOptVerifyResult vr = wf_opt_verify_module(&vscratch, &mod);
            if (!vr.ok)
            {
                fprintf(stderr, "FAIL [neg/%s]: indirect verify failed unexpectedly: %s\n", label, vr.msg);
            }
            else
            {
                WfOptInterpResult r;
                (void)wf_opt_interp_run(&mod, "entry", NULL, 0u, 100000u, &r);
                if (!r.ok && r.err == expected_err)
                {
                    ok = true;
                }
                else
                {
                    fprintf(stderr, "FAIL [neg/%s]: expected interp err=%u, got ok=%d err=%u (%s)\n",
                            label, (unsigned)expected_err, r.ok ? 1 : 0, (unsigned)r.err, r.msg);
                }
                wf_opt_interp_result_destroy(&r);
            }
        }
        wf_opt_ir_arena_destroy(&vscratch);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// The binary IR's version: a stored dump of each (#5601)
// ---------------------------------------------------------------------------

// What `wf_opt_b1_test --file F --dump-bin D` wrote for `void f(void) {}` when the format's version was 1, before homes (#5601).
static const char ir_dump_version_1[] =
    "5746495242494e31010000007797774e010000000000000002000000000000000000000001000000000000000000000000000000010000000000000400000000"
    "ffffffff00000000010000000000000000000000000000000000000066000000000000000000000000000c000000000000000000000000000000000000000000"
    "00000100000001000000000000000000000000000000000000000000000000000000000000000000000001000000000000000000000000000000000000000000"
    "00000000000000000000000000004f000000ffffffffffffffffffffffff00000000000000000000000000000000";

// And in version 2, before a function had its features, for `int sum(int n) { int s = 0; while (n > 0) { s += n; n -= 1; } return s; }`.
static const char ir_dump_version_2[] =
    "5746495242494e3102000000691a174a010000000100000004000000000000000000000001000000000000000000000000000000030000000004000400000000"
    "ffffffff000000000100000000000000000000000000000001000000040000000073756d00000000000400000000000000080000000000000001000000010000"
    "000000000000000000040000000c0000000400000004000000000000000000000000000000000000000000000002000000040000000000000004000000000000"
    "0000000000000000000000000001000000ffffffff00000000000000000000000002000000040000000300000000000000000000000200000001000000020000"
    "00ffffffff0100000002000000000000000000000007000000040000000000000002000000010000000300000001000000ffffffff0100000002000000020000"
    "00020000000b000000010000000000000003000000010000000400000000000000ffffffff0000000000000000000000000000000002040000ffffffffffffff"
    "ffffffffff03040000ffffffffffffffffffffffff03040000ffffffffffffffffffffffff4b000000ffffffffffffffffffffffff03040000ffffffffffffff"
    "ffffffffff230100000c00000004000000ffffffff4c0000000500000002000000030000000b0400000d0000000c000000ffffffff03040000ffffffffffffff"
    "ffffffffff0c0400000c00000008000000ffffffff4b000000ffffffffffffffffffffffff4f0000000d000000ffffffffffffffff0000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000000000010000000000000000000000000000000000000000000000000000"
    "00000000000400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000100000000000000000000"
    "00000000000000000000000000000000000000000001000000010000000000000000000000000000000000000000000000000000000000000002000000010000"
    "00010000000100000002000000030000000100000004040000000000000000010000000100000001000000070000000000000009000000";

// And in version 3, with -march=x86-64-v3, when syscall's number was call.helper's.
static const char ir_dump_version_3[] =
    "5746495242494e3103000000f6b87961010000000100000004000000000000000000000001000000000000000000000000000000030000000004000400000000"
    "ffffffff000000000100000000000000000000000000000001000000040000000073756d00000000000400000000000000080000000000000001000000010000"
    "000000000000000000040000000c000000040000000400000000000000000000000000000000000000000000000200000004000000ffff030000000000000000"
    "00040000000000000000000000000000000000000001000000ffffffff0000000000000000000000000200000004000000030000000000000000000000020000"
    "000100000002000000ffffffff0100000002000000000000000000000007000000040000000000000002000000010000000300000001000000ffffffff010000"
    "000200000002000000020000000b000000010000000000000003000000010000000400000000000000ffffffff00000000000000000000000000000000020400"
    "00ffffffffffffffffffffffff03040000ffffffffffffffffffffffff03040000ffffffffffffffffffffffff4b000000ffffffffffffffffffffffff030400"
    "00ffffffffffffffffffffffff230100000c00000004000000ffffffff4c0000000500000002000000030000000b0400000d0000000c000000ffffffff030400"
    "00ffffffffffffffffffffffff0c0400000c00000008000000ffffffff4b000000ffffffffffffffffffffffff4f0000000d000000ffffffffffffffff000000"
    "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001000000000000000000000000000000000000"
    "00000000000000000000000000040000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000010000"
    "00000000000000000000000000000000000000000000000000000000000100000001000000000000000000000000000000000000000000000000000000000000"
    "000200000001000000010000000100000002000000030000000100000004040000000000000000010000000100000001000000070000000000000009000000";

// Version 4 (#6094) of the same function, and behind it of one with a volatile x86.nul that nobody reads and a syscall:
//     long ask(long n) { void* t; long r; __asm__ __volatile__("mov %%fs:0,%0" : "=r"(t));
//                        __asm__ __volatile__("syscall" : "=a"(r) : "a"(n) : "rcx", "r11", "memory"); return r; }
// A build whose structures or numbers have changed under the same version reads other functions. A new version puts its own dump here.
static const char ir_dump_version_4[] =
    "5746495242494e3104000000f173ff91020000000200000008000000000000000000000002000000000000000000000000000000030000000004000400000000"
    "ffffffff00000000010000000000000000000000000000000100000004000000030000000005000401000000ffffffff00000000010000000000000000000000"
    "01000000010000000405000000000000000073756d0061736b000000000004000000000000000800000000000000010000000100000000000000000000000400"
    "00000c000000040000000400000000000000000000000000000000000000000000000200000004000000ffff0300000000000000000004000000000000000000"
    "0000000000000000000001000000ffffffff0000000000000000000000000200000004000000030000000000000000000000020000000100000002000000ffff"
    "ffff0100000002000000000000000000000007000000040000000000000002000000010000000300000001000000ffffffff0100000002000000020000000200"
    "00000b000000010000000000000003000000010000000400000000000000ffffffff0000000000000000000000000000000002040000ffffffffffffffffffff"
    "ffff03040000ffffffffffffffffffffffff03040000ffffffffffffffffffffffff4b000000ffffffffffffffffffffffff03040000ffffffffffffffffffff"
    "ffff230100000c00000004000000ffffffff4c0000000500000002000000030000000b0400000d0000000c000000ffffffff03040000ffffffffffffffffffff"
    "ffff0c0400000c00000008000000ffffffff4b000000ffffffffffffffffffffffff4f0000000d000000ffffffffffffffff0000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000010000000000000000000000000000000000000000000000000000000000"
    "00000400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000100000000000000000000000000"
    "00000000000000000000000000000000000001000000010000000000000000000000000000000000000000000000000000000000000002000000010000000100"
    "00000100000002000000030000000100000004040000000000000000010000000100000001000000070000000000000009000000010000000500000000000000"
    "04000000010000000100000000000000000000000100000001000000050000000000000000000000000000000100000000000000000000000000000000000000"
    "00000000ffff03000000000000000000050000000000000000000000000000000000000000000000000000000000000000000000000000000000000002050000"
    "ffffffffffffffffffffffff5e051000ffffffffffffffffffffffff3007000001000000ffffffffffffffff45050000ffffffffffffffffffffffff4f000000"
    "03000000ffffffffffffffff00000000000000000000000000000000130000000000000000000000000000000000000000000000000000000000000000000000"
    "0100000000000000000000000000000000000000000000000000000000000000";

// Version 5 (#6065), with -march=x86-64-v3 as above. After sum and ask:
//     int dispatch(void) { static void* p = &&hit; goto *p; hit: return 42; }
// An older reader must reject this dump before it can skip the relocation and leave p null.
static const char ir_dump_version_5[] =
    "5746495242494e3105000000283557c204000000020000001f000000080000000100000003000000000000000000000000000000030000000004000400000000"
    "ffffffff00000000010000000000000000000000000000000100000004000000030000000005000401000000ffffffff00000000010000000000000000000000"
    "010000000100000008000000080000000004000402000000ffffffff000000000100000000000000000000000200000000000000110000000d00000002070001"
    "ffffffff000000000800000008000000000000000100000000000000000000000405000000000000000073756d0061736b006469737061746368005f5f77665f"
    "736c6f635f325f3000000000000000000000000000ffffffff020000000100000000000000040000000000000008000000000000000100000001000000000000"
    "0000000000040000000c000000040000000400000000000000000000000000000000000000000000000200000004000000ffff03000000000000000000040000"
    "000000000000000000000000000000000001000000ffffffff000000000000000000000000020000000400000003000000000000000000000002000000010000"
    "0002000000ffffffff0100000002000000000000000000000007000000040000000000000002000000010000000300000001000000ffffffff01000000020000"
    "0002000000020000000b000000010000000000000003000000010000000400000000000000ffffffff0000000000000000000000000000000002040000ffffff"
    "ffffffffffffffffff03040000ffffffffffffffffffffffff03040000ffffffffffffffffffffffff4b000000ffffffffffffffffffffffff03040000ffffff"
    "ffffffffffffffffff230100000c00000004000000ffffffff4c0000000500000002000000030000000b0400000d0000000c000000ffffffff03040000ffffff"
    "ffffffffffffffffff0c0400000c00000008000000ffffffff4b000000ffffffffffffffffffffffff4f0000000d000000ffffffffffffffff00000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000000000000000000100000000000000000000000000000000000000000000"
    "00000000000000000004000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001000000000000"
    "00000000000000000000000000000000000000000000000000010000000100000000000000000000000000000000000000000000000000000000000000020000"
    "00010000000100000001000000020000000300000001000000040400000000000000000100000001000000010000000700000000000000090000000100000005"
    "00000000000000040000000100000001000000000000000000000001000000010000000500000000000000000000000000000001000000000000000000000000"
    "0000000000000000000000ffff030000000000000000000500000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "00000002050000ffffffffffffffffffffffff5e051000ffffffffffffffffffffffff3007000001000000ffffffffffffffff45050000ffffffffffffffffff"
    "ffffff4f00000003000000ffffffffffffffff000000000000000000000000000000001300000000000000000000000000000000000000000000000000000000"
    "0000000000000001000000000000000000000000000000000000000000000000000000000000000200000004000000000000006c000000020000000000000000"
    "00000000000000000000000300000007000000020000000200000000000000000000000000000001000000000000000000000000000000ffff03000000000000"
    "000000040000000000000000000000000000000000000001000000ffffffff000000000000000000000000000000000400000002000000000000000000000001"
    "0000000100000000000000ffffffff0000000001000000000000000000000006000000010000000000000001000000010000000100000001000000ffffffff00"
    "00000000000000000000000000000005070000ffffffffffffffffffffffff3307000000000000ffffffffffffffff03040000ffffffffffffffffffffffff4b"
    "000000ffffffffffffffffffffffff03040000ffffffffffffffffffffffff4f00000004000000ffffffffffffffff4e00000001000000ffffffffffffffff03"
    "0000000000000000000000000000000000000000000000000000000800000000000000000000000000000000000000020000000000000000000000000000002a"
    "00000000000000000000000000000000000000000000000000000000000000000000000100000000000000000000000200000000000000020000000100000001"
    "00000000000000";

static size_t ir_dump_bytes(const char* hex, uint8_t* out)
{
    size_t n = 0u;
    for (const char* p = hex; p[0] != '\0' && p[1] != '\0'; p += 2)
    {
        const char pair[3] = { p[0], p[1], '\0' };
        out[n] = (uint8_t)strtoul(pair, NULL, 16);
        n += 1u;
    }
    return n;
}

static bool test_binary_version(void)
{
    static const char sum[] = "fn @sum(i32) -> i32 [leaf, x86-64-v3, loop_count=1] {\n"
                              "homes [i32, i32]\n"
                              "bb0:\n"
                              "  %0:i32 = param 0\n"
                              "  %1:i32 = iconst 0x0000000000000000\n"
                              "  %2:i32 = iconst 0x0000000000000000\n"
                              "  home_write %h0 = %0\n"
                              "  home_write %h1 = %1\n"
                              "  br bb1#0\n"
                              "bb1:\n"
                              "  %4:i32 = iconst 0x0000000000000000\n"
                              "  %5:i1 = icmp sgt %h0, %4\n"
                              "  cond_br %5, bb2#0, bb3#0\n"
                              "bb2:\n"
                              "  %7:i32 = add %h1, %h0\n"
                              "  %8:i32 = iconst 0x0000000000000001\n"
                              "  %9:i32 = sub %h0, %8\n"
                              "  home_write %h1 = %7\n"
                              "  home_write %h0 = %9\n"
                              "  br bb1#1\n"
                              "bb3:\n"
                              "  ret %h1\n"
                              "}\n";
    static const char ask[] = "fn @ask(i64) -> i64 [acyclic, x86-64-v3, loop_count=0] {\n"
                              "bb0:\n"
                              "  %0:i64 = param 0\n"
                              "  %1:i64 = x86.nul.volatile fs0\n"
                              "  %2:ptr = inttoptr %1\n"
                              "  %3:i64 = syscall (%0)\n"
                              "  ret %3\n"
                              "}\n";
    bool ok = false;
    uint8_t* const bin = (uint8_t*)calloc(1u, 2048u);
    uint8_t* const again = (uint8_t*)calloc(1u, 2048u);
    char* const text = (char*)calloc(1u, 4096u);
    WfOptModule mod;
    WfOptIrArena vs;
    if (bin != NULL && again != NULL && text != NULL && wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20))
    {
        char why[256] = "";
        const char* const old[5] = { ir_dump_version_1, ir_dump_version_2, ir_dump_version_3, ir_dump_version_4, ir_dump_version_5 };
        ok = true;
        for (uint32_t v = 0u; v < 5u; v += 1u)
        {
            char version[16];
            snprintf(version, sizeof(version), "version %u of", v + 1u);
            const bool refused = !wf_opt_load_bin(bin, ir_dump_bytes(old[v], bin), &mod, why, sizeof(why)) && strstr(why, version) != NULL && strstr(why, "only version 6 ") != NULL &&
                                 strstr(why, "wf_opt_b1_test --dump-bin") != NULL;
            if (!refused)
            {
                fprintf(stderr, "FAIL [binary_version]: a dump of version %u must be refused with both versions and the way to a new one, not with '%s'\n", v + 1u, why);
            }
            ok = refused && ok;
        }

        size_t len = ir_dump_bytes(ir_dump_version_5, bin);
        // None of these functions has FENV_ACCESS. Only the version byte outside the checksum changed.
        bin[8] = 6u;
        size_t text_len = 0u;
        size_t again_len = 0u;
        WfInterpVal ten;
        memset(&ten, 0, sizeof(ten));
        ten.ty = WF_IR_TY_I32;
        ten.v.u64 = 10u;
        WfInterpVal nothing; // the number of no system call
        memset(&nothing, 0, sizeof(nothing));
        nothing.ty = WF_IR_TY_I64;
        nothing.v.u64 = 0x1000u;
        WfOptInterpResult result;
        WfOptInterpResult answer;
        WfOptInterpResult jump = { 0 };
        memset(&result, 0, sizeof(result));
        memset(&answer, 0, sizeof(answer));
        snprintf(why, sizeof(why), "loaded");
        const bool same = wf_opt_load_bin(bin, len, &mod, why, sizeof(why)) && wf_opt_verify_module(&vs, &mod).ok && wf_opt_print_ir(&mod, text, 4096u, &text_len) &&
                          strstr(text, sum) != NULL && strstr(text, ask) != NULL && wf_opt_dump_bin(&mod, again, 2048u, &again_len) && again_len == len && memcmp(bin, again, len) == 0 &&
                          wf_opt_interp_run(&mod, "sum", &ten, 1u, 1000u, &result) && (uint32_t)result.ret_u64 == 55u &&
                          wf_opt_interp_run(&mod, "ask", &nothing, 1u, 1000u, &answer) && answer.ret_u64 == (uint64_t)-ENOSYS &&
                          strstr(text, "reloc 0:blockaddr @dispatch bb") != NULL &&
                          wf_opt_interp_run(&mod, "dispatch", NULL, 0u, 1000u, &jump) && jump.ret_u64 == 42u;
        if (!same)
        {
            fprintf(stderr, "FAIL [binary_version]: the stored dump of version 6 has other functions now (%s):\n%s\n", why, text);
        }
        wf_opt_interp_result_destroy(&result);
        wf_opt_interp_result_destroy(&answer);
        wf_opt_interp_result_destroy(&jump);

        // Each refusal has its own reason: the version is read before the checksum, which a dump that is cut short lacks too.
        bin[len - 1u] ^= 1u;
        const bool sum_seen = !wf_opt_load_bin(bin, len, &mod, why, sizeof(why)) && strstr(why, "checksum") != NULL;
        bin[8] = 7u;
        const bool later_seen = !wf_opt_load_bin(bin, len, &mod, why, sizeof(why)) && strstr(why, "version 7 of") != NULL;
        const bool short_seen = !wf_opt_load_bin(bin, 40u, &mod, why, sizeof(why)) && strstr(why, "no dump") != NULL;
        bin[0] ^= 1u;
        const bool other_seen = !wf_opt_load_bin(bin, len, &mod, why, sizeof(why)) && strstr(why, "no dump") != NULL;
        if (!sum_seen || !later_seen || !short_seen || !other_seen)
        {
            fprintf(stderr, "FAIL [binary_version]: refused for another reason: checksum %d, version 7 %d, cut short %d, another file %d\n", sum_seen, later_seen, short_seen, other_seen);
        }
        ok = ok && same && sum_seen && later_seen && short_seen && other_seen;
        if (ok)
        {
            printf("  [binary_version] PASS (version 6 loads, prints and runs a static label jump, versions 1 to 5 are refused with what to do)\n");
        }
        wf_opt_ir_arena_destroy(&vs);
        wf_opt_mod_destroy(&mod);
    }
    free(bin);
    free(again);
    free(text);
    return ok;
}

// ---------------------------------------------------------------------------
// What a function's target has (#6125): in the text form, in a dump, and what the verifier refuses without it
// ---------------------------------------------------------------------------

// A function's features come back as they were, from its text and from a dump. READ is what the text says, SHOWN what is printed.
static bool ir_features_come_back(const char* read, const char* shown, uint64_t isa)
{
    bool ok = false;
    char src[256];
    char want[256];
    char text[1024] = "";
    char perr[256] = "";
    static uint8_t bin[4096];
    size_t text_len = 0u;
    size_t bin_len = 0u;
    WfOptModule mod;
    snprintf(src, sizeof(src), "fn @f() -> void [auto%s%s] {\nbb0:\n  ret\n}\n", read[0] != '\0' ? ", " : "", read);
    snprintf(want, sizeof(want), "fn @f() -> void [acyclic, leaf, %s%sloop_count=0] {", shown, shown[0] != '\0' ? ", " : "");
    if (wf_opt_mod_init(&mod, UINT64_C(8) << 20))
    {
        ok = wf_opt_parse_ir(src, strlen(src), &mod, perr, sizeof(perr)) && mod.funcs[0].isa == isa && wf_opt_dump_bin(&mod, bin, sizeof(bin), &bin_len) &&
             wf_opt_load_bin(bin, bin_len, &mod, perr, sizeof(perr)) && mod.funcs[0].isa == isa && wf_opt_print_ir(&mod, text, sizeof(text), &text_len) && strstr(text, want) != NULL;
        wf_opt_mod_destroy(&mod);
    }
    if (!ok)
    {
        fprintf(stderr, "FAIL [function_features]: '%s' must be %#llx and print as '%s': %s\n%s\n", read, (unsigned long long)isa, want, perr, text);
    }
    return ok;
}

static bool test_function_features(void)
{
    const uint64_t v3 = BUSTER_WF_ISA_MASK_V3;
    const uint64_t v4 = BUSTER_WF_ISA_MASK_V4;
    char hex[32];
    snprintf(hex, sizeof(hex), "isa=0x%016llx", (unsigned long long)(v3 & ~BUSTER_WF_ISA_FMA));
    bool ok = ir_features_come_back("", "", BUSTER_WF_ISA_MASK_X86_64);
    ok = ir_features_come_back("x86-64-v2", "x86-64-v2", BUSTER_WF_ISA_MASK_V2) && ok;
    ok = ir_features_come_back("x86-64-v3", "x86-64-v3", v3) && ok;
    ok = ir_features_come_back("x86-64-v4", "x86-64-v4", v4) && ok;
    ok = ir_features_come_back("znver5", "znver5", BUSTER_WF_ISA_MASK_ZNVER5) && ok;
    ok = ir_features_come_back(hex, hex, v3 & ~BUSTER_WF_ISA_FMA) && ok;
    ok = ir_features_come_back("isa=0", "isa=0x0000000000000000", 0u) && ok;

    // A value, a parameter or a home needs its register: 32 bytes AVX2, 64 all that x86-64-v4 has of AVX-512, and so does a mask of any size.
    // Without a part of that, an operation on the vectors that are left is as good as with it.
    static const struct
    {
        uint64_t lacks;
        const char* name;
    } without[] = {
        { 0u, "nothing" },
        { BUSTER_WF_ISA_FMA, "FMA" },
        { BUSTER_WF_ISA_AVX, "AVX" },
        { BUSTER_WF_ISA_AVX2, "AVX2" },
        { BUSTER_WF_ISA_AVX512F, "AVX512F" },
        { BUSTER_WF_ISA_AVX512BW, "AVX512BW" },
        { BUSTER_WF_ISA_AVX512CD, "AVX512CD" },
        { BUSTER_WF_ISA_AVX512DQ, "AVX512DQ" },
        { BUSTER_WF_ISA_AVX512VL, "AVX512VL" },
    };
    static const char* const places[3] = {
        "extern fn @g(ptr) -> void\nfn @f(ptr) -> void [auto, isa=%1$#llx] {\nbb0:\n  %%0:ptr = param 0\n  %%1:%2$s = load %%0 align 1 alias 0\n  %%2:%2$s = vec.bin %3$s %%1, %%1 imm 0\n  store %%0, %%2 align 1 alias 0\n  ret\n}\n",
        "fn @f(ptr, %2$s) -> void [auto, isa=%1$#llx] {\nbb0:\n  %%0:ptr = param 0\n  ret\n}\n",
        "fn @f(ptr) -> void [auto, isa=%#llx] {\nhomes [%s]\nbb0:\n  ret\n}\n",
    };
    uint32_t refused = 0u;
    uint32_t accepted = 0u;
    for (uint32_t i = 0u; i < sizeof(without) / sizeof(without[0]); i += 1u)
    {
        for (uint32_t place = 0u; place < 3u; place += 1u)
        {
            // A mask is no parameter anywhere.
            for (uint32_t k = 0u; k < (place == 1u ? 3u : 7u); k += 1u)
            {
                static const char* const types[7] = { "v128", "v256", "v512", "k8", "k16", "k32", "k64" };
                char ir[512];
                char label[64];
                // 128-bit vectors are SSE2's, and those of 32 bytes ask nothing of AVX-512.
                const bool fits = k == 0u || i < 2u || (k == 1u && i >= 4u);
                snprintf(ir, sizeof(ir), places[place], (unsigned long long)(v4 & ~without[i].lacks), types[k], k < 3u ? "pxor" : "mask.xor");
                snprintf(label, sizeof(label), "%s_without_%s_%u", types[k], without[i].name, place);
                ok = (fits ? wf_test_parse_verify_and_run(ir, NULL, NULL, 0u, NULL, true) : wf_test_expect_verify_err(label, ir, WF_VERIFY_ERR_FEATURES)) && ok;
                refused += fits ? 0u : 1u;
                accepted += fits ? 1u : 0u;
            }
        }
    }
    // Whether an argument is unnamed isn't in the row, and an unnamed vector of more than 16 bytes goes in memory.
    static const struct
    {
        const char* name;
        const char* rows;
        uint8_t err; // 0: it is accepted
    } calls[] = {
        { "wide_named", "  %1:v256 = load %0 align 1 alias 0\n  call @g(%1)\n", 0u },
        { "wide_maybe_unnamed", "  %1:v256 = load %0 align 1 alias 0\n  call @g(%1) variadic\n", WF_VERIFY_ERR_CALL_SIGNATURE },
        { "wider_maybe_unnamed", "  %1:v512 = load %0 align 1 alias 0\n  call @g(%0, %1) variadic\n", WF_VERIFY_ERR_CALL_SIGNATURE },
        { "wide_through_a_pointer", "  %1:v256 = load %0 align 1 alias 0\n  call.ind %0(%0, %1) variadic\n", WF_VERIFY_ERR_CALL_SIGNATURE },
        { "narrow_maybe_unnamed", "  %1:v128 = load %0 align 1 alias 0\n  call @g(%1) variadic\n", 0u },
        { "va_arg_narrow", "  %1:v128 = va_arg %0\n", 0u },
        { "va_arg_wide", "  %1:v256 = va_arg %0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "va_arg_wider", "  %1:v512 = va_arg %0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
    };
    for (uint32_t i = 0u; i < sizeof(calls) / sizeof(calls[0]); i += 1u)
    {
        char ir[512];
        snprintf(ir, sizeof(ir), "extern fn @g(...) -> void\nfn @f(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:ptr = param 0\n%s  ret\n}\n", calls[i].rows);
        ok = (calls[i].err == 0u ? wf_test_parse_verify_and_run(ir, NULL, NULL, 0u, NULL, true) : wf_test_expect_verify_err(calls[i].name, ir, calls[i].err)) && ok;
        refused += calls[i].err != 0u ? 1u : 0u;
        accepted += calls[i].err != 0u ? 0u : 1u;
    }
    if (ok)
    {
        printf("  [function_features] PASS (seven sets come back from text and dump, %u places without a register for their vector or mask, or its passing, refused, %u neighbours accepted)\n", refused, accepted);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 1: Canonical Textual IR Roundtrip & Neutral Binary Dump + CRC32C (#5523/#5524)
// ---------------------------------------------------------------------------
static bool test_ir_roundtrip_and_binary(void)
{
    bool ok = false;
    const char* const src =
        "; wf_opt_ir v1\n"
        "extern fn @printf(ptr, ...) -> i32\n"
        "extern global @stdout\n"
        "extern global @e_tls tls\n"
        "global @g_ro rodata align 16 size 4 = hex \"deadbeef\"\n"
        "global @g_fp data align 8 size 8 = hex \"0000000000000000\" reloc 0:@target_fn+0\n"
        "global @labels data align 8 size 8 = hex \"0000000000000000\" reloc 0:blockaddr @destination bb1\n"
        "global @g_bss bss align 8 size 16\n"
        "global @g_tls bss align 4 size 4 static tls\n"
        "\n"
        "fn @destination() -> void [auto] {\n"
        "bb0:\n  br bb1\n"
        "bb1 [addr_taken]:\n  ret\n}\n"
        "fn @target_fn(i64) -> i64 [static, acyclic, leaf, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = iconst 0x0000000000000007\n"
        "  %2:i64 = add.wrap %0, %1\n"
        "  ret %2\n"
        "}\n"
        "\n"
        "extern fn @make(agg 16, i8, ...) -> agg\n"
        "\n"
        "fn @aggregates(agg 16, i16, ptr) -> agg 24 in_memory [auto] {\n"
        "bb0:\n"
        "  %0:agg = param 0 size 16 abi 8\n"
        "  %1:i16 = param 1\n"
        "  %2:ptr = param 2\n"
        "  %3:i8 = trunc %1\n"
        "  %4:agg = va_arg %2 size 12 abi 9\n"
        "  %5:agg = call @make(%0, %3, %4) variadic signed 1 abi 24:2, 16:8, 12:9\n"
        "  %6:i16 = call.ind %2(%1, %5) signed 1 abi 24:2\n"
        "  ret %5 abi 2\n"
        "}\n"
        "\n"
        "fn @narrow(i16) -> i16 [auto] {\n"
        "bb0:\n"
        "  %0:i16 = param 0\n"
        "  ret %0 signed\n"
        "}\n"
        "\n"
        "fn @all_types(i32, agg 16) -> f64 [auto] {\n"
        "bb0:\n"
        "  %0:i32 = param 0\n"
        "  %1:agg = param 1 size 16\n"
        "  %2:f64 = fconst 0x8000000000000000\n"
        "  %3:f64 = fconst 0x7ff8000000001234\n"
        "  %4:f80 = fconst 0x8000000000000000 0x0000000000003fff\n"
        "  %5:i64 = iconst 0x0000000000000001\n"
        "  %6:i64 = iconst 0x0000000000000002\n"
        "  %7:i128 = i128.make %5, %6\n"
        "  %8:i64 = i128.hi %7\n"
        "  %9:ptr = alloca size 16 align 8\n"
        "  agg.store %9, %1 size 16 align 8 alias 16\n"
        "  %10:i32 = iconst 0\n"
        "  br_table %0, default bb3 [0 => bb1, 1 => bb2]\n"
        "bb1:\n"
        "  %11:i32 = iconst 10\n"
        "  br bb4\n"
        "bb2:\n"
        "  %12:i32 = iconst 20\n"
        "  br bb4\n"
        "bb3:\n"
        "  %13:i32 = iconst 30\n"
        "  br bb4\n"
        "bb4:\n"
        "  %14:i32 = phi %11, %12, %13\n"
        "  %15:f64 = sitofp %14\n"
        "  %16:f64 = fadd.fp_off %15, %2\n"
        "  %17:i1 = fcmp uno %3, %16\n"
        "  %18:f64 = select %17, %16, %2\n"
        "  ret %18\n"
        "}\n"
        "\n"
        "fn @homes_loop(i64) -> i64 [auto] {\n"
        "  homes [i64, i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = iconst 0\n"
        "  %2:i64 = iconst 1\n"
        "  home_write %h0 = %0\n"
        "  home_write %h1 = %1\n"
        "  home_write %h2 = %2\n"
        "  br bb1\n"
        "bb1:\n"
        "  %3:i64 = iconst 0\n"
        "  %4:i1 = icmp sgt %h0, %3\n"
        "  cond_br %4, bb2, bb3\n"
        "bb2:\n"
        "  %5:i64 = iconst 1\n"
        "  %6:i64 = sub.wrap %h0, %5\n"
        "  %7:i64 = add.wrap %h1, %h2\n"
        "  home_write %h0 = %6\n"
        "  home_write %h1 = %h2\n"
        "  home_write %h2 = %7\n"
        "  br bb1\n"
        "bb3:\n"
        "  ret %h1\n"
        "}\n";

    WfOptModule m0;
    WfOptModule m1;
    WfOptModule m2;
    WfOptIrArena vs;
    char* text1 = (char*)calloc(1u, 65536u);
    char* text2 = (char*)calloc(1u, 65536u);
    char* text3 = (char*)calloc(1u, 65536u);
    uint8_t* bin = (uint8_t*)calloc(1u, 262144u);
    if (text1 != NULL && text2 != NULL && text3 != NULL && bin != NULL &&
        wf_opt_mod_init(&m0, UINT64_C(16) << 20) && wf_opt_mod_init(&m1, UINT64_C(16) << 20) &&
        wf_opt_mod_init(&m2, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20))
    {
        char perr[256];
        size_t l1 = 0u;
        size_t l2 = 0u;
        size_t l3 = 0u;
        size_t blen = 0u;
        const uint32_t gen0 = m0.arena.generation;
        if (wf_opt_parse_ir(src, strlen(src), &m0, perr, sizeof(perr)))
        {
            const uint32_t gen1 = m0.arena.generation;
            const WfOptVerifyResult v0 = wf_opt_verify_module(&vs, &m0);
            if (!v0.ok)
            {
                fprintf(stderr, "FAIL [roundtrip]: v0 failed: %s\n", v0.msg);
            }
            else if (gen1 <= gen0)
            {
                fprintf(stderr, "FAIL [roundtrip]: arena generation did not advance on reset\n");
            }
            else if (!wf_opt_print_ir(&m0, text1, 65536u, &l1) ||
                     !wf_opt_parse_ir(text1, l1, &m1, perr, sizeof(perr)) ||
                     !wf_opt_print_ir(&m1, text2, 65536u, &l2))
            {
                fprintf(stderr, "FAIL [roundtrip]: text roundtrip failed: %s\n", perr);
            }
            else if (strstr(text1, "variadic signed 1 abi 24:2, 16:8, 12:9\n") == NULL || strstr(text1, " signed 1 abi 24:2\n") == NULL ||
                     strstr(text1, " size 12 abi 9\n") == NULL || strstr(text1, " size 16 abi 8\n") == NULL ||
                     strstr(text1, "ret %5 abi 2\n") == NULL || strstr(text1, "-> agg 24 in_memory [") == NULL || strstr(text1, "ret %0 signed\n") == NULL)
            {
                fprintf(stderr, "FAIL [roundtrip]: a call, a parameter or a return lost how it is passed\n");
            }
            else if (strstr(text1, "reloc 0:blockaddr @destination bb1\n") == NULL)
            {
                fprintf(stderr, "  roundtrip: missing static block address\n");
            }
            else if (strstr(text1, "@e_tls tls\n") == NULL || strstr(text1, "@g_tls bss align 4 size 4 static tls\n") == NULL)
            {
                fprintf(stderr, "FAIL [roundtrip]: thread-local symbols lost their mark\n");
            }
            else if (strstr(text1, "homes [i64, i64, i64]\n") == NULL || strstr(text1, "  home_write %h1 = %h2\n") == NULL)
            {
                fprintf(stderr, "FAIL [roundtrip]: homes or home_write lost in canonical text\n");
            }
            else if (l1 != l2 || memcmp(text1, text2, l1) != 0)
            {
                fprintf(stderr, "FAIL [roundtrip]: canonical text not byte-identical after roundtrip\n");
            }
            else if (!wf_opt_dump_bin(&m0, bin, 262144u, &blen) || !wf_opt_load_bin(bin, blen, &m2, perr, sizeof(perr)))
            {
                fprintf(stderr, "FAIL [roundtrip]: neutral binary dump/load failed: %s\n", perr);
            }
            else
            {
                const WfOptVerifyResult v1 = wf_opt_verify_module(&vs, &m1);
                const WfOptVerifyResult v2 = wf_opt_verify_module(&vs, &m2);
                const bool p3 = wf_opt_print_ir(&m2, text3, 65536u, &l3);
                // Interpret Homes IR (fib(10) = 55) directly and after wf_opt_homes_to_ssa materialization.
                WfInterpVal ha;
                memset(&ha, 0, sizeof(ha));
                ha.ty = WF_IR_TY_I64;
                ha.v.u64 = 10u;
                WfOptInterpResult hr_home;
                WfOptInterpResult hr_ssa;
                memset(&hr_home, 0, sizeof(hr_home));
                memset(&hr_ssa, 0, sizeof(hr_ssa));
                (void)wf_opt_interp_run(&m2, "homes_loop", &ha, 1u, 100000u, &hr_home);
                bool hts_ok = false;
                if (m2.func_count > 0u)
                {
                    const uint32_t hfi = m2.func_count - 1u;
                    const WfOptFunc saved_fn = m2.funcs[hfi];
                    WfOptFunc ssa_fn;
                    if (wf_opt_homes_to_ssa(&m2.arena, &saved_fn, &ssa_fn))
                    {
                        m2.funcs[hfi] = ssa_fn;
                        const WfOptVerifyResult v_ssa = wf_opt_verify_func(&vs, &m2, hfi);
                        (void)wf_opt_interp_run(&m2, "homes_loop", &ha, 1u, 100000u, &hr_ssa);
                        hts_ok = v_ssa.ok && ssa_fn.home_count == 0u && ssa_fn.home_write_count == 0u &&
                                 hr_ssa.ok && hr_ssa.ret_u64 == 55u;
                        m2.funcs[hfi] = saved_fn;
                    }
                }
                // Corrupt 1 bit in binary payload -> hardware CRC32C MUST reject!
                bin[blen - 1u] ^= 0x01u;
                const bool bad_crc_rejected = !wf_opt_load_bin(bin, blen, &m2, perr, sizeof(perr));
                if (!v1.ok || !v2.ok || !p3 || l1 != l3 || memcmp(text1, text3, l1) != 0 || !bad_crc_rejected ||
                    !hr_home.ok || hr_home.ret_u64 != 55u || !hts_ok)
                {
                    fprintf(stderr, "FAIL [roundtrip]: binary/homes check failed (v1=%d v2=%d crc=%d home=%llu hts=%d ssa=%llu)\n",
                            v1.ok ? 1 : 0, v2.ok ? 1 : 0, bad_crc_rejected ? 1 : 0,
                            (unsigned long long)hr_home.ret_u64, hts_ok ? 1 : 0, (unsigned long long)hr_ssa.ret_u64);
                }
                else
                {
                    printf("  [opt2_1_roundtrip_and_binary] PASS (text=%zu B, bin=%zu B, CRC32C tamper caught, homes+SSA fib(10)=55)\n",
                           l1, blen);
                    ok = true;
                }
                wf_opt_interp_result_destroy(&hr_home);
                wf_opt_interp_result_destroy(&hr_ssa);
            }
        }
        else
        {
            fprintf(stderr, "FAIL [roundtrip]: parse error: %s\n", perr);
        }
        wf_opt_ir_arena_destroy(&vs);
        wf_opt_mod_destroy(&m2);
        wf_opt_mod_destroy(&m1);
        wf_opt_mod_destroy(&m0);
    }
    free(text1);
    free(text2);
    free(text3);
    free(bin);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 1b: Opcode-row text remap and table-driven verifier controls (#5679)
// ---------------------------------------------------------------------------
static bool test_opcode_row_consumers(void)
{
    bool ok = false;
    // Sparse %IDs make the parser remap non-identity: %0 maps to dense iid 1, %2 maps to dense iid 5.
    // The br_table default block bb2 and default edge #0 collide with those IDs; they must stay branch fields.
    const char* const src =
        "fn @row_consumers(i32) -> i32 [auto] {\n"
        "bb0:\n"
        "  nop\n"
        "  %0:i32 = param 0\n"
        "  %5:i32 = iconst 0x0000000000000001\n"
        "  %7:i1 = icmp eq %0, %5\n"
        "  br_table %0, default bb2#0 [0 => bb1#0]\n"
        "bb1:\n"
        "  %2:i32 = iconst 0x0000000000000010\n"
        "  br bb3#0\n"
        "bb2:\n"
        "  %11:i32 = iconst 0x0000000000000020\n"
        "  br bb3#1\n"
        "bb3:\n"
        "  %13:i32 = phi2 %2, %11\n"
        "  %15:i32 = select %7, %13, %5\n"
        "  ret %15\n"
        "}\n";
    const char* const bad_src =
        "fn @row_bad_operand(i32) -> i32 [auto] {\n"
        "bb0:\n"
        "  %0:i32 = param 0\n"
        "  %1:i64 = sext %0\n"
        "  %2:i32 = add %0, %1\n"
        "  ret %2\n"
        "}\n";
    WfOptModule m0;
    WfOptModule m1;
    WfOptIrArena vs;
    char* text1 = (char*)calloc(1u, 65536u);
    char* text2 = (char*)calloc(1u, 65536u);
    if (text1 != NULL && text2 != NULL &&
        wf_opt_mod_init(&m0, UINT64_C(16) << 20) && wf_opt_mod_init(&m1, UINT64_C(16) << 20) &&
        wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20))
    {
        char perr[256];
        size_t l1 = 0u;
        size_t l2 = 0u;
        if (wf_opt_parse_ir(src, strlen(src), &m0, perr, sizeof(perr)))
        {
            const WfOptVerifyResult v0 = wf_opt_verify_module(&vs, &m0);
            const WfOptFunc* const fn = &m0.funcs[0];
            const WfOptInst* const term = &fn->insts[fn->blocks[0].inst_off + fn->blocks[0].inst_count - 1u];
            const WfOptInst* const sel = &fn->insts[10];
            const bool fields_ok = v0.ok && fn->block_count == 4u && term->op == WF_IR_OP_BR_TABLE &&
                                   term->op0 == 1u && term->op1 == 2u && term->op2 == 0u &&
                                   sel->op == WF_IR_OP_SELECT && sel->op0 == 3u && sel->op1 == 9u &&
                                   sel->op2 == 2u;
            if (!fields_ok)
            {
                fprintf(stderr, "FAIL [opcode_rows]: row consumers failed (v0=%d op=%u br=%u/%u/%u select=%u/%u/%u): %s\n",
                        v0.ok ? 1 : 0, (unsigned)term->op, term->op0, term->op1, term->op2,
                        (unsigned)sel->op0, (unsigned)sel->op1, (unsigned)sel->op2, v0.msg);
            }
            else if (!wf_opt_print_ir(&m0, text1, 65536u, &l1) ||
                     !wf_opt_parse_ir(text1, l1, &m1, perr, sizeof(perr)) ||
                     !wf_opt_print_ir(&m1, text2, 65536u, &l2))
            {
                fprintf(stderr, "FAIL [opcode_rows]: text roundtrip failed: %s\n", perr);
            }
            else if (l1 != l2 || memcmp(text1, text2, l1) != 0)
            {
                fprintf(stderr, "FAIL [opcode_rows]: canonical text not byte-identical after roundtrip\n");
            }
            else
            {
                const WfOptVerifyResult v1 = wf_opt_verify_module(&vs, &m1);
                WfInterpVal arg0;
                WfInterpVal arg1;
                memset(&arg0, 0, sizeof(arg0));
                memset(&arg1, 0, sizeof(arg1));
                arg0.ty = WF_IR_TY_I32;
                arg0.v.u64 = 0u;
                arg1.ty = WF_IR_TY_I32;
                arg1.v.u64 = 1u;
                WfOptInterpResult r0;
                WfOptInterpResult r1;
                const bool run0 = wf_opt_interp_run(&m0, "row_consumers", &arg0, 1u, 100000u, &r0) &&
                                  r0.ok && r0.ret_u64 == 1u;
                const bool run1 = wf_opt_interp_run(&m0, "row_consumers", &arg1, 1u, 100000u, &r1) &&
                                  r1.ok && r1.ret_u64 == 0x20u;
                wf_opt_interp_result_destroy(&r0);
                wf_opt_interp_result_destroy(&r1);
                const bool bad_ok =
                    wf_test_expect_verify_err("row_operand_type_mismatch", bad_src, WF_VERIFY_ERR_TYPE_MISMATCH);
                if (!v1.ok || !run0 || !run1 || !bad_ok)
                {
                    fprintf(stderr, "FAIL [opcode_rows]: v1=%d run0=%d run1=%d bad_type_control=%d\n",
                            v1.ok ? 1 : 0, run0 ? 1 : 0, run1 ? 1 : 0, bad_ok ? 1 : 0);
                }
                else
                {
                    printf("  [opt2_1_opcode_row_consumers] PASS (3-value select + br_table block/edge remap + bad operand type)\n");
                    ok = true;
                }
            }
        }
        else
        {
            fprintf(stderr, "FAIL [opcode_rows]: parse error: %s\n", perr);
        }
        wf_opt_ir_arena_destroy(&vs);
        wf_opt_mod_destroy(&m1);
        wf_opt_mod_destroy(&m0);
    }
    free(text1);
    free(text2);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 2: 2-Tier SSA Builder (#4337 Irreducible Loop Fix) + Acyclic/Leaf Fast Path
// ---------------------------------------------------------------------------
static bool test_ssa_builder_2tier_and_4337_irreducible(void)
{
    bool ok = false;
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vs;
    if (wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ssa_init(&ssa, UINT64_C(8) << 20) &&
        wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20))
    {
        ok = true;
        // 2A: Irreducible 2-entry cycle with both Tier-1 SSA local (x) and Tier-2 addr-taken local (y)!
    //   bb0: x = 1; y = 10; if (p0 == 0) goto bb1 else goto bb2
    //   bb1: x = x + 3; y = y + 1; if (x < 10) goto bb2 else goto bb3
    //   bb2: x = x + 2; if (x < 10) goto bb1 else goto bb3
    //   bb3: return x + y
    const uint32_t sym_irr = wf_opt_mod_add_sym(&mod, "irr_loop", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
    const uint8_t ptys[1] = { WF_IR_TY_I64 };
    if (!wf_opt_ssa_begin_func(&ssa, 16u, 128u, 16u))
    {
        ok = false;
    }
    else
    {
        const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
        const uint32_t bb1 = wf_opt_ssa_new_block(&ssa);
        const uint32_t bb2 = wf_opt_ssa_new_block(&ssa);
        const uint32_t bb3 = wf_opt_ssa_new_block(&ssa);
        wf_opt_ssa_set_block(&ssa, bb0);
        const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                            BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t v_x = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u); // Tier 1 SSA!
        const uint32_t v_y = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, true, false, 8u, 8u);  // Tier 2 addr-taken ALLOCA!
        const uint32_t c0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                            BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t c1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                            BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 1u, 0u, 0u);
        const uint32_t c2 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                            BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 2u, 0u, 0u);
        const uint32_t c3 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                            BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 3u, 0u, 0u);
        const uint32_t c10 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                             BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 10u, 0u, 0u);
        (void)wf_opt_ssa_write_var(&ssa, v_x, c1, 0u, 0u);
        (void)wf_opt_ssa_write_var(&ssa, v_y, c10, 0u, 3u);
        const uint32_t cmp0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, p0, c0, BUSTER_WF_IR_VAL_NONE,
                                              wf_ir_aux_pack(WF_IR_ICMP_EQ, 0u), 0u, 0u);
        (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cmp0, bb1, bb2, 0u, 0u, 0u);

        wf_opt_ssa_set_block(&ssa, bb1);
        const uint32_t rx1 = wf_opt_ssa_read_var(&ssa, v_x, 0u, 0u);
        const uint32_t nx1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                             rx1, c3, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_opt_ssa_write_var(&ssa, v_x, nx1, 0u, 0u);
        const uint32_t ry1 = wf_opt_ssa_read_var(&ssa, v_y, 0u, 3u);
        const uint32_t ny1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                             ry1, c1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_opt_ssa_write_var(&ssa, v_y, ny1, 0u, 3u);
        const uint32_t cmp1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, nx1, c10, BUSTER_WF_IR_VAL_NONE,
                                              wf_ir_aux_pack(WF_IR_ICMP_SLT, 0u), 0u, 0u);
        (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cmp1, bb2, bb3, 0u, 0u, 0u);

        wf_opt_ssa_set_block(&ssa, bb2);
        const uint32_t rx2 = wf_opt_ssa_read_var(&ssa, v_x, 0u, 0u);
        const uint32_t nx2 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                             rx2, c2, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_opt_ssa_write_var(&ssa, v_x, nx2, 0u, 0u);
        const uint32_t cmp2 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, nx2, c10, BUSTER_WF_IR_VAL_NONE,
                                              wf_ir_aux_pack(WF_IR_ICMP_SLT, 0u), 0u, 0u);
        (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cmp2, bb1, bb3, 0u, 0u, 0u);

        wf_opt_ssa_set_block(&ssa, bb3);
        const uint32_t rx3 = wf_opt_ssa_read_var(&ssa, v_x, 0u, 0u);
        const uint32_t ry3 = wf_opt_ssa_read_var(&ssa, v_y, 0u, 3u);
        const uint32_t sum = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                             rx3, ry3, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, sum, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                              0u, 0u, 0u);

        uint32_t fi = 0u;
        if (!wf_opt_ssa_finalize(&ssa, &mod, sym_irr, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, &fi))
        {
            fprintf(stderr, "FAIL [ssa_4337]: finalize failed\n");
            ok = false;
        }
        else
        {
            const WfOptVerifyResult vr = wf_opt_verify_func(&vs, &mod, fi);
            const WfOptFunc* const fn = &mod.funcs[fi];
            if (!vr.ok)
            {
                fprintf(stderr, "FAIL [ssa_4337]: verify failed: %s\n", vr.msg);
                ok = false;
            }
            else if ((fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u || (fn->flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) == 0u ||
                     fn->loop_count != 1u || fn->irreducible_scc_count != 1u || (fn->flags & BUSTER_WF_IR_FN_LEAF) == 0u)
            {
                fprintf(stderr, "FAIL [ssa_4337]: CFG fastpath flags wrong (flags=0x%x loops=%u irred=%u)\n",
                        fn->flags, fn->loop_count, fn->irreducible_scc_count);
                ok = false;
            }
            else
            {
                // Execute BOTH entries through wf_opt_interp and verify exact values!
                // p0 == 0: bb1(x=4,y=11) -> bb2(x=6) -> bb1(x=9,y=12) -> bb2(x=11) -> bb3: 11+12 = 23
                // p0 == 1: bb2(x=3) -> bb1(x=6,y=11) -> bb2(x=8) -> bb1(x=11,y=12) -> bb3: 11+12 = 23
                WfInterpVal a0;
                memset(&a0, 0, sizeof(a0));
                a0.ty = WF_IR_TY_I64;
                a0.v.u64 = 0u;
                WfOptInterpResult r0;
                WfOptInterpResult r1;
                (void)wf_opt_interp_run(&mod, "irr_loop", &a0, 1u, 100000u, &r0);
                a0.v.u64 = 1u;
                (void)wf_opt_interp_run(&mod, "irr_loop", &a0, 1u, 100000u, &r1);
                if (!r0.ok || !r1.ok || r0.ret_u64 != 23u || r1.ret_u64 != 23u)
                {
                    fprintf(stderr, "FAIL [ssa_4337]: interp wrong (r0=%llu ok=%d, r1=%llu ok=%d)\n",
                            (unsigned long long)r0.ret_u64, r0.ok ? 1 : 0, (unsigned long long)r1.ret_u64, r1.ok ? 1 : 0);
                    ok = false;
                }
                wf_opt_interp_result_destroy(&r0);
                wf_opt_interp_result_destroy(&r1);
            }
        }
    }

    // 2B: Separate leaf checks (direct call, indirect call, implicit helper, inline_asm, i128 sdiv -> all !LEAF).
    const char* const leaf_ir =
        "extern fn @ext(i64) -> i64\n"
        "fn @f_leaf(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = iconst 1\n"
        "  %2:i64 = add.wrap %0, %1\n"
        "  ret %2\n"
        "}\n"
        "fn @f_call(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = call @ext(%0)\n"
        "  ret %1\n"
        "}\n"
        "fn @f_ind(ptr, i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:ptr = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = call.ind %0(%1)\n"
        "  ret %2\n"
        "}\n"
        "fn @f_syscall(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = syscall (%0, %0)\n"
        "  %2:i64 = x86.nul fs0\n"
        "  %3:i64 = x86.nul.volatile fs0\n"
        "  %4:i64 = syscall (%2, %1, %0, %2, %1, %0, %2)\n"
        "  ret %4\n"
        "}\n"
        "fn @f_asm() -> void [auto] {\n"
        "bb0:\n"
        "  inline_asm\n"
        "  ret\n"
        "}\n"
        "fn @f_i128div(i128, i128) -> i128 [auto] {\n"
        "bb0:\n"
        "  %0:i128 = param 0\n"
        "  %1:i128 = param 1\n"
        "  %2:i128 = sdiv %0, %1\n"
        "  ret %2\n"
        "}\n";
    WfOptModule lm;
    if (ok && wf_opt_mod_init(&lm, UINT64_C(8) << 20))
    {
        char perr[256];
        if (!wf_opt_parse_ir(leaf_ir, strlen(leaf_ir), &lm, perr, sizeof(perr)))
        {
            fprintf(stderr, "FAIL [leaf_check]: parse failed: %s\n", perr);
            ok = false;
        }
        else
        {
            const WfOptVerifyResult vr = wf_opt_verify_module(&vs, &lm);
            const bool expect_leaf[6] = { true, false, false, false, true, false }; // an asm statement calls nothing
            if (!vr.ok || lm.func_count != 6u)
            {
                fprintf(stderr, "FAIL [leaf_check]: verify failed: %s\n", vr.msg);
                ok = false;
            }
            for (uint32_t i = 0u; i < 6u && ok; i += 1u)
            {
                const bool is_leaf = (lm.funcs[i].flags & BUSTER_WF_IR_FN_LEAF) != 0u;
                const bool is_acyc = (lm.funcs[i].flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
                if (is_leaf != expect_leaf[i] || !is_acyc)
                {
                    fprintf(stderr, "FAIL [leaf_check]: fn %u leaf=%d (exp %d) acyc=%d\n",
                            i, is_leaf ? 1 : 0, expect_leaf[i] ? 1 : 0, is_acyc ? 1 : 0);
                    ok = false;
                }
            }
        }
        wf_opt_mod_destroy(&lm);
    }

    // 2C: Dense vars x joins (32 live SSA locals updated on one arm of 32 consecutive diamonds = 1,024 phis in 97 blocks).
    if (ok)
    {
        const uint32_t sym_dense = wf_opt_mod_add_sym(&mod, "dense_32x32", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
        if (!wf_opt_ssa_begin_func(&ssa, 128u, 4096u, 40u))
        {
            ok = false;
        }
        else
        {
            const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
            wf_opt_ssa_set_block(&ssa, bb0);
            const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t c0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t c1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 1u, 0u, 0u);
            const uint32_t cond = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, p0, c0, BUSTER_WF_IR_VAL_NONE,
                                                  wf_ir_aux_pack(WF_IR_ICMP_NE, 0u), 0u, 0u);
            uint32_t vars[32];
            for (uint32_t v = 0u; v < 32u; v += 1u)
            {
                vars[v] = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
                (void)wf_opt_ssa_write_var(&ssa, vars[v], c0, 0u, 0u);
            }
            uint32_t cur = bb0;
            for (uint32_t d = 0u; d < 32u; d += 1u)
            {
                const uint32_t arm = wf_opt_ssa_new_block(&ssa);
                const uint32_t join = wf_opt_ssa_new_block(&ssa);
                wf_opt_ssa_set_block(&ssa, cur);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cond, arm, join, 0u, 0u, 0u);
                wf_opt_ssa_set_block(&ssa, arm);
                for (uint32_t v = 0u; v < 32u; v += 1u)
                {
                    const uint32_t rv = wf_opt_ssa_read_var(&ssa, vars[v], 0u, 0u);
                    const uint32_t nv = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                                        rv, c1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                    (void)wf_opt_ssa_write_var(&ssa, vars[v], nv, 0u, 0u);
                }
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(join, 0u), 0u, 0u);
                cur = join;
            }
            wf_opt_ssa_set_block(&ssa, cur);
            uint32_t total = c0;
            for (uint32_t v = 0u; v < 32u; v += 1u)
            {
                const uint32_t rv = wf_opt_ssa_read_var(&ssa, vars[v], 0u, 0u);
                total = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP,
                                        total, rv, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, total, BUSTER_WF_IR_VAL_NONE,
                                  BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            uint32_t dfi = 0u;
            if (!wf_opt_ssa_finalize(&ssa, &mod, sym_dense, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, &dfi))
            {
                fprintf(stderr, "FAIL [ssa_dense_32x32]: finalize rejected 32x32 (1024 phis)\n");
                ok = false;
            }
            else
            {
                const WfOptVerifyResult vr = wf_opt_verify_func(&vs, &mod, dfi);
                uint32_t total_phis = 0u;
                for (uint32_t b = 0u; b < mod.funcs[dfi].block_count; b += 1u)
                {
                    total_phis += mod.funcs[dfi].blocks[b].phi_count;
                }
                const uint32_t home_cnt = mod.funcs[dfi].home_count;
                WfInterpVal da;
                memset(&da, 0, sizeof(da));
                da.ty = WF_IR_TY_I64;
                da.v.u64 = 1u;
                WfOptInterpResult dr1;
                WfOptInterpResult dr0;
                (void)wf_opt_interp_run(&mod, "dense_32x32", &da, 1u, 200000u, &dr1);
                da.v.u64 = 0u;
                (void)wf_opt_interp_run(&mod, "dense_32x32", &da, 1u, 200000u, &dr0);
                // Also materialize classic SSA via wf_opt_homes_to_ssa and check 1024 PHIs + identical results.
                uint32_t ssa_phis = 0u;
                bool ssa_vr_ok = false;
                WfOptInterpResult sr1;
                WfOptInterpResult sr0;
                memset(&sr1, 0, sizeof(sr1));
                memset(&sr0, 0, sizeof(sr0));
                const WfOptFunc saved_df = mod.funcs[dfi];
                WfOptFunc ssa_df;
                if (wf_opt_homes_to_ssa(&mod.arena, &saved_df, &ssa_df))
                {
                    mod.funcs[dfi] = ssa_df;
                    const WfOptVerifyResult svr = wf_opt_verify_func(&vs, &mod, dfi);
                    ssa_vr_ok = svr.ok && ssa_df.home_count == 0u;
                    for (uint32_t b = 0u; b < ssa_df.block_count; b += 1u)
                    {
                        ssa_phis += ssa_df.blocks[b].phi_count;
                    }
                    da.v.u64 = 1u;
                    (void)wf_opt_interp_run(&mod, "dense_32x32", &da, 1u, 200000u, &sr1);
                    da.v.u64 = 0u;
                    (void)wf_opt_interp_run(&mod, "dense_32x32", &da, 1u, 200000u, &sr0);
                    mod.funcs[dfi] = saved_df;
                }
                if (!vr.ok || home_cnt != 32u || total_phis != 0u || !dr1.ok || dr1.ret_u64 != 1024u || !dr0.ok ||
                    dr0.ret_u64 != 0u || !ssa_vr_ok || ssa_phis != 1024u || !sr1.ok || sr1.ret_u64 != 1024u ||
                    !sr0.ok || sr0.ret_u64 != 0u)
                {
                    fprintf(stderr,
                            "FAIL [ssa_dense_32x32]: vr=%d homes=%u phis=%u r1=%llu r0=%llu ssa_vr=%d ssa_phis=%u sr1=%llu sr0=%llu\n",
                            vr.ok ? 1 : 0, home_cnt, total_phis, (unsigned long long)dr1.ret_u64,
                            (unsigned long long)dr0.ret_u64, ssa_vr_ok ? 1 : 0, ssa_phis,
                            (unsigned long long)sr1.ret_u64, (unsigned long long)sr0.ret_u64);
                    ok = false;
                }
                wf_opt_interp_result_destroy(&dr1);
                wf_opt_interp_result_destroy(&dr0);
                wf_opt_interp_result_destroy(&sr1);
                wf_opt_interp_result_destroy(&sr0);
            }
        }
    }

        wf_opt_ir_arena_destroy(&vs);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    if (ok)
    {
        printf("  [opt2_1_ssa_2tier_4337_and_fastpath] PASS (irreducible 2-entry Homes + 32x32 32-home/1024-phi web + 6 leaf/acyclic contracts)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 3: Negative Verifier Suite (Structural/SSA/CFG/Flag/Call-Signature Errors)
// ---------------------------------------------------------------------------
static bool test_verifier_negative_suite(void)
{
    bool ok = true;
    // 1. Fake acyclic on backward-goto cycle
    ok = wf_test_expect_verify_err("fake_acyclic_backgoto",
        "fn @f(i1) -> void [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i1 = param 0\n  br bb1\n"
        "bb1:\n  cond_br %0, bb1, bb2\n"
        "bb2:\n  ret\n}\n", WF_VERIFY_ERR_FAKE_ACYCLIC) && ok;
    // 2. Fake acyclic on irreducible 2-entry loop
    ok = wf_test_expect_verify_err("fake_acyclic_irreducible",
        "fn @f(i1) -> void [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1, bb2\n"
        "bb1:\n  cond_br %0, bb2, bb3\n"
        "bb2:\n  cond_br %0, bb1, bb3\n"
        "bb3:\n  ret\n}\n", WF_VERIFY_ERR_FAKE_ACYCLIC) && ok;
    // 3. Wrong loop_count=0 on cycle (even without acyclic bit)
    ok = wf_test_expect_verify_err("wrong_loop_count",
        "fn @f(i1) -> void [leaf, loop_count=0] {\n"
        "bb0:\n  %0:i1 = param 0\n  br bb1\n"
        "bb1:\n  cond_br %0, bb1, bb2\n"
        "bb2:\n  ret\n}\n", WF_VERIFY_ERR_LOOP_COUNT) && ok;
    // 4. Fake leaf with direct call
    ok = wf_test_expect_verify_err("fake_leaf_call",
        "extern fn @ext() -> void\n"
        "fn @f() -> void [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  call @ext()\n  ret\n}\n", WF_VERIFY_ERR_FAKE_LEAF) && ok;
    // 5. Fake leaf with a system call, and calls that no kernel takes
    ok = wf_test_expect_verify_err("fake_leaf_syscall",
        "fn @f(i64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = syscall (%0)\n  ret %1\n}\n", WF_VERIFY_ERR_FAKE_LEAF) && ok;
    ok = wf_test_expect_verify_err("syscall_no_number",
        "fn @f() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n  %0:i64 = syscall ()\n  ret %0\n}\n", WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    ok = wf_test_expect_verify_err("syscall_seven_arguments",
        "fn @f(i64) -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = syscall (%0, %0, %0, %0, %0, %0, %0, %0)\n  ret %1\n}\n", WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    ok = wf_test_expect_verify_err("syscall_variadic",
        "fn @f(i64) -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = syscall (%0) variadic\n  ret %1\n}\n", WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    ok = wf_test_expect_verify_err("syscall_narrow_argument",
        "fn @f(i64, i32) -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i32 = param 1\n  %2:i64 = syscall (%0, %1)\n  ret %2\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("syscall_narrow_result",
        "fn @f(i64) -> i32 [acyclic, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i32 = syscall (%0)\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_no_operand",
        "fn @f() -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = x86.nul bswap\n  ret %0\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_volatile_with_an_operand",
        "fn @f(i64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = x86.un.volatile bswap %0\n  ret %1\n}\n", WF_VERIFY_ERR_FLAGS) && ok;
    ok = wf_test_expect_verify_err("x86_sqrt_of_an_integer",
        "fn @f(i64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = x86.un sqrt %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_bswap_of_a_double",
        "fn @f(f64) -> f64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:f64 = param 0\n  %1:f64 = x86.un bswap %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_cvt_of_the_other_size",
        "fn @f(f64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:f64 = param 0\n  %1:i64 = x86.un cvtss2si %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_pause_with_a_value",
        "fn @f() -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = x86.nul pause\n  ret %0\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_thread_pointer_operand",
        "fn @f(i64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = x86.un fs0 %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // 6. x86-64 instructions on a type or in an operation that hasn't them
    ok = wf_test_expect_verify_err("x86_narrow",
        "fn @f(i16) -> i16 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i16 = param 0\n  %1:i16 = x86.un bswap %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_operands",
        "fn @f(i64) -> i64 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = x86.un bzhi %0\n  ret %1\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("x86_memory",
        "fn @f(ptr) -> void [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:ptr = param 0\n  x86.sys popcnt %0\n  ret\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // 7. Fake leaf with i128 sdiv (implicit runtime helper)
    ok = wf_test_expect_verify_err("fake_leaf_i128div",
        "fn @f(i128, i128) -> i128 [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:i128 = param 0\n  %1:i128 = param 1\n  %2:i128 = sdiv %0, %1\n  ret %2\n}\n", WF_VERIFY_ERR_FAKE_LEAF) && ok;
    // 8. Broken SSA dominance (use def from non-dominating sibling branch)
    ok = wf_test_expect_verify_err("broken_dominance",
        "fn @f(i1) -> i64 [auto] {\n"
        "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1, bb2\n"
        "bb1:\n  %1:i64 = iconst 5\n  br bb3\n"
        "bb2:\n  br bb3\n"
        "bb3:\n  ret %1\n}\n", WF_VERIFY_ERR_DOMINANCE) && ok;
    // 9. Broken #4337 phi dominance (incoming def from wrong predecessor branch!)
    ok = wf_test_expect_verify_err("broken_phi_dominance",
        "fn @f(i1) -> i64 [auto] {\n"
        "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1, bb2\n"
        "bb1:\n  %1:i64 = iconst 1\n  br bb3\n"
        "bb2:\n  %2:i64 = iconst 2\n  br bb3\n"
        "bb3:\n  %3:i64 = phi2 %2, %1\n  ret %3\n}\n", WF_VERIFY_ERR_PHI_DOMINANCE) && ok;
    // 10. Phi arity mismatch (phi2 in 1-predecessor block)
    ok = wf_test_expect_verify_err("phi_arity",
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 1\n  br bb1\n"
        "bb1:\n  %1:i64 = phi2 %0, %0\n  ret %1\n}\n", WF_VERIFY_ERR_PHI_ARITY) && ok;
    // 11. Duplicate edge ordinal (#4409)
    ok = wf_test_expect_verify_err("dup_edge_ord",
        "fn @f(i1) -> void [auto] {\n"
        "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1#0, bb1#0\n"
        "bb1:\n  ret\n}\n", WF_VERIFY_ERR_EDGE_ORDINAL) && ok;
    // 12. Type mismatch (add i32, i64)
    ok = wf_test_expect_verify_err("type_mismatch",
        "fn @f(i32, i64) -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = param 0\n  %1:i64 = param 1\n  %2:i32 = add %0, %1\n  ret %2\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // 13. Conflicting NSW + WRAP flags
    ok = wf_test_expect_verify_err("nsw_with_wrap",
        "fn @f(i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = add.nsw.wrap %0, %0\n  ret %1\n}\n", WF_VERIFY_ERR_FLAGS) && ok;
    // 14. Invalid atomic order (atomic.load.release)
    ok = wf_test_expect_verify_err("atomic_load_release",
        "fn @f(ptr) -> i32 [auto] {\n"
        "bb0:\n  %0:ptr = param 0\n  %1:i32 = atomic.load.release %0 align 4 alias 0\n  ret %1\n}\n",
        WF_VERIFY_ERR_ATOMIC_ORDER) && ok;
    // 15. Misplaced phi after non-phi
    ok = wf_test_expect_verify_err("phi_after_nonphi",
        "fn @f(i1) -> i64 [auto] {\n"
        "bb0:\n  %0:i1 = param 0\n  %1:i64 = iconst 1\n  cond_br %0, bb1, bb2\n"
        "bb1:\n  br bb3\n"
        "bb2:\n  br bb3\n"
        "bb3:\n  %2:i64 = iconst 2\n  %3:i64 = phi2 %1, %1\n  ret %3\n}\n", WF_VERIFY_ERR_PHI_PLACEMENT) && ok;
    // 16. indirect_br missing [addr_taken] on target block (explicit flags bypass [auto] inference)
    ok = wf_test_expect_verify_err("indbr_missing_addr_taken",
        "fn @f() -> void [acyclic, leaf, loop_count=0] {\n"
        "bb0:\n  %0:ptr = blockaddr bb1\n  indirect_br %0 [bb1]\n"
        "bb1:\n  ret\n}\n", WF_VERIFY_ERR_CFG_EDGE) && ok;
    ok = wf_test_expect_verify_err("static_block_bad_owner",
        "global @labels data align 8 size 8 = hex \"0000000000000000\" reloc 0:blockaddr @labels bb1\n"
        "fn @f() -> void [auto] {\nbb0:\n  br bb1\nbb1 [addr_taken]:\n  ret\n}\n", WF_VERIFY_ERR_SYMBOL) && ok;
    ok = wf_test_expect_verify_err("static_block_missing_label",
        "global @labels data align 8 size 8 = hex \"0000000000000000\" reloc 0:blockaddr @f bb2\n"
        "fn @f() -> void [auto] {\nbb0:\n  br bb1\nbb1 [addr_taken]:\n  ret\n}\n", WF_VERIFY_ERR_SYMBOL) && ok;
    ok = wf_test_expect_verify_err("static_block_not_taken",
        "global @labels data align 8 size 8 = hex \"0000000000000000\" reloc 0:blockaddr @f bb1\n"
        "fn @f() -> void [auto] {\nbb0:\n  br bb1\nbb1:\n  ret\n}\n", WF_VERIFY_ERR_SYMBOL) && ok;
    ok = wf_test_expect_verify_err("static_block_overrun",
        "global @labels data align 8 size 8 = hex \"0000000000000000\" reloc 1:blockaddr @f bb1\n"
        "fn @f() -> void [auto] {\nbb0:\n  br bb1\nbb1 [addr_taken]:\n  ret\n}\n", WF_VERIFY_ERR_SYMBOL) && ok;
    // 17. Dynamic alloca non-i64 size operand (i32 rejected)
    ok = wf_test_expect_verify_err("dyn_alloca_i32",
        "fn @f(i32) -> ptr [auto] {\n"
        "bb0:\n  %0:i32 = param 0\n  %1:ptr = alloca dyn %0 size 0 align 16\n  ret %1\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // 18. Dynamic alloca non-i64 size operand (i128 rejected)
    ok = wf_test_expect_verify_err("dyn_alloca_i128",
        "fn @f(i128) -> ptr [auto] {\n"
        "bb0:\n  %0:i128 = param 0\n  %1:ptr = alloca dyn %0 size 0 align 16\n  ret %1\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // 19. Direct call missing trailing arguments (#5568)
    ok = wf_test_expect_verify_err("call_missing_args",
        "fn @g(i64, i64, ptr) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:ptr = param 2\n"
        "  %3:i64 = sub.wrap %0, %1\n  ret %3\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 5\n  %1:i64 = call @g(%0)\n  ret %1\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // How a call, a parameter or a return value is passed (#5829).
    static const struct
    {
        const char* name;
        uint32_t err;
        const char* row;
    } passed[] = {
        { "abi_too_few", WF_VERIFY_ERR_OPERAND_RANGE, "call @g(%0, %0) abi 16:5" },
        { "abi_none_to_describe", WF_VERIFY_ERR_OPERAND_RANGE, "call @h(%1) abi 16:5" },
        { "abi_wrong_size", WF_VERIFY_ERR_CALL_SIGNATURE, "call @g(%0, %0) abi 16:5, 24:2" },
        { "abi_no_such_class", WF_VERIFY_ERR_CALL_SIGNATURE, "call @g(%0, %0) abi 16:5, 16:18" },
        { "abi_wide_class_of_16_bytes", WF_VERIFY_ERR_CALL_SIGNATURE, "call @g(%0, %0) abi 16:5, 16:16" },
        { "abi_no_class", WF_VERIFY_ERR_CALL_SIGNATURE, "call @g(%0, %0) abi 16:0, 16:5" },
        { "abi_of_an_integer", WF_VERIFY_ERR_CALL_SIGNATURE, "%2:i32 = va_arg %1 abi 4" },
        { "abi_va_arg_no_such_class", WF_VERIFY_ERR_CALL_SIGNATURE, "%2:agg = va_arg %1 size 16 abi 18" },
        { "abi_va_arg_in_ymm", WF_VERIFY_ERR_CALL_SIGNATURE, "%2:agg = va_arg %1 size 32 abi 16" },
        { "abi_va_arg_in_zmm", WF_VERIFY_ERR_CALL_SIGNATURE, "%2:agg = va_arg %1 size 64 abi 17" },
    };
    for (uint32_t i = 0u; i < sizeof(passed) / sizeof(passed[0]); i += 1u)
    {
        char ir[512];
        (void)snprintf(ir, sizeof(ir),
                       "extern fn @g(agg 16, agg 16) -> void\nextern fn @h(ptr) -> void\nfn @f(agg 16, ptr) -> void [auto] {\nbb0:\n"
                       "  %%0:agg = param 0 size 16 abi 5\n  %%1:ptr = param 1\n  %s\n  ret\n}\n",
                       passed[i].row);
        ok = wf_test_expect_verify_err(passed[i].name, ir, passed[i].err) && ok;
    }
    // The same against callees that the module defines, which say how they return and take each aggregate. Without any
    // class, the last row's call is valid IR: it can be interpreted.
    static const struct
    {
        const char* name;
        bool accepted;
        const char* pair;
        const char* triple;
        const char* take;
    } called[] = {
        { "abi_callees_agree", true, " abi 16:5", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_other_size", false, " abi 24:5", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_other_size_in_memory", false, " abi 16:5", " abi 40:2", " abi 16:8, 24:2" },
        { "abi_returns_in_memory", false, " abi 16:2", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_in_aligned_memory", false, " abi 16:13", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_in_registers", false, " abi 16:5", " abi 24:5", " abi 16:8, 24:2" },
        { "abi_returns_in_sse_registers", false, " abi 16:7", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_in_mixed_registers", false, " abi 16:8", " abi 24:2", " abi 16:8, 24:2" },
        { "abi_returns_in_other_memory", false, " abi 16:5", " abi 24:13", " abi 16:8, 24:2" },
        { "abi_takes_other_size", false, " abi 16:5", " abi 24:2", " abi 16:8, 16:2" },
        { "abi_takes_other_registers", false, " abi 16:5", " abi 24:2", " abi 16:5, 24:2" },
        { "abi_takes_in_registers", false, " abi 16:5", " abi 24:2", " abi 16:2, 24:2" },
        { "abi_takes_in_memory", false, " abi 16:5", " abi 24:2", " abi 16:8, 24:5" },
        { "abi_takes_in_aligned_memory", false, " abi 16:5", " abi 24:2", " abi 16:8, 24:13" },
        { "abi_not_said", true, "", "", "" },
    };
    for (uint32_t i = 0u; i < sizeof(called) / sizeof(called[0]); i += 1u)
    {
        char ir[1024];
        (void)snprintf(ir, sizeof(ir),
                       "fn @pair(ptr) -> agg 16 [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = agg.load %%0 size 16 align 8 alias 0\n"
                       "  ret %%1 abi 5\n}\n"
                       "fn @triple(ptr) -> agg 24 in_memory [auto] {\nbb0:\n  %%0:ptr = param 0\n"
                       "  %%1:agg = agg.load %%0 size 24 align 8 alias 0\n  ret %%1 abi 2\n}\n"
                       "fn @take(ptr, agg 16, agg 24) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = param 1 size 16 abi 8\n"
                       "  %%2:agg = param 2 size 24 abi 2\n  ret\n}\n"
                       "fn @f(ptr) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:agg = call @pair(%%0)%s\n"
                       "  %%2:agg = call @triple(%%0)%s\n  call @take(%%0, %%1, %%2)%s\n  ret\n}\n",
                       called[i].pair, called[i].triple, called[i].take);
        ok = (called[i].accepted ? wf_test_parse_verify_and_run(ir, NULL, NULL, 0u, NULL, true)
                                 : wf_test_expect_verify_err(called[i].name, ir, WF_VERIFY_ERR_CALL_SIGNATURE)) &&
             ok;
    }
    // A function's return sites agree, as each of them says, and none may be silent beside one that isn't.
    static const struct
    {
        const char* name;
        bool accepted;
        const char* first;
        const char* second;
    } sites[] = {
        { "abi_return_sites_agree", true, " abi 5", " abi 5" },
        { "abi_return_sites_differ", false, " abi 5", " abi 7" },
        { "abi_return_site_silent", false, " abi 5", "" },
        { "abi_return_sites_silent", true, "", "" },
    };
    for (uint32_t i = 0u; i < sizeof(sites) / sizeof(sites[0]); i += 1u)
    {
        char ir[512];
        (void)snprintf(ir, sizeof(ir),
                       "fn @f(ptr, i1) -> agg 16 [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:i1 = param 1\n"
                       "  %%2:agg = agg.load %%0 size 16 align 8 alias 0\n  cond_br %%1, bb1, bb2\nbb1:\n  ret %%2%s\nbb2:\n  ret %%2%s\n}\n",
                       sites[i].first, sites[i].second);
        ok = (sites[i].accepted ? wf_test_parse_verify_and_run(ir, NULL, NULL, 0u, NULL, true)
                                : wf_test_expect_verify_err(sites[i].name, ir, WF_VERIFY_ERR_CALL_SIGNATURE)) &&
             ok;
    }
    ok = wf_test_expect_verify_err("abi_ret_in_memory",
        "fn @f(ptr) -> agg 24 [auto] {\nbb0:\n  %0:ptr = param 0\n  %1:agg = agg.load %0 size 24 align 8 alias 0\n  ret %1 abi 2\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // Operations that x86-64 has no instruction for, or that would read the undefined bits above a narrow value (#5947).
    static const struct
    {
        const char* name;
        const char* ty;
        const char* result;
        const char* row;
    } narrow[] = {
        { "sdiv_i8", "i8", "i8", "sdiv %0, %1" },          { "udiv_i16", "i16", "i16", "udiv %0, %1" },
        { "srem_i16", "i16", "i16", "srem %0, %1" },       { "urem_i8", "i8", "i8", "urem %0, %1" },
        { "lshr_i8_by_var", "i8", "i8", "lshr %0, %1" },   { "ashr_i16_by_var", "i16", "i16", "ashr %0, %1" },
        { "sitofp_i16", "i16", "f64", "sitofp %0" },       { "uitofp_i8", "i8", "f32", "uitofp %0" },
        { "sitofp_i1", "i1", "f64", "sitofp %0" },         { "sext_i1", "i1", "i32", "sext %0" },
        { "trunc_i1", "i32", "i1", "trunc %0" },           { "not_i1", "i1", "i1", "not %0" },
        { "sdiv_i16", "i16", "i16", "sdiv %0, %1" },       { "udiv_i8", "i8", "i8", "udiv %0, %1" },
        { "srem_i8", "i8", "i8", "srem %0, %1" },          { "urem_i16", "i16", "i16", "urem %0, %1" },
        { "lshr_i16_by_var", "i16", "i16", "lshr %0, %1" }, { "ashr_i8_by_var", "i8", "i8", "ashr %0, %1" },
        { "sitofp_i8", "i8", "f32", "sitofp %0" },         { "uitofp_i16", "i16", "f64", "uitofp %0" },
        { "add_i1", "i1", "i1", "add %0, %1" },            { "ptradd_i32", "i32", "ptr", "ptradd %2, %0" },
    };
    for (uint32_t i = 0u; i < sizeof(narrow) / sizeof(narrow[0]); i += 1u)
    {
        char ir[256];
        (void)snprintf(ir, sizeof(ir),
                       "fn @f(%s, %s, ptr) -> %s [auto] {\nbb0:\n  %%0:%s = param 0\n  %%1:%s = param 1\n  %%2:ptr = param 2\n"
                       "  %%3:%s = %s\n  ret %%3\n}\n",
                       narrow[i].ty, narrow[i].ty, narrow[i].result, narrow[i].ty, narrow[i].ty, narrow[i].result, narrow[i].row);
        ok = wf_test_expect_verify_err(narrow[i].name, ir, WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    }
    // 20. Direct call with extra trailing arguments (#5568)
    ok = wf_test_expect_verify_err("call_extra_args",
        "fn @g(i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  ret %0\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 1\n  %1:i64 = iconst 2\n  %2:i64 = iconst 3\n  %3:i64 = iconst 4\n"
        "  %4:i64 = call @g(%0, %1, %2, %3)\n  ret %4\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 21. Direct call fixed argument type mismatch f64 vs i64 (#5568)
    ok = wf_test_expect_verify_err("call_arg_f64_vs_i64",
        "fn @g(i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  ret %0\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:f64 = fconst 0x4008000000000000\n  %1:i64 = call @g(%0)\n  ret %1\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 22. Direct call fixed argument type mismatch i64 vs i8 (#5568)
    ok = wf_test_expect_verify_err("call_arg_i64_vs_i8",
        "fn @g(i8) -> i64 [auto] {\n"
        "bb0:\n  %0:i8 = param 0\n  %1:i64 = sext %0\n  ret %1\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 0x1234567890abcdef\n  %1:i64 = call @g(%0)\n  ret %1\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 23. Direct call result type mismatch i64 vs i8 (#5568)
    ok = wf_test_expect_verify_err("call_result_i64_vs_i8",
        "fn @g() -> i8 [auto] {\n"
        "bb0:\n  %0:i8 = iconst 0xff\n  ret %0\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = call @g()\n  ret %0\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 24. Direct call result type mismatch i64 vs void (#5568)
    ok = wf_test_expect_verify_err("call_result_i64_vs_void",
        "fn @g() -> void [auto] {\n"
        "bb0:\n  ret\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = call @g()\n  ret %0\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 25. Direct call aggregate argument size mismatch (#5568)
    ok = wf_test_expect_verify_err("call_agg_size_mismatch",
        "fn @g(agg 16) -> i64 [auto] {\n"
        "bb0:\n  %0:agg = param 0 size 16\n  %1:i64 = iconst 0\n  ret %1\n}\n"
        "fn @f(ptr) -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = param 0\n  %1:agg = agg.load %0 size 32 align 8 alias 0\n"
        "  %2:i64 = call @g(%1)\n  ret %2\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 26. Variadic direct call below its fixed argument count (#5568)
    ok = wf_test_expect_verify_err("call_variadic_missing_fixed",
        "extern fn @printf(ptr, ...) -> i32\n"
        "fn @f() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = call @printf()\n  ret %0\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 27. A call without a prototype ("variadic", to a callee that isn't) may pass anything (#5524), but its result is one type
    ok = wf_test_parse_verify_and_run(
             "fn @g(ptr, i32) -> i64 [auto] {\n"
             "bb0:\n  %0:i64 = iconst 1\n  ret %0\n}\n"
             "fn @f() -> i64 [auto] {\n"
             "bb0:\n  %0:i32 = iconst 0\n  %1:i64 = call @g(%0, %0) variadic\n  %2:i64 = call @g(%0) variadic\n  ret %2\n}\n",
             NULL, NULL, 0u, NULL, true) && ok;
    ok = wf_test_expect_verify_err("call_unprototyped_result",
        "fn @g() -> i8 [auto] {\n"
        "bb0:\n  %0:i8 = iconst 0xff\n  ret %0\n}\n"
        "fn @f() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = call @g() variadic\n  ret %0\n}\n",
        WF_VERIFY_ERR_CALL_SIGNATURE) && ok;
    // 28-35. Homes IR verifier negative controls (#5601)
    ok = wf_test_expect_verify_err("home_void_type",
        "fn @f() -> void [auto] {\n"
        "homes [void]\n"
        "bb0:\n  ret\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("home_write_bad_rhs_home",
        "fn @f() -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  home_write %h0 = %h1\n  ret %h0\n}\n",
        WF_VERIFY_ERR_OPERAND_RANGE) && ok;
    ok = wf_test_expect_verify_err("home_write_type_mismatch",
        "fn @f(i32) -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i32 = param 0\n  home_write %h0 = %0\n  br bb1\n"
        "bb1:\n  ret %h0\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("home_write_non_dom",
        "fn @f(i1) -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i1 = param 0\n  cond_br %0, bb1, bb2\n"
        "bb1:\n  %1:i64 = iconst 1\n  br bb2\n"
        "bb2:\n  home_write %h0 = %1\n  br bb3\n"
        "bb3:\n  ret %h0\n}\n",
        WF_VERIFY_ERR_DOMINANCE) && ok;
    ok = wf_test_expect_verify_err("home_write_duplicate",
        "fn @f(i64) -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i64 = param 0\n  home_write %h0 = %0\n  home_write %h0 = %0\n  br bb1\n"
        "bb1:\n  ret %h0\n}\n",
        WF_VERIFY_ERR_OPERAND_RANGE) && ok;
    ok = wf_test_expect_verify_err("home_operand_type_mismatch",
        "fn @f(i32) -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i32 = param 0\n  %1:i64 = add.wrap %h0, %0\n  ret %1\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    // The home's number in memory, which no row of the text has, and a home that isn't there.
    ok = wf_test_expect_verify_err("home_by_number",
        "fn @f(i64) -> i64 [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i64 = param 0\n  home_write %h0 = %0\n  br bb1\n"
        "bb1:\n  ret %3\n}\n",
        WF_VERIFY_ERR_OPERAND_RANGE) && ok;
    ok = wf_test_expect_verify_err("home_missing_in_void_ret",
        "fn @f(i64) -> void [auto] {\n"
        "homes [i64]\n"
        "bb0:\n  %0:i64 = param 0\n  home_write %h0 = %0\n  br bb1\n"
        "bb1:\n  ret %h1\n}\n",
        WF_VERIFY_ERR_TYPE_MISMATCH) && ok;

    if (ok)
    {
        printf("  [opt3_1_verifier_negative_suite] PASS (83/83 negative cases caught with exact error codes, 5 valid neighbours accepted)\n");
    }
    return ok;
}

// How many bytes a copy moves at a time (#6086): 16, or what the back end likes. The parser reads each number that the IR can hold, and
// the verifier refuses the others.
static bool test_copy_pieces(void)
{
    static const struct
    {
        const char* text;
        bool read;
        bool accepted;
        bool shown;
    } pieces[] = {
        { "", true, true, false },
        { " piece 0", true, true, false },
        { " piece 16", true, true, true },
        { " piece 8", true, false, false },
        { " piece 32", true, false, false },
        { " piece 4294967295", true, false, false },
        { " piece 4294967296", false, false, false },
        { " piece 4294967312", false, false, false },
        { " piece", false, false, false },
    };
    static const struct
    {
        const char* name;
        const char* before;
        const char* behind;
    } copies[] = {
        { "agg.load", "  %2:agg = agg.load %0 size 32", " align 1 alias 0\n  agg.store %1, %2 size 32 align 1 alias 0\n" },
        { "agg.store", "  %2:agg = agg.load %0 size 32 align 1 alias 0\n  agg.store %1, %2 size 32", " align 1 alias 0\n" },
        { "memcpy", "  %2:i64 = iconst 32\n  memcpy %1, %0, %2", "\n" },
    };
    bool ok = true;
    for (uint32_t c = 0u; c < sizeof(copies) / sizeof(copies[0]); c += 1u)
    {
        for (uint32_t p = 0u; p < sizeof(pieces) / sizeof(pieces[0]); p += 1u)
        {
            char ir[512];
            char text[4096];
            char perr[256];
            size_t length = 0u;
            snprintf(ir, sizeof(ir), "fn @f(ptr, ptr) -> void [auto] {\nbb0:\n  %%0:ptr = param 0\n  %%1:ptr = param 1\n%s%s%s  ret\n}\n",
                     copies[c].before, pieces[p].text, copies[c].behind);
            WfOptModule mod;
            WfOptIrArena scratch;
            bool right = false;
            if (wf_opt_mod_init(&mod, UINT64_C(8) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20))
            {
                const bool read = wf_opt_parse_ir(ir, strlen(ir), &mod, perr, sizeof(perr));
                const bool accepted = read && wf_opt_verify_module(&scratch, &mod).ok;
                const bool shown = accepted && wf_opt_print_ir(&mod, text, sizeof(text), &length) && strstr(text, " piece ") != NULL;
                right = read == pieces[p].read && accepted == pieces[p].accepted && shown == pieces[p].shown;
                wf_opt_ir_arena_destroy(&scratch);
                wf_opt_mod_destroy(&mod);
            }
            if (!right)
            {
                fprintf(stderr, "FAIL [copy_pieces]: %s with '%s' isn't read, accepted and shown as it should be\n", copies[c].name, pieces[p].text);
            }
            ok = right && ok;
        }
    }
    if (ok)
    {
        printf("  [copy_pieces] PASS (three copies: 16 bytes at a time come back in the text, other numbers are refused, whatever their low half is)\n");
    }
    return ok;
}

// Indirect call signature checks run at interpreter dispatch time (#5568).
static bool test_interp_indirect_call_signature(void)
{
    bool ok = true;
    // 1. Indirect target expects two arguments, call supplies one.
    ok = wf_test_expect_interp_err("call_ind_missing_args",
        "fn @g(i64, i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:i64 = sub.wrap %0, %1\n  ret %2\n}\n"
        "fn @f(ptr) -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = param 0\n  %1:i64 = iconst 5\n  %2:i64 = call.ind %0(%1)\n  ret %2\n}\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @g\n  %1:i64 = call @f(%0)\n  ret %1\n}\n",
        WF_INTERP_ERR_CALL_SIGNATURE) && ok;
    // 2. Indirect target expects i64, call supplies f64.
    ok = wf_test_expect_interp_err("call_ind_arg_type",
        "fn @g(i64) -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = param 0\n  ret %0\n}\n"
        "fn @f(ptr) -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = param 0\n  %1:f64 = fconst 0x4008000000000000\n"
        "  %2:i64 = call.ind %0(%1)\n  ret %2\n}\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @g\n  %1:i64 = call @f(%0)\n  ret %1\n}\n",
        WF_INTERP_ERR_CALL_SIGNATURE) && ok;
    // 3. Indirect target returns i8, call site declares i64 result.
    ok = wf_test_expect_interp_err("call_ind_result_type",
        "fn @g() -> i8 [auto] {\n"
        "bb0:\n  %0:i8 = iconst 0xff\n  ret %0\n}\n"
        "fn @f(ptr) -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = param 0\n  %1:i64 = call.ind %0()\n  ret %1\n}\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @g\n  %1:i64 = call @f(%0)\n  ret %1\n}\n",
        WF_INTERP_ERR_CALL_SIGNATURE) && ok;
    // 4. Indirect call to declared extern with wrong fixed argument type.
    ok = wf_test_expect_interp_err("call_ind_extern_arg_type",
        "extern fn @strlen(ptr) -> i64\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @strlen\n  %1:i64 = iconst 1\n"
        "  %2:i64 = call.ind %0(%1)\n  ret %2\n}\n",
        WF_INTERP_ERR_CALL_SIGNATURE) && ok;
    if (ok)
    {
        printf("  [opt3_2_interp_indirect_call_signature] PASS (4/4 runtime call.ind signature traps)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 4: Linear Complexity Guards (#1353, #1384, #4408, #5549)
// ---------------------------------------------------------------------------
typedef struct WfStressSample WfStressSample;
struct WfStressSample
{
    uint64_t cpu_ns;
    size_t ir_delta_bytes;
    WfOptWorkMetrics metrics;
};

typedef struct WfScopeStressSample WfScopeStressSample;
struct WfScopeStressSample
{
    uint64_t cpu_ns;
    uint64_t capture_bytes;
    uint64_t name_log_entries;
    uint64_t body_toks;
};

static bool wf_run_stress_scale(uint32_t n, WfStressSample* out)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    WfOptModule mod;
    WfOptSsaBuilder ssa;
    WfOptIrArena vs;
    if (wf_opt_mod_init(&mod, UINT64_C(64) << 20) && wf_opt_ssa_init(&ssa, UINT64_C(64) << 20) &&
        wf_opt_ir_arena_init(&vs, UINT64_C(32) << 20))
    {
        const size_t mod_base_used = mod.arena.used;
        memset(&wf_opt_test_metrics, 0, sizeof(wf_opt_test_metrics));
        const uint64_t t0 = wf_test_thread_cpu_ns();
        const uint8_t ptys[1] = { WF_IR_TY_I64 };
        // Stress A: Dense diamond phi web (N diamonds, 4 live SSA variables) + deep expr chain
        const uint32_t sym_a = wf_opt_mod_add_sym(&mod, "stress_phi_web", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
        bool step_ok = wf_opt_ssa_begin_func(&ssa, n * 3u + 16u, n * 16u + 128u, 16u);
        if (step_ok)
        {
            const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
            wf_opt_ssa_set_block(&ssa, bb0);
            const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t c1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 1u, 0u, 0u);
            const uint32_t c0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            uint32_t vars[4];
            for (uint32_t v = 0u; v < 4u; v += 1u)
            {
                vars[v] = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
                (void)wf_opt_ssa_write_var(&ssa, vars[v], p0, 0u, 0u);
            }
            // Deep expression chain of N adds in bb0
            uint32_t acc = p0;
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                acc = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, acc, c1,
                                      BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            (void)wf_opt_ssa_write_var(&ssa, vars[0], acc, 0u, 0u);

            uint32_t cur = bb0;
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const uint32_t bt = wf_opt_ssa_new_block(&ssa);
                const uint32_t bf = wf_opt_ssa_new_block(&ssa);
                const uint32_t bm = wf_opt_ssa_new_block(&ssa);
                wf_opt_ssa_set_block(&ssa, cur);
                const uint32_t rv = wf_opt_ssa_read_var(&ssa, vars[k & 3u], 0u, 0u);
                const uint32_t cond = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, rv, c0,
                                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(WF_IR_ICMP_SGT, 0u), 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cond, bt, bf, 0u, 0u, 0u);
                wf_opt_ssa_set_block(&ssa, bt);
                const uint32_t rt = wf_opt_ssa_read_var(&ssa, vars[k & 3u], 0u, 0u);
                const uint32_t nt = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, rt, c1,
                                                    BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, vars[k & 3u], nt, 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bm, 0u), 0u, 0u);
                wf_opt_ssa_set_block(&ssa, bf);
                const uint32_t rf = wf_opt_ssa_read_var(&ssa, vars[k & 3u], 0u, 0u);
                const uint32_t nf = wf_opt_ssa_emit(&ssa, WF_IR_OP_SUB, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, rf, c1,
                                                    BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, vars[k & 3u], nf, 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bm, 0u), 0u, 0u);
                cur = bm;
            }
            wf_opt_ssa_set_block(&ssa, cur);
            const uint32_t r0 = wf_opt_ssa_read_var(&ssa, vars[0], 0u, 0u);
            const uint32_t r1 = wf_opt_ssa_read_var(&ssa, vars[1], 0u, 0u);
            const uint32_t retv = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, r0, r1,
                                                  BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, retv, BUSTER_WF_IR_VAL_NONE,
                                  BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            step_ok = wf_opt_ssa_finalize(&ssa, &mod, sym_a, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, NULL);
        }

        // Stress B: Wide switch table (N cases -> 1 merge block with N+1-predecessor PHI!)
        const uint32_t sym_b = wf_opt_mod_add_sym(&mod, "stress_wide_switch", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
        if (step_ok && wf_opt_ssa_begin_func(&ssa, n + 4u, n * 4u + 64u, 8u))
        {
            const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
            const uint32_t bb_def = wf_opt_ssa_new_block(&ssa);
            const uint32_t bb_m = wf_opt_ssa_new_block(&ssa);
            wf_opt_ssa_set_block(&ssa, bb0);
            const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t v_res = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
            const uint32_t sc_off = ssa.switch_case_count;
            uint32_t first_case_bb = 0u;
            for (uint32_t c = 0u; c < n; c += 1u)
            {
                const uint32_t cbb = wf_opt_ssa_new_block(&ssa);
                if (c == 0u)
                {
                    first_case_bb = cbb;
                }
                ssa.switch_cases[ssa.switch_case_count].value = (int64_t)c;
                ssa.switch_cases[ssa.switch_case_count].target_bb = cbb;
                ssa.switch_cases[ssa.switch_case_count].edge_ord = 0u;
                ssa.switch_case_count += 1u;
            }
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u, p0, bb_def, 0u,
                                  wf_ir_aux_pack(sc_off, n), 0u, 0u);
            wf_opt_ssa_set_block(&ssa, bb_def);
            const uint32_t cd = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 999u, 0u, 0u);
            (void)wf_opt_ssa_write_var(&ssa, v_res, cd, 0u, 0u);
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bb_m, 0u), 0u, 0u);
            for (uint32_t c = 0u; c < n; c += 1u)
            {
                wf_opt_ssa_set_block(&ssa, first_case_bb + c);
                const uint32_t cv = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                    BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                    (uint64_t)(c * 3u), 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, v_res, cv, 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bb_m, 0u), 0u, 0u);
            }
            wf_opt_ssa_set_block(&ssa, bb_m);
            const uint32_t fr = wf_opt_ssa_read_var(&ssa, v_res, 0u, 0u);
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, fr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, 0u, 0u);
            step_ok = wf_opt_ssa_finalize(&ssa, &mod, sym_b, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, NULL);
        }

        // Stress C: Long basic-block chain (N sequential blocks with SSA live-through variable)
        const uint32_t sym_c = wf_opt_mod_add_sym(&mod, "stress_bb_chain", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
        if (step_ok && wf_opt_ssa_begin_func(&ssa, n + 4u, n * 4u + 64u, 8u))
        {
            const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
            wf_opt_ssa_set_block(&ssa, bb0);
            const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t c1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 1u, 0u, 0u);
            const uint32_t v_a = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
            (void)wf_opt_ssa_write_var(&ssa, v_a, p0, 0u, 0u);
            uint32_t prev = bb0;
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const uint32_t nxt = wf_opt_ssa_new_block(&ssa);
                wf_opt_ssa_set_block(&ssa, prev);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(nxt, 0u), 0u, 0u);
                wf_opt_ssa_set_block(&ssa, nxt);
                const uint32_t ra = wf_opt_ssa_read_var(&ssa, v_a, 0u, 0u);
                const uint32_t na = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, ra, c1,
                                                    BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, v_a, na, 0u, 0u);
                prev = nxt;
            }
            wf_opt_ssa_set_block(&ssa, prev);
            const uint32_t outv = wf_opt_ssa_read_var(&ssa, v_a, 0u, 0u);
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, outv, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, 0u, 0u);
            step_ok = wf_opt_ssa_finalize(&ssa, &mod, sym_c, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, NULL);
        }

        // Stress D (#1353): N diamonds x N distinct block-scoped SSA locals (blocks * vars = 3*N^2 if dense, O(N) sparse)
        const uint32_t sym_d = wf_opt_mod_add_sym(&mod, "stress_1353_sparse_locals", WF_IR_SYM_FUNC_DEF, WF_IR_TY_I64);
        if (step_ok && wf_opt_ssa_begin_func(&ssa, n * 3u + 16u, n * 16u + 128u, n + 16u))
        {
            const uint32_t bb0 = wf_opt_ssa_new_block(&ssa);
            wf_opt_ssa_set_block(&ssa, bb0);
            const uint32_t p0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t c1 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 1u, 0u, 0u);
            const uint32_t c0 = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u,
                                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            const uint32_t v_acc = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
            (void)wf_opt_ssa_write_var(&ssa, v_acc, p0, 0u, 0u);
            uint32_t cur = bb0;
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const uint32_t vk = wf_opt_ssa_decl_local(&ssa, WF_IR_TY_I64, false, false, 8u, 8u);
                const uint32_t bt = wf_opt_ssa_new_block(&ssa);
                const uint32_t bf = wf_opt_ssa_new_block(&ssa);
                const uint32_t bm = wf_opt_ssa_new_block(&ssa);
                wf_opt_ssa_set_block(&ssa, cur);
                const uint32_t rv = wf_opt_ssa_read_var(&ssa, v_acc, 0u, 0u);
                const uint32_t cond = wf_opt_ssa_emit(&ssa, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, rv, c0,
                                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(WF_IR_ICMP_SGT, 0u), 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cond, bt, bf, 0u, 0u, 0u);
                wf_opt_ssa_set_block(&ssa, bt);
                const uint32_t rt = wf_opt_ssa_read_var(&ssa, v_acc, 0u, 0u);
                const uint32_t nt = wf_opt_ssa_emit(&ssa, WF_IR_OP_ADD, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, rt, c1,
                                                    BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, vk, nt, 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bm, 0u), 0u, 0u);
                wf_opt_ssa_set_block(&ssa, bf);
                const uint32_t rf = wf_opt_ssa_read_var(&ssa, v_acc, 0u, 0u);
                const uint32_t nf = wf_opt_ssa_emit(&ssa, WF_IR_OP_SUB, WF_IR_TY_I64, BUSTER_WF_IR_F_WRAP, rf, c1,
                                                    BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, vk, nf, 0u, 0u);
                (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(bm, 0u), 0u, 0u);
                wf_opt_ssa_set_block(&ssa, bm);
                const uint32_t mv = wf_opt_ssa_read_var(&ssa, vk, 0u, 0u);
                (void)wf_opt_ssa_write_var(&ssa, v_acc, mv, 0u, 0u);
                cur = bm;
            }
            wf_opt_ssa_set_block(&ssa, cur);
            const uint32_t outv = wf_opt_ssa_read_var(&ssa, v_acc, 0u, 0u);
            (void)wf_opt_ssa_emit(&ssa, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, outv, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, 0u, 0u);
            step_ok = wf_opt_ssa_finalize(&ssa, &mod, sym_d, WF_IR_TY_I64, 0u, 0u, ptys, NULL, 1u, NULL);
        }

        if (step_ok)
        {
            const size_t homes_ir_delta = mod.arena.used - mod_base_used;
            const WfOptVerifyResult vr = wf_opt_verify_module(&vs, &mod);
            if (!vr.ok)
            {
                fprintf(stderr, "FAIL [stress N=%u]: verify failed: %s\n", n, vr.msg);
            }
            else
            {
                WfOptIrArena hts_arena;
                bool hts_ok = wf_opt_ir_arena_init(&hts_arena, UINT64_C(32) << 20);
                for (uint32_t fi = 0u; fi < mod.func_count && hts_ok; fi += 1u)
                {
                    wf_opt_ir_arena_reset(&hts_arena);
                    const WfOptFunc saved_fn = mod.funcs[fi];
                    WfOptFunc ssa_fn;
                    if (!wf_opt_homes_to_ssa(&hts_arena, &saved_fn, &ssa_fn))
                    {
                        fprintf(stderr, "FAIL [stress N=%u]: homes_to_ssa failed on fn %u\n", n, fi);
                        hts_ok = false;
                    }
                    else
                    {
                        mod.funcs[fi] = ssa_fn;
                        const WfOptVerifyResult svr = wf_opt_verify_func(&vs, &mod, fi);
                        mod.funcs[fi] = saved_fn;
                        if (!svr.ok)
                        {
                            fprintf(stderr, "FAIL [stress N=%u]: SSA verify failed on fn %u: %s\n", n, fi, svr.msg);
                            hts_ok = false;
                        }
                    }
                }
                wf_opt_ir_arena_destroy(&hts_arena);
                if (hts_ok)
                {
                    const uint64_t t1 = wf_test_thread_cpu_ns();
                    out->cpu_ns = t1 - t0;
                    out->ir_delta_bytes = homes_ir_delta;
                    out->metrics = wf_opt_test_metrics;
                    ok = true;
                }
            }
        }
        wf_opt_ir_arena_destroy(&vs);
        wf_opt_ssa_destroy(&ssa);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static bool wf_run_nested_scope_opt1_stress(uint32_t depth, WfScopeStressSample* out)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    const size_t cap = (size_t)depth * 48u + 512u;
    char* const src = (char*)calloc(1u, cap);
    if (src != NULL)
    {
        size_t pos = (size_t)snprintf(src, cap, "int nested_fn(int x) {\nint acc = x;\n");
        for (uint32_t i = 0u; i < depth; i += 1u)
        {
            pos += (size_t)snprintf(src + pos, cap - pos, "{ int t%u = acc + 1; acc = t%u;\n", i, i);
        }
        for (uint32_t i = 0u; i < depth; i += 1u)
        {
            pos += (size_t)snprintf(src + pos, cap - pos, "}\n");
        }
        pos += (size_t)snprintf(src + pos, cap - pos, "return acc;\n}\n");

        WfOptCfg cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.opt_active = true;
        cfg.opt_level = WF_OPT_O2;
        cfg.arch = WF_OPT_ARCH_X86_64;
        cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;

        const uint64_t t0 = wf_test_thread_cpu_ns();
        wf_engine_destroy(&ir_t_eng);
        memset(&ir_t_eng, 0, sizeof(ir_t_eng));
        if (wf_engine_init_ex(&ir_t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) &&
            wf_opt_init_cold(&ir_t_eng, &ir_t_opt, &cfg) &&
            wf_load_source_buf_into_slab(&ir_t_eng, "nested.c", (const uint8_t*)src, (uint64_t)pos) &&
            wf_compile_memory(&ir_t_eng, false))
        {
            const uint64_t t1 = wf_test_thread_cpu_ns();
            out->cpu_ns = t1 - t0;
            out->capture_bytes = ir_t_opt.stats.capture_total_bytes;
            out->name_log_entries = ir_t_opt.stats.name_log_entries;
            out->body_toks = ir_t_opt.stats.captured_body_toks;
            ok = true;
        }
        wf_engine_destroy(&ir_t_eng);
        memset(&ir_t_eng, 0, sizeof(ir_t_eng));
        free(src);
    }
    return ok;
}

static bool wf_test_check_linear_ratio(const char* name, uint64_t small_v, uint64_t large_v, double max_ratio)
{
    bool ok = false;
    if (small_v == 0u)
    {
        fprintf(stderr, "FAIL [linear_complexity/%s]: small_v == 0 (large_v=%llu)\n",
                name, (unsigned long long)large_v);
    }
    else
    {
        const double ratio = (double)large_v / (double)small_v;
        if (ratio > max_ratio)
        {
            fprintf(stderr, "FAIL [linear_complexity/%s]: super-linear scaling %.2fx (%llu -> %llu, limit %.2fx)\n",
                    name, ratio, (unsigned long long)small_v, (unsigned long long)large_v, max_ratio);
        }
        else
        {
            ok = true;
        }
    }
    return ok;
}

static uint64_t wf_stress_total_work(const WfOptWorkMetrics* m)
{
    return m->cfg_edges_walked + m->dom_pred_scans + m->dom_intersect_steps + m->df_walk_steps +
           m->idf_worklist_pops + m->idf_df_edges_scanned + m->rename_blocks + m->rename_phi_fills +
           m->tarjan_steps + m->verify_insts_checked + m->verify_edges_checked + m->verify_phi_args_checked +
           m->home_writes_emitted + m->verify_home_writes_checked;
}

static bool test_linear_complexity_guards(void)
{
    bool ok = false;
    WfStressSample ir_s;
    WfStressSample ir_l;
    WfScopeStressSample sc_s;
    WfScopeStressSample sc_l;
    if (wf_run_stress_scale(256u, &ir_s) && wf_run_stress_scale(1024u, &ir_l) &&
        wf_run_nested_scope_opt1_stress(48u, &sc_s) && wf_run_nested_scope_opt1_stress(192u, &sc_l))
    {
        // Deterministic 4x N scaling checks (zero wall-clock flakiness on loaded CI runners; #5549).
        const double max_4x = 4.5;
        bool checks = true;
        checks = wf_test_check_linear_ratio("ir_delta_bytes", (uint64_t)ir_s.ir_delta_bytes, (uint64_t)ir_l.ir_delta_bytes, max_4x) && checks;
        checks = wf_test_check_linear_ratio("ssa_scratch_peak", ir_s.metrics.ssa_scratch_peak_bytes, ir_l.metrics.ssa_scratch_peak_bytes, max_4x) && checks;
        checks = wf_test_check_linear_ratio("verify_scratch_peak", ir_s.metrics.verify_scratch_peak_bytes, ir_l.metrics.verify_scratch_peak_bytes, max_4x) && checks;
        checks = wf_test_check_linear_ratio("cfg_edges_walked", ir_s.metrics.cfg_edges_walked, ir_l.metrics.cfg_edges_walked, max_4x) && checks;
        checks = wf_test_check_linear_ratio("home_count", ir_s.metrics.home_count, ir_l.metrics.home_count, max_4x) && checks;
        checks = wf_test_check_linear_ratio("home_writes_emitted", ir_s.metrics.home_writes_emitted, ir_l.metrics.home_writes_emitted, max_4x) && checks;
        checks = wf_test_check_linear_ratio("verify_home_writes_checked", ir_s.metrics.verify_home_writes_checked, ir_l.metrics.verify_home_writes_checked, max_4x) && checks;
        checks = wf_test_check_linear_ratio("dom_fixpoint_iters", ir_s.metrics.dom_fixpoint_iters, ir_l.metrics.dom_fixpoint_iters, 1.01) && checks;
        checks = wf_test_check_linear_ratio("dom_pred_scans", ir_s.metrics.dom_pred_scans, ir_l.metrics.dom_pred_scans, max_4x) && checks;
        checks = wf_test_check_linear_ratio("dom_intersect_steps", ir_s.metrics.dom_intersect_steps, ir_l.metrics.dom_intersect_steps, max_4x) && checks;
        checks = wf_test_check_linear_ratio("df_walk_steps", ir_s.metrics.df_walk_steps, ir_l.metrics.df_walk_steps, max_4x) && checks;
        checks = wf_test_check_linear_ratio("df_edges_emitted", ir_s.metrics.df_edges_emitted, ir_l.metrics.df_edges_emitted, max_4x) && checks;
        checks = wf_test_check_linear_ratio("idf_worklist_pops", ir_s.metrics.idf_worklist_pops, ir_l.metrics.idf_worklist_pops, max_4x) && checks;
        checks = wf_test_check_linear_ratio("idf_df_edges_scanned", ir_s.metrics.idf_df_edges_scanned, ir_l.metrics.idf_df_edges_scanned, max_4x) && checks;
        checks = wf_test_check_linear_ratio("phi_count", ir_s.metrics.phi_count, ir_l.metrics.phi_count, max_4x) && checks;
        checks = wf_test_check_linear_ratio("phi_args_total", ir_s.metrics.phi_args_total, ir_l.metrics.phi_args_total, max_4x) && checks;
        checks = wf_test_check_linear_ratio("rename_blocks", ir_s.metrics.rename_blocks, ir_l.metrics.rename_blocks, max_4x) && checks;
        checks = wf_test_check_linear_ratio("rename_phi_fills", ir_s.metrics.rename_phi_fills, ir_l.metrics.rename_phi_fills, max_4x) && checks;
        checks = wf_test_check_linear_ratio("tarjan_steps", ir_s.metrics.tarjan_steps, ir_l.metrics.tarjan_steps, max_4x) && checks;
        checks = wf_test_check_linear_ratio("verify_insts_checked", ir_s.metrics.verify_insts_checked, ir_l.metrics.verify_insts_checked, max_4x) && checks;
        checks = wf_test_check_linear_ratio("verify_edges_checked", ir_s.metrics.verify_edges_checked, ir_l.metrics.verify_edges_checked, max_4x) && checks;
        checks = wf_test_check_linear_ratio("verify_phi_args_checked", ir_s.metrics.verify_phi_args_checked, ir_l.metrics.verify_phi_args_checked, max_4x) && checks;
        checks = wf_test_check_linear_ratio("scopes_capture_bytes", sc_s.capture_bytes, sc_l.capture_bytes, max_4x) && checks;
        if (sc_s.name_log_entries != 0u || sc_l.name_log_entries != 0u)
        {
            // Only a declaration at file scope that changes what an earlier function names has an entry.
            fprintf(stderr, "FAIL [linear_complexity/scopes_name_log]: %llu and %llu entries for the names of blocks\n",
                    (unsigned long long)sc_s.name_log_entries, (unsigned long long)sc_l.name_log_entries);
            checks = false;
        }
        checks = wf_test_check_linear_ratio("scopes_body_toks", sc_s.body_toks, sc_l.body_toks, max_4x) && checks;

        if (checks)
        {
            const uint64_t work_s = wf_stress_total_work(&ir_s.metrics);
            const uint64_t work_l = wf_stress_total_work(&ir_l.metrics);
            const double mem_ratio = (double)ir_l.ir_delta_bytes / (double)ir_s.ir_delta_bytes;
            const double ssa_ratio = (double)ir_l.metrics.ssa_scratch_peak_bytes / (double)ir_s.metrics.ssa_scratch_peak_bytes;
            const double ver_ratio = (double)ir_l.metrics.verify_scratch_peak_bytes / (double)ir_s.metrics.verify_scratch_peak_bytes;
            const double work_ratio = (double)work_l / (double)work_s;
            const double sc_mem_ratio = (double)sc_l.capture_bytes / (double)sc_s.capture_bytes;
            const double cpu_ratio = ir_s.cpu_ns != 0u ? (double)ir_l.cpu_ns / (double)ir_s.cpu_ns : 0.0;
            printf("  [opt3_1_linear_complexity] PASS (4x N: ir_mem=%.2fx, ssa_scratch=%.2fx, ver_scratch=%.2fx, work=%.2fx, dom_iters=%llu->%llu; scopes_mem=%.2fx; advisory_cpu=%.2fx [%.2f->%.2f ms])\n",
                   mem_ratio, ssa_ratio, ver_ratio, work_ratio,
                   (unsigned long long)ir_s.metrics.dom_fixpoint_iters, (unsigned long long)ir_l.metrics.dom_fixpoint_iters,
                   sc_mem_ratio, cpu_ratio, (double)ir_s.cpu_ns / 1e6, (double)ir_l.cpu_ns / 1e6);
            ok = true;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 5: Interpreter Scalar Integers, i128, Parallel Phis & Div/Overflow Traps
// ---------------------------------------------------------------------------
static bool test_interp_scalar_int_and_i128(void)
{
    bool ok = true;
    // Fibonacci with simultaneous parallel phi2 swap: (a, b) = (b, a + b)
    const char* const fib_ir =
        "fn @fib_and_i128(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = iconst 0\n"
        "  %2:i64 = iconst 1\n"
        "  br bb1\n"
        "bb1:\n"
        "  %3:i64 = phi2 %1, %8\n"
        "  %4:i64 = phi2 %1, %5\n"
        "  %5:i64 = phi2 %2, %7\n"
        "  %6:i1 = icmp slt %3, %0\n"
        "  cond_br %6, bb2, bb3\n"
        "bb2:\n"
        "  %7:i64 = add.wrap %4, %5\n"
        "  %8:i64 = add.wrap %3, %2\n"
        "  br bb1\n"
        "bb3:\n"
        "  %9:i64 = iconst 0x0000000000000003\n"
        "  %10:i128 = i128.make %4, %9\n"
        "  %11:i64 = iconst 0x0000000000000003\n"
        "  %12:i128 = zext %11\n"
        "  %13:i128 = udiv %10, %12\n"
        "  %14:i64 = i128.hi %13\n"
        "  %15:i64 = i128.lo %13\n"
        "  %16:i64 = mul.wrap %14, %11\n"
        "  %17:i64 = add.wrap %15, %16\n"
        "  ret %17\n"
        "}\n";
    WfInterpVal arg;
    memset(&arg, 0, sizeof(arg));
    arg.ty = WF_IR_TY_I64;
    arg.v.u64 = 10u; // fib(10) = 55; ((3<<64) | 55) / 3 -> hi=1, lo=18 -> 18 + 1*3 = 21!
    WfOptInterpResult r;
    if (!wf_test_parse_verify_and_run(fib_ir, "fib_and_i128", &arg, 1u, &r, true) || !r.ok || r.ret_u64 != 21u)
    {
        fprintf(stderr, "FAIL [interp_int]: fib_and_i128 failed (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // Div-by-zero trap
    const char* const div0_ir =
        "fn @div0() -> i32 [auto] {\n"
        "bb0:\n  %0:i32 = iconst 7\n  %1:i32 = iconst 0\n  %2:i32 = sdiv %0, %1\n  ret %2\n}\n";
    if (!wf_test_parse_verify_and_run(div0_ir, "div0", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_DIV_ZERO)
    {
        fprintf(stderr, "FAIL [interp_int]: div0 did not trap cleanly (err=%u)\n", (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // Paired flagged (nsw/nuw/exact) vs. unflagged/wrap arithmetic checks!
    static const struct
    {
        const char* name;
        const char* ir_plain;
        uint64_t plain_ret;
        const char* ir_flagged;
        uint8_t flagged_err;
    } flag_pairs[] = {
        {
            "add_nsw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x7fffffff\n  %1:i32 = iconst 1\n  %2:i32 = add.wrap %0, %1\n  ret %2\n}\n",
            0x80000000u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x7fffffff\n  %1:i32 = iconst 1\n  %2:i32 = add.nsw %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_NSW_OVERFLOW,
        },
        {
            "add_nuw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0xffffffff\n  %1:i32 = iconst 1\n  %2:i32 = add.wrap %0, %1\n  ret %2\n}\n",
            0u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0xffffffff\n  %1:i32 = iconst 1\n  %2:i32 = add.nuw %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_NUW_OVERFLOW,
        },
        {
            "sub_nuw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0\n  %1:i32 = iconst 1\n  %2:i32 = sub.wrap %0, %1\n  ret %2\n}\n",
            0xffffffffu,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0\n  %1:i32 = iconst 1\n  %2:i32 = sub.nuw %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_NUW_OVERFLOW,
        },
        {
            "mul_nsw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 100000\n  %1:i32 = mul.wrap %0, %0\n  ret %1\n}\n",
            1410065408u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 100000\n  %1:i32 = mul.nsw %0, %0\n  ret %1\n}\n",
            WF_INTERP_ERR_NSW_OVERFLOW,
        },
        {
            "shl_nsw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x40000000\n  %1:i32 = iconst 1\n  %2:i32 = shl.wrap %0, %1\n  ret %2\n}\n",
            0x80000000u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x40000000\n  %1:i32 = iconst 1\n  %2:i32 = shl.nsw %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_NSW_OVERFLOW,
        },
        {
            "shl_nuw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x80000000\n  %1:i32 = iconst 1\n  %2:i32 = shl.wrap %0, %1\n  ret %2\n}\n",
            0u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x80000000\n  %1:i32 = iconst 1\n  %2:i32 = shl.nuw %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_NUW_OVERFLOW,
        },
        {
            "neg_nsw_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x80000000\n  %1:i32 = neg.wrap %0\n  ret %1\n}\n",
            0x80000000u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x80000000\n  %1:i32 = neg.nsw %0\n  ret %1\n}\n",
            WF_INTERP_ERR_NSW_OVERFLOW,
        },
        {
            "lshr_exact_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 3\n  %1:i32 = iconst 1\n  %2:i32 = lshr %0, %1\n  ret %2\n}\n",
            1u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 3\n  %1:i32 = iconst 1\n  %2:i32 = lshr.exact %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_EXACT_LOSS,
        },
        {
            "ashr_exact_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst -3\n  %1:i32 = iconst 1\n  %2:i32 = ashr %0, %1\n  ret %2\n}\n",
            0xfffffffeu,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst -3\n  %1:i32 = iconst 1\n  %2:i32 = ashr.exact %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_EXACT_LOSS,
        },
        {
            "sdiv_exact_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 7\n  %1:i32 = iconst 2\n  %2:i32 = sdiv %0, %1\n  ret %2\n}\n",
            3u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 7\n  %1:i32 = iconst 2\n  %2:i32 = sdiv.exact %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_EXACT_LOSS,
        },
        {
            "udiv_exact_i32",
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 7\n  %1:i32 = iconst 2\n  %2:i32 = udiv %0, %1\n  ret %2\n}\n",
            3u,
            "fn @f() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 7\n  %1:i32 = iconst 2\n  %2:i32 = udiv.exact %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_EXACT_LOSS,
        },
        {
            "add_nsw_i128",
            "fn @f() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 0xffffffffffffffff\n  %1:i64 = iconst 0x7fffffffffffffff\n  %2:i128 = i128.make %0, %1\n  %3:i64 = iconst 1\n  %4:i128 = zext %3\n  %5:i128 = add.wrap %2, %4\n  %6:i64 = i128.hi %5\n  ret %6\n}\n",
            UINT64_C(0x8000000000000000),
            "fn @f() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 0xffffffffffffffff\n  %1:i64 = iconst 0x7fffffffffffffff\n  %2:i128 = i128.make %0, %1\n  %3:i64 = iconst 1\n  %4:i128 = zext %3\n  %5:i128 = add.nsw %2, %4\n  %6:i64 = i128.hi %5\n  ret %6\n}\n",
            WF_INTERP_ERR_NSW_OVERFLOW,
        },
        {
            "lshr_exact_i128",
            "fn @f() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 3\n  %1:i128 = zext %0\n  %2:i64 = iconst 1\n  %3:i128 = zext %2\n  %4:i128 = lshr %1, %3\n  %5:i64 = i128.lo %4\n  ret %5\n}\n",
            1u,
            "fn @f() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 3\n  %1:i128 = zext %0\n  %2:i64 = iconst 1\n  %3:i128 = zext %2\n  %4:i128 = lshr.exact %1, %3\n  %5:i64 = i128.lo %4\n  ret %5\n}\n",
            WF_INTERP_ERR_EXACT_LOSS,
        },
    };
    const size_t npairs = sizeof(flag_pairs) / sizeof(flag_pairs[0]);
    for (size_t i = 0u; i < npairs; i += 1u)
    {
        WfOptInterpResult rp;
        WfOptInterpResult rf;
        const bool ok_p = wf_test_parse_verify_and_run(flag_pairs[i].ir_plain, "f", NULL, 0u, &rp, true);
        const bool ok_f = wf_test_parse_verify_and_run(flag_pairs[i].ir_flagged, "f", NULL, 0u, &rf, true);
        if (!ok_p || !rp.ok || rp.ret_u64 != flag_pairs[i].plain_ret || !ok_f || rf.ok || rf.err != flag_pairs[i].flagged_err)
        {
            fprintf(stderr, "FAIL [interp_flag_pair/%s]: plain(ok=%d ret=0x%llx exp=0x%llx) flagged(ok=%d err=%u exp=%u)\n",
                    flag_pairs[i].name, rp.ok ? 1 : 0, (unsigned long long)rp.ret_u64,
                    (unsigned long long)flag_pairs[i].plain_ret, rf.ok ? 1 : 0,
                    (unsigned)rf.err, (unsigned)flag_pairs[i].flagged_err);
            ok = false;
        }
        wf_opt_interp_result_destroy(&rp);
        wf_opt_interp_result_destroy(&rf);
    }

    // Valid (non-overflowing / exact-divisible) flagged ops MUST still pass!
    const char* const valid_flagged_ir =
        "fn @ok_flags() -> i32 [auto] {\n"
        "bb0:\n"
        "  %0:i32 = iconst 100\n"
        "  %1:i32 = iconst 20\n"
        "  %2:i32 = add.nsw.nuw %0, %1\n"
        "  %3:i32 = iconst 2\n"
        "  %4:i32 = lshr.exact %2, %3\n"
        "  %5:i32 = iconst 3\n"
        "  %6:i32 = sdiv.exact %4, %5\n"
        "  ret %6\n"
        "}\n";
    // (100 + 20) >> 2 = 30; 30 / 3 = 10!
    if (!wf_test_parse_verify_and_run(valid_flagged_ir, "ok_flags", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 10u)
    {
        fprintf(stderr, "FAIL [interp_int]: valid nsw/nuw/exact failed (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    if (ok)
    {
        printf("  [opt3_2_interp_int_i128_phi] PASS (parallel phi2 + i128 + div0 + 13 paired nsw/nuw/exact checks)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 6: Interpreter IEEE-754 f32, f64, f80, FMA, -0.0 & NaN Predicates
// ---------------------------------------------------------------------------
static bool test_interp_fp_f32_f64_f80(void)
{
    bool ok = true;
    // Tests fma(2.0, 3.5, 1.25) == 8.25, f80 (1.0L + 1.0L == 2.0L), -0.0 sign bit, and NaN fcmp uno/oeq.
    const char* const fp_ir =
        "fn @fp_test() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = fconst 0x4000000000000000\n"
        "  %1:f64 = fconst 0x400c000000000000\n"
        "  %2:f64 = fconst 0x3ff4000000000000\n"
        "  %3:f64 = fma %0, %1, %2\n"
        "  %4:f64 = fconst 0x4020800000000000\n"
        "  %5:i1 = fcmp oeq %3, %4\n"
        "  %6:f64 = fconst 0x8000000000000000\n"
        "  %7:i64 = bitcast %6\n"
        "  %8:i64 = iconst 0x8000000000000000\n"
        "  %9:i1 = icmp eq %7, %8\n"
        "  %10:f64 = fconst 0x7ff8000000000001\n"
        "  %11:i1 = fcmp uno %10, %0\n"
        "  %12:i1 = fcmp oeq %10, %10\n"
        "  %13:i1 = icmp ne %12, %11\n"
        "  %14:f80 = fconst 0x8000000000000000 0x0000000000003fff\n"
        "  %15:f80 = fadd %14, %14\n"
        "  %16:i64 = fptosi %15\n"
        "  %17:i64 = iconst 2\n"
        "  %18:i1 = icmp eq %16, %17\n"
        "  %19:i1 = and %5, %9\n"
        "  %20:i1 = and %11, %13\n"
        "  %21:i1 = and %19, %20\n"
        "  %22:i1 = and %21, %18\n"
        "  %23:i1 = fcmp.fenv solt %0, %1\n"
        "  %24:i1 = fcmp.fenv solt %10, %0\n"
        "  %25:i1 = icmp ne %23, %24\n"
        "  %26:i1 = and %22, %25\n"
        "  %27:i64 = zext %26\n"
        "  ret %27\n"
        "}\n";
    const char* const bad_sig_ir =
        "fn @bad_sig() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:f64 = fconst 0x3ff0000000000000\n"
        "  %1:i1 = fcmp solt %0, %0\n"
        "  %2:i64 = zext %1\n"
        "  ret %2\n"
        "}\n";
    WfOptInterpResult r;
    if (!wf_test_parse_verify_and_run(fp_ir, "fp_test", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 1u)
    {
        fprintf(stderr, "FAIL [interp_fp]: fp_test failed (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    else if (!wf_test_parse_verify_and_run(bad_sig_ir, "bad_sig", NULL, 0u, NULL, false))
    {
        fprintf(stderr, "FAIL [interp_fp]: verifier accepted signalling fcmp without fenv flag\n");
        ok = false;
    }
    else
    {
        printf("  [opt3_2_interp_fp_f32_f64_f80] PASS (fma + -0.0 sign bit + NaN uno/oeq + solt + x87 f80)\n");
    }
    wf_opt_interp_result_destroy(&r);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 7: Jump Tables (br_table) & Computed Goto (blockaddr + indirect_br)
// ---------------------------------------------------------------------------
// The interpreters' long double against this processor's x87: + - * / and fmal on every pair of 40 values, NaNs of both kinds
// and signs among them, with their bytes. Where the host's long double is another format there is nothing to compare.
static bool test_interp_x87(void)
{
    bool ok = true;
#if defined(__x86_64__) && LDBL_MANT_DIG == 64
    static const struct
    {
        uint64_t significand;
        uint16_t exponent;
    } values[20] = {
        { 0u, 0u },
        { 1u, 0u },
        { UINT64_C(0x7fffffffffffffff), 0u },
        { UINT64_C(0x8000000000000000), 1u },
        { UINT64_C(0x8000000000000001), 1u },
        { UINT64_C(0xffffffffffffffff), 16382u },
        { UINT64_C(0x8000000000000000), 16383u },
        { UINT64_C(0x8000000000000001), 16383u },
        { UINT64_C(0xcccccccccccccccd), 16380u },
        { UINT64_C(0xaaaaaaaaaaaaaaab), 16381u },
        { UINT64_C(0xc000000000000000), 16384u },
        { UINT64_C(0x8000000000000000), 16447u },
        { UINT64_C(0xffffffffffffffff), 32766u },
        { UINT64_C(0x8000000000000000), 32767u }, // infinity
        { UINT64_C(0xc000000000000000), 32767u }, // quiet NaNs
        { UINT64_C(0xc000000000000001), 32767u },
        { UINT64_C(0xffffffffffffffff), 32767u },
        { UINT64_C(0x8000000000000001), 32767u }, // signaling ones
        { UINT64_C(0xa000000000000000), 32767u },
        { UINT64_C(0xbfffffffffffffff), 32767u },
    };
    static const char* const names[5] = { "a + b", "a - b", "a * b", "a / b", "fmal(a, b, c)" };
    uint32_t checked = 0u;
    for (uint32_t i = 0u; i < 40u * 40u * 40u; i += 1u)
    {
        const uint32_t at[3] = { i % 40u, i / 40u % 40u, i / 1600u };
        WfF80 x[3];
        volatile long double y[3];
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            x[k] = wf_ldouble_join(values[at[k] >> 1].significand, (uint16_t)(values[at[k] >> 1].exponent | (at[k] & 1u) << 15));
            long double host = 0.0L;
            memcpy(&host, &x[k], 10u);
            y[k] = host;
        }
        // Two operands need one round of the third.
        for (uint32_t op = at[2] == 0u ? 0u : 4u; op < 5u; op += 1u)
        {
            const WfF80 got = op == 4u ? wf_interp_fmal(x[0], x[1], x[2]) : wf_interp_x87((WfRealOp)op, x[0], x[1]);
            const long double want = op == 0u ? y[0] + y[1] : (op == 1u ? y[0] - y[1] : (op == 2u ? y[0] * y[1] : (op == 3u ? y[0] / y[1] : fmal(y[0], y[1], y[2]))));
            checked += 1u;
            if (memcmp(&got, &want, 10u) != 0 && ok)
            {
                uint64_t bits[2] = { 0u, 0u };
                memcpy(&bits[0], &got, 8u);
                memcpy(&bits[1], &want, 8u);
                fprintf(stderr, "  [interp_x87] FAIL: %s of values %u, %u and %u has the significand 0x%016llx and not 0x%016llx, or another exponent\n", names[op],
                        at[0], at[1], at[2], (unsigned long long)bits[0], (unsigned long long)bits[1]);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [interp_x87] PASS (%u results of the interpreters' long double are x87's, their NaNs too)\n", checked);
    }
#endif
    return ok;
}

static bool test_interp_jump_table_and_computed_goto(void)
{
    bool ok = true;
    // Mini bytecode VM using computed goto (indirect_br) + br_table!
    // Program ops: [1 (add 10), 2 (mul 3), 1 (add 10), 0 (halt)] -> ((0 + 10) * 3) + 10 = 40!
    const char* const vm_ir =
        "global @g_prog rodata align 4 size 16 = hex \"01000000020000000100000000000000\"\n"
        "fn @run_vm() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:ptr = alloca size 24 align 8\n"
        "  %1:ptr = blockaddr bb2\n"
        "  %2:ptr = blockaddr bb3\n"
        "  %3:ptr = blockaddr bb4\n"
        "  %4:i64 = iconst 8\n"
        "  %5:i64 = iconst 16\n"
        "  %6:ptr = ptradd %0, %4\n"
        "  %7:ptr = ptradd %0, %5\n"
        "  store %0, %1 align 8 alias 0\n"
        "  store %6, %2 align 8 alias 0\n"
        "  store %7, %3 align 8 alias 0\n"
        "  %8:ptr = symaddr @g_prog\n"
        "  %9:i64 = iconst 0\n"
        "  %10:i64 = iconst 1\n"
        "  %11:i64 = iconst 3\n"
        "  %12:i64 = iconst 10\n"
        "  %13:i64 = iconst 2\n"
        "  br bb1\n"
        "bb1:\n"
        "  %14:i64 = phi %9, %23, %25\n"
        "  %15:i64 = phi %9, %24, %26\n"
        "  %16:i64 = shl %14, %13\n"
        "  %17:ptr = ptradd %8, %16\n"
        "  %18:i32 = load %17 align 4 alias 3\n"
        "  %19:i64 = sext %18\n"
        "  %20:i64 = shl %19, %11\n"
        "  %21:ptr = ptradd %0, %20\n"
        "  %22:ptr = load %21 align 8 alias 0\n"
        "  indirect_br %22 [bb2, bb3, bb4]\n"
        "bb2 [addr_taken]:\n"
        "  br_table %15, default bb5 [40 => bb6]\n"
        "bb3 [addr_taken]:\n"
        "  %23:i64 = add.wrap %14, %10\n"
        "  %24:i64 = add.wrap %15, %12\n"
        "  br bb1\n"
        "bb4 [addr_taken]:\n"
        "  %25:i64 = add.wrap %14, %10\n"
        "  %26:i64 = mul.wrap %15, %11\n"
        "  br bb1\n"
        "bb5:\n"
        "  %27:i64 = iconst 999\n"
        "  ret %27\n"
        "bb6:\n"
        "  ret %15\n"
        "}\n";
    WfOptInterpResult r;
    if (!wf_test_parse_verify_and_run(vm_ir, "run_vm", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 40u)
    {
        fprintf(stderr, "FAIL [interp_vm]: run_vm failed (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // Negative: indirect_br through bogus non-blockaddr pointer MUST trap!
    const char* const bad_ind_ir =
        "fn @bad_ind() -> void [auto] {\n"
        "bb0:\n  %0:i64 = iconst 12345\n  %1:ptr = inttoptr %0\n  indirect_br %1 [bb1]\n"
        "bb1 [addr_taken]:\n  ret\n}\n";
    if (!wf_test_parse_verify_and_run(bad_ind_ir, "bad_ind", NULL, 0u, &r, true) || r.ok ||
        r.err != WF_INTERP_ERR_BAD_BLOCKADDR)
    {
        fprintf(stderr, "FAIL [interp_vm]: bad indirect_br did not trap (err=%u)\n", (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    if (ok)
    {
        printf("  [opt3_2_interp_br_table_and_computed_goto] PASS (indirect_br VM dispatch + br_table + bad-target trap)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 8: By-Value Aggregates (Inline <=64B & Large >64B) + C17 Variadics (va_arg)
// ---------------------------------------------------------------------------
static bool test_interp_aggregates_and_variadics(void)
{
    bool ok = true;
    const char* const agg_va_ir =
        "extern fn @vsnprintf(ptr, i64, ptr, ptr) -> i32\n"
        "global @g_fmt rodata align 1 size 6 = hex \"25643a256400\"\n" // "%d:%d\0"
        "fn @make_big(i64) -> agg 96 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:ptr = alloca size 96 align 8\n"
        "  %2:i64 = iconst 88\n"
        "  %3:ptr = ptradd %1, %2\n"
        "  store %3, %0 align 8 alias 0\n"
        "  %4:agg = agg.load %1 size 96 align 8 alias 0\n"
        "  ret %4\n"
        "}\n"
        "fn @va_sum(i32, ...) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i32 = param 0\n"
        "  %1:ptr = alloca size 32 align 8\n"
        "  %2:ptr = alloca size 32 align 8\n"
        "  va_start %1\n"
        "  va_copy %2, %1\n"
        "  %3:i64 = va_arg %1\n"
        "  %4:agg = va_arg %1 size 96\n"
        "  %5:ptr = alloca size 96 align 8\n"
        "  agg.store %5, %4 size 96 align 8 alias 0\n"
        "  %6:i64 = iconst 88\n"
        "  %7:ptr = ptradd %5, %6\n"
        "  %8:i64 = load %7 align 8 alias 0\n"
        "  %9:i64 = add.wrap %3, %8\n"
        "  %10:i64 = va_arg %2\n"
        "  %11:i64 = add.wrap %9, %10\n"
        "  va_end %1\n"
        "  va_end %2\n"
        "  ret %11\n"
        "}\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 100\n"
        "  %1:agg = call @make_big(%0)\n"
        "  %2:i32 = iconst 2\n"
        "  %3:i64 = iconst 25\n"
        "  %4:i64 = call @va_sum(%2, %3, %1)\n"
        "  ret %4\n"
        "}\n";
    WfOptInterpResult r;
    // 25 + 100 + 25 (via va_copy!) = 150!
    if (!wf_test_parse_verify_and_run(agg_va_ir, "entry", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 150u)
    {
        fprintf(stderr, "FAIL [interp_agg_va]: failed (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    else
    {
        printf("  [opt3_2_interp_aggregates_and_variadics] PASS (96B by-value agg return + va_arg agg + va_copy)\n");
    }
    wf_opt_interp_result_destroy(&r);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 9: Volatile & _Atomic Load/Store/RMW/CAS/Fence + Deterministic Trace
// ---------------------------------------------------------------------------
static bool test_interp_volatile_and_atomics_trace(void)
{
    bool ok = true;
    const char* const at_ir =
        "fn @atomics_test() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:ptr = alloca size 8 align 8\n"
        "  %1:i64 = iconst 10\n"
        "  store.volatile %0, %1 align 8 alias 0\n"
        "  %2:i64 = load.volatile %0 align 8 alias 0\n"
        "  %3:i64 = iconst 5\n"
        "  %4:i64 = atomic.rmw.seq_cst add %0, %3 align 8 alias 0\n"
        "  %5:i64 = iconst 15\n"
        "  %6:i64 = iconst 42\n"
        "  %7:i64 = atomic.cas.acq_rel %0, %5, %6 align 8 alias 0\n"
        "  %8:i64 = atomic.cas.acq_rel.weak %0, %5, %1 align 8 alias 0\n"
        "  fence.seq_cst\n"
        "  %9:i64 = atomic.load.acquire %0 align 8 alias 0\n"
        "  %10:i64 = add.wrap %2, %4\n"
        "  %11:i64 = add.wrap %10, %7\n"
        "  %12:i64 = add.wrap %11, %8\n"
        "  %13:i64 = add.wrap %12, %9\n"
        "  ret %13\n"
        "}\n";
    WfOptInterpResult r;
    // v2=10, rmw_old=10 (mem=15), cas1_old=15 (succeeds -> mem=42), cas2_old=42 (fails -> mem=42), load=42 -> sum=119!
    if (!wf_test_parse_verify_and_run(at_ir, "atomics_test", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 119u)
    {
        fprintf(stderr, "FAIL [interp_atomics]: wrong result (ok=%d ret=%llu msg=%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    else if (r.trace_count != 7u ||
             r.trace[0].kind != WF_TRACE_VOLATILE_STORE || r.trace[1].kind != WF_TRACE_VOLATILE_LOAD ||
             r.trace[2].kind != WF_TRACE_ATOMIC_RMW || r.trace[2].mem_order != WF_IR_MO_SEQ_CST ||
             r.trace[3].kind != WF_TRACE_ATOMIC_CAS || r.trace[3].size_or_subop != 1u ||
             r.trace[4].kind != WF_TRACE_ATOMIC_CAS || r.trace[4].size_or_subop != 0u ||
             r.trace[5].kind != WF_TRACE_FENCE || r.trace[6].kind != WF_TRACE_ATOMIC_LOAD ||
             r.trace[6].mem_order != WF_IR_MO_ACQUIRE)
    {
        fprintf(stderr, "FAIL [interp_atomics]: trace mismatch (count=%u)\n", r.trace_count);
        ok = false;
    }
    else
    {
        printf("  [opt3_2_interp_volatile_and_atomics] PASS (ret=119, 7 ordered volatile/atomic/CAS/fence trace events)\n");
    }
    wf_opt_interp_result_destroy(&r);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 10: T3 Mapped 4 KiB Page + Suppressed-Lane Semantics & Strict OOB/Guard Traps
// ---------------------------------------------------------------------------
static bool test_interp_t3_mapped_page_and_bounds(void)
{
    bool ok = true;
    WfOptInterpResult r;

    // 10A: Same-page 64B aligned load over a 20-byte object (lanes 0..19 active, 20..63 suppressed -> PASSES!).
    const char* const t3_same_page_ir =
        "global @g_buf rodata align 64 size 20 = hex \"0102030405060708090a0b0c0d0e0f1011121314\"\n"
        "fn @t3_ok() -> i64 [auto, x86-64-v4] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_buf\n"
        "  %1:k64 = iconst 0x00000000000fffff\n"
        "  %2:i8 = iconst 0x77\n"
        "  %3:v512 = vbroadcast %2\n"
        "  %4:v512 = load.aligned_page %0, %1, %3 block 64 elem 1 alias 0\n"
        "  %5:i8 = vextract %4 lane 19 elem 1\n"
        "  %6:i8 = vextract %4 lane 20 elem 1\n"
        "  %7:i64 = zext %5\n"
        "  %8:i64 = zext %6\n"
        "  %9:i64 = iconst 256\n"
        "  %10:i64 = mul.wrap %8, %9\n"
        "  %11:i64 = add.wrap %10, %7\n"
        "  ret %11\n"
        "}\n";
    // lane 19 = 0x14 (20), suppressed lane 20 = passthru 0x77 -> (0x77 << 8) | 0x14 = 0x7714!
    if (!wf_test_parse_verify_and_run(t3_same_page_ir, "t3_ok", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 0x7714u)
    {
        fprintf(stderr, "FAIL [t3_same_page]: ok=%d ret=0x%llx msg=%s\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10B: Same-page aligned-down prefix load on a 32-byte page_end object (lanes 0..31 suppressed, 32..63 active -> PASSES!).
    const char* const t3_prefix_ir =
        "global @g_end rodata align 32 size 32 page_end = hex "
        "\"2a0000000000000000000000000000000000000000000000000000000000005b\"\n"
        "fn @t3_prefix() -> i64 [auto, x86-64-v4] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_end\n"
        "  %1:i64 = iconst -32\n"
        "  %2:ptr = ptradd %0, %1\n"
        "  %3:k64 = iconst 0xffffffff00000000\n"
        "  %4:i8 = iconst 0x00\n"
        "  %5:v512 = vbroadcast %4\n"
        "  %6:v512 = load.aligned_page %2, %3, %5 block 64 elem 1 alias 0\n"
        "  %7:i8 = vextract %6 lane 32 elem 1\n"
        "  %8:i8 = vextract %6 lane 63 elem 1\n"
        "  %9:i64 = zext %7\n"
        "  %10:i64 = zext %8\n"
        "  %11:i64 = add.wrap %9, %10\n"
        "  ret %11\n"
        "}\n";
    // 0x2a (42) + 0x5b (91) = 133!
    if (!wf_test_parse_verify_and_run(t3_prefix_ir, "t3_prefix", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 133u)
    {
        fprintf(stderr, "FAIL [t3_prefix]: ok=%d ret=%llu msg=%s\n", r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10C: Active lane 20 past 20-byte object -> TRAPS OOB!
    const char* const t3_active_oob_ir =
        "global @g_buf rodata align 64 size 20 = hex \"0102030405060708090a0b0c0d0e0f1011121314\"\n"
        "fn @t3_oob() -> void [auto, x86-64-v4] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_buf\n"
        "  %1:k64 = iconst 0x00000000001fffff\n"
        "  %2:i8 = iconst 0\n"
        "  %3:v512 = vbroadcast %2\n"
        "  %4:v512 = load.aligned_page %0, %1, %3 block 64 elem 1 alias 0\n"
        "  ret\n}\n";
    if (!wf_test_parse_verify_and_run(t3_active_oob_ir, "t3_oob", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_OOB)
    {
        fprintf(stderr, "FAIL [t3_active_oob]: expected OOB trap, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10D: Stepping into unmapped 4 KiB guard page (even with mask == 0!) -> TRAPS GUARD_PAGE!
    const char* const t3_guard_ir =
        "global @g_end rodata align 32 size 32 page_end = hex "
        "\"0000000000000000000000000000000000000000000000000000000000000000\"\n"
        "fn @t3_guard() -> void [auto, x86-64-v4] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_end\n"
        "  %1:i64 = iconst 32\n"
        "  %2:ptr = ptradd %0, %1\n"
        "  %3:k64 = iconst 0\n"
        "  %4:i8 = iconst 0\n"
        "  %5:v512 = vbroadcast %4\n"
        "  %6:v512 = load.aligned_page %2, %3, %5 block 64 elem 1 alias 0\n"
        "  ret\n}\n";
    if (!wf_test_parse_verify_and_run(t3_guard_ir, "t3_guard", NULL, 0u, &r, true) || r.ok ||
        r.err != WF_INTERP_ERR_GUARD_PAGE)
    {
        fprintf(stderr, "FAIL [t3_guard]: expected GUARD_PAGE trap, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10E: Ordinary load past byte 20 of same object -> STRICT OOB trap!
    const char* const ord_oob_ir =
        "global @g_buf rodata align 64 size 20 = hex \"0102030405060708090a0b0c0d0e0f1011121314\"\n"
        "fn @ord_oob() -> i8 [auto] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_buf\n"
        "  %1:i64 = iconst 20\n"
        "  %2:ptr = ptradd %0, %1\n"
        "  %3:i8 = load %2 align 1 alias 0\n"
        "  ret %3\n}\n";
    if (!wf_test_parse_verify_and_run(ord_oob_ir, "ord_oob", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_OOB)
    {
        fprintf(stderr, "FAIL [ord_oob]: expected OOB trap, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10F: Write to .rodata -> RO_WRITE trap; UAF after free -> UAF trap!
    const char* const ro_wr_ir =
        "global @g_ro rodata align 4 size 4 = hex \"01020304\"\n"
        "fn @ro_wr() -> void [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @g_ro\n  %1:i8 = iconst 9\n  store %0, %1 align 1 alias 0\n  ret\n}\n";
    if (!wf_test_parse_verify_and_run(ro_wr_ir, "ro_wr", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_RO_WRITE)
    {
        fprintf(stderr, "FAIL [ro_wr]: expected RO_WRITE trap, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    const char* const uaf_ir =
        "extern fn @malloc(i64) -> ptr\n"
        "extern fn @free(ptr) -> void\n"
        "fn @uaf() -> i8 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 16\n  %1:ptr = call @malloc(%0)\n  call @free(%1)\n  %2:i8 = load %1 align 1 alias 0\n  ret %2\n}\n";
    if (!wf_test_parse_verify_and_run(uaf_ir, "uaf", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_UAF)
    {
        fprintf(stderr, "FAIL [uaf]: expected UAF trap, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 10G: Dynamic alloca exact bounds: valid 32B passes, 0B deref -> OOB, undef size -> UNDEF_USE, >16 MiB -> OOM!
    const char* const dyn_ok_ir =
        "fn @dyn_ok() -> i64 [auto] {\n"
        "bb0:\n  %0:i64 = iconst 32\n  %1:ptr = alloca dyn %0 size 0 align 16\n"
        "  %2:i64 = iconst 24\n  %3:ptr = ptradd %1, %2\n  %4:i64 = iconst 77\n"
        "  store %3, %4 align 8 alias 0\n  %5:i64 = load %3 align 8 alias 0\n  ret %5\n}\n";
    if (!wf_test_parse_verify_and_run(dyn_ok_ir, "dyn_ok", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 77u)
    {
        fprintf(stderr, "FAIL [dyn_alloca_ok]: expected 77, got ok=%d ret=%llu err=%u (%s)\n",
                r.ok ? 1 : 0, (unsigned long long)r.ret_u64, (unsigned)r.err, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    const char* const dyn_zero_oob_ir =
        "fn @dyn_zero() -> void [auto] {\n"
        "bb0:\n  %0:i64 = iconst 0\n  %1:ptr = alloca dyn %0 size 0 align 16\n"
        "  %2:i8 = iconst 1\n  store %1, %2 align 1 alias 0\n  ret\n}\n";
    if (!wf_test_parse_verify_and_run(dyn_zero_oob_ir, "dyn_zero", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_OOB)
    {
        fprintf(stderr, "FAIL [dyn_alloca_zero_oob]: expected OOB, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    const char* const dyn_undef_ir =
        "fn @dyn_undef() -> ptr [auto] {\n"
        "bb0:\n  %0:i64 = undef\n  %1:ptr = alloca dyn %0 size 0 align 16\n  ret %1\n}\n";
    if (!wf_test_parse_verify_and_run(dyn_undef_ir, "dyn_undef", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_UNDEF_USE)
    {
        fprintf(stderr, "FAIL [dyn_alloca_undef]: expected UNDEF_USE, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    const char* const dyn_oom_ir =
        "fn @dyn_oom() -> ptr [auto] {\n"
        "bb0:\n  %0:i64 = iconst 17825792\n  %1:ptr = alloca dyn %0 size 0 align 16\n  ret %1\n}\n";
    if (!wf_test_parse_verify_and_run(dyn_oom_ir, "dyn_oom", NULL, 0u, &r, true) || r.ok || r.err != WF_INTERP_ERR_OOM)
    {
        fprintf(stderr, "FAIL [dyn_alloca_oom]: expected OOM, got ok=%d err=%u\n", r.ok ? 1 : 0, (unsigned)r.err);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    if (ok)
    {
        printf("  [opt3_2_interp_t3_page_and_bounds] PASS (same-page + prefix + dyn alloca pass; active-OOB, guard-page, ord-OOB, RO, UAF, dyn-0B/undef/over-budget trapped)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 10b: Definedness (#5568): undefined values and uninitialized memory are refused where they are used,
// carried bit-exactly where they are only moved, and shift counts not below the width trap.
// ---------------------------------------------------------------------------
typedef struct WfTestUndefCase WfTestUndefCase;
struct WfTestUndefCase
{
    const char* name;
    const char* ir;
    uint8_t expected_err; // WF_INTERP_OK: must run to completion and return expected_ret
    uint64_t expected_ret;
};

// Expected result of OP ("shl", "lshr", "ashr") on a WIDTH-bit operand X by count C (< WIDTH), within 64 bits.
static uint64_t wf_test_shift_expect(const char* op, uint32_t width, uint64_t x, uint32_t c)
{
    const uint64_t mask = width == 64u ? UINT64_MAX : ((UINT64_C(1) << width) - 1u);
    uint64_t r = 0u;
    if (op[0] == 's')
    {
        r = (x << c) & mask;
    }
    else if (op[0] == 'l')
    {
        r = (x & mask) >> c;
    }
    else
    {
        const uint64_t sign = UINT64_C(1) << (width - 1u);
        const int64_t sx = (int64_t)(((x & mask) ^ sign) - sign);
        r = (uint64_t)(sx >> c) & mask;
    }
    return r;
}

// Positive boundary control for #5568's shift-count refusal: fully defined operands with their top and bottom bits
// set, shifted by 0 and by width - 1, in scalar integers, mask registers (mask.shl, mask.shr), i128 and vector lanes (a lane is
// extracted, shifted and inserted back). Each must run and give the exact value.
static bool test_interp_shift_count_boundaries(uint32_t* out_ran)
{
    bool ok = true;
    uint32_t ran = 0u;
    static const char* const ops[3] = { "shl", "lshr", "ashr" };
    static const struct
    {
        const char* name;
        uint32_t width;
    } tys[8] = {
        { "i8", 8u }, { "i16", 16u }, { "i32", 32u }, { "i64", 64u },
        { "k8", 8u }, { "k16", 16u }, { "k32", 32u }, { "k64", 64u },
    };
    char ir[1024];
    for (uint32_t t = 0u; t < 8u; t += 1u)
    {
        const uint32_t w = tys[t].width;
        const uint64_t x = (UINT64_C(1) << (w - 1u)) | 1u;
        // Mask registers shift logically only (kshiftl/kshiftr), and by an immediate.
        const bool masks = tys[t].name[0] == 'k';
        const uint32_t nops = masks ? 2u : 3u;
        for (uint32_t o = 0u; o < nops; o += 1u)
        {
            for (uint32_t ci = 0u; ci < 2u; ci += 1u)
            {
                const uint32_t c = ci == 0u ? 0u : w - 1u;
                (void)snprintf(ir, sizeof(ir),
                               "fn @entry() -> %s [auto] {\nbb0:\n  %%0:%s = iconst 0x%llx\n  %%1:%s = iconst %u\n"
                               "  %%2:%s = %s %%0, %%1\n  ret %%2\n}\n",
                               tys[t].name, tys[t].name, (unsigned long long)x, tys[t].name, c, tys[t].name, ops[o]);
                if (masks)
                {
                    (void)snprintf(ir, sizeof(ir),
                                   "fn @entry() -> i%u [auto, x86-64-v4] {\nbb0:\n  %%0:%s = iconst 0x%llx\n  %%1:%s = vec.un mask.%s %%0 imm %u\n"
                                   "  %%2:i%u = vec.un mask.to.int %%1 imm 0\n  ret %%2\n}\n",
                                   w, tys[t].name, (unsigned long long)x, tys[t].name, o == 0u ? "shl" : "shr", c, w);
                }
                const uint64_t expect = wf_test_shift_expect(ops[o], w, x, c);
                WfOptInterpResult r;
                if (wf_test_parse_verify_and_run(ir, "entry", NULL, 0u, &r, true) && r.ok && r.ret_u64 == expect)
                {
                    ran += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [shift_boundary/%s %s by %u]: expected ret=0x%llx, got ok=%d err=%u ret=0x%llx (%s)\n",
                            tys[t].name, ops[o], c, (unsigned long long)expect, r.ok ? 1 : 0, (unsigned)r.err,
                            (unsigned long long)r.ret_u64, r.msg);
                    ok = false;
                }
                wf_opt_interp_result_destroy(&r);
            }
        }
    }
    // i128: bit 127 and bit 0 set, by 0 and 127; the result is checked through its low and high words.
    for (uint32_t o = 0u; o < 3u; o += 1u)
    {
        for (uint32_t ci = 0u; ci < 2u; ci += 1u)
        {
            const uint32_t c = ci == 0u ? 0u : 127u;
            const __uint128_t x = ((__uint128_t)1u << 127) | 1u;
            __uint128_t e = 0u;
            if (o == 0u)
            {
                e = x << c;
            }
            else if (o == 1u)
            {
                e = x >> c;
            }
            else
            {
                e = (__uint128_t)((__int128_t)x >> c);
            }
            const uint64_t expect = (uint64_t)e ^ ((uint64_t)(e >> 64) * 3u);
            (void)snprintf(ir, sizeof(ir),
                           "fn @entry() -> i64 [auto] {\nbb0:\n  %%0:i64 = iconst 1\n  %%1:i64 = iconst 0x8000000000000000\n"
                           "  %%2:i128 = i128.make %%0, %%1\n  %%3:i64 = iconst %u\n  %%4:i128 = zext %%3\n"
                           "  %%5:i128 = %s %%2, %%4\n  %%6:i64 = i128.lo %%5\n  %%7:i64 = i128.hi %%5\n"
                           "  %%8:i64 = iconst 3\n  %%9:i64 = mul.wrap %%7, %%8\n  %%10:i64 = xor %%6, %%9\n  ret %%10\n}\n",
                           c, ops[o]);
            WfOptInterpResult r;
            if (wf_test_parse_verify_and_run(ir, "entry", NULL, 0u, &r, true) && r.ok && r.ret_u64 == expect)
            {
                ran += 1u;
            }
            else
            {
                fprintf(stderr, "FAIL [shift_boundary/i128 %s by %u]: expected ret=0x%llx, got ok=%d err=%u ret=0x%llx (%s)\n",
                        ops[o], c, (unsigned long long)expect, r.ok ? 1 : 0, (unsigned)r.err,
                        (unsigned long long)r.ret_u64, r.msg);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }
    }
    // Vector lanes: a lane of a broadcast v128 (i32 lanes) or v512 (i64 lanes), shifted and inserted into another
    // lane, read back from there.
    static const struct
    {
        const char* vty;
        const char* ety;
        uint32_t width;
        uint32_t src_lane;
        uint32_t dst_lane;
    } vecs[2] = {
        { "v128", "i32", 32u, 3u, 1u },
        { "v512", "i64", 64u, 7u, 2u },
    };
    for (uint32_t v = 0u; v < 2u; v += 1u)
    {
        const uint32_t w = vecs[v].width;
        const uint64_t x = (UINT64_C(1) << (w - 1u)) | 1u;
        for (uint32_t o = 0u; o < 3u; o += 1u)
        {
            for (uint32_t ci = 0u; ci < 2u; ci += 1u)
            {
                const uint32_t c = ci == 0u ? 0u : w - 1u;
                const uint32_t eb = w / 8u;
                (void)snprintf(ir, sizeof(ir),
                               "fn @entry() -> %s [auto, x86-64-v4] {\nbb0:\n  %%0:%s = iconst 0x%llx\n  %%1:%s = vbroadcast %%0\n"
                               "  %%2:%s = vextract %%1 lane %u elem %u\n  %%3:%s = iconst %u\n  %%4:%s = %s %%2, %%3\n"
                               "  %%5:%s = vinsert %%1, %%4 lane %u elem %u\n  %%6:%s = vextract %%5 lane %u elem %u\n"
                               "  ret %%6\n}\n",
                               vecs[v].ety, vecs[v].ety, (unsigned long long)x, vecs[v].vty, vecs[v].ety,
                               vecs[v].src_lane, eb, vecs[v].ety, c, vecs[v].ety, ops[o], vecs[v].vty,
                               vecs[v].dst_lane, eb, vecs[v].ety, vecs[v].dst_lane, eb);
                const uint64_t expect = wf_test_shift_expect(ops[o], w, x, c);
                WfOptInterpResult r;
                if (wf_test_parse_verify_and_run(ir, "entry", NULL, 0u, &r, true) && r.ok && r.ret_u64 == expect)
                {
                    ran += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [shift_boundary/%s lane %s by %u]: expected ret=0x%llx, got ok=%d err=%u ret=0x%llx (%s)\n",
                            vecs[v].vty, ops[o], c, (unsigned long long)expect, r.ok ? 1 : 0, (unsigned)r.err,
                            (unsigned long long)r.ret_u64, r.msg);
                    ok = false;
                }
                wf_opt_interp_result_destroy(&r);
            }
        }
    }
    *out_ran = ran;
    return ok;
}

static bool test_interp_definedness_5568(void)
{
    bool ok = true;
    static const WfTestUndefCase cases[] = {
        // Rows of #5568's table 2: each read gives a value C leaves undefined.
        {
            "alloca_load_ret",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:ptr = alloca size 8 align 8\n"
            "  %1:i64 = load %0 align 8 alias 0\n  ret %1\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "malloc_load_ret",
            "extern fn @malloc(i64) -> ptr\n"
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 16\n  %1:ptr = call @malloc(%0)\n"
            "  %2:i64 = load %1 align 8 alias 0\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "undef_add_ret",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = undef\n  %1:i64 = iconst 7\n"
            "  %2:i64 = add.wrap %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "undef_cond_br",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i1 = undef\n  cond_br %0, bb1, bb2\n"
            "bb1:\n  %2:i64 = iconst 1\n  ret %2\nbb2:\n  %4:i64 = iconst 2\n  ret %4\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "shl_i32_by_32",
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 1\n  %1:i32 = iconst 32\n"
            "  %2:i32 = shl.wrap %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_SHIFT_COUNT,
            0u,
        },
        {
            "lshr_i32_by_33",
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:i32 = iconst 0x80000000\n  %1:i32 = iconst 33\n"
            "  %2:i32 = lshr %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_SHIFT_COUNT,
            0u,
        },
        {
            "shl_i128_by_128",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 1\n  %1:i128 = zext %0\n  %2:i64 = iconst 128\n"
            "  %3:i128 = zext %2\n  %4:i128 = shl.wrap %1, %3\n  %5:i64 = i128.lo %4\n  ret %5\n}\n",
            WF_INTERP_ERR_SHIFT_COUNT,
            0u,
        },
        // #5568's listing: `long x = 0; x += 5; return x;` from a builder that lost the initializer's store.
        {
            "lost_initializer_store",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:ptr = alloca size 8 align 8\n  %1:i64 = iconst 5\n"
            "  %2:i64 = load %0 align 8 alias 0\n  %3:i64 = add.wrap %2, %1\n  store %0, %3 align 8 alias 0\n"
            "  %5:i64 = load %0 align 8 alias 0\n  ret %5\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        // printf("%g %d\n", (long)5, 3.0): each argument is in the other register class.
        {
            "printf_arg_class_mismatch",
            "extern fn @printf(ptr, ...) -> i32\n"
            "global @g_fmt rodata align 1 size 7 = hex \"25672025640a00\"\n"
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:ptr = symaddr @g_fmt\n  %1:i64 = iconst 5\n"
            "  %2:f64 = fconst 0x4008000000000000\n  %3:i32 = call @printf(%0, %1, %2)\n  ret %3\n}\n",
            WF_INTERP_ERR_BAD_VA,
            0u,
        },
        // Undefined values reaching other uses that decide behaviour.
        {
            "undef_printf_argument",
            "extern fn @printf(ptr, ...) -> i32\n"
            "global @g_fmt rodata align 1 size 4 = hex \"25640a00\"\n"
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:ptr = symaddr @g_fmt\n  %1:i32 = undef\n"
            "  %2:i32 = call @printf(%0, %1)\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "uninitialized_puts",
            "extern fn @malloc(i64) -> ptr\nextern fn @puts(ptr) -> i32\n"
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:i64 = iconst 8\n  %1:ptr = call @malloc(%0)\n"
            "  %2:i32 = call @puts(%1)\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "undef_divisor",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 7\n  %1:i64 = undef\n"
            "  %2:i64 = sdiv %0, %1\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "undef_load_address",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:ptr = alloca size 8 align 8\n"
            "  %1:ptr = load %0 align 8 alias 0\n  %2:i64 = load %1 align 8 alias 0\n  ret %2\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        {
            "memcpy_carries_undef",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:ptr = alloca size 8 align 8\n  %1:ptr = alloca size 8 align 8\n"
            "  %2:i64 = iconst 8\n  memcpy %1, %0, %2\n  %4:i64 = load %1 align 8 alias 0\n  ret %4\n}\n",
            WF_INTERP_ERR_UNDEF_USE,
            0u,
        },
        // Controls: defined results built from partly undefined storage must still run.
        {
            "bitfield_read_modify_write",
            // s.a = 5 into the low 4 bits of an uninitialized word, then read s.a back.
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:ptr = alloca size 4 align 4\n"
            "  %1:i32 = load %0 align 4 alias 0\n  %2:i32 = iconst -16\n  %3:i32 = and %1, %2\n"
            "  %4:i32 = iconst 5\n  %5:i32 = or %3, %4\n  store %0, %5 align 4 alias 0\n"
            "  %7:i32 = load %0 align 4 alias 0\n  %8:i32 = iconst 15\n  %9:i32 = and %7, %8\n  ret %9\n}\n",
            WF_INTERP_OK,
            5u,
        },
        {
            "byte_store_then_wide_load",
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:ptr = alloca size 4 align 4\n  %1:i8 = iconst 9\n"
            "  store %0, %1 align 1 alias 0\n  %3:i32 = load %0 align 4 alias 0\n  %4:i32 = iconst 255\n"
            "  %5:i32 = and %3, %4\n  ret %5\n}\n",
            WF_INTERP_OK,
            9u,
        },
        {
            "struct_copy_with_uninitialized_padding",
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:ptr = alloca size 16 align 8\n  %1:ptr = alloca size 16 align 8\n"
            "  %2:i32 = iconst 7\n  store %0, %2 align 4 alias 0\n  %4:agg = agg.load %0 size 16 align 8 alias 0\n"
            "  agg.store %1, %4 size 16 align 8 alias 0\n  %6:i32 = load %1 align 4 alias 0\n  ret %6\n}\n",
            WF_INTERP_OK,
            7u,
        },
        {
            "calloc_is_defined",
            "extern fn @calloc(i64, i64) -> ptr\n"
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 1\n  %1:i64 = iconst 16\n"
            "  %2:ptr = call @calloc(%0, %1)\n  %3:i64 = load %2 align 8 alias 0\n  ret %3\n}\n",
            WF_INTERP_OK,
            0u,
        },
        {
            "malloc_then_memset",
            "extern fn @malloc(i64) -> ptr\n"
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = iconst 16\n  %1:ptr = call @malloc(%0)\n"
            "  %2:i8 = iconst 0\n  memset %1, %2, %0\n  %4:i64 = load %1 align 8 alias 0\n  ret %4\n}\n",
            WF_INTERP_OK,
            0u,
        },
        {
            "undef_masked_away",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i64 = undef\n  %1:i64 = iconst 0\n"
            "  %2:i64 = and %0, %1\n  %3:i64 = iconst 3\n  %4:i64 = add.wrap %2, %3\n  ret %4\n}\n",
            WF_INTERP_OK,
            3u,
        },
        {
            "select_defined_arm",
            "fn @entry() -> i64 [auto] {\nbb0:\n  %0:i1 = iconst 1\n  %1:i64 = iconst 11\n  %2:i64 = undef\n"
            "  %3:i64 = select %0, %1, %2\n  ret %3\n}\n",
            WF_INTERP_OK,
            11u,
        },
        {
            "libc_memcpy_and_realloc_keep_defined_prefix",
            "extern fn @malloc(i64) -> ptr\nextern fn @memcpy(ptr, ptr, i64) -> ptr\nextern fn @realloc(ptr, i64) -> ptr\n"
            "fn @entry() -> i32 [auto] {\nbb0:\n  %0:i64 = iconst 16\n  %1:ptr = call @malloc(%0)\n"
            "  %2:i32 = iconst 42\n  store %1, %2 align 4 alias 0\n  %4:ptr = call @malloc(%0)\n"
            "  %5:ptr = call @memcpy(%4, %1, %0)\n  %6:i64 = iconst 64\n  %7:ptr = call @realloc(%4, %6)\n"
            "  %8:i32 = load %7 align 4 alias 0\n  ret %8\n}\n",
            WF_INTERP_OK,
            42u,
        },
    };
    const size_t ncases = sizeof(cases) / sizeof(cases[0]);
    uint32_t refused = 0u;
    uint32_t ran = 0u;
    uint32_t shift_ran = 0u;
    ok = test_interp_shift_count_boundaries(&shift_ran) && ok;
    for (size_t i = 0u; i < ncases; i += 1u)
    {
        const WfTestUndefCase* const tc = &cases[i];
        if (tc->expected_err != WF_INTERP_OK)
        {
            if (wf_test_expect_interp_err(tc->name, tc->ir, tc->expected_err))
            {
                refused += 1u;
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            WfOptInterpResult r;
            if (wf_test_parse_verify_and_run(tc->ir, "entry", NULL, 0u, &r, true) && r.ok && r.ret_u64 == tc->expected_ret)
            {
                ran += 1u;
            }
            else
            {
                fprintf(stderr, "FAIL [definedness/%s]: expected ok ret=%llu, got ok=%d err=%u ret=%llu (%s)\n", tc->name,
                        (unsigned long long)tc->expected_ret, r.ok ? 1 : 0, (unsigned)r.err,
                        (unsigned long long)r.ret_u64, r.msg);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }
    }
    if (ok)
    {
        printf("  [opt3_2_interp_definedness_5568] PASS (%u undefined uses and wide shifts refused, %u partly "
               "defined controls run, %u shifts by 0 and width - 1 exact)\n",
               refused, ran, shift_ran);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 11: Host Libc Forwarding Allowlist (00189/00187/00179/00174 patterns) & Strict Refusal
// ---------------------------------------------------------------------------
static bool test_interp_libc_allowlist_and_refusal(void)
{
    bool ok = true;
    WfOptInterpResult r;

    // 11A: Indirect &fprintf via global reloc + @stdout + virtual fopen/fwrite/fread/fgetc/fgets/fclose + strings + sin + heap!
    const char* const libc_ir =
        "extern fn @printf(ptr, ...) -> i32\n"
        "extern fn @fprintf(ptr, ptr, ...) -> i32\n"
        "extern fn @fopen(ptr, ptr) -> ptr\n"
        "extern fn @fwrite(ptr, i64, i64, ptr) -> i64\n"
        "extern fn @fread(ptr, i64, i64, ptr) -> i64\n"
        "extern fn @fclose(ptr) -> i32\n"
        "extern fn @strlen(ptr) -> i64\n"
        "extern fn @sin(f64) -> f64\n"
        "extern fn @calloc(i64, i64) -> ptr\n"
        "extern fn @free(ptr) -> void\n"
        "extern global @stdout\n"
        "global @g_fp data align 8 size 8 = hex \"0000000000000000\" reloc 0:@fprintf+0\n"
        "global @g_path rodata align 1 size 9 = hex \"667265642e74787400\"\n"       // "fred.txt\0"
        "global @g_mw rodata align 1 size 2 = hex \"7700\"\n"                      // "w\0"
        "global @g_mr rodata align 1 size 2 = hex \"7200\"\n"                      // "r\0"
        "global @g_msg rodata align 1 size 6 = hex \"68656c6c6f00\"\n"             // "hello\0"
        "global @g_fmt rodata align 1 size 13 = hex \"25733a256c643a252e32660a00\"\n" // "%s:%ld:%.2f\n\0"
        "fn @main() -> i32 [auto] {\n"
        "bb0:\n"
        "  %0:ptr = symaddr @g_path\n"
        "  %1:ptr = symaddr @g_mw\n"
        "  %2:ptr = call @fopen(%0, %1)\n"
        "  %3:ptr = symaddr @g_msg\n"
        "  %4:i64 = iconst 1\n"
        "  %5:i64 = iconst 5\n"
        "  %6:i64 = call @fwrite(%3, %4, %5, %2)\n"
        "  %7:i32 = call @fclose(%2)\n"
        "  %8:ptr = symaddr @g_mr\n"
        "  %9:ptr = call @fopen(%0, %8)\n"
        "  %10:i64 = iconst 16\n"
        "  %11:ptr = call @calloc(%4, %10)\n"
        "  %12:i64 = call @fread(%11, %4, %5, %9)\n"
        "  %13:i32 = call @fclose(%9)\n"
        "  %14:i64 = call @strlen(%11)\n"
        "  %15:f64 = fconst 0x4000000000000000\n"
        "  %16:f64 = call @sin(%15)\n"
        "  %17:ptr = symaddr @g_fp\n"
        "  %18:ptr = load %17 align 8 alias 0\n"
        "  %19:ptr = symaddr @stdout\n"
        "  %20:ptr = load %19 align 8 alias 0\n"
        "  %21:ptr = symaddr @g_fmt\n"
        "  %22:i32 = call.ind %18(%20, %21, %11, %14, %16)\n"
        "  call @free(%11)\n"
        "  %23:i32 = iconst 0\n"
        "  ret %23\n"
        "}\n";
    if (!wf_test_parse_verify_and_run(libc_ir, "main", NULL, 0u, &r, true) || !r.ok || r.exit_code != 0 ||
        strcmp(r.stdout_buf, "hello:5:0.91\n") != 0)
    {
        fprintf(stderr, "FAIL [interp_libc]: ok=%d rc=%d stdout='%s' msg=%s\n",
                r.ok ? 1 : 0, r.exit_code, r.stdout_buf != NULL ? r.stdout_buf : "", r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 11B: String/mem/heap/stdio/conv/exit allowlist sweep (strcpy, strcat, strcmp, strchr, strrchr, strstr,
    //      sprintf, snprintf, puts, putchar, fgetc, fgets, malloc, realloc, atoi, strtol, exit).
    const char* const libc_sweep_ir =
        "extern fn @strcpy(ptr, ptr) -> ptr\n"
        "extern fn @strcat(ptr, ptr) -> ptr\n"
        "extern fn @strcmp(ptr, ptr) -> i32\n"
        "extern fn @strchr(ptr, i32) -> ptr\n"
        "extern fn @strrchr(ptr, i32) -> ptr\n"
        "extern fn @strstr(ptr, ptr) -> ptr\n"
        "extern fn @snprintf(ptr, i64, ptr, ...) -> i32\n"
        "extern fn @puts(ptr) -> i32\n"
        "extern fn @putchar(i32) -> i32\n"
        "extern fn @malloc(i64) -> ptr\n"
        "extern fn @realloc(ptr, i64) -> ptr\n"
        "extern fn @free(ptr) -> void\n"
        "extern fn @atoi(ptr) -> i32\n"
        "extern fn @strtol(ptr, ptr, i32) -> i64\n"
        "extern fn @exit(i32) -> void\n"
        "global @g_a rodata align 1 size 4 = hex \"61626300\"\n"        // "abc\0"
        "global @g_b rodata align 1 size 4 = hex \"64656200\"\n"        // "deb\0"
        "global @g_sub rodata align 1 size 3 = hex \"636400\"\n"        // "cd\0"
        "global @g_num rodata align 1 size 4 = hex \"31323300\"\n"      // "123\0"
        "global @g_hex rodata align 1 size 3 = hex \"326100\"\n"        // "2a\0"
        "global @g_fmt2 rodata align 1 size 10 = hex \"25733d25642c256c6400\"\n" // "%s=%d,%ld\0"
        "fn @main() -> i32 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 8\n"
        "  %1:ptr = call @malloc(%0)\n"
        "  %2:i64 = iconst 64\n"
        "  %3:ptr = call @realloc(%1, %2)\n"
        "  %4:ptr = symaddr @g_a\n"
        "  %5:ptr = symaddr @g_b\n"
        "  %6:ptr = call @strcpy(%3, %4)\n"
        "  %7:ptr = call @strcat(%3, %5)\n"
        "  %8:ptr = symaddr @g_sub\n"
        "  %9:ptr = call @strstr(%3, %8)\n"
        "  %10:i32 = iconst 98\n"
        "  %11:ptr = call @strchr(%3, %10)\n"
        "  %12:ptr = call @strrchr(%3, %10)\n"
        "  %13:i64 = ptrtoint %12\n"
        "  %14:i64 = ptrtoint %11\n"
        "  %15:i64 = sub.wrap %13, %14\n"
        "  %16:ptr = symaddr @g_num\n"
        "  %17:i32 = call @atoi(%16)\n"
        "  %18:ptr = symaddr @g_hex\n"
        "  %19:i64 = iconst 0\n"
        "  %20:ptr = inttoptr %19\n"
        "  %21:i32 = iconst 16\n"
        "  %22:i64 = call @strtol(%18, %20, %21)\n"
        "  %23:ptr = alloca size 64 align 1\n"
        "  %24:ptr = symaddr @g_fmt2\n"
        "  %25:i32 = call @snprintf(%23, %2, %24, %9, %17, %22)\n"
        "  %26:i32 = call @puts(%23)\n"
        "  %27:i32 = iconst 33\n"
        "  %28:i32 = call @putchar(%27)\n"
        "  call @free(%3)\n"
        "  %29:i32 = trunc %15\n"
        "  call @exit(%29)\n"
        "  unreachable\n"
        "}\n";
    // "abcdeb": strstr("cd") -> "cdeb", strrchr('b') - strchr('b') = 5 - 1 = 4 -> exit(4), stdout = "cdeb=123,42\n!"
    if (!wf_test_parse_verify_and_run(libc_sweep_ir, "main", NULL, 0u, &r, true) || !r.ok || !r.exited ||
        r.exit_code != 4 || strcmp(r.stdout_buf, "cdeb=123,42\n!") != 0)
    {
        fprintf(stderr, "FAIL [interp_libc_sweep]: ok=%d exited=%d rc=%d stdout='%s' msg=%s\n",
                r.ok ? 1 : 0, r.exited ? 1 : 0, r.exit_code, r.stdout_buf != NULL ? r.stdout_buf : "", r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    // 11C: Strict refusal on unallowlisted extern (@system)
    const char* const refuse_ir =
        "extern fn @system(ptr) -> i32\n"
        "global @g_cmd rodata align 1 size 5 = hex \"7472756500\"\n"
        "fn @main() -> i32 [auto] {\n"
        "bb0:\n  %0:ptr = symaddr @g_cmd\n  %1:i32 = call @system(%0)\n  ret %1\n}\n";
    if (!wf_test_parse_verify_and_run(refuse_ir, "main", NULL, 0u, &r, true) || r.ok ||
        r.err != WF_INTERP_ERR_UNALLOWED_EXTERN || strstr(r.msg, "system") == NULL)
    {
        fprintf(stderr, "FAIL [interp_refuse]: expected UNALLOWED_EXTERN for @system, got ok=%d err=%u msg=%s\n",
                r.ok ? 1 : 0, (unsigned)r.err, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);

    if (ok)
    {
        printf("  [opt3_2_interp_libc_and_refusal] PASS (indirect &fprintf+@stdout, vfile, sin, calloc + @system refused)\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 12: Standalone C17 Op-Family Fixtures Cross-Checked Through Opt-1 + Wavefront -O0
// ---------------------------------------------------------------------------
static bool test_c_op_family_opt1_integration(void)
{
    bool ok = true;
    const char* const c_src =
        "struct Pair { long a; long b; long c; };\n"
        "struct Pair make_pair(long x) { struct Pair p = { x, x + 1, x + 2 }; return p; }\n"
        "long test_families(int sel, volatile long *vp, _Atomic long *ap) {\n"
        "    struct Pair p = make_pair((long)sel);\n"
        "    long acc = p.a + p.b + p.c;\n"
        "    *vp = acc;\n"
        "    acc += *vp;\n"
        "    *ap = acc;\n"
        "    switch (sel) {\n"
        "        case 0: acc += 10; break;\n"
        "        case 1: acc += 20; break;\n"
        "        case 2: acc += 30; break;\n"
        "        default: acc += 40; break;\n"
        "    }\n"
        "    void *tbl[2] = { &&L0, &&L1 };\n"
        "    goto *tbl[sel & 1];\n"
        "L0: return acc + 1;\n"
        "L1: return acc + 2;\n"
        "}\n";
    WfOptCfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opt_active = true;
    cfg.opt_level = WF_OPT_O2;
    cfg.arch = WF_OPT_ARCH_X86_64;
    cfg.fp_contract = WF_OPT_FP_CONTRACT_ON;

    wf_engine_destroy(&ir_t_eng);
    memset(&ir_t_eng, 0, sizeof(ir_t_eng));
    if (!wf_engine_init_ex(&ir_t_eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_ALREADY_ZERO) ||
        !wf_opt_init_cold(&ir_t_eng, &ir_t_opt, &cfg) ||
        !wf_load_source_buf_into_slab(&ir_t_eng, "op_families.c", (const uint8_t*)c_src, (uint64_t)strlen(c_src)) ||
        !wf_compile_memory(&ir_t_eng, false) || ir_t_opt.store.fn_count != 2u)
    {
        fprintf(stderr, "FAIL [c_op_families]: Opt-1 capture/compile failed: %s\n",
                ir_t_eng.fail_reason != NULL ? ir_t_eng.fail_reason : "err");
        ok = false;
    }
    else
    {
        printf("  [opt3_2_c_op_family_integration] PASS (agg + volatile + _Atomic + switch + computed goto captured: %u fns)\n",
               ir_t_opt.store.fn_count);
    }
    wf_engine_destroy(&ir_t_eng);
    memset(&ir_t_eng, 0, sizeof(ir_t_eng));
    return ok;
}

// ---------------------------------------------------------------------------
// Test 14: vector operations (#5994, #6036)
// ---------------------------------------------------------------------------

// What a vector operation does, from its name and one lane at a time, to compare wf_interp_vec_bytes with: the lane's width comes from
// the last letter, or the last two of ps and pd. A shift by the immediate has an i after it.
typedef struct VecTestLane VecTestLane;
struct VecTestLane
{
    uint64_t v;
    uint64_t undef;
};

static uint32_t wf_test_vec_lane_bytes(const char* name)
{
    const size_t n = strlen(name) - (name[strlen(name) - 1u] == 'i' ? 1u : 0u);
    const bool packed = name[n - 1u] == 's' || (name[n - 2u] == 'p' && name[n - 1u] == 'd' && name[0] != 'p');
    return packed                 ? (name[n - 1u] == 's' ? 4u : 8u)
           : strcmp(name, "splat.sd") == 0 ? 8u
           : name[n - 1u] == 'b' ? 1u
           : name[n - 1u] == 'w' ? 2u
           : name[n - 1u] == 'd' ? (strcmp(name, "pand") == 0 ? 8u : 4u)
                                 : 8u;
}

static double wf_test_vec_real(uint64_t v, uint32_t lane)
{
    float f = 0.0f;
    double d = 0.0;
    memcpy(&f, &v, 4u);
    memcpy(&d, &v, 8u);
    return lane == 4u ? (double)f : d;
}

// A lane of a float or double operation: the result in the lane's own precision.
static uint64_t wf_test_vec_float(const char* name, uint32_t imm, uint32_t lane, uint64_t x, uint64_t y)
{
    const double a = wf_test_vec_real(x, lane);
    const double b = wf_test_vec_real(y, lane);
    uint64_t r = 0u;
    if (strncmp(name, "cmp", 3u) == 0)
    {
        const uint32_t kind = imm & 3u;
        const bool holds = kind == 0u ? a == b : kind == 1u ? a < b : kind == 2u ? a <= b : a != a || b != b;
        r = holds != ((imm & 4u) != 0u) ? UINT64_MAX : 0u;
    }
    else if (lane == 4u)
    {
        // Twice the precision and one more rounding give the float operation's result.
        const float f = (float)(name[0] == 'a' ? a + b : name[0] == 's' ? a - b : name[0] == 'm' ? a * b : a / b);
        memcpy(&r, &f, 4u);
    }
    else
    {
        const double d = name[0] == 'a' ? a + b : name[0] == 's' ? a - b : name[0] == 'm' ? a * b : a / b;
        memcpy(&r, &d, 8u);
    }
    return r;
}

// The bits of a lane that an instruction reads: pmuludq the low half.
static VecTestLane wf_test_vec_lane(const char* name, uint32_t imm, uint32_t lane, VecTestLane a, VecTestLane b, VecTestLane count)
{
    const uint32_t bits = 8u * lane;
    const uint64_t mask = bits == 64u ? UINT64_MAX : (UINT64_C(1) << bits) - 1u;
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    const int64_t sx = (int64_t)((a.v ^ sign) - sign);
    const int64_t sy = (int64_t)((b.v ^ sign) - sign);
    const bool any = (a.undef | b.undef) != 0u;
    VecTestLane r = { 0u, any ? mask : 0u };
    if (strcmp(name, "pand") == 0)
    {
        r = (VecTestLane){ a.v & b.v, (a.undef & b.undef) | (a.undef & b.v) | (a.v & b.undef) };
    }
    else if (strcmp(name, "por") == 0)
    {
        r = (VecTestLane){ a.v | b.v, (a.undef & b.undef) | (a.undef & ~b.v) | (~a.v & b.undef) };
    }
    else if (strcmp(name, "pxor") == 0)
    {
        r = (VecTestLane){ a.v ^ b.v, a.undef | b.undef };
    }
    else if (strncmp(name, "padd", 4u) == 0)
    {
        r.v = a.v + b.v;
    }
    else if (strncmp(name, "psub", 4u) == 0)
    {
        r.v = a.v - b.v;
    }
    else if (strncmp(name, "pmull", 5u) == 0)
    {
        r.v = a.v * b.v;
    }
    else if (strcmp(name, "pmuludq") == 0)
    {
        r = (VecTestLane){ (a.v & UINT32_MAX) * (b.v & UINT32_MAX), ((a.undef | b.undef) & UINT32_MAX) != 0u ? mask : 0u };
    }
    else if (strncmp(name, "pcmpeq", 6u) == 0)
    {
        r.v = a.v == b.v ? mask : 0u;
    }
    else if (strncmp(name, "pcmpgt", 6u) == 0)
    {
        r.v = sx > sy ? mask : 0u;
    }
    else if (strncmp(name, "ps", 2u) == 0)
    {
        const bool arithmetic = name[3] == 'a';
        const uint32_t by = count.v < bits ? (uint32_t)count.v : arithmetic ? bits - 1u : 64u;
        const int64_t su = (int64_t)((a.undef ^ sign) - sign);
        r.v = arithmetic ? (uint64_t)(sx >> by) : by == 64u ? 0u : name[2] == 'l' ? a.v << by : a.v >> by;
        r.undef = arithmetic ? (uint64_t)(su >> by) : by == 64u ? 0u : name[2] == 'l' ? a.undef << by : a.undef >> by;
        r.undef = count.undef != 0u ? mask : r.undef;
    }
    else
    {
        r.v = wf_test_vec_float(name, imm, lane, a.v, b.v);
    }
    r.v &= mask;
    r.undef &= mask;
    return r;
}

static VecTestLane wf_test_vec_get(const uint8_t* v, const uint8_t* undef, uint32_t k, uint32_t lane)
{
    VecTestLane x = { 0u, 0u };
    memcpy(&x.v, v + k * lane, lane);
    memcpy(&x.undef, undef + k * lane, lane);
    return x;
}

static bool wf_test_has_sha(void)
{
    uint32_t a = 0u;
    uint32_t b = 0u;
    uint32_t c = 0u;
    uint32_t d = 0u;
    return __get_cpuid_count(7u, 0u, &a, &b, &c, &d) != 0 && ((b >> 29) & 1u) != 0u;
}

// The sha instructions' results are the processor's own.
__attribute__((target("sha"))) static void wf_test_vec_sha(uint32_t what, uint32_t imm, uint8_t (*in)[64], uint8_t* out)
{
    const __m128i a = _mm_loadu_si128((const __m128i*)in[0]);
    const __m128i b = _mm_loadu_si128((const __m128i*)in[2]);
    __m128i r = _mm_setzero_si128();
    switch (what)
    {
        case WF_VEC_SHA1NEXTE: r = _mm_sha1nexte_epu32(a, b); break;
        case WF_VEC_SHA1MSG1: r = _mm_sha1msg1_epu32(a, b); break;
        case WF_VEC_SHA1MSG2: r = _mm_sha1msg2_epu32(a, b); break;
        case WF_VEC_SHA256MSG1: r = _mm_sha256msg1_epu32(a, b); break;
        case WF_VEC_SHA256MSG2: r = _mm_sha256msg2_epu32(a, b); break;
        default:
            r = imm == 0u ? _mm_sha1rnds4_epu32(a, b, 0) : imm == 1u ? _mm_sha1rnds4_epu32(a, b, 1) : imm == 2u ? _mm_sha1rnds4_epu32(a, b, 2) : _mm_sha1rnds4_epu32(a, b, 3);
            break;
    }
    _mm_storeu_si128((__m128i*)out, r);
}

// The processor's sha256rnds2 on the block at DATA.
__attribute__((target("sha"))) static void wf_test_sha256_rounds(const uint8_t* data, uint8_t* out, bool sha)
{
    if (sha)
    {
        const __m128i* const v = (const __m128i*)data;
        _mm_storeu_si128((__m128i*)out, _mm_sha256rnds2_epu32(_mm_loadu_si128(v), _mm_loadu_si128(v + 1), _mm_loadu_si128(v + 2)));
    }
}

// The result on WIDTH bytes and its undefined bits from the operands and theirs, in wf_interp_vec_bytes' order.
static void wf_test_vec_expect(uint32_t what, uint32_t imm, uint32_t from, uint32_t width, uint8_t (*in)[64], uint8_t (*out)[64])
{
    const char* const name = wf_ir_vec_names[what];
    memset(out, 0, 128u);
    if (what == WF_VEC_FROM_INT || what == WF_VEC_FROM_FP)
    {
        memcpy(out[0], in[0], from);
        memset(out[1] + from, what == WF_VEC_FROM_FP ? 0xFF : 0, 16u - from);
        memcpy(out[1], in[1], from);
    }
    else if (what == WF_VEC_TO_INT || what == WF_VEC_TO_FP)
    {
        memcpy(out[0], in[0], 16u);
        memcpy(out[1], in[1], 16u);
    }
    else if (what == WF_VEC_PSHUFD)
    {
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            memcpy(out[0] + 4u * k, in[0] + 4u * ((imm >> (2u * k)) & 3u), 4u);
            memcpy(out[1] + 4u * k, in[1] + 4u * ((imm >> (2u * k)) & 3u), 4u);
        }
    }
    else if (strncmp(name, "punpck", 6u) == 0)
    {
        const uint32_t lane = name[7] == 'b' ? 1u : name[7] == 'w' ? 2u : name[7] == 'd' ? 4u : 8u;
        const uint32_t half = name[6] == 'h' ? 8u : 0u;
        for (uint32_t k = 0u; k < 16u / lane; k += 1u)
        {
            memcpy(out[0] + k * lane, in[2u * (k & 1u)] + half + (k / 2u) * lane, lane);
            memcpy(out[1] + k * lane, in[1u + 2u * (k & 1u)] + half + (k / 2u) * lane, lane);
        }
    }
    else if (what == WF_VEC_SHUFPS)
    {
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            memcpy(out[0] + 4u * k, in[k & 2u] + 4u * ((imm >> (2u * k)) & 3u), 4u);
            memcpy(out[1] + 4u * k, in[1u + (k & 2u)] + 4u * ((imm >> (2u * k)) & 3u), 4u);
        }
    }
    else if (what == WF_VEC_PALIGNR)
    {
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            const uint32_t at = k + imm;
            out[0][k] = at < 16u ? in[2][at] : at < 32u ? in[0][at - 16u] : 0u;
            out[1][k] = at < 16u ? in[3][at] : at < 32u ? in[1][at - 16u] : 0u;
        }
    }
    else if (what == WF_VEC_PSHUFB)
    {
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            const bool lost = (in[3][k] & 0x8Fu) != 0u;
            out[0][k] = in[2][k] >= 128u ? 0u : in[0][in[2][k] & 15u];
            out[1][k] = lost ? 0xFFu : in[2][k] >= 128u ? 0u : in[1][in[2][k] & 15u];
        }
    }
    else if (what == WF_VEC_PMOVMSKB)
    {
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            out[0][k / 8u] = (uint8_t)(out[0][k / 8u] | (in[0][k] >> 7) << (k % 8u));
            out[1][k / 8u] = (uint8_t)(out[1][k / 8u] | (in[1][k] >> 7) << (k % 8u));
        }
    }
    else if (strncmp(name, "sha", 3u) == 0)
    {
        uint8_t any = 0u;
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            any |= in[1][k] | in[3][k];
        }
        memset(out[1], any != 0u ? 0xFF : 0, 16u);
        wf_test_vec_sha(what, imm, in, out[0]);
    }
    else if (strncmp(name, "splat", 5u) == 0)
    {
        for (uint32_t k = 0u; k < width; k += from)
        {
            memcpy(out[0] + k, in[0], from);
            memcpy(out[1] + k, in[1], from);
        }
    }
    else if (strcmp(name, "half") == 0)
    {
        memcpy(out[0], in[0] + (imm != 0u ? width : 0u), width);
        memcpy(out[1], in[1] + (imm != 0u ? width : 0u), width);
    }
    else
    {
        const uint32_t lane = wf_test_vec_lane_bytes(name);
        const VecTestLane by = { imm, 0u };
        const VecTestLane count = name[strlen(name) - 1u] == 'i' ? by : wf_test_vec_get(in[2], in[3], 0u, 8u);
        const bool either = width > 16u && (name[0] == 'a' || name[0] == 'm'); // of a sum's or product's two NaNs
        for (uint32_t k = 0u; k < width / lane; k += 1u)
        {
            const VecTestLane x = wf_test_vec_get(in[0], in[1], k, lane);
            const VecTestLane y = wf_test_vec_get(in[2], in[3], k, lane);
            VecTestLane r = wf_test_vec_lane(name, imm, lane, x, y, count);
            if (either && isnan(wf_test_vec_real(x.v, lane)) && isnan(wf_test_vec_real(y.v, lane)))
            {
                r.undef |= lane == 4u ? UINT64_C(0x803FFFFF) : UINT64_C(0x8007FFFFFFFFFFFF);
            }
            memcpy(out[0] + k * lane, &r.v, lane);
            memcpy(out[1] + k * lane, &r.undef, lane);
        }
    }
}

// The bytes of GOT and WANT are the same, but for a lane where both are NaNs, whose payloads the processor picks by the order of
// the operands and C doesn't say.
static bool wf_test_vec_equal(uint32_t what, uint32_t width, const uint8_t* got, const uint8_t* want)
{
    const bool fp = what >= WF_VEC_ADDPS && what <= WF_VEC_DIVPD;
    const uint32_t lane = fp ? wf_test_vec_lane_bytes(wf_ir_vec_names[what]) : 16u;
    bool same = true;
    for (uint32_t k = 0u; k < width / lane; k += 1u)
    {
        uint64_t g = 0u;
        uint64_t w = 0u;
        memcpy(&g, got + k * lane, lane < 8u ? lane : 8u);
        memcpy(&w, want + k * lane, lane < 8u ? lane : 8u);
        const double x = fp ? wf_test_vec_real(g, lane) : 0.0;
        const double y = fp ? wf_test_vec_real(w, lane) : 0.0;
        same = same && ((x != x && y != y) || memcmp(got + k * lane, want + k * lane, lane) == 0);
    }
    return same;
}

// Form N of WHAT, an operation with a mask that doesn't use memory: the bytes of its first operand and of its result. False if there are no
// more.
static bool wf_test_mask_form(uint32_t what, uint32_t n, uint32_t* from, uint32_t* width)
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t size = 1u << (n & 3u);
    const uint32_t vector = 16u << (n & 3u);
    const uint32_t lanes = vector / (wf_ir_vec_lanes[what] != 0u ? wf_ir_vec_lanes[what] : 1u);
    const uint32_t mask = lanes < 8u ? 1u : lanes / 8u;
    uint32_t count = 4u;
    *from = size;
    *width = size;
    if (wf_ir_vec_is_memory(what) || what >= WF_VEC_SHLW)
    {
        count = 0u; // tests/compiler/opt/ir_mem.c and tests/compiler/opt/ir_arith.c
    }
    else if (shape == WF_VEC_SHAPE_CMP || shape == WF_VEC_SHAPE_BLEND || shape == WF_VEC_SHAPE_KLANES || shape == WF_VEC_SHAPE_PACK)
    {
        count = 3u;
        *from = shape == WF_VEC_SHAPE_KLANES ? mask : vector;
        *width = shape == WF_VEC_SHAPE_CMP ? mask : vector;
    }
    else if (shape == WF_VEC_SHAPE_KJOIN)
    {
        count = 3u;
        *width = 2u * size;
    }
    else if (shape == WF_VEC_SHAPE_KSIZE)
    {
        // From each of the four sizes to the three others.
        count = 12u;
        *from = 1u << (n / 3u);
        *width = 1u << ((n / 3u + 1u + n % 3u) & 3u);
    }
    else if (shape == WF_VEC_SHAPE_KTEST)
    {
        *width = 1u;
    }
    return n < count;
}

// A bit that is 0 or 1, or that may be either.
enum WfTestBit
{
    BIT_0,
    BIT_1,
    BIT_ANY,
};

static uint8_t wf_test_bit(uint8_t (*in)[64], uint32_t operand, uint32_t i)
{
    const bool any = ((in[2u * operand + 1u][i / 8u] >> (i % 8u)) & 1u) != 0u;
    const bool one = ((in[2u * operand][i / 8u] >> (i % 8u)) & 1u) != 0u;
    return any ? BIT_ANY : one ? BIT_1 : BIT_0;
}

static uint8_t wf_test_bit_and(uint8_t x, uint8_t y)
{
    return x == BIT_0 || y == BIT_0 ? BIT_0 : x == BIT_1 && y == BIT_1 ? BIT_1 : BIT_ANY;
}

static uint8_t wf_test_bit_not(uint8_t x)
{
    return x == BIT_ANY ? BIT_ANY : x == BIT_1 ? BIT_0 : BIT_1;
}

// The comparisons that the manual names with these numbers.
static bool wf_test_compares_ints(uint32_t imm, bool less, bool equal)
{
    const bool holds[8] = { equal, less, less || equal, false, !equal, !less, !(less || equal), true };
    return holds[imm & 7u];
}

static bool wf_test_compares_reals(uint32_t imm, double a, double b)
{
    const bool unordered = isunordered(a, b);
    const bool holds[16] = { a == b, a < b, a <= b, unordered, !(a == b), !(a < b), !(a <= b), !unordered,
                             unordered || a == b, !(a >= b), !(a > b), false, !unordered && a != b, a >= b, a > b, true };
    return holds[imm & 15u];
}

// One lane of a comparison: names end with its type.
static bool wf_test_compares(uint32_t what, uint32_t imm, const uint8_t* x, const uint8_t* y)
{
    const char kind = wf_ir_vec_names[what][4];
    const uint32_t bits = (uint32_t)atoi(wf_ir_vec_names[what] + 5);
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    uint64_t a = 0u;
    uint64_t b = 0u;
    memcpy(&a, x, bits / 8u);
    memcpy(&b, y, bits / 8u);
    const int64_t sa = (int64_t)((a ^ sign) - sign);
    const int64_t sb = (int64_t)((b ^ sign) - sign);
    return kind == 'f' ? wf_test_compares_reals(imm, wf_test_vec_real(a, bits / 8u), wf_test_vec_real(b, bits / 8u))
                       : wf_test_compares_ints(imm, kind == 'i' ? sa < sb : a < b, a == b);
}

// What wf_interp_vec_bytes has to give for an operation with a mask, one bit or lane at a time.
static void wf_test_mask_expect(uint32_t what, uint32_t imm, uint32_t from, uint32_t width, uint8_t (*in)[64], uint8_t (*out)[64])
{
    const uint8_t shape = wf_ir_vec_shapes[what];
    const uint32_t lane = wf_ir_vec_lanes[what];
    const uint32_t bits = 8u * from;
    const bool compresses = strncmp(wf_ir_vec_names[what], "compress", 8u) == 0;
    bool lost = false; // an undefined bit that takes the whole result along
    bool some = false;
    bool every = true;
    for (uint32_t i = 0u; i < bits; i += 1u)
    {
        const uint8_t x = wf_test_bit(in, 0u, i);
        const uint8_t active = shape == WF_VEC_SHAPE_KTEST ? wf_test_bit(in, 1u, i) : BIT_0;
        lost = lost || ((shape == WF_VEC_SHAPE_KTO || compresses) && x == BIT_ANY) || active == BIT_ANY || (active == BIT_1 && x == BIT_ANY);
        some = some || (active == BIT_1 && x == BIT_1);
        every = every && (active != BIT_1 || x == BIT_1);
    }
    uint32_t takes[64]; // compress and expand: by lanes of the result, the operand's that goes there, or 64 for none
    uint32_t taken = 0u;
    memset(takes, 0xFF, sizeof(takes));
    for (uint32_t k = 0u; k < 64u && shape == WF_VEC_SHAPE_PACK && k < width / lane; k += 1u)
    {
        const uint8_t active = wf_test_bit(in, 1u, k);
        lost = lost || active == BIT_ANY;
        takes[compresses ? taken : k] = active != BIT_1 ? UINT32_MAX : compresses ? k : taken;
        taken += active == BIT_1 ? 1u : 0u;
    }
    memset(out, 0, 128u);
    for (uint32_t i = 0u; i < 8u * width; i += 1u)
    {
        const uint32_t k = lane == 0u ? 0u : i / (8u * lane);
        const uint8_t x = wf_test_bit(in, 0u, i);
        const uint8_t y = wf_test_bit(in, 1u, i);
        uint8_t r = BIT_0;
        switch (shape)
        {
            case WF_VEC_SHAPE_CMP:
                if (i < from / lane)
                {
                    const VecTestLane a = wf_test_vec_get(in[0], in[1], i, lane);
                    const VecTestLane b = wf_test_vec_get(in[2], in[3], i, lane);
                    r = (a.undef | b.undef) != 0u ? BIT_ANY : wf_test_compares(what, imm, in[0] + i * lane, in[2] + i * lane) ? BIT_1 : BIT_0;
                    r = wf_test_bit_and(r, wf_test_bit(in, 2u, i));
                }
                break;
            case WF_VEC_SHAPE_BLEND:
            {
                const uint8_t taken = wf_test_bit(in, 2u, k);
                r = taken == BIT_ANY ? BIT_ANY : taken == BIT_1 ? y : x;
                break;
            }
            case WF_VEC_SHAPE_KLANES: r = wf_test_bit(in, 0u, k); break;
            case WF_VEC_SHAPE_PACK: r = lost ? BIT_ANY : takes[k] == UINT32_MAX ? BIT_0 : wf_test_bit(in, 0u, takes[k] * 8u * lane + i % (8u * lane)); break;
            case WF_VEC_SHAPE_KNOT: r = wf_test_bit_not(x); break;
            case WF_VEC_SHAPE_KSHIFT:
                r = what == WF_VEC_KSHL ? (i >= imm ? wf_test_bit(in, 0u, i - imm) : BIT_0) : i + imm < 8u * width ? wf_test_bit(in, 0u, i + imm) : BIT_0;
                break;
            case WF_VEC_SHAPE_KJOIN: r = i < bits ? y : wf_test_bit(in, 0u, i - bits); break;
            case WF_VEC_SHAPE_KTEST: r = i != 0u ? BIT_0 : lost ? BIT_ANY : (what == WF_VEC_KANY ? some : every) ? BIT_1 : BIT_0; break;
            case WF_VEC_SHAPE_KBITS:
                r = what == WF_VEC_KAND    ? wf_test_bit_and(x, y)
                    : what == WF_VEC_KANDN ? wf_test_bit_and(wf_test_bit_not(x), y)
                    : what == WF_VEC_KOR   ? wf_test_bit_not(wf_test_bit_and(wf_test_bit_not(x), wf_test_bit_not(y)))
                    : x == BIT_ANY || y == BIT_ANY ? (uint8_t)BIT_ANY
                                                   : x == y ? (uint8_t)BIT_0 : (uint8_t)BIT_1;
                break;
            default: r = i >= bits ? BIT_0 : lost ? BIT_ANY : x; break;
        }
        out[0][i / 8u] = (uint8_t)(out[0][i / 8u] | (r == BIT_1 ? 1u : 0u) << (i % 8u));
        out[1][i / 8u] = (uint8_t)(out[1][i / 8u] | (r == BIT_ANY ? 1u : 0u) << (i % 8u));
    }
}

// The reference's 32 orders of floating point numbers are the processor's.
static bool test_mask_orders(void)
{
    static const double values[] = { 0.0, -0.0, 1.0, -1.0, 1.5, 1e-40, -1e30, INFINITY, -INFINITY, NAN };
    uint32_t wrong = 0u;
    for (uint32_t i = 0u; i < 10u * 10u; i += 1u)
    {
        const double a = values[i / 10u];
        const double b = values[i % 10u];
        const __m128d x = _mm_set_sd(a);
        const __m128d y = _mm_set_sd(b);
        uint32_t got = 0u;
#define BUSTER_WF_TEST_ORDER(n) got |= (uint32_t)(_mm_cmp_sd_mask(x, y, (n)) & 1u) << (n);
#define BUSTER_WF_TEST_ORDERS(n) \
    BUSTER_WF_TEST_ORDER(n) \
    BUSTER_WF_TEST_ORDER((n) + 1) \
    BUSTER_WF_TEST_ORDER((n) + 2) \
    BUSTER_WF_TEST_ORDER((n) + 3) \
    BUSTER_WF_TEST_ORDER((n) + 4) \
    BUSTER_WF_TEST_ORDER((n) + 5) \
    BUSTER_WF_TEST_ORDER((n) + 6) \
    BUSTER_WF_TEST_ORDER((n) + 7)
        BUSTER_WF_TEST_ORDERS(0)
        BUSTER_WF_TEST_ORDERS(8)
        BUSTER_WF_TEST_ORDERS(16)
        BUSTER_WF_TEST_ORDERS(24)
#undef BUSTER_WF_TEST_ORDERS
#undef BUSTER_WF_TEST_ORDER
        for (uint32_t imm = 0u; imm < 32u; imm += 1u)
        {
            wrong += wf_test_compares_reals(imm, a, b) != (((got >> imm) & 1u) != 0u) ? 1u : 0u;
        }
    }
    if (wrong != 0u)
    {
        fprintf(stderr, "FAIL [vector]: %u of 3200 comparisons in the test aren't the processor's\n", wrong);
    }
    return wrong == 0u;
}

// Each operation with a mask on 4,000 inputs in each form: lanes that are equal and that differ in one bit, masks of all kinds.
static bool test_mask_operations(uint32_t* checked)
{
    bool ok = test_mask_orders();
    uint64_t seed = UINT64_C(0xA0761D6478BD642F);
    for (uint32_t c = 0u; c < 12u * WF_VEC_COUNT; c += 1u)
    {
        const uint32_t what = c / 12u;
        uint32_t from = 0u;
        uint32_t width = 0u;
        const bool there = what > WF_VEC_HALF && wf_test_mask_form(what, c % 12u, &from, &width);
        for (uint32_t n = 0u; n < 4000u && ok && there; n += 1u)
        {
            static const uint64_t edges[] = { 0u, UINT64_MAX, 1u, UINT64_C(0x8000000000000000), UINT64_C(0x7FF8000000000000), UINT64_C(0x3FF0000000000000), UINT64_C(0x7FC000003F800000),
                                               UINT64_C(0x7F80FF8000000080), UINT64_C(0x0F0F0F0F0F0F0F0F), UINT64_C(0xFF) };
            uint64_t words[48]; // three operands, each with its undefined bits behind it
            for (uint32_t k = 0u; k < 48u; k += 1u)
            {
                seed ^= seed << 13;
                seed ^= seed >> 7;
                seed ^= seed << 17;
                const uint64_t edge = edges[(seed >> 20) % (sizeof(edges) / sizeof(edges[0]))];
                const uint64_t one = UINT64_C(1) << ((seed >> 30) & 63u);
                const uint32_t dice = (uint32_t)(seed >> 9) & 7u;
                const bool second = k >= 16u && k < 24u;
                words[k] = (k & 8u) != 0u      ? (dice != 0u ? 0u : one)
                           : second && dice < 3u ? words[k - 16u]                       // as the first
                           : second && dice < 5u ? words[k - 16u] ^ one                 // but for one bit
                           : second && dice < 6u ? words[k - 16u] & seed                // some of its bits
                           : dice < 4u           ? seed
                                                 : edge;
            }
            uint8_t in[6][64];
            uint8_t want[2][64];
            uint8_t got[2][64];
            memcpy(in, words, sizeof(in));
            // Every order and count, those past the last bit too.
            const uint32_t imm = n % (wf_ir_vec_last_imm(what) + 1u);
            wf_test_mask_expect(what, imm, from, width, in, want);
            for (uint32_t k = 0u; k < 6u; k += 1u)
            {
                // A value has no more bytes than its type. A mask is the third or, for compress and expand, the second.
                const bool vector = k < 2u || (k < 4u && wf_ir_vec_shapes[what] != WF_VEC_SHAPE_PACK);
                const uint32_t bytes = vector ? from : (wf_ir_vec_lanes[what] != 0u && from / wf_ir_vec_lanes[what] > 8u ? from / wf_ir_vec_lanes[what] / 8u : 1u);
                memset(in[k] + bytes, 0, 64u - bytes);
            }
            wf_interp_vec_bytes(wf_ir_vec_pack(what, imm), from, width, in, got);
            for (uint32_t k = 0u; k < 64u; k += 1u)
            {
                got[0][k] = (uint8_t)(got[0][k] & ~got[1][k]);
            }
            // Of the result only its own bytes mean something, and of an i1 the lowest bit.
            const bool same = memcmp(got[0], want[0], width) == 0 && memcmp(got[1], want[1], width) == 0;
            if (!same)
            {
                fprintf(stderr, "FAIL [vector]: %s imm %u from %u to %u bytes: a bit differs from the one computed by itself, in its %s\n", wf_ir_vec_names[what], imm, from, width,
                        memcmp(got[1], want[1], width) != 0 ? "undefined bits" : "value");
                ok = false;
            }
            *checked += 1u;
        }
    }
    return ok;
}

static size_t wf_test_put_hex(char* out, size_t room, const char* name, const uint8_t* bytes, uint32_t count)
{
    size_t n = (size_t)snprintf(out, room, "global @%s data align 16 size %u = hex \"", name, count);
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        n += (size_t)snprintf(out + n, room - n, "%02x", bytes[k]);
    }
    return n + (size_t)snprintf(out + n, room - n, "\"\n");
}

// The instructions of x86.sys that have a meaning in the interpreters give what the processor gives, read no byte that a mask
// leaves out, and keep a result undefined that depends on an undefined byte.
static bool test_wide_instructions(bool sha)
{
#define BUSTER_WF_TEST_BLOCK \
    "fn @entry(i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:ptr = symaddr @a\n  %%2:ptr = symaddr @b\n  %%3:ptr = symaddr @t\n  %%4:ptr = symaddr @out\n  %%5:ptr = alloca size 32 align 16\n" \
    "  %%6:i64 = iconst 8\n  %%7:i64 = iconst 16\n  %%8:i64 = iconst 24\n  %%9:ptr = ptradd %%5, %%6\n  %%10:ptr = ptradd %%5, %%7\n  %%11:ptr = ptradd %%5, %%8\n" \
    "  %%12:i64 = ptrtoint %%1\n  %%13:i64 = ptrtoint %%2\n  %%14:i64 = ptrtoint %%3\n  %%15:i64 = ptrtoint %%4\n  %%16:i64 = iconst 0x%llx\n" \
    "  store %%5, %%%u align 8 alias 0\n  store %%9, %%%u align 8 alias 0\n  store %%10, %%%u align 8 alias 0\n  store %%11, %%15 align 8 alias 0\n" \
    "  x86.sys %s %%5%s\n  %%20:ptr = ptradd %%%u, %%0\n  %%21:i64 = load %%20 align 8 alias 0\n  ret %%21\n}\n"
    char* const ir = (char*)malloc(16384u);
    bool ok = ir != NULL;
    uint64_t seed = UINT64_C(0xD1B54A32D192ED03);
    for (uint32_t n = 0u; n < 88u && ok; n += 1u)
    {
        uint64_t words[25];
        for (uint32_t k = 0u; k < 25u; k += 1u)
        {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            words[k] = k > 8u && k < 13u ? words[k - 8u] : seed; // half of B is A's
        }
        const uint8_t* const data = (const uint8_t*)words;
        const __m512i a = _mm512_loadu_si512(data);
        const __m512i b = _mm512_loadu_si512(data + 64);
        const __m512i t = _mm512_loadu_si512(data + 128);
        const uint64_t mask = words[24];
        const uint32_t kind = n % 11u;
        char imm[16] = "";
        uint64_t want[8] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        uint32_t from[3] = { 14u, 12u, 13u }; // vpermi2b's: the indexes and the two halves of the table
        const char* name = "vpermi2b";
        if (kind < 8u)
        {
            const __mmask64 r[8] = { _mm512_cmpeq_epu8_mask(a, b), _mm512_cmplt_epu8_mask(a, b), _mm512_cmple_epu8_mask(a, b), 0u, _mm512_cmpneq_epu8_mask(a, b),
                                     _mm512_cmpge_epu8_mask(a, b), _mm512_cmpgt_epu8_mask(a, b), UINT64_MAX };
            want[0] = r[kind];
            name = "vpcmpub";
            from[0] = 12u;
            from[1] = 13u;
            from[2] = 14u;
            snprintf(imm, sizeof(imm), " imm %u", kind);
        }
        else if (kind == 8u)
        {
            _mm512_storeu_si512(want, _mm512_permutex2var_epi8(a, t, b));
        }
        else if (kind == 9u)
        {
            _mm512_storeu_si512(want, _mm512_mask_blend_epi8(mask, b, a));
            name = "vmovdqu8";
            from[0] = 16u;
        }
        else
        {
            name = "sha256rnds2";
        }
        size_t used = wf_test_put_hex(ir, 16384u, "a", data, 64u);
        used += wf_test_put_hex(ir + used, 16384u - used, "b", data + 64, 64u);
        used += wf_test_put_hex(ir + used, 16384u - used, "t", data + 128, 64u);
        used += (size_t)snprintf(ir + used, 16384u - used, "global @out bss align 16 size 64\n");
        if (kind < 10u)
        {
            snprintf(ir + used, 16384u - used, BUSTER_WF_TEST_BLOCK, (unsigned long long)mask, from[0], from[1], from[2], name, imm, kind < 8u ? 5u : 4u);
        }
        else
        {
            // The first 48 bytes of A are its block.
            snprintf(ir + used, 16384u - used, "fn @entry(i64) -> i64 [auto] {\nbb0:\n  %%0:i64 = param 0\n  %%1:ptr = symaddr @a\n  x86.sys sha256rnds2 %%1\n  %%2:ptr = ptradd %%1, %%0\n"
                                               "  %%3:i64 = load %%2 align 8 alias 0\n  ret %%3\n}\n");
            wf_test_sha256_rounds(data, (uint8_t*)want, sha);
        }
        const uint32_t count = kind < 8u ? 1u : kind == 10u ? 2u : 8u;
        for (uint32_t k = 0u; k < count && ok && (kind != 10u || sha); k += 1u)
        {
            WfInterpVal at;
            memset(&at, 0, sizeof(at));
            at.ty = WF_IR_TY_I64;
            at.v.u64 = 8u * k;
            WfOptInterpResult r;
            if (!wf_test_parse_verify_and_run(ir, "entry", &at, 1u, &r, true) || !r.ok || r.ret_u64 != want[k])
            {
                fprintf(stderr, "FAIL [wide]: %s%s: word %u is 0x%llx and not the processor's 0x%llx %s\n", name, imm, k, (unsigned long long)r.ret_u64, (unsigned long long)want[k], r.msg);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }
    }
#undef BUSTER_WF_TEST_BLOCK
    free(ir);
    // A load of the 32 bytes before the end of an object, and of a 33rd.
#define BUSTER_WF_TEST_MASKED(mask) \
    "global @end rodata align 32 size 32 page_end = hex \"0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20\"\nglobal @out bss align 16 size 64\n" \
    "fn @entry() -> i64 [auto] {\nbb0:\n  %0:ptr = symaddr @end\n  %1:ptr = symaddr @out\n  %2:ptr = alloca size 32 align 16\n  %3:i64 = iconst 8\n  %4:i64 = iconst 16\n  %5:i64 = iconst 24\n" \
    "  %6:ptr = ptradd %2, %3\n  %7:ptr = ptradd %2, %4\n  %8:ptr = ptradd %2, %5\n  %9:i64 = ptrtoint %0\n  %10:i64 = ptrtoint %1\n  %11:i64 = iconst " mask "\n" \
    "  store %2, %11 align 8 alias 0\n  store %6, %9 align 8 alias 0\n  store %7, %10 align 8 alias 0\n  store %8, %10 align 8 alias 0\n  x86.sys vmovdqu8 %2\n" \
    "  %12:ptr = ptradd %1, %5\n  %13:i64 = load %12 align 8 alias 0\n  ret %13\n}\n"
    WfOptInterpResult r;
    if (!wf_test_parse_verify_and_run(BUSTER_WF_TEST_MASKED("0xffffffff"), "entry", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != UINT64_C(0x201F1E1D1C1B1A19))
    {
        fprintf(stderr, "FAIL [wide]: a masked load up to the end of an object: ok=%d 0x%llx %s\n", r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);
    ok = wf_test_expect_interp_err("wide_load_past_end", BUSTER_WF_TEST_MASKED("0x1ffffffff"), WF_INTERP_ERR_OOB) && ok;
#undef BUSTER_WF_TEST_MASKED
    // One byte of 64 without a value: its bit in the comparison may be used by nothing.
    static const char* const undefined =
        "fn @entry() -> i64 [auto] {\nbb0:\n  %%0:ptr = alloca size 64 align 16\n  %%1:ptr = alloca size 16 align 16\n  %%2:i32 = iconst 0\n  %%3:i64 = iconst 63\n  memset %%0, %%2, %%3\n"
        "  %%4:i64 = iconst 8\n  %%5:ptr = ptradd %%1, %%4\n  %%6:i64 = ptrtoint %%0\n  store %%1, %%6 align 8 alias 0\n  store %%5, %%6 align 8 alias 0\n  x86.sys vpcmpub %%1 imm 0\n"
        "  %%7:i64 = load %%1 align 8 alias 0\n  %%8:i64 = iconst %s\n  %%9:i64 = and %%7, %%8\n  %%10:i1 = icmp eq %%9, %%8\n  cond_br %%10, bb1, bb2\nbb1:\n  ret %%4\nbb2:\n  ret %%3\n}\n";
    char some[2048];
    snprintf(some, sizeof(some), undefined, "0x7fffffffffffffff");
    if (!wf_test_parse_verify_and_run(some, "entry", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 8u)
    {
        fprintf(stderr, "FAIL [wide]: a comparison's defined bits: ok=%d %llu %s\n", r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
        ok = false;
    }
    wf_opt_interp_result_destroy(&r);
    snprintf(some, sizeof(some), undefined, "0xffffffffffffffff");
    ok = wf_test_expect_interp_err("wide_undefined_byte", some, WF_INTERP_ERR_UNDEF_USE) && ok;
    // An index, a mask and a state without a value: a branch on the result's last word, and on one that none of them reaches.
    static const struct
    {
        const char* name;
        const char* rows;
        const char* word; // where the result has it
        uint8_t err;
    } lost[] = {
        { "wide_undefined_index", "  store %1, %15 align 8 alias 0\n  store %5, %14 align 8 alias 0\n  store %6, %14 align 8 alias 0\n  store %7, %14 align 8 alias 0\n  x86.sys vpermi2b %1\n", "56",
          WF_INTERP_ERR_UNDEF_USE },
        { "wide_defined_index", "  store %1, %15 align 8 alias 0\n  store %5, %14 align 8 alias 0\n  store %6, %14 align 8 alias 0\n  store %7, %14 align 8 alias 0\n  x86.sys vpermi2b %1\n", "48",
          0u },
        { "wide_undefined_mask", "  store %5, %14 align 8 alias 0\n  store %6, %14 align 8 alias 0\n  store %7, %14 align 8 alias 0\n  x86.sys vmovdqu8 %1\n", "56", WF_INTERP_ERR_UNDEF_USE },
        { "wide_undefined_address", "  store %5, %14 align 8 alias 0\n  store %6, %14 align 8 alias 0\n  store %1, %14 align 8 alias 0\n  x86.sys vpermi2b %1\n", "56", WF_INTERP_ERR_UNDEF_USE },
        // System calls (#6094): an argument without a value, one that has it, and calls that the interpreter doesn't make.
        { "wide_hlt", "  inline_asm hlt\n", "8", WF_INTERP_ERR_ABORT },
        { "wide_pause", "  inline_asm pause\n", "8", 0u },
        { "wide_syscall_undefined", "  %20:i64 = iconst 56\n  %21:ptr = ptradd %13, %20\n  %22:i64 = load %21 align 8 alias 0\n  %23:i64 = iconst 5000\n  %24:i64 = syscall (%23, %22)\n", "8",
          WF_INTERP_ERR_UNDEF_USE },
        { "wide_syscall_defined", "  %20:i64 = iconst 48\n  %21:ptr = ptradd %13, %20\n  %22:i64 = load %21 align 8 alias 0\n  %23:i64 = iconst 5000\n  %24:i64 = syscall (%23, %22)\n", "8", 0u },
        { "wide_syscall_getpid", "  %20:i64 = iconst 39\n  %21:i64 = syscall (%20)\n", "8", WF_INTERP_ERR_UNALLOWED_EXTERN },
        { "wide_syscall_futex_wait", "  %20:i64 = iconst 202\n  %21:i64 = iconst 0\n  %22:i64 = syscall (%20, %14, %21, %21, %21, %14, %21)\n", "8", WF_INTERP_ERR_UNALLOWED_EXTERN },
        { "rounds_undefined_constant", "  %20:i64 = iconst 39\n  memset %0, %8, %20\n  x86.sys sha256rnds2 %0\n", "8", WF_INTERP_ERR_UNDEF_USE },
        { "rounds_unread_half", "  %20:i64 = iconst 40\n  memset %0, %8, %20\n  x86.sys sha256rnds2 %0\n", "8", 0u },
    };
    for (uint32_t i = 0u; i < sizeof(lost) / sizeof(lost[0]); i += 1u)
    {
        // %0 is 64 bytes that get zeros, or have no value until the rows give them one; the last byte at %13 never has one.
        snprintf(some, sizeof(some),
                 "fn @entry() -> i64 [auto] {\nbb0:\n  %%0:ptr = alloca size 64 align 16\n  %%1:ptr = alloca size 32 align 16\n  %%13:ptr = alloca size 64 align 16\n  %%2:i64 = iconst 8\n"
                 "  %%3:i64 = iconst 16\n  %%4:i64 = iconst 24\n  %%5:ptr = ptradd %%1, %%2\n  %%6:ptr = ptradd %%1, %%3\n  %%7:ptr = ptradd %%1, %%4\n  %%8:i32 = iconst 0\n  %%9:i64 = iconst 63\n"
                 "  memset %%13, %%8, %%9\n%s  %%14:i64 = ptrtoint %%0\n  %%15:i64 = ptrtoint %%13\n%s  %%30:i64 = iconst %s\n  %%31:ptr = ptradd %%0, %%30\n  %%32:i64 = load %%31 align 8 alias 0\n"
                 "  %%33:i1 = icmp eq %%32, %%2\n  cond_br %%33, bb1, bb2\nbb1:\n  ret %%2\nbb2:\n  ret %%3\n}\n",
                 strncmp(lost[i].name, "wide", 4u) == 0 ? "  %16:i64 = iconst 64\n  memset %0, %8, %16\n" : "", lost[i].rows, lost[i].word);
        if (lost[i].err != 0u)
        {
            ok = wf_test_expect_interp_err(lost[i].name, some, lost[i].err) && ok;
        }
        else
        {
            if (!wf_test_parse_verify_and_run(some, "entry", NULL, 0u, &r, true) || !r.ok || r.ret_u64 != 16u)
            {
                fprintf(stderr, "FAIL [wide]: %s has a value: ok=%d %llu %s\n", lost[i].name, r.ok ? 1 : 0, (unsigned long long)r.ret_u64, r.msg);
                ok = false;
            }
            wf_opt_interp_result_destroy(&r);
        }
    }
    return ok;
}

#include "ir_mem.c"
#include "ir_arith.c"

// Every operation at every width, and wide constants of each number of pieces, come back from text and from the binary dump as they were.
static bool test_vector_text(void)
{
    enum
    {
        ROOM = 1 << 17,
    };
    static const char* const vectors[3] = { "v128", "v256", "v512" };
    static const char* const operands[3] = { "%2", "%5", "%8" };
    char* const text = (char*)malloc(ROOM);
    char* const again = (char*)malloc(ROOM);
    uint8_t* const dump = (uint8_t*)malloc(ROOM);
    size_t used = text == NULL ? 0u
                               : (size_t)snprintf(text, ROOM, "fn @f(i64) -> void [auto, znver5] {\nbb0:\n  %%0:i64 = param 0\n  %%1:v128 = vec.un from.int %%0 imm 0\n"
                                                              "  %%2:v128 = fconst 0x0000000000000001 0x8000000000000002\n  %%3:f64 = vec.un to.fp %%2 imm 0\n"
                                                              "  %%4:v256 = fconst 0x0000000000000003 0x0000000000000004\n"
                                                              "  %%5:v256 = fconst 0x0000000000000005 0x0000000000000006 0x0000000000000007 0x0000000000000008\n"
                                                              "  %%6:v512 = fconst 0x0000000000000009 0x000000000000000a\n"
                                                              "  %%7:v512 = fconst 0x000000000000000b 0x000000000000000c 0x000000000000000d 0x000000000000000e\n"
                                                              "  %%8:v512 = fconst 0x000000000000000f 0x0000000000000010 0x0000000000000011 0x0000000000000012 0x0000000000000013 0x0000000000000014 "
                                                              "0x0000000000000015 0x0000000000000016\n"
                                                              "  %%9:i8 = trunc %%0\n  %%10:i16 = trunc %%0\n  %%11:i32 = trunc %%0\n  %%12:f32 = vec.un to.fp %%2 imm 0\n"
                                                              "  %%13:k8 = iconst 0x00000000000000a5\n  %%14:k16 = iconst 0x000000000000a5a5\n  %%15:k32 = iconst 0x00000000a5a5a5a5\n"
                                                              "  %%16:k64 = iconst 0xa5a5a5a5a5a5a5a5\n  %%17:k64 = bitcast %%16\n");
    uint32_t row = 18u;
    for (uint32_t c = 0u; c < 12u * WF_VEC_COUNT && used != 0u; c += 1u)
    {
        const uint32_t what = c / 12u;
        uint32_t from = 0u;
        uint32_t width = 0u;
        if (what > WF_VEC_HALF && wf_test_mask_form(what, c % 12u, &from, &width))
        {
            // By size: the operands and the types of masks, integers and vectors.
            static const char* const masks[4] = { "%13", "%14", "%15", "%16" };
            static const char* const ints[4] = { "%9", "%10", "%11", "%0" };
            static const char* const types[3][7] = { { "k8", "k16", "k32", "k64", "v128", "v256", "v512" }, { "i8", "i16", "i32", "i64", "", "", "" }, { "i1", "", "", "", "", "", "" } };
            const uint8_t shape = wf_ir_vec_shapes[what];
            const uint32_t f = (uint32_t)__builtin_ctz(from);
            const uint32_t w = (uint32_t)__builtin_ctz(width);
            const uint32_t kind = shape == WF_VEC_SHAPE_KTO ? 1u : shape == WF_VEC_SHAPE_KTEST ? 2u : 0u;
            const char* const x = shape == WF_VEC_SHAPE_KFROM ? ints[f] : f < 4u ? masks[f] : operands[f - 4u];
            const uint32_t count = wf_ir_op_operand_count_tbl[wf_ir_vec_op(what)];
            const uint32_t lanes = f < 4u ? 1u : from / wf_ir_vec_lanes[what];
            const char* const active = masks[lanes > 32u ? 3u : lanes > 16u ? 2u : lanes > 8u ? 1u : 0u];
            const char* const second = shape == WF_VEC_SHAPE_PACK ? active : x;
            used += (size_t)snprintf(text + used, ROOM - used, "  %%%u:%s = %s %s %s%s%s%s%s imm %u\n", row, types[kind][w], wf_ir_op_names[wf_ir_vec_op(what)], wf_ir_vec_names[what], x,
                                     count > 1u ? ", " : "", count > 1u ? second : "", count > 2u ? ", " : "", count > 2u ? active : "", 179u & wf_ir_vec_last_imm(what));
            row += 1u;
        }
    }
    for (uint32_t c = 0u; c < 3u * (WF_VEC_HALF + 1u) && used != 0u; c += 1u)
    {
        const uint32_t what = c / 3u;
        const uint32_t w = c % 3u;
        const uint8_t shape = wf_ir_vec_shapes[what];
        const uint32_t lane = wf_ir_vec_lanes[what];
        const bool half = shape == WF_VEC_SHAPE_HALF;
        const bool there = w == 0u || (wf_vi_of_vec[what] != WF_VI_NONE && !(half && w == 2u));
        const char* const type = what == WF_VEC_TO_INT || what == WF_VEC_PMOVMSKB ? "i32" : what == WF_VEC_TO_FP ? "f32" : vectors[w];
        const char* const scalar = what == WF_VEC_SPLATSS ? "%12" : what == WF_VEC_SPLATSD || what == WF_VEC_FROM_FP ? "%3" : lane == 1u ? "%9" : lane == 2u ? "%10" : lane == 4u ? "%11" : "%0";
        const bool one = shape == WF_VEC_SHAPE_FROM || shape == WF_VEC_SHAPE_SPLAT;
        const bool two = !wf_ir_vec_is_unary(what);
        if (there)
        {
            used += (size_t)snprintf(text + used, ROOM - used, "  %%%u:%s = vec.%s %s %s%s%s imm %u\n", row, type, two ? "bin" : "un", wf_ir_vec_names[what], one ? scalar : operands[half ? w + 1u : w],
                                     two ? ", " : "", two ? operands[w] : "", 179u & wf_ir_vec_last_imm(what));
            row += 1u;
        }
    }
    for (uint32_t c = 0u; c < 3u * (WF_VEC_COUNT - WF_VEC_SHLW) && used != 0u; c += 1u)
    {
        const WfTestArith t = wf_test_arith_of(WF_VEC_SHLW + c / 3u);
        uint32_t from = 0u;
        uint32_t width = 0u;
        if (wf_test_arith_form(&t, 16u << (c % 3u), &from, &width))
        {
            const char* const x = operands[__builtin_ctz(from) - 4];
            const uint32_t count = wf_test_arith_operands(&t);
            used += (size_t)snprintf(text + used, ROOM - used, "  %%%u:%s = vec.%s %s %s%s%s%s%s imm %u\n", row, vectors[__builtin_ctz(width) - 4], count == 1u ? "un" : count == 2u ? "bin" : "ter",
                                     wf_ir_vec_names[t.what], x, count > 1u ? ", " : "", count > 1u ? x : "", count > 2u ? ", " : "", count > 2u ? x : "",
                                     t.kind == WF_TEST_ROUND ? 11u : t.kind == WF_TEST_QUARTER ? 3u : 0u);
            row += 1u;
        }
    }
    WfOptModule mod[2];
    WfOptIrArena scratch;
    char perr[256] = "no memory";
    size_t len = 0u;
    size_t bytes = 0u;
    const bool opened = text != NULL && again != NULL && dump != NULL && snprintf(text + used, ROOM - used, "  ret\n}\n") > 0 && wf_opt_mod_init(&mod[0], UINT64_C(16) << 20) &&
                        wf_opt_mod_init(&mod[1], UINT64_C(16) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    const char* const body = opened ? strstr(text, "  %1:v128") : NULL;
    const bool read = opened && wf_opt_parse_ir(text, strlen(text), &mod[0], perr, sizeof(perr));
    const WfOptVerifyResult v = read ? wf_opt_verify_module(&scratch, &mod[0]) : (WfOptVerifyResult){ .ok = false };
    const bool same = v.ok && wf_opt_print_ir(&mod[0], again, ROOM, &len) && strstr(again, body) != NULL;
    const bool dumped = same && wf_opt_dump_bin(&mod[0], dump, ROOM, &bytes) && wf_opt_load_bin(dump, bytes, &mod[1], perr, sizeof(perr)) &&
                        wf_opt_print_ir(&mod[1], again, ROOM, &len) && strstr(again, body) != NULL;
    if (!dumped)
    {
        fprintf(stderr, "FAIL [vector]: the operations did not come back from %s as they were: %s %s\n", same ? "a dump" : "text", perr, read && !v.ok ? v.msg : "");
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod[0]);
        wf_opt_mod_destroy(&mod[1]);
    }
    free(text);
    free(again);
    free(dump);
    return dumped;
}

// A wide constant has 1, 2 or 4 pieces, no more than fill it, and all of them in its function's pool. The verifier refuses the rest,
// which no text can say. One of 16 bytes with more than two words is no text.
static bool test_vector_constants(void)
{
    static const char longer[] = "fn @f(ptr) -> void [auto] {\nbb0:\n  %0:ptr = param 0\n  %1:v128 = fconst 1 2 3 4\n  store %0, %1 align 1 alias 0\n  ret\n}\n";
    static const char text[] = "fn @f(ptr) -> void [auto, x86-64-v4] {\nbb0:\n  %0:ptr = param 0\n  %1:v512 = fconst 1 2 3 4 5 6 7 8\n  %2:v256 = fconst 9 10 11 12\n"
                               "  store %0, %1 align 1 alias 0\n  store %0, %2 align 1 alias 0\n  ret\n}\n";
    WfOptModule mod;
    WfOptModule other;
    WfOptIrArena scratch;
    char err[256] = "no memory";
    const bool opened = wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_mod_init(&other, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    bool ok = opened && wf_opt_parse_ir(text, strlen(text), &mod, err, sizeof(err)) && mod.funcs[0].const_pool_count == 6u;
    if (ok && wf_opt_parse_ir(longer, strlen(longer), &other, err, sizeof(err)))
    {
        snprintf(err, sizeof(err), "four words are taken for 16 bytes");
        ok = false;
    }
    for (uint32_t k = 0u; k < 2u * 8u * 7u && ok; k += 1u)
    {
        const uint32_t row = 1u + k / 56u;
        const uint32_t at = k / 7u % 8u;
        const uint32_t pieces = k % 7u;
        const bool fits = (pieces == 1u || pieces == 2u || pieces == 4u) && 16u * pieces <= (row == 1u ? 64u : 32u) && at + pieces <= 6u;
        const uint64_t was = mod.funcs[0].aux[row].imm_u64;
        mod.funcs[0].aux[row].imm_u64 = wf_ir_aux_pack(at, pieces);
        const WfOptVerifyResult v = wf_opt_verify_module(&scratch, &mod);
        mod.funcs[0].aux[row].imm_u64 = was;
        ok = v.ok == fits && (v.ok || v.err == WF_VERIFY_ERR_OPERAND_RANGE);
        snprintf(err, sizeof(err), "%u pieces from %u on, of 6, are %s for row %u", pieces, at, v.ok ? "taken" : "refused", row);
    }
    if (!ok)
    {
        fprintf(stderr, "FAIL [vector]: wide constants: %s\n", err);
    }
    if (opened)
    {
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&other);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// The verifier takes each operation at each width on a target that has it, and on no other: today's on 16 bytes everywhere, and the rest
// where AVX, AVX2 or the part of AVX-512 is there that the manual names. A load or store under a mask needs all that a mask does. Those from shl.w
// on are in tests/compiler/opt/ir_arith.c.
static bool test_vector_targets(uint32_t* accepted)
{
    static const uint64_t bw = BUSTER_WF_ISA_AVX512BW;
    static const uint64_t dq = BUSTER_WF_ISA_AVX512DQ;
    static const uint64_t targets[9] = {
        BUSTER_WF_ISA_MASK_X86_64,
        BUSTER_WF_ISA_MASK_V2,
        BUSTER_WF_ISA_MASK_V2 | BUSTER_WF_ISA_AVX,
        BUSTER_WF_ISA_MASK_V3,
        BUSTER_WF_ISA_MASK_V4,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VL,
        BUSTER_WF_ISA_MASK_V3 | BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512DQ,
        BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI2,
        BUSTER_WF_ISA_MASK_ZNVER5,
    };
    bool ok = true;
    for (uint32_t c = 0u; c < 3u * WF_VEC_SHLW; c += 1u)
    {
        const uint32_t what = c / 3u;
        const uint32_t width = 16u << (c % 3u);
        const char* const name = wf_ir_vec_names[what];
        const uint8_t ty = width == 16u ? WF_IR_TY_V128 : width == 32u ? WF_IR_TY_V256 : WF_IR_TY_V512;
        const uint8_t from = what != WF_VEC_HALF ? ty : width == 16u ? WF_IR_TY_V256 : WF_IR_TY_V512;
        const bool old = what <= WF_VEC_SHA256MSG2;
        const bool there = !(old && width > 16u && wf_vi_of_vec[what] == WF_VI_NONE) && !(what == WF_VEC_HALF && width == 64u);
        // An instruction on vectors of integers takes AVX for 16 bytes and AVX2 for 32, one on floating point AVX. Repeating an element takes
        // AVX2, and AVX for one half too. Then there is AVX-512: F, and BW for bytes and words, and DQ for a product of 64 bits.
        const bool real = name[0] == 'a' || name[0] == 'm' || name[0] == 'd' || strncmp(name, "sub", 3u) == 0;
        // Comparisons, blends and lanes from a mask are AVX-512's, the last DQ's from 32 bits on. What works on masks alone is where masks are.
        const bool masks = what > WF_VEC_HALF;
        const bool alone = strncmp(name, "mask.", 5u) == 0 && strncmp(name, "mask.lanes", 10u) != 0;
        const bool from_bits = what >= WF_VEC_LANESB && what <= WF_VEC_LANESQ;
        const bool packs = strncmp(name, "compress", 8u) == 0 || strncmp(name, "expand", 6u) == 0;
        const bool memory = what > WF_VEC_KALL && !packs;
        const bool narrow = (masks ? wf_ir_vec_lanes[what] : wf_test_vec_lane_bytes(name)) < 4u && what != WF_VEC_HALF;
        const bool only512 = what == WF_VEC_PMULLQ || what == WF_VEC_PSRAQI || masks;
        const uint64_t avx2 = (width == 16u && strncmp(name, "splat", 5u) != 0 && what != WF_VEC_HALF) || real ? BUSTER_WF_ISA_AVX : BUSTER_WF_ISA_AVX2;
        const uint64_t avx512 = BUSTER_WF_ISA_AVX512F | (width == 64u || (what == WF_VEC_HALF && width == 32u) ? 0u : BUSTER_WF_ISA_AVX512VL) |
                                (narrow ? packs ? BUSTER_WF_ISA_AVX512VBMI2 : bw : 0u) | (what == WF_VEC_PMULLQ || (from_bits && !narrow) ? dq : 0u) |
                                (alone || memory ? BUSTER_WF_ISA_MASK_V4 & ~BUSTER_WF_ISA_MASK_V3 : 0u);
        for (uint32_t k = 0u; k < sizeof(targets) / sizeof(targets[0]) && there; k += 1u)
        {
            const bool vex = width <= 32u && !only512 && !(what == WF_VEC_HALF && width == 32u) && (targets[k] & avx2) == avx2;
            const bool want = (old && width == 16u) || vex || (targets[k] & avx512) == avx512;
            const bool got = wf_verify_vec_target(wf_ir_vec_pack(what, 0u), ty, from, targets[k]);
            *accepted += got ? 1u : 0u;
            if (got != want)
            {
                fprintf(stderr, "FAIL [vector]: %s on %u bytes is %s for the features 0x%llx\n", name, width, got ? "there" : "refused", (unsigned long long)targets[k]);
                ok = false;
            }
        }
    }
    return ok;
}

static bool test_vector_operations(void)
{
    static const uint64_t edges[] = { 0u, 1u, UINT64_MAX, UINT64_C(0x8000000000000000), UINT64_C(0x7FFFFFFF80000000), UINT64_C(0x8000000080000000), UINT64_C(0x80807F7FFF00FF01),
                                       UINT64_C(0x3FF0000000000000), UINT64_C(0x7FF8000000000000), UINT64_C(0x3F800000BF800000), 7u, 8u, 15u, 16u, 31u, 32u, 63u, 64u };
    const bool sha = wf_test_has_sha();
    bool ok = true;
    uint32_t checked = 0u;
    uint64_t seed = UINT64_C(0x9E3779B97F4A7C15);
    for (uint32_t c = 0u; c < 3u * (WF_VEC_HALF + 1u); c += 1u)
    {
        const uint32_t what = c / 3u;
        const uint32_t width = 16u << (c % 3u);
        const uint8_t shape = wf_ir_vec_shapes[what];
        const bool there = width == 16u || (wf_vi_of_vec[what] != WF_VI_NONE && !(shape == WF_VEC_SHAPE_HALF && width == 64u));
        const bool runs = there && (strncmp(wf_ir_vec_names[what], "sha", 3u) != 0 || sha);
        for (uint32_t n = 0u; n < 4000u && ok && runs; n += 1u)
        {
            uint64_t words[32]; // the first operand, its undefined bits, the second and its
            for (uint32_t k = 0u; k < 32u; k += 1u)
            {
                seed ^= seed << 13;
                seed ^= seed >> 7;
                seed ^= seed << 17;
                const uint64_t edge = edges[(seed >> 20) % (sizeof(edges) / sizeof(edges[0]))];
                words[k] = (k & 8u) == 0u ? ((seed >> 9) & 1u) != 0u ? edge : seed : ((seed >> 9) & 3u) != 0u ? 0u : UINT64_C(1) << ((seed >> 30) & 63u);
            }
            uint8_t in[6][64] = { 0 };
            uint8_t want[2][64];
            uint8_t got[2][64];
            memcpy(in, words, sizeof(words));
            const uint32_t from = shape == WF_VEC_SHAPE_SPLAT ? wf_test_vec_lane_bytes(wf_ir_vec_names[what]) : shape == WF_VEC_SHAPE_HALF ? 2u * width : (n & 1u) != 0u ? 4u : 8u;
            // palignr's results past 32 are all zeros.
            const uint32_t imm = what == WF_VEC_PALIGNR ? n % 40u : n & wf_ir_vec_last_imm(what);
            wf_test_vec_expect(what, imm, from, width, in, want);
            wf_interp_vec_bytes(wf_ir_vec_pack(what, imm), from, width, in, got);
            // An undefined bit may have either value.
            for (uint32_t k = 0u; k < 64u; k += 1u)
            {
                got[0][k] = (uint8_t)(got[0][k] & ~want[1][k]);
                want[0][k] = (uint8_t)(want[0][k] & ~want[1][k]);
            }
            if (!wf_test_vec_equal(what, width, got[0], want[0]) || memcmp(got[1], want[1], 64u) != 0)
            {
                fprintf(stderr, "FAIL [vector]: %s imm %u on %u bytes: a lane differs from the one computed by itself, in its %s\n", wf_ir_vec_names[what], imm, width,
                        memcmp(got[1], want[1], 64u) != 0 ? "undefined bits" : "value");
                ok = false;
            }
            checked += 1u;
        }
    }
    ok = test_mask_operations(&checked) && ok;
    uint32_t accesses = 0u;
    uint32_t wrong = 0u;
    ok = test_vector_memory(&accesses, &wrong) && ok;
    ok = test_vector_text() && ok;
    ok = test_vector_constants() && ok;
    // The verifier refuses an operation on lanes, a class of value or a count of them that it doesn't have.
    static const struct
    {
        const char* name;
        const char* rows;
        uint8_t err;
    } refused[] = {
        { "vec_narrow_scalar", "  %3:i16 = vec.un to.int %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_real_to_int", "  %3:i64 = vec.un to.fp %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_int_to_real", "  %3:f32 = vec.un to.int %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_from_real", "  %3:f64 = vec.un to.fp %1 imm 0\n  %4:v128 = vec.un from.int %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_from_vector", "  %3:v128 = vec.un from.int %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_scalar_shuffle", "  %3:v128 = vec.un pshufd %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_too_many_lanes", "  %3:v256 = vec.un pshufd %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_wide_lanes", "  %3:v256 = vec.bin paddb %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_other_operand", "  %3:i128 = bitcast %2\n  %4:v128 = vec.bin paddb %1, %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_mask_type", "  %3:i32 = vec.bin pcmpeqd %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_two_of_one", "  %3:v128 = vec.bin pshufd %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_one_of_two", "  %3:v128 = vec.un paddb %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_predicate", "  %3:v128 = vec.bin cmpps %1, %2 imm 8\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_stray_immediate", "  %3:v128 = vec.bin paddb %1, %2 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_wide_bitcast", "  %3:v256 = fconst 0x1 0x2\n  %4:v512 = bitcast %3\n", WF_VERIFY_ERR_FEATURES },
        { "vec_wide_compare", "  %3:v256 = fconst 0x1 0x2\n  %4:v256 = vec.bin pcmpeqd %3, %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_wide_shuffle", "  %3:v256 = fconst 0x1 0x2\n  %4:v256 = vec.un pshufd %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_wide_to_int", "  %3:v256 = fconst 0x1 0x2\n  %4:i32 = vec.un to.int %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_wide_from_int", "  %3:v256 = vec.un from.int %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_constant_pieces", "  %3:v256 = fconst 0x1 0x2 0x3 0x4 0x5 0x6 0x7 0x8\n", WF_VERIFY_ERR_OPERAND_RANGE },
        { "vec_constant_three", "  %3:v256 = fconst 0x1 0x2 0x3 0x4 0x5 0x6\n", WF_VERIFY_ERR_OPERAND_RANGE },
        { "vec_shift_two", "  %3:v128 = vec.bin psllwi %1, %2 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_shift_type", "  %3:v256 = vec.un psllwi %1 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_narrow", "  %3:v256 = vec.un splat.b %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_bit", "  %3:i1 = icmp eq %0, %0\n  %4:v256 = vec.un splat.b %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_real", "  %3:f64 = vec.un to.fp %1 imm 0\n  %4:v256 = vec.un splat.q %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_int", "  %3:v256 = vec.un splat.sd %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_double", "  %3:f64 = vec.un to.fp %1 imm 0\n  %4:v256 = vec.un splat.ss %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_vector", "  %3:v256 = vec.un splat.q %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_splat_scalar", "  %3:i64 = vec.un splat.q %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_half_of_16", "  %3:v128 = vec.un half %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_half_whole", "  %3:v256 = fconst 0x1 0x2\n  %4:v256 = vec.un half %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_third_half", "  %3:v256 = fconst 0x1 0x2\n  %4:v128 = vec.un half %3 imm 2\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_v3_pmullq", "  %3:v256 = fconst 0x1 0x2\n  %4:v256 = vec.bin pmullq %3, %3 imm 0\n", WF_VERIFY_ERR_FEATURES },
        { "vec_v3_pmullq_16", "  %3:v128 = vec.bin pmullq %1, %2 imm 0\n", WF_VERIFY_ERR_FEATURES },
        { "vec_v3_psraqi", "  %3:v256 = fconst 0x1 0x2\n  %4:v256 = vec.un psraqi %3 imm 1\n", WF_VERIFY_ERR_FEATURES },
        { "vec_v3_psraqi_16", "  %3:v128 = vec.un psraqi %1 imm 1\n", WF_VERIFY_ERR_FEATURES },
        { "vec_long_mask", "  %3:i64 = vec.un pmovmskb %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_mask_of_int", "  %3:i32 = vec.un pmovmskb %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_vector_mask", "  %3:v128 = vec.un pmovmskb %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_round_function", "  %3:v128 = vec.bin sha1rnds4 %1, %2 imm 4\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vec_table_immediate", "  %3:v128 = vec.bin pshufb %1, %2 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86_wide_predicate", "  %3:ptr = alloca size 16 align 16\n  x86.sys vpcmpub %3 imm 8\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86_wide_address", "  x86.sys vpermi2b %0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "x86_wide_result", "  %3:ptr = alloca size 16 align 16\n  %4:i64 = x86.un vpcmpub %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
    };
    for (uint32_t i = 0u; i < sizeof(refused) / sizeof(refused[0]); i += 1u)
    {
        char ir[512];
        snprintf(ir, sizeof(ir), "fn @f(i64) -> void [auto, x86-64-v3] {\nbb0:\n  %%0:i64 = param 0\n  %%1:v128 = vec.un from.int %%0 imm 0\n  %%2:v128 = vec.un pshufd %%1 imm 0\n%s  ret\n}\n", refused[i].rows);
        ok = wf_test_expect_verify_err(refused[i].name, ir, refused[i].err) && ok;
    }
    // With FENV_ACCESS the same rows must have come from B1. Test the result types that don't say FP too.
    static const char* const fp[] = {
        "f32 = fadd%s %%0, %%0",
        "f32 = x86.un%s sqrt %%0",
        "i64 = x86.un%s cvtss2si %%0",
        "v512 = vec.bin%s addps %%1, %%1 imm 0",
        "v512 = vec.ter%s madd.f32 %%1, %%1, %%1 imm 0",
        "v512 = vec.un%s cvt.f32.i32 %%1 imm 0",
        "k16 = vec.cmp%s cmp.f32 %%1, %%1, %%2 imm 1",
    };
    for (uint32_t i = 0u; i < sizeof(fp) / sizeof(fp[0]); i += 1u)
    {
        for (uint32_t mark = 0u; mark < 2u; mark += 1u)
        {
            char row[128];
            char ir[512];
            snprintf(row, sizeof(row), fp[i], mark ? ".fenv" : "");
            snprintf(ir, sizeof(ir), "fn @f(f32) -> void [auto, fenv, x86-64-v4] {\nbb0:\n  %%0:f32 = param 0\n  %%1:v512 = fconst 0x0 0x0\n  %%2:k16 = iconst 0xffff\n  %%3:%s\n  ret\n}\n", row);
            ok = (mark ? wf_test_parse_verify_and_run(ir, NULL, NULL, 0u, NULL, true) : wf_test_expect_verify_err("fenv", ir, WF_VERIFY_ERR_FLAGS)) && ok;
        }
    }
    // The same for masks. %3 has 16 lanes of 32 bits.
    static const struct
    {
        const char* name;
        const char* rows;
        uint8_t err;
    } masks[] = {
        { "vec_mask_register", "  %7:k16 = vec.bin pcmpeqb %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_add", "  %7:k16 = add %5, %5\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_and", "  %7:k16 = and %5, %5\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_not", "  %7:k16 = not %5\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_shift", "  %7:k64 = shl %6, %6\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_division", "  %7:k8 = udiv %4, %4\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_to_bits", "  %7:i64 = bitcast %6\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_from_bits", "  %7:k64 = bitcast %0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_to_other_size", "  %7:k16 = bitcast %6\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_compare", "  %7:i1 = icmp eq %5, %5\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_scalar_trunc", "  %7:k8 = trunc %5\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_broadcast", "  %7:v128 = vbroadcast %4\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_lane", "  %7:k8 = vextract %1 lane 0 elem 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_into_lane", "  %7:v128 = vinsert %1, %4 lane 0 elem 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_atomic", "  %7:ptr = alloca size 8 align 8\n  %8:k64 = atomic.load.acquire %7 align 8 alias 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_argument", "  call @g(%5)\n", WF_VERIFY_ERR_CALL_SIGNATURE },
        { "mask_call_result", "  %7:k16 = call @g()\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_result_size", "  %7:k8 = vec.cmp cmp.i32 %3, %3, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_active_size", "  %7:k16 = vec.cmp cmp.i32 %3, %3, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_four_lanes", "  %7:k16 = vec.cmp cmp.i32 %1, %1, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_vector_result", "  %7:v512 = vec.cmp cmp.i32 %3, %3, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_two_sizes", "  %7:k16 = vec.cmp cmp.i32 %3, %1, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_of_masks", "  %7:k64 = vec.cmp cmp.i8 %6, %6, %6 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_active_vector", "  %7:k16 = vec.cmp cmp.i32 %3, %3, %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_of_two", "  %7:k16 = vec.bin cmp.i32 %3, %3 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_order", "  %7:k16 = vec.cmp cmp.i32 %3, %3, %5 imm 8\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_real_order", "  %7:k16 = vec.cmp cmp.f32 %3, %3, %5 imm 32\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "cmp_old", "  %7:k16 = vec.cmp pcmpeqd %3, %3, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_as_comparison", "  %7:k16 = vec.cmp blend.d %3, %3, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_mask_size", "  %7:v512 = vec.ter blend.d %3, %3, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_two_sizes", "  %7:v512 = vec.ter blend.d %3, %1, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_by_int", "  %7:v512 = vec.ter blend.q %3, %3, %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_of_masks", "  %7:k16 = vec.ter blend.d %5, %5, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "blend_immediate", "  %7:v512 = vec.ter blend.d %3, %3, %5 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "lanes_mask_size", "  %7:v512 = vec.un mask.lanes.d %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "lanes_of_int", "  %7:v512 = vec.un mask.lanes.b %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "and_two_sizes", "  %7:k16 = vec.bin mask.and %5, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "and_result_size", "  %7:k8 = vec.bin mask.and %5, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "and_of_vectors", "  %7:v128 = vec.bin mask.and %1, %2 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "and_of_ints", "  %7:i64 = vec.bin mask.and %0, %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "vectors_and_of_masks", "  %7:k16 = vec.bin pand %5, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "not_immediate", "  %7:k16 = vec.un mask.not %5 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "not_result_size", "  %7:k32 = vec.un mask.not %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "shift_result_size", "  %7:k32 = vec.un mask.shl %5 imm 1\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "join_same_size", "  %7:k16 = vec.bin mask.join %5, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "join_to_four", "  %7:k32 = vec.bin mask.join %4, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "size_same", "  %7:k16 = vec.un mask.size %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "size_to_int", "  %7:i32 = vec.un mask.size %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "from_int_size", "  %7:k16 = vec.un mask.from.int %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "from_int_mask", "  %7:k16 = vec.un mask.from.int %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "from_one_bit", "  %7:i1 = icmp eq %0, %0\n  %8:k8 = vec.un mask.from.int %7 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "to_int_size", "  %7:i32 = vec.un mask.to.int %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "to_one_bit", "  %7:i1 = vec.un mask.to.int %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "to_int_of_vector", "  %7:i64 = vec.un mask.to.int %1 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "any_result", "  %7:i32 = vec.bin mask.any %5, %5 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "any_of_ints", "  %7:i1 = vec.bin mask.any %0, %0 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "all_two_sizes", "  %7:i1 = vec.bin mask.all %5, %4 imm 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_address", "  %7:i64 = load %5 align 8 alias 0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
        { "mask_condition", "  %7:i64 = select %4, %0, %0\n", WF_VERIFY_ERR_TYPE_MISMATCH },
    };
    for (uint32_t i = 0u; i < sizeof(masks) / sizeof(masks[0]); i += 1u)
    {
        char ir[1024];
        snprintf(ir, sizeof(ir), "extern fn @g(...) -> void\nfn @f(i64) -> void [auto, x86-64-v4] {\nbb0:\n  %%0:i64 = param 0\n  %%1:v128 = vec.un from.int %%0 imm 0\n  %%2:v128 = vec.un pshufd %%1 imm 0\n"
                                 "  %%3:v512 = vec.un splat.q %%0 imm 0\n  %%4:k8 = iconst 3\n  %%5:k16 = iconst 3\n  %%6:k64 = iconst 3\n%s  ret\n}\n", masks[i].rows);
        ok = wf_test_expect_verify_err(masks[i].name, ir, masks[i].err) && ok;
    }
    // No row reads the parameter or returns the result, since that alone is refused as well.
    ok = wf_test_expect_verify_err("mask_parameter", "fn @f(i64, k16) -> void [auto, x86-64-v4] {\nbb0:\n  ret\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("mask_result", "fn @f() -> k16 [auto, x86-64-v4] {\nbb0:\n  unreachable\n}\n", WF_VERIFY_ERR_TYPE_MISMATCH) && ok;
    ok = wf_test_expect_verify_err("mask_without_registers", "fn @f() -> void [auto, x86-64-v3] {\nbb0:\n  %0:k16 = iconst 1\n  ret\n}\n", WF_VERIFY_ERR_FEATURES) && ok;
    uint32_t accepted = 0u;
    ok = test_vector_targets(&accepted) && ok;
    ok = test_wide_instructions(sha) && ok;
    if (ok)
    {
        printf("  [vector_operations] PASS (%u operations: %u results and %u accesses equal the lanes' own, their text and dump come back, %u malformed ones refused, %u forms on 9 targets)\n",
               (uint32_t)WF_VEC_COUNT, checked, accesses, (uint32_t)(sizeof(refused) / sizeof(refused[0]) + sizeof(masks) / sizeof(masks[0]) + 3u) + wrong, accepted);
    }
    return ok;
}

// Verifies WfOptIrArena dirty_top tracking, bottom/top overlap zeroing on reuse, and generation wrap (#6142).
static bool test_arena_dirty_top_and_reuse(void)
{
    printf("  [20/20] WfOptIrArena dirty_top & reuse zeroing (#6142)...\n");
    bool ok = false;
    WfOptIrArena a;
    if (wf_opt_ir_arena_init_ex(&a, UINT64_C(256) << 10, false))
    {
        const size_t orig_cap = a.cap;
        ok = a.dirty_top == orig_cap && a.generation == 1u;
        uint8_t* const lo = (uint8_t*)wf_opt_ir_arena_alloc(&a, 4096u, 64u);
        WfOptIrArena top_sub = { 0 };
        const size_t top_sz = UINT64_C(64) << 10;
        ok = ok && lo != NULL && wf_opt_ir_arena_init_sub_top(&top_sub, &a, top_sz, 64u);
        if (ok)
        {
            memset(lo, 0x5Au, 4096u);
            uint8_t* const hi = (uint8_t*)wf_opt_ir_arena_alloc(&top_sub, top_sz - 128u, 64u);
            ok = hi != NULL && a.dirty_top <= orig_cap - top_sz;
            if (ok)
            {
                memset(hi, 0xA5u, top_sz - 128u);
                // Reset with wrap check (UINT32_MAX -> 2u, never 0u or 1u) and restore orig_cap as mod reuse does.
                a.generation = UINT32_MAX;
                a.cap = orig_cap;
                wf_opt_ir_arena_reset(&a);
                ok = a.used == 0u && a.generation == 2u && a.dirty_top <= orig_cap - top_sz;
                // zalloc across both previous high_water and dirty_top must return all zeroes.
                const size_t span = orig_cap - 4096u;
                uint8_t* const z = (uint8_t*)wf_opt_ir_arena_zalloc(&a, span, 64u);
                ok = ok && z != NULL;
                for (size_t i = 0u; ok && i < span; i += 61u)
                {
                    ok = z[i] == 0u;
                }
                if (ok)
                {
                    memset(z, 0x3Cu, span);
                    a.cap = orig_cap;
                    wf_opt_ir_arena_reset(&a);
                    WfOptIrArena top_sub2 = { 0 };
                    ok = wf_opt_ir_arena_init_sub_top(&top_sub2, &a, top_sz, 64u);
                    uint8_t* const hz = ok ? (uint8_t*)wf_opt_ir_arena_zalloc(&top_sub2, top_sz - 128u, 64u) : NULL;
                    ok = ok && hz != NULL;
                    for (size_t i = 0u; ok && i < top_sz - 128u; i += 53u)
                    {
                        ok = hz[i] == 0u;
                    }
                }
            }
        }
        wf_opt_ir_arena_destroy(&a);
        ok = ok && a.base == NULL && !a.owned;
    }
    if (!ok)
    {
        fprintf(stderr, "  FAIL: test_arena_dirty_top_and_reuse\n");
    }
    return ok;
}

// What B1 writes for a loop that has work for each pass in front of B2: a value and a load that are the same in each turn, a load that is there twice, and a branch that becomes a
// conditional move. The second call has no turn and no pointer to what the first load reads.
static const char wf_test_passes_ir[] =
    "fn @work(ptr, ptr, i64, i64) -> i64 [leaf, loop_count=1] {\n"
    "homes [i64, i64]\n"
    "bb0:\n"
    "  %0:ptr = param 0\n"
    "  %1:ptr = param 1\n"
    "  %2:i64 = param 2\n"
    "  %3:i64 = param 3\n"
    "  %4:i64 = iconst 0x0000000000000000\n"
    "  %5:i64 = iconst 0x0000000000000000\n"
    "  %6:i32 = iconst 0x0000000000000000\n"
    "  home_write %h0 = %4\n"
    "  home_write %h1 = %5\n"
    "  br bb1#0\n"
    "bb1:\n"
    "  %8:i1 = icmp slt %h1, %2\n"
    "  cond_br %8, bb2#0, bb6#0\n"
    "bb2:\n"
    "  %10:i64 = iconst 0x0000000000000007\n"
    "  %11:i64 = mul %3, %10\n"
    "  %12:i32 = load %1 align 4 alias 0\n"
    "  %13:i64 = sext %12\n"
    "  %14:i64 = add %11, %13\n"
    "  %15:i64 = add %h0, %14\n"
    "  %16:i64 = iconst 0x0000000000000004\n"
    "  %17:i64 = iconst 0x0000000000000002\n"
    "  %18:i64 = shl %h1, %17\n"
    "  %19:ptr = ptradd %0, %18\n"
    "  %20:i32 = load %19 align 4 alias 0\n"
    "  %21:i32 = iconst 0x0000000000000003\n"
    "  %22:i1 = icmp sgt %20, %21\n"
    "  home_write %h0 = %15\n"
    "  cond_br %22, bb3#0, bb4#0\n"
    "bb3:\n"
    "  %24:i64 = iconst 0x0000000000000004\n"
    "  %25:i64 = iconst 0x0000000000000002\n"
    "  %26:i64 = shl %h1, %25\n"
    "  %27:ptr = ptradd %0, %26\n"
    "  %28:i32 = load %27 align 4 alias 0\n"
    "  %29:i64 = sext %28\n"
    "  %30:i64 = xor %h0, %29\n"
    "  home_write %h0 = %30\n"
    "  br bb4#1\n"
    "bb4:\n"
    "  br bb5#0\n"
    "bb5:\n"
    "  %33:i64 = iconst 0x0000000000000001\n"
    "  %34:i64 = add %h1, %33\n"
    "  home_write %h1 = %34\n"
    "  br bb1#1\n"
    "bb6:\n"
    "  ret %h0\n"
    "}\n"
    "fn @go() -> i64 [acyclic, loop_count=0] {\n"
    "bb0:\n"
    "  %0:ptr = alloca size 16 align 4\n"
    "  %1:i64 = iconst 4\n"
    "  %2:i64 = iconst 8\n"
    "  %3:i64 = iconst 12\n"
    "  %4:ptr = ptradd %0, %1\n"
    "  %5:ptr = ptradd %0, %2\n"
    "  %6:ptr = ptradd %0, %3\n"
    "  %7:i32 = iconst 1\n"
    "  %8:i32 = iconst 5\n"
    "  %9:i32 = iconst 2\n"
    "  %10:i32 = iconst 9\n"
    "  store %0, %7 align 4 alias 0\n"
    "  store %4, %8 align 4 alias 0\n"
    "  store %5, %9 align 4 alias 0\n"
    "  store %6, %10 align 4 alias 0\n"
    "  %15:ptr = alloca size 4 align 4\n"
    "  %16:i32 = iconst 3\n"
    "  store %15, %16 align 4 alias 0\n"
    "  %18:i64 = iconst 4\n"
    "  %19:i64 = iconst 11\n"
    "  %20:i64 = call @work(%0, %15, %18, %19)\n"
    "  %21:i64 = iconst 0\n"
    "  %22:ptr = inttoptr %21\n"
    "  %23:i64 = iconst 0\n"
    "  %24:i64 = iconst 5\n"
    "  %25:i64 = call @work(%0, %22, %23, %24)\n"
    "  %26:i64 = add %20, %25\n"
    "  ret %26\n"
    "}\n";

// The bytes of FN's rows, blocks, edges and side tables, one behind the other, in TO, which has ROOM for them. Returns how many there are.
static size_t wf_test_passes_bytes(const WfOptFunc* fn, uint8_t* to, size_t room)
{
    const void* const from[] = { fn->insts, fn->aux, fn->blocks, fn->preds, fn->succs, fn->phi_args, fn->call_args, fn->home_writes, fn->home_tys };
    const size_t sizes[] = { fn->inst_count * sizeof(*fn->insts),         fn->inst_count * sizeof(*fn->aux),
                             fn->block_count * sizeof(*fn->blocks),       fn->pred_count * sizeof(*fn->preds),
                             fn->succ_count * sizeof(*fn->succs),         fn->phi_arg_count * sizeof(*fn->phi_args),
                             fn->call_arg_count * sizeof(*fn->call_args), fn->home_write_count * sizeof(*fn->home_writes),
                             fn->home_count * sizeof(*fn->home_tys) };
    size_t at = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i += 1)
    {
        if (sizes[i] != 0 && at + sizes[i] <= room)
        {
            memcpy(to + at, from[i], sizes[i]);
        }
        at += sizes[i];
    }
    return at;
}

// The passes in front of B2 with an arena that ends after ROOM bytes more: what they leave is valid and computes the same, and the rows that they began with, which the inliner
// may still need, are as they were. DONE gets how many of the passes changed something.
static bool wf_test_passes_with(size_t room, uint32_t* done)
{
    static uint8_t before[1 << 14];
    static uint8_t after[1 << 14];
    WfOptModule mod;
    WfOptIrArena scratch;
    char why[256] = "";
    *done = 0;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    if (ok)
    {
        ok = wf_opt_parse_ir(wf_test_passes_ir, strlen(wf_test_passes_ir), &mod, why, sizeof(why)) && wf_opt_verify_module(&scratch, &mod).ok;
        if (ok)
        {
            const WfOptFunc first = mod.funcs[0];
            const size_t size = wf_test_passes_bytes(&first, before, sizeof(before));
            const size_t cap = mod.arena.cap;
            WfOptFunc* saved = NULL;
            bool shared = true;
            WfValues rows;
            mod.arena.cap = mod.arena.used + room < cap ? mod.arena.used + room : cap;
            const uint32_t asks = wf_values_begin(&mod.arena, &rows, &mod.funcs[0]);
            for (uint32_t pass = 0; pass < 3 && rows.calls != NULL; pass += 1)
            {
                const bool changed = pass == 0   ? wf_values_run(&mod.arena, &rows, asks, &saved, &shared)
                                     : pass == 1 ? wf_choose_run(&mod.arena, &rows, &saved, &shared)
                                                 : wf_hoist_run(&mod.arena, &rows, &saved, &shared, &mod);
                *done += changed ? 1 : 0;
            }
            mod.arena.cap = cap;
            WfOptInterpResult r;
            memset(&r, 0, sizeof(r));
            const WfOptVerifyResult v = wf_opt_verify_module(&scratch, &mod);
            (void)wf_opt_interp_run(&mod, "go", NULL, 0, UINT64_C(100000), &r);
            // ((((0 + 80) + 80) ^ 5) + 80 + 80) ^ 9
            ok = v.ok && r.ok && r.ret_u64 == 332;
            if (!ok)
            {
                fprintf(stderr, "  with %zu bytes: verified %d (%s), ran %d, result %llu\n", room, v.ok ? 1 : 0, v.msg, r.ok ? 1 : 0, (unsigned long long)r.ret_u64);
            }
            wf_opt_interp_result_destroy(&r);
            const WfOptFunc* const old = saved != NULL ? saved : &mod.funcs[0];
            const bool kept = wf_test_passes_bytes(old, after, sizeof(after)) == size && size <= sizeof(before) && memcmp(before, after, size) == 0 && (saved != NULL || *done == 0);
            if (!kept)
            {
                fprintf(stderr, "  with %zu bytes: the rows before the passes have changed\n", room);
            }
            ok = ok && kept;
        }
        else
        {
            fprintf(stderr, "  parse failed: %s\n", why);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

static bool test_passes_without_room(void)
{
    uint32_t most = 0;
    uint32_t seen = 0; // a bit for each number of passes that changed something
    bool ok = wf_test_passes_with((size_t)1 << 20, &most) && most == 3;
    size_t room = 0;
    // To where all three have what they need, and one step at a time of what the arena gives out.
    for (uint32_t done = 0; ok && done < 3 && room < (size_t)1 << 18; room += 64)
    {
        ok = wf_test_passes_with(room, &done);
        seen |= (uint32_t)1 << done;
    }
    ok = ok && (seen & 1) != 0 && (seen & 8) != 0;
    if (ok)
    {
        printf("  [passes] values, choices and loops in an arena that ends after each 64 bytes up to %zu: the function is valid, computes the same, and its first rows are kept (#7223) PASS\n", room);
    }
    else
    {
        fprintf(stderr, "  FAIL: test_passes_without_room (%u passes change something with room, seen %x)\n", most, seen);
    }
    return ok;
}

typedef struct WfTestHoistCase WfTestHoistCase;
struct WfTestHoistCase
{
    const char* name;
    const char* ir;
    uint64_t want;
    uint32_t want_guards;
    bool check_untouched_ends;
    bool check_phi_args;
};

// Runs wf_hoist_run on CASE's @work function in three storage modes (0: unshared at mod->insts_buf tail, 1: unshared non-tail, 2: shared),
// plus optional arena cap ROOM, checking verifier, pre/post interpreter identity, in-place pointer/arena invariants, and untouched original bytes.
static bool wf_test_hoist_case(const WfTestHoistCase* tc, uint32_t mode, size_t room, bool* did_change)
{
    static uint8_t before[1 << 14];
    static uint8_t after[1 << 14];
    WfOptModule mod;
    WfOptIrArena scratch;
    char why[256] = "";
    *did_change = false;
    bool ok = wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    if (ok)
    {
        const bool parsed = wf_opt_parse_ir(tc->ir, strlen(tc->ir), &mod, why, sizeof(why));
        const WfOptVerifyResult v0 = parsed ? wf_opt_verify_module(&scratch, &mod) : (WfOptVerifyResult){ 0 };
        ok = parsed && v0.ok;
        if (ok)
        {
            WfOptInterpResult pre;
            memset(&pre, 0, sizeof(pre));
            ok = wf_opt_interp_run(&mod, "go", NULL, 0, UINT64_C(200000), &pre) && pre.ok && pre.ret_u64 == tc->want;
            wf_opt_interp_result_destroy(&pre);
            WfOptFunc* const work = &mod.funcs[0];
            if (ok && mode == 0 && mod.insts_buf != NULL && mod.aux_buf != NULL && work->inst_count + 64 <= mod.insts_cap)
            {
                memcpy(mod.insts_buf, work->insts, (size_t)work->inst_count * sizeof(*work->insts));
                memcpy(mod.aux_buf, work->aux, (size_t)work->inst_count * sizeof(*work->aux));
                work->insts = mod.insts_buf;
                work->aux = mod.aux_buf;
                work->inst_cap = work->inst_count;
                mod.insts_used = work->inst_count;
            }
            const WfOptFunc orig = *work;
            const WfOptInst* const orig_insts = work->insts;
            const uint32_t orig_nb = work->block_count;
            const uint32_t orig_ni = work->inst_count;
            const uint32_t orig_first_off = work->blocks[0].inst_off;
            const uint32_t orig_first_cnt = work->blocks[0].inst_count;
            const uint32_t orig_last_off = work->blocks[orig_nb - 1].inst_off;
            const uint32_t orig_last_cnt = work->blocks[orig_nb - 1].inst_count;
            const size_t orig_bytes = wf_test_passes_bytes(&orig, before, sizeof(before));
            const size_t cap = mod.arena.cap;
            const size_t mark = mod.arena.used;
            if (room != SIZE_MAX)
            {
                mod.arena.cap = mark + room < cap ? mark + room : cap;
            }
            WfOptFunc* saved = NULL;
            bool shared = mode == 2;
            WfValues rows;
            const uint32_t asks = wf_values_begin(&mod.arena, &rows, work);
            (void)asks;
            const size_t mark_hoist = mod.arena.used;
            const bool changed = rows.calls != NULL && wf_hoist_run(&mod.arena, &rows, &saved, &shared, &mod);
            const size_t used_after = mod.arena.used;
            mod.arena.cap = cap;
            *did_change = changed;
            const WfOptVerifyResult v = wf_opt_verify_module(&scratch, &mod);
            WfOptInterpResult post;
            memset(&post, 0, sizeof(post));
            (void)wf_opt_interp_run(&mod, "go", NULL, 0, UINT64_C(200000), &post);
            ok = ok && v.ok && post.ok && post.ret_u64 == tc->want;
            if (ok && room == SIZE_MAX)
            {
                ok = changed && work->block_count == orig_nb + tc->want_guards;
                if (mode == 0)
                {
                    ok = ok && work->insts == orig_insts && saved == NULL && !shared;
                    ok = ok && mod.insts_used == work->inst_count;
                    if (tc->want_guards == 0)
                    {
                        ok = ok && work->inst_count == orig_ni && used_after == mark_hoist;
                    }
                }
                else if (mode == 1)
                {
                    ok = ok && saved == NULL && !shared;
                    ok = ok && (tc->want_guards != 0 || (work->insts == orig_insts && used_after == mark_hoist));
                }
                else
                {
                    ok = ok && saved != NULL && !shared;
                }
                if (tc->check_untouched_ends && tc->want_guards == 0)
                {
                    ok = ok && work->blocks[0].inst_off == orig_first_off && work->blocks[0].inst_count == orig_first_cnt &&
                         work->blocks[orig_nb - 1].inst_off == orig_last_off && work->blocks[orig_nb - 1].inst_count == orig_last_cnt;
                }
                if (tc->check_phi_args)
                {
                    ok = ok && work->phi_arg_count >= 3;
                }
            }
            if (ok && (mode == 2 || !changed))
            {
                const WfOptFunc* const check = saved != NULL ? saved : work;
                ok = wf_test_passes_bytes(check, after, sizeof(after)) == orig_bytes && orig_bytes <= sizeof(before) && memcmp(before, after, orig_bytes) == 0;
            }
            if (!ok)
            {
                fprintf(stderr, "  FAIL [hoist_ranges/%s mode=%u room=%zu]: changed=%d v=%d(%s) post=%d got=%llu want=%llu nb=%u->%u ni=%u->%u\n", tc->name, mode, room,
                        changed ? 1 : 0, v.ok ? 1 : 0, v.msg, post.ok ? 1 : 0, (unsigned long long)post.ret_u64, (unsigned long long)tc->want, orig_nb, work->block_count, orig_ni,
                        work->inst_count);
            }
            wf_opt_interp_result_destroy(&post);
        }
        else
        {
            fprintf(stderr, "  FAIL [hoist_ranges/%s]: parse=%d(%s) verify=%d(%s)\n", tc->name, parsed ? 1 : 0, why, v0.ok ? 1 : 0, v0.msg);
        }
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod);
    }
    return ok;
}

// Affected-range loop hoisting (#7230): ordering, CFG edges, home writes, phi/call args, scatter pairs and arena safety across multiple and nested loops.
static bool test_hoist_ranges(void)
{
    static const char ir_disjoint[] =
        "fn @work(i64, i64, i64) -> i64 [loop_count=2] {\n"
        "homes [i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = iconst 3\n"
        "  %4:i64 = call @mix(%2, %3)\n"
        "  %5:i64 = iconst 0\n"
        "  home_write %h0 = %4\n"
        "  home_write %h1 = %5\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  br bb2#0\n"
        "bb2:\n"
        "  %8:i1 = icmp slt %h1, %0\n"
        "  cond_br %8, bb3#0, bb4#0\n"
        "bb3:\n"
        "  %10:i64 = iconst 7\n"
        "  %11:i64 = mul %2, %10\n"
        "  %12:i64 = add %h0, %11\n"
        "  %13:i64 = iconst 1\n"
        "  %14:i64 = add %h1, %13\n"
        "  home_write %h0 = %12\n"
        "  home_write %h1 = %14\n"
        "  br bb2#1\n"
        "bb4:\n"
        "  %16:i64 = call @mix(%h0, %4)\n"
        "  %17:i64 = iconst 0\n"
        "  home_write %h0 = %16\n"
        "  home_write %h1 = %17\n"
        "  br bb5#0\n"
        "bb5:\n"
        "  br bb6#0\n"
        "bb6:\n"
        "  %20:i1 = icmp slt %h1, %1\n"
        "  cond_br %20, bb7#0, bb8#0\n"
        "bb7:\n"
        "  %22:i64 = iconst 11\n"
        "  %23:i64 = mul %16, %22\n"
        "  %24:i64 = add %h0, %23\n"
        "  %25:i64 = iconst 1\n"
        "  %26:i64 = add %h1, %25\n"
        "  home_write %h0 = %24\n"
        "  home_write %h1 = %26\n"
        "  br bb6#1\n"
        "bb8:\n"
        "  %28:i64 = call @mix(%h0, %16)\n"
        "  %29:i64 = add %28, %4\n"
        "  ret %29\n"
        "}\n"
        "fn @mix(i64, i64) -> i64 [leaf, acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = xor %0, %1\n"
        "  %3:i64 = iconst 5\n"
        "  %4:i64 = add %2, %3\n"
        "  ret %4\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 4\n"
        "  %1:i64 = iconst 3\n"
        "  %2:i64 = iconst 9\n"
        "  %3:i64 = call @work(%0, %1, %2)\n"
        "  %4:i64 = iconst 0\n"
        "  %5:i64 = iconst 0\n"
        "  %6:i64 = iconst 13\n"
        "  %7:i64 = call @work(%4, %5, %6)\n"
        "  %8:i64 = add %3, %7\n"
        "  ret %8\n"
        "}\n";
    // Three-level nested unguarded loops: L0 hoists from L2 to bb0, L1 hoists a row using L0's value and L1.from's home_write, L2 hoists a row using L1's value.
    static const char ir_nested_unguarded[] =
        "fn @work(i64, i64, i64, i64) -> i64 [leaf, loop_count=1] {\n"
        "homes [i64, i64, i64, i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = param 3\n"
        "  %4:i64 = iconst 0\n"
        "  home_write %h0 = %4\n"
        "  home_write %h1 = %4\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %6:i1 = icmp slt %h1, %0\n"
        "  cond_br %6, bb2#0, bb9#0\n"
        "bb2:\n"
        "  %8:i64 = iconst 5\n"
        "  %9:i64 = add %h1, %8\n"
        "  %10:i64 = iconst 0\n"
        "  home_write %h2 = %10\n"
        "  home_write %h4 = %9\n"
        "  br bb3#0\n"
        "bb3:\n"
        "  %12:i1 = icmp slt %h2, %1\n"
        "  cond_br %12, bb4#0, bb8#0\n"
        "bb4:\n"
        "  %14:i64 = iconst 0\n"
        "  home_write %h3 = %14\n"
        "  br bb5#0\n"
        "bb5:\n"
        "  %16:i1 = icmp slt %h3, %2\n"
        "  cond_br %16, bb6#0, bb7#0\n"
        "bb6:\n"
        "  %18:i64 = iconst 7\n"
        "  %19:i64 = mul %3, %18\n"
        "  %20:i64 = add %19, %h4\n"
        "  %21:i64 = xor %20, %h2\n"
        "  %22:i64 = add %21, %h3\n"
        "  %23:i64 = add %h0, %22\n"
        "  %24:i64 = iconst 1\n"
        "  %25:i64 = add %h3, %24\n"
        "  home_write %h0 = %23\n"
        "  home_write %h3 = %25\n"
        "  br bb5#1\n"
        "bb7:\n"
        "  %27:i64 = iconst 1\n"
        "  %28:i64 = add %h2, %27\n"
        "  home_write %h2 = %28\n"
        "  br bb3#1\n"
        "bb8:\n"
        "  %30:i64 = iconst 1\n"
        "  %31:i64 = add %h1, %30\n"
        "  home_write %h1 = %31\n"
        "  br bb1#1\n"
        "bb9:\n"
        "  ret %h0\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 3\n"
        "  %1:i64 = iconst 4\n"
        "  %2:i64 = iconst 5\n"
        "  %3:i64 = iconst 11\n"
        "  %4:i64 = call @work(%0, %1, %2, %3)\n"
        "  ret %4\n"
        "}\n";
    // Nested guarded outer + guarded inner: L0 hoists a faulting load from bb2 (which is also L1.from, so bb2 has pad!=0 && loop_tag!=0)
    // and hoists k*3 out of L1.head; L1 hoists two faulting loads (delta < 0 pad). Called with null pointers when n0==0 and when n1==0.
    static const char ir_nested_guarded[] =
        "fn @work(ptr, ptr, i64, i64, i64) -> i64 [leaf, loop_count=1] {\n"
        "homes [i64, i64, i64]\n"
        "bb0:\n"
        "  %0:ptr = param 0\n"
        "  %1:ptr = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = param 3\n"
        "  %4:i64 = param 4\n"
        "  %5:i64 = iconst 0\n"
        "  home_write %h0 = %5\n"
        "  home_write %h1 = %5\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %7:i1 = icmp slt %h1, %2\n"
        "  cond_br %7, bb2#0, bb6#0\n"
        "bb2:\n"
        "  %9:i32 = load %0 align 4 alias 0\n"
        "  %10:i64 = sext %9\n"
        "  %11:i64 = add %h0, %10\n"
        "  %12:i64 = iconst 0\n"
        "  home_write %h0 = %11\n"
        "  home_write %h2 = %12\n"
        "  br bb3#0\n"
        "bb3:\n"
        "  %14:i64 = iconst 3\n"
        "  %15:i64 = mul %4, %14\n"
        "  %16:i64 = add %h2, %15\n"
        "  %17:i64 = add %3, %15\n"
        "  %18:i1 = icmp slt %16, %17\n"
        "  cond_br %18, bb4#0, bb5#0\n"
        "bb4:\n"
        "  %20:i32 = load %1 align 4 alias 0\n"
        "  %21:i64 = sext %20\n"
        "  %22:i64 = iconst 4\n"
        "  %23:ptr = ptradd %1, %22\n"
        "  %24:i32 = load %23 align 4 alias 0\n"
        "  %25:i64 = sext %24\n"
        "  %26:i64 = add %21, %25\n"
        "  %27:i64 = add %26, %10\n"
        "  %28:i64 = add %h0, %27\n"
        "  %29:i64 = iconst 1\n"
        "  %30:i64 = add %h2, %29\n"
        "  home_write %h0 = %28\n"
        "  home_write %h2 = %30\n"
        "  br bb3#1\n"
        "bb5:\n"
        "  %32:i64 = iconst 1\n"
        "  %33:i64 = add %h1, %32\n"
        "  home_write %h1 = %33\n"
        "  br bb1#1\n"
        "bb6:\n"
        "  ret %h0\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:ptr = alloca size 4 align 4\n"
        "  %1:i32 = iconst 17\n"
        "  store %0, %1 align 4 alias 0\n"
        "  %3:ptr = alloca size 8 align 4\n"
        "  %4:i64 = iconst 4\n"
        "  %5:ptr = ptradd %3, %4\n"
        "  %6:i32 = iconst 23\n"
        "  %7:i32 = iconst 31\n"
        "  store %3, %6 align 4 alias 0\n"
        "  store %5, %7 align 4 alias 0\n"
        "  %10:i64 = iconst 0\n"
        "  %11:ptr = inttoptr %10\n"
        "  %12:i64 = iconst 3\n"
        "  %13:i64 = iconst 4\n"
        "  %14:i64 = iconst 5\n"
        "  %15:i64 = call @work(%11, %11, %10, %13, %14)\n"
        "  %16:i64 = call @work(%0, %11, %12, %10, %14)\n"
        "  %17:i64 = call @work(%0, %3, %12, %13, %14)\n"
        "  %18:i64 = add %15, %16\n"
        "  %19:i64 = add %18, %17\n"
        "  ret %19\n"
        "}\n";
    // Two disjoint guarded loops both with positive delta (5-row header test, 1 hoisted faulting load -> delta=+3 each),
    // exercising shift_in, gap memmove, tail memmove, home_delta, call_args and home_writes remapping.
    static const char ir_multi_pos_delta[] =
        "fn @work(ptr, ptr, i64, i64) -> i64 [loop_count=2] {\n"
        "homes [i64, i64]\n"
        "bb0:\n"
        "  %0:ptr = param 0\n"
        "  %1:ptr = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = param 3\n"
        "  %4:i64 = iconst 0\n"
        "  home_write %h0 = %4\n"
        "  home_write %h1 = %4\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %6:i64 = iconst 1\n"
        "  %7:i64 = add %h1, %6\n"
        "  %8:i64 = sub %7, %6\n"
        "  %9:i1 = icmp slt %8, %2\n"
        "  cond_br %9, bb2#0, bb3#0\n"
        "bb2:\n"
        "  %11:i64 = load %0 align 8 alias 0\n"
        "  %12:i64 = add %h0, %11\n"
        "  %13:i64 = iconst 1\n"
        "  %14:i64 = add %h1, %13\n"
        "  home_write %h0 = %12\n"
        "  home_write %h1 = %14\n"
        "  br bb1#1\n"
        "bb3:\n"
        "  %16:i64 = call @bump(%h0, %2)\n"
        "  %17:i64 = iconst 0\n"
        "  home_write %h0 = %16\n"
        "  home_write %h1 = %17\n"
        "  br bb4#0\n"
        "bb4:\n"
        "  %19:i64 = iconst 1\n"
        "  %20:i64 = add %h1, %19\n"
        "  %21:i64 = sub %20, %19\n"
        "  %22:i1 = icmp slt %21, %3\n"
        "  cond_br %22, bb5#0, bb6#0\n"
        "bb5:\n"
        "  %24:i64 = load %1 align 8 alias 0\n"
        "  %25:i64 = add %h0, %24\n"
        "  %26:i64 = iconst 1\n"
        "  %27:i64 = add %h1, %26\n"
        "  home_write %h0 = %25\n"
        "  home_write %h1 = %27\n"
        "  br bb4#1\n"
        "bb6:\n"
        "  %29:i64 = call @bump(%h0, %16)\n"
        "  ret %29\n"
        "}\n"
        "fn @bump(i64, i64) -> i64 [leaf, acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = add %0, %1\n"
        "  %3:i64 = iconst 1\n"
        "  %4:i64 = add %2, %3\n"
        "  ret %4\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:ptr = alloca size 8 align 8\n"
        "  %1:ptr = alloca size 8 align 8\n"
        "  %2:i64 = iconst 19\n"
        "  %3:i64 = iconst 29\n"
        "  store %0, %2 align 8 alias 0\n"
        "  store %1, %3 align 8 alias 0\n"
        "  %6:i64 = iconst 0\n"
        "  %7:ptr = inttoptr %6\n"
        "  %8:i64 = iconst 3\n"
        "  %9:i64 = iconst 4\n"
        "  %10:i64 = call @work(%7, %7, %6, %6)\n"
        "  %11:i64 = call @work(%0, %1, %8, %9)\n"
        "  %12:i64 = add %10, %11\n"
        "  ret %12\n"
        "}\n";
    // Outer loop L0 with last_bb (bb2) < L0.last (bb5) and inner loop L1 sharing bb5 (L1.last == L0.last).
    // Disjoint spans [bb0..bb2] and [bb3..bb5]: right-to-left mutates blocks[bb5] in place before emitting L0, proving loop_end[] caps L0's scan.
    static const char ir_outer_short_last[] =
        "fn @work(i64, i64, i64) -> i64 [leaf, loop_count=1] {\n"
        "homes [i64, i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = iconst 0\n"
        "  home_write %h0 = %3\n"
        "  home_write %h1 = %3\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %5:i1 = icmp slt %h1, %0\n"
        "  cond_br %5, bb2#0, bb6#0\n"
        "bb2:\n"
        "  %7:i64 = iconst 13\n"
        "  %8:i64 = mul %2, %7\n"
        "  %9:i64 = add %h0, %8\n"
        "  %10:i64 = iconst 1\n"
        "  %11:i64 = add %h1, %10\n"
        "  home_write %h0 = %9\n"
        "  home_write %h1 = %11\n"
        "  br bb3#0\n"
        "bb3:\n"
        "  %13:i64 = iconst 0\n"
        "  home_write %h2 = %13\n"
        "  br bb4#0\n"
        "bb4:\n"
        "  %15:i1 = icmp slt %h2, %1\n"
        "  cond_br %15, bb5#0, bb1#1\n"
        "bb5:\n"
        "  %17:i64 = iconst 17\n"
        "  %18:i64 = mul %h1, %17\n"
        "  %19:i64 = add %h0, %18\n"
        "  %20:i64 = iconst 1\n"
        "  %21:i64 = add %h2, %20\n"
        "  home_write %h0 = %19\n"
        "  home_write %h2 = %21\n"
        "  br bb4#1\n"
        "bb6:\n"
        "  ret %h0\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 4\n"
        "  %1:i64 = iconst 3\n"
        "  %2:i64 = iconst 5\n"
        "  %3:i64 = call @work(%0, %1, %2)\n"
        "  ret %3\n"
        "}\n";
    // Unrelated block bb2 numbered between L.from (bb1) and L.head (bb3), whose value is read by a phi after the loop.
    static const char ir_intervening[] =
        "fn @work(i64, i64, i64) -> i64 [leaf, loop_count=1] {\n"
        "homes [i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = iconst 0\n"
        "  %4:i1 = icmp ne %0, %3\n"
        "  home_write %h0 = %3\n"
        "  home_write %h1 = %3\n"
        "  cond_br %4, bb1#0, bb2#0\n"
        "bb1:\n"
        "  br bb3#0\n"
        "bb2:\n"
        "  %7:i64 = iconst 19\n"
        "  %8:i64 = mul %2, %7\n"
        "  br bb5#0\n"
        "bb3:\n"
        "  %10:i1 = icmp slt %h1, %1\n"
        "  cond_br %10, bb4#0, bb5#1\n"
        "bb4:\n"
        "  %12:i64 = iconst 7\n"
        "  %13:i64 = mul %2, %12\n"
        "  %14:i64 = add %h0, %13\n"
        "  %15:i64 = iconst 1\n"
        "  %16:i64 = add %h1, %15\n"
        "  home_write %h0 = %14\n"
        "  home_write %h1 = %16\n"
        "  br bb3#1\n"
        "bb5:\n"
        "  %18:i64 = phi %8, %h0\n"
        "  ret %18\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 1\n"
        "  %1:i64 = iconst 4\n"
        "  %2:i64 = iconst 6\n"
        "  %3:i64 = call @work(%0, %1, %2)\n"
        "  %4:i64 = iconst 0\n"
        "  %5:i64 = call @work(%4, %1, %2)\n"
        "  %6:i64 = add %3, %5\n"
        "  ret %6\n"
        "}\n";
    // Unhoistable outer loop (contains a call) whose header bb1 < first_lo holds a phi reading a value hoisted out of inner loop header bb3 to bb2.
    static const char ir_backedge_phi[] =
        "fn @work(i64, i64, i64) -> i64 [loop_count=1] {\n"
        "homes [i64, i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = iconst 0\n"
        "  home_write %h0 = %3\n"
        "  home_write %h1 = %3\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %5:i64 = phi %2, %10\n"
        "  %6:i1 = icmp slt %h1, %0\n"
        "  cond_br %6, bb2#0, bb6#0\n"
        "bb2:\n"
        "  %8:i64 = iconst 0\n"
        "  home_write %h2 = %8\n"
        "  br bb3#0\n"
        "bb3:\n"
        "  %10:i64 = add %5, %0\n"
        "  %11:i1 = icmp slt %h2, %1\n"
        "  cond_br %11, bb4#0, bb5#0\n"
        "bb4:\n"
        "  %13:i64 = add %h0, %10\n"
        "  %14:i64 = iconst 1\n"
        "  %15:i64 = add %h2, %14\n"
        "  home_write %h0 = %13\n"
        "  home_write %h2 = %15\n"
        "  br bb3#1\n"
        "bb5:\n"
        "  %17:i64 = call @step(%h0, %10)\n"
        "  %18:i64 = iconst 1\n"
        "  %19:i64 = add %h1, %18\n"
        "  home_write %h0 = %17\n"
        "  home_write %h1 = %19\n"
        "  br bb1#1\n"
        "bb6:\n"
        "  %21:i64 = add %h0, %5\n"
        "  ret %21\n"
        "}\n"
        "fn @step(i64, i64) -> i64 [leaf, acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = xor %0, %1\n"
        "  ret %2\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 3\n"
        "  %1:i64 = iconst 4\n"
        "  %2:i64 = iconst 5\n"
        "  %3:i64 = call @work(%0, %1, %2)\n"
        "  ret %3\n"
        "}\n";
    // Guarded loop with negative delta (2 hoisted faulting divisions vs 1-row header -> pad=1 NOP) whose last_bb has a vec.mask + vec.scatter pair.
    // Proves NOP padding lands right before the terminator and never splits vec.mask/vec.scatter.
    static const char ir_scatter_pad[] =
        "fn @work(i64, i64, i64, i64) -> i64 [leaf, loop_count=1, x86-64-v4] {\n"
        "homes [i64, i64]\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = param 3\n"
        "  %4:ptr = alloca size 64 align 64\n"
        "  %5:i32 = iconst 0\n"
        "  %6:v512 = vbroadcast %5\n"
        "  %7:k16 = iconst 1\n"
        "  %8:i64 = iconst 0\n"
        "  home_write %h0 = %8\n"
        "  home_write %h1 = %8\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %10:i1 = icmp slt %h1, %0\n"
        "  cond_br %10, bb2#0, bb3#0\n"
        "bb2:\n"
        "  %12:i64 = sdiv %1, %3\n"
        "  %13:i64 = sdiv %2, %3\n"
        "  %14:i64 = add %12, %13\n"
        "  vec.mask %7\n"
        "  vec.scatter scatter.dd %4, %6, %6 imm 0\n"
        "  %17:i64 = add %h0, %14\n"
        "  %18:i64 = iconst 1\n"
        "  %19:i64 = add %h1, %18\n"
        "  home_write %h0 = %17\n"
        "  home_write %h1 = %19\n"
        "  br bb1#1\n"
        "bb3:\n"
        "  ret %h0\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 0\n"
        "  %1:i64 = iconst 100\n"
        "  %2:i64 = iconst 200\n"
        "  %3:i64 = call @work(%0, %1, %2, %0)\n"
        "  %4:i64 = iconst 3\n"
        "  %5:i64 = iconst 5\n"
        "  %6:i64 = call @work(%4, %1, %2, %5)\n"
        "  %7:i64 = add %3, %6\n"
        "  ret %7\n"
        "}\n";
    // Three-predecessor PHI (out-of-line fn->phi_args, not PHI2) at outer header bb1 < first_lo reading an untouched param,
    // an inner-loop early-hoisted value, and a home shifted by positive-delta guarded hoisting, alongside call_args in bb5.
    static const char ir_phi3_out_of_line[] =
        "fn @work(ptr, i64, i64, i64) -> i64 [loop_count=1] {\n"
        "homes [i64, i64, i64]\n"
        "bb0:\n"
        "  %0:ptr = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = param 2\n"
        "  %3:i64 = param 3\n"
        "  %4:i64 = iconst 0\n"
        "  home_write %h0 = %4\n"
        "  home_write %h1 = %4\n"
        "  br bb1#0\n"
        "bb1:\n"
        "  %6:i64 = phi %3, %11, %h0\n"
        "  %7:i1 = icmp slt %h1, %1\n"
        "  cond_br %7, bb2#0, bb7#0\n"
        "bb2:\n"
        "  %9:i64 = iconst 0\n"
        "  home_write %h2 = %9\n"
        "  br bb3#0\n"
        "bb3:\n"
        "  %11:i64 = add %6, %1\n"
        "  %12:i64 = iconst 1\n"
        "  %13:i64 = add %h2, %12\n"
        "  %14:i64 = sub %13, %12\n"
        "  %15:i1 = icmp slt %14, %2\n"
        "  cond_br %15, bb4#0, bb5#0\n"
        "bb4:\n"
        "  %17:i64 = load %0 align 8 alias 0\n"
        "  %18:i64 = add %17, %11\n"
        "  %19:i64 = add %h0, %18\n"
        "  %20:i64 = iconst 1\n"
        "  %21:i64 = add %h2, %20\n"
        "  home_write %h0 = %19\n"
        "  home_write %h2 = %21\n"
        "  br bb3#1\n"
        "bb5:\n"
        "  %23:i64 = call @step(%h0, %11)\n"
        "  %24:i64 = iconst 1\n"
        "  %25:i64 = add %h1, %24\n"
        "  %26:i64 = and %h1, %24\n"
        "  %27:i64 = iconst 0\n"
        "  %28:i1 = icmp eq %26, %27\n"
        "  home_write %h0 = %23\n"
        "  home_write %h1 = %25\n"
        "  cond_br %28, bb1#1, bb6#0\n"
        "bb6:\n"
        "  br bb1#2\n"
        "bb7:\n"
        "  %31:i64 = add %h0, %6\n"
        "  ret %31\n"
        "}\n"
        "fn @step(i64, i64) -> i64 [leaf, acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = param 1\n"
        "  %2:i64 = xor %0, %1\n"
        "  ret %2\n"
        "}\n"
        "fn @go() -> i64 [acyclic, loop_count=0] {\n"
        "bb0:\n"
        "  %0:ptr = alloca size 8 align 8\n"
        "  %1:i64 = iconst 19\n"
        "  store %0, %1 align 8 alias 0\n"
        "  %3:i64 = iconst 0\n"
        "  %4:ptr = inttoptr %3\n"
        "  %5:i64 = iconst 3\n"
        "  %6:i64 = iconst 4\n"
        "  %7:i64 = iconst 5\n"
        "  %8:i64 = call @work(%4, %5, %3, %7)\n"
        "  %9:i64 = call @work(%0, %6, %5, %7)\n"
        "  %10:i64 = add %8, %9\n"
        "  ret %10\n"
        "}\n";
    static const WfTestHoistCase cases[] = {
        { "disjoint_unguarded", ir_disjoint, 8807, 0, true, false },
        { "nested_unguarded", ir_nested_unguarded, 5090, 0, false, false },
        { "nested_guarded", ir_nested_guarded, 954, 2, false, false },
        { "multi_pos_delta", ir_multi_pos_delta, 242, 2, false, false },
        { "outer_short_last", ir_outer_short_last, 770, 0, false, false },
        { "intervening_block", ir_intervening, 282, 0, false, false },
        { "backedge_phi", ir_backedge_phi, 167, 0, false, false },
        { "scatter_pad", ir_scatter_pad, 180, 1, false, false },
        { "phi3_out_of_line", ir_phi3_out_of_line, 3423, 1, false, true },
    };
    bool ok = true;
    for (uint32_t c = 0; c < sizeof(cases) / sizeof(cases[0]) && ok; c += 1)
    {
        for (uint32_t mode = 0; mode < 3 && ok; mode += 1)
        {
            bool changed = false;
            ok = wf_test_hoist_case(&cases[c], mode, SIZE_MAX, &changed);
        }
    }
    // Constrained-arena OOM sweep over nested_guarded (unshared-tail & shared) and phi3_out_of_line (shared, covering phi_args/call_args).
    static const uint32_t oom_cases[3] = { 2, 2, 8 };
    static const uint32_t oom_modes[3] = { 0, 2, 2 };
    size_t oom_max = 0;
    for (uint32_t m = 0; m < 3 && ok; m += 1)
    {
        bool saw_fail = false;
        bool saw_pass = false;
        size_t room = 0;
        for (; ok && !saw_pass && room < (size_t)1 << 16; room += 64)
        {
            bool changed = false;
            ok = wf_test_hoist_case(&cases[oom_cases[m]], oom_modes[m], room, &changed);
            saw_fail = saw_fail || !changed;
            saw_pass = saw_pass || changed;
        }
        ok = ok && saw_fail && saw_pass;
        oom_max = room > oom_max ? room : oom_max;
    }
    if (ok)
    {
        printf("  [hoist_ranges] PASS (#7230: %u multi/nested/guarded/scatter cases x 3 modes + 64B OOM sweep up to %zu B)\n",
               (uint32_t)(sizeof(cases) / sizeof(cases[0])), oom_max);
    }
    return ok;
}

// The two tables of the text's reader (#6125). A name is one symbol wherever the text has it, before its definition too, and also where another
// name begins with it. A value's number belongs to one function. Both tables start anew with each text, also behind one that is refused in
// the middle of a function.
static bool test_text_tables(void)
{
    enum
    {
        CHAIN = 60, // the module has room for 64 symbols, so the reader's table for 128, and many names want the same place in it
        FUNCS = CHAIN + 2,
        ROOM = 16384,
    };
    static const char refused[] = "fn @f7(i64) -> i64 [auto] {\nbb0:\n  %9:i64 = param 0\n  %700:i64 = iconst 1\n  %700:i64 = iconst 2\n  ret %700\n}\n";
    char* const text = (char*)malloc(ROOM);
    char* const first = (char*)malloc(ROOM);
    char* const again = (char*)malloc(ROOM);
    char err[256] = "no memory";
    WfOptModule mod[2];
    WfOptIrArena scratch;
    size_t used = 0u;
    size_t len[2] = { 0u, 0u };
    const bool opened = text != NULL && first != NULL && again != NULL && wf_opt_mod_init_ex(&mod[0], UINT64_C(4) << 20, 64u, 64u, 256u, 4096u, 4096u, 64u) &&
                        wf_opt_mod_init_ex(&mod[1], UINT64_C(4) << 20, 64u, 64u, 256u, 4096u, 4096u, 64u) && wf_opt_ir_arena_init(&scratch, UINT64_C(4) << 20);
    for (uint32_t k = 0u; k < CHAIN && opened; k += 1u)
    {
        // Each adds its number, from 1 on, and calls the next one, which the text has not defined yet. The last one calls two whose names have the
        // same place, and the second name is the beginning of the first.
        used += (size_t)snprintf(text + used, ROOM - used, "fn @f%u(i64) -> i64 [auto] {\nbb0:\n  %%9:i64 = param 0\n  %%700:i64 = iconst %u\n  %%2:i64 = add %%9, %%700\n", k, k + 1u);
        used += k + 1u < CHAIN ? (size_t)snprintf(text + used, ROOM - used, "  %%40:i64 = call @f%u(%%2)\n  ret %%40\n}\n", k + 1u)
                               : (size_t)snprintf(text + used, ROOM - used, "  %%40:i64 = call @tail_406(%%2)\n  %%41:i64 = call @tail(%%40)\n  ret %%41\n}\n"
                                                                            "fn @tail_406(i64) -> i64 [auto] {\nbb0:\n  %%41:i64 = param 0\n  %%2:i64 = iconst 1000\n  %%9:i64 = add %%41, %%2\n  ret %%9\n}\n"
                                                                            "fn @tail(i64) -> i64 [auto] {\nbb0:\n  %%40:i64 = param 0\n  %%9:i64 = add %%40, %%40\n  ret %%9\n}\n");
    }
    bool ok = opened;
    for (uint32_t turn = 0u; turn < 2u && ok; turn += 1u)
    {
        // The second time behind the refused text, in the module that had it.
        WfOptInterpResult res;
        const WfInterpVal arg = { .ty = WF_IR_TY_I64 };
        memset(&res, 0, sizeof(res));
        ok = wf_opt_parse_ir(text, used, &mod[0], err, sizeof(err)) && mod[0].sym_count == FUNCS && mod[0].func_count == FUNCS && wf_opt_verify_module(&scratch, &mod[0]).ok &&
             wf_opt_interp_run(&mod[0], "f0", &arg, 1u, UINT64_C(100000), &res) && res.ret_u64 == 2u * (CHAIN * (CHAIN + 1u) / 2u + 1000u);
        wf_opt_interp_result_destroy(&res);
        // What is printed reads the same in a module that has read nothing, or this before.
        ok = ok && wf_opt_print_ir(&mod[0], first, ROOM, &len[0]) && wf_opt_parse_ir(first, len[0], &mod[1], err, sizeof(err)) && wf_opt_print_ir(&mod[1], again, ROOM, &len[1]) &&
             len[0] == len[1] && memcmp(first, again, len[0]) == 0;
        ok = ok && !wf_opt_parse_ir(refused, sizeof(refused) - 1u, &mod[0], err, sizeof(err)) && strstr(err, "line 5: duplicate") != NULL;
    }
    const uint32_t syms = opened ? mod[0].sym_count : 0u;
    const uint32_t funcs = opened ? mod[0].func_count : 0u;
    if (opened)
    {
        wf_opt_ir_arena_destroy(&scratch);
        wf_opt_mod_destroy(&mod[0]);
        wf_opt_mod_destroy(&mod[1]);
    }
    free(text);
    free(first);
    free(again);
    if (ok)
    {
        printf("  [text_tables] PASS (%u names, each used before its definition, the same value numbers in every function, again behind a refused text)\n", (uint32_t)FUNCS);
    }
    else
    {
        fprintf(stderr, "FAIL [text_tables]: %u symbols and %u functions of %u, last message: %s\n", syms, funcs, (uint32_t)FUNCS, err);
    }
    return ok;
}

// The module's tables, by the numbers that test_table_growth counts them with.
enum
{
    TABLE_SYMS,
    TABLE_NAMES,
    TABLE_DATA,
    TABLE_RELOCS,
    TABLE_PARAMS,
    TABLE_COUNT,
};

// What element K of a table holds.
static uint32_t test_table_value(uint32_t k)
{
    return k * UINT32_C(2654435761) ^ (k >> 3);
}

// Adds element K to TABLE of MOD: one symbol, one byte of a name, one byte of data, one relocation of symbol 0, or one parameter.
static bool test_table_add(WfOptModule* mod, uint32_t table, uint32_t k)
{
    bool ok = false;
    if (table == TABLE_SYMS)
    {
        // The name is empty, which leaves the names room for all.
        const uint32_t sym = wf_opt_mod_add_sym_unique(mod, "", 0u, WF_IR_SYM_FUNC_EXTERN, WF_IR_TY_I32);
        ok = sym == k;
        if (ok)
        {
            mod->syms[sym].data_size = test_table_value(k);
        }
    }
    else if (table == TABLE_NAMES)
    {
        // A name takes its length and the zero behind it: every second byte is one.
        const char byte = (char)(test_table_value(k) | 1u);
        ok = (k & 1u) != 0u || wf_opt_mod_intern_str(mod, &byte, 1u) == k;
    }
    else if (table == TABLE_DATA)
    {
        const uint8_t byte = (uint8_t)test_table_value(k);
        ok = wf_opt_mod_add_data(mod, &byte, 1u) == k;
    }
    else if (table == TABLE_RELOCS)
    {
        ok = wf_opt_mod_add_global_reloc(mod, 0u, k, 0u, test_table_value(k));
    }
    else if (mod->param_used < mod->param_cap || wf_opt_mod_grow_params_cold(mod, 1u))
    {
        ok = mod->param_used == k;
        mod->param_tys[k] = (uint8_t)test_table_value(k);
        mod->param_agg_sizes[k] = test_table_value(k);
        mod->param_used += 1u;
    }
    return ok;
}

// Whether TABLE has its first COUNT elements.
static bool test_table_holds(const WfOptModule* mod, uint32_t table, uint32_t count)
{
    bool ok = true;
    for (uint32_t k = 0u; k < count && ok; k += 1u)
    {
        const uint32_t v = test_table_value(k);
        ok = table == TABLE_SYMS     ? mod->syms[k].data_size == v
             : table == TABLE_NAMES  ? mod->str_pool[k] == ((k & 1u) != 0u ? '\0' : (char)(v | 1u))
             : table == TABLE_DATA   ? mod->data_pool[k] == (uint8_t)v
             : table == TABLE_RELOCS ? mod->relocs[k].byte_off == k && mod->relocs[k].addend == v
                                     : mod->param_tys[k] == (uint8_t)v && mod->param_agg_sizes[k] == v;
    }
    return ok;
}

// The module's tables grow when they are full (#6396). Each gets one element less than it starts with, as many, and one more, and the same for
// twice that. A table that isn't full stays where it was. What is in it, and the rows below, are the same after every move. Where the arena
// has no more room, the next element is refused, those before it stay, and the module can be used again.
static bool test_table_growth(void)
{
    static const char* const names[TABLE_COUNT] = { "symbols", "names", "data", "relocations", "parameters" };
    static const uint32_t starts[TABLE_COUNT] = { 64u, 4096u, 4096u, 64u, 256u };
    bool ok = true;
    uint32_t cases = 0u;
    for (uint32_t t = 0u; t < TABLE_COUNT && ok; t += 1u)
    {
        for (uint32_t c = 0u; c < 7u && ok; c += 1u)
        {
            const uint32_t count = c < 3u ? starts[t] - 1u + c : c < 6u ? 2u * starts[t] - 4u + c : 33u * starts[t] + 5u;
            WfOptModule mod;
            ok = wf_opt_mod_init_ex(&mod, UINT64_C(16) << 20, starts[TABLE_SYMS], 64u, starts[TABLE_PARAMS], starts[TABLE_NAMES], starts[TABLE_DATA],
                                    starts[TABLE_RELOCS]);
            const uint32_t used = t != TABLE_RELOCS ? 0u : 1u; // the symbol that has the relocations
            ok = ok && (used == 0u || wf_opt_mod_add_global_unique(&mod, "", 0u, WF_IR_SYM_GLOBAL_DATA, 1u, NULL, 4u) == 0u);
            uint8_t* const rows = ok ? (uint8_t*)wf_opt_ir_arena_alloc(&mod.arena, 4096u, 64u) : NULL;
            ok = rows != NULL;
            if (ok)
            {
                memset(rows, 0xA5, 4096u);
                const size_t mark = mod.arena.used;
                const void* const before[TABLE_COUNT] = { mod.syms, mod.str_pool, mod.data_pool, mod.relocs, mod.param_tys };
                for (uint32_t k = 0u; k < count && ok; k += 1u)
                {
                    ok = test_table_add(&mod, t, k);
                }
                const void* const after[TABLE_COUNT] = { mod.syms, mod.str_pool, mod.data_pool, mod.relocs, mod.param_tys };
                const uint32_t caps[TABLE_COUNT] = { mod.sym_cap, mod.str_cap, mod.data_cap, mod.reloc_cap, mod.param_cap };
                // An odd number of names' bytes ends in a name, whose zero needs the next one.
                const uint32_t need = t == TABLE_NAMES ? (count + 1u) & ~1u : count;
                ok = ok && test_table_holds(&mod, t, count) && caps[t] >= need && (after[t] != before[t]) == (need > starts[t]) && mod.arena.used == mark;
                for (uint32_t i = 0u; i < 4096u && ok; i += 1u)
                {
                    ok = rows[i] == 0xA5u;
                }
                for (uint32_t o = 0u; o < TABLE_COUNT && ok; o += 1u)
                {
                    // Each symbol has an empty name, whose zero is in the names.
                    ok = o == t || (t == TABLE_SYMS && o == TABLE_NAMES) || after[o] == before[o];
                }
                cases += 1u;
            }
            wf_opt_mod_destroy(&mod);
            if (!ok)
            {
                fprintf(stderr, "FAIL [table_growth]: %u %s, in a table that starts with room for %u\n", count, names[t], starts[t]);
            }
        }
        // As many as the arena has room for, twice.
        WfOptModule mod;
        ok = ok && wf_opt_mod_init_ex(&mod, UINT64_C(1) << 20, starts[TABLE_SYMS], 64u, starts[TABLE_PARAMS], 65536u, starts[TABLE_DATA], starts[TABLE_RELOCS]);
        const bool opened = ok;
        for (uint32_t turn = 0u; turn < 2u && ok; turn += 1u)
        {
            ok = t != TABLE_RELOCS || wf_opt_mod_add_global_unique(&mod, "", 0u, WF_IR_SYM_GLOBAL_DATA, 1u, NULL, 4u) == 0u;
            uint32_t count = 0u;
            while (ok && count < (UINT32_C(1) << 20) && test_table_add(&mod, t, count))
            {
                count += 1u;
            }
            ok = ok && count >= 2u * starts[t] && count < (UINT32_C(1) << 20) && !test_table_add(&mod, t, count) && test_table_holds(&mod, t, count) && wf_opt_mod_reset(&mod);
            if (!ok)
            {
                fprintf(stderr, "FAIL [table_growth]: %u %s until the arena is full\n", count, names[t]);
            }
        }
        if (opened)
        {
            wf_opt_mod_destroy(&mod);
        }
    }
    if (ok)
    {
        printf("  [table_growth] PASS (#6396: %u tables, %u numbers of elements around the first size, twice that and 33 times that, and until the arena is full)\n", (uint32_t)TABLE_COUNT, cases);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Test 25: Check each generated opcode trait against wf_opt_interp (#5679)
// ---------------------------------------------------------------------------

typedef struct WfTraitOutcome WfTraitOutcome;
struct WfTraitOutcome
{
    bool ok;
    uint8_t err;
    uint8_t val_ty;
    uint16_t agg_size;
    uint8_t val_bytes[64];
    uint8_t val_sh[64];
    uint64_t ret_u64;
    uint32_t trace_count;
    uint8_t trace_kinds[8];
    uint64_t trace_v0[8];
    uint32_t stdout_len;
    uint32_t stderr_len;
    uint32_t obj_delta;
    uint8_t rw0[64];
    uint8_t rw1[64];
};

typedef struct WfTraitObs WfTraitObs;
struct WfTraitObs
{
    bool observed;
    bool invalid_ir;
    bool frame_dep;
    bool is_cfg_op12;
    bool is_special_uses;
    bool slot_optional0;
    bool slot_affects[3];
    bool reads_mem;
    bool writes_mem;
    bool may_trap;
    bool pure;
    bool commutative;
    bool volatile_allowed;
    bool verified;
};

typedef struct WfTraitEnv WfTraitEnv;
struct WfTraitEnv
{
    WfOptModule mod;
    WfOptIrArena vscratch;
    WfInterpState st;
    WfOptInterpResult res;
    uint32_t sym_rw0;
    uint32_t sym_rw1;
    uint32_t sym_ro0;
    uint32_t sym_callee_rw;
    uint32_t sym_callee_alt;
    uint32_t sym_probe;
    uint32_t probe_fi;
    uint32_t obj_rw0;
    uint32_t obj_rw1;
    uint32_t obj_ro0;
    uint32_t base_objs;
    uint64_t base_next_va;
    WfOptInst insts[64];
    WfOptInstAux aux[64];
    WfOptBlock blocks[8];
    uint32_t preds[16];
    uint32_t succs[16];
    uint32_t call_args[16];
    WfOptSwitchCase switch_cases[8];
    WfOptIndTarget ind_targets[8];
    uint32_t phi_args[8];
    WfOptConst128 const_pool[16];
};

static bool wf_trait_env_open(WfTraitEnv* env)
{
    static const char base_ir[] =
        "global @g_rw0 bss align 64 size 64\n"
        "global @g_rw1 bss align 64 size 64\n"
        "global @g_ro0 rodata align 64 size 64 = hex \""
        "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20"
        "2122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f40\"\n"
        "fn @callee_rw(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:ptr = symaddr @g_rw0\n"
        "  %2:i64 = load %1 align 8 alias 0\n"
        "  %3:i64 = add %2, %0\n"
        "  store %1, %3 align 8 alias 0\n"
        "  ret %2\n"
        "}\n"
        "fn @callee_alt(i64) -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = param 0\n"
        "  %1:i64 = iconst 0x0000000000000064\n"
        "  %2:i64 = add %0, %1\n"
        "  ret %2\n"
        "}\n"
        "fn @probe(i64) -> void [auto, znver5] {\n"
        "bb0:\n"
        "  ret\n"
        "}\n";
    memset(env, 0, sizeof(*env));
    bool ok = wf_opt_mod_init(&env->mod, UINT64_C(4) << 20) && wf_opt_ir_arena_init(&env->vscratch, UINT64_C(2) << 20);
    char perr[256];
    if (ok && !wf_opt_parse_ir(base_ir, strlen(base_ir), &env->mod, perr, sizeof(perr)))
    {
        fprintf(stderr, "FAIL [traits]: base IR parse failed: %s\n", perr);
        ok = false;
    }
    if (ok)
    {
        env->sym_rw0 = wf_opt_mod_find_sym(&env->mod, "g_rw0", 5u);
        env->sym_rw1 = wf_opt_mod_find_sym(&env->mod, "g_rw1", 5u);
        env->sym_ro0 = wf_opt_mod_find_sym(&env->mod, "g_ro0", 5u);
        env->sym_callee_rw = wf_opt_mod_find_sym(&env->mod, "callee_rw", 9u);
        env->sym_callee_alt = wf_opt_mod_find_sym(&env->mod, "callee_alt", 10u);
        env->sym_probe = wf_opt_mod_find_sym(&env->mod, "probe", 5u);
        ok = env->sym_rw0 != BUSTER_WF_IR_SYM_NONE && env->sym_rw1 != BUSTER_WF_IR_SYM_NONE &&
             env->sym_ro0 != BUSTER_WF_IR_SYM_NONE && env->sym_callee_rw != BUSTER_WF_IR_SYM_NONE &&
             env->sym_callee_alt != BUSTER_WF_IR_SYM_NONE && env->sym_probe != BUSTER_WF_IR_SYM_NONE;
    }
    if (ok)
    {
        env->probe_fi = env->mod.syms[env->sym_probe].func_idx;
        wf_interp_open(&env->st, &env->mod, BUSTER_WF_INTERP_VA_OBJ_BASE, 100000u, &env->res);
        ok = env->res.ok;
    }
    if (ok)
    {
        env->base_objs = env->st.obj_count;
        env->base_next_va = env->st.next_page_va;
        env->obj_rw0 = UINT32_MAX;
        env->obj_rw1 = UINT32_MAX;
        env->obj_ro0 = UINT32_MAX;
        for (uint32_t i = 0u; i < env->base_objs; i += 1u)
        {
            if (env->st.objs[i].base == env->st.sym_addr[env->sym_rw0])
            {
                env->obj_rw0 = i;
            }
            else if (env->st.objs[i].base == env->st.sym_addr[env->sym_rw1])
            {
                env->obj_rw1 = i;
            }
            else if (env->st.objs[i].base == env->st.sym_addr[env->sym_ro0])
            {
                env->obj_ro0 = i;
            }
        }
        ok = env->obj_rw0 != UINT32_MAX && env->obj_rw1 != UINT32_MAX && env->obj_ro0 != UINT32_MAX;
    }
    return ok;
}

static void wf_trait_env_close(WfTraitEnv* env)
{
    wf_interp_close(&env->st);
    wf_opt_interp_result_destroy(&env->res);
    wf_opt_ir_arena_destroy(&env->vscratch);
    wf_opt_mod_destroy(&env->mod);
}

static void wf_trait_probe_begin(WfTraitEnv* env, uint8_t ret_ty, bool variadic, bool leaf)
{
    WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
    WfOptSymbol* const sym = &env->mod.syms[env->sym_probe];
    memset(env->insts, 0, sizeof(env->insts));
    memset(env->aux, 0, sizeof(env->aux));
    memset(env->blocks, 0, sizeof(env->blocks));
    memset(env->preds, 0, sizeof(env->preds));
    memset(env->succs, 0, sizeof(env->succs));
    memset(env->call_args, 0, sizeof(env->call_args));
    memset(env->switch_cases, 0, sizeof(env->switch_cases));
    memset(env->ind_targets, 0, sizeof(env->ind_targets));
    memset(env->phi_args, 0, sizeof(env->phi_args));
    memset(env->const_pool, 0, sizeof(env->const_pool));
    fn->ret_ty = ret_ty;
    fn->ret_agg_size = 0u;
    fn->flags = BUSTER_WF_IR_FN_ACYCLIC | (leaf ? BUSTER_WF_IR_FN_LEAF : 0u) | (variadic ? BUSTER_WF_IR_FN_VARIADIC : 0u);
    fn->isa = BUSTER_WF_ISA_MASK_ZNVER5;
    fn->loop_count = 0u;
    fn->irreducible_scc_count = 0u;
    fn->call_site_count = 0u;
    fn->blocks = env->blocks;
    fn->block_count = 1u;
    fn->block_cap = 8u;
    fn->insts = env->insts;
    fn->aux = env->aux;
    fn->inst_count = 0u;
    fn->inst_cap = 64u;
    fn->preds = env->preds;
    fn->pred_count = 0u;
    fn->pred_cap = 16u;
    fn->succs = env->succs;
    fn->succ_count = 0u;
    fn->succ_cap = 16u;
    fn->phi_args = env->phi_args;
    fn->phi_arg_count = 0u;
    fn->phi_arg_cap = 8u;
    fn->call_args = env->call_args;
    fn->call_arg_count = 0u;
    fn->call_arg_cap = 16u;
    fn->switch_cases = env->switch_cases;
    fn->switch_case_count = 0u;
    fn->switch_case_cap = 8u;
    fn->ind_targets = env->ind_targets;
    fn->ind_target_count = 0u;
    fn->ind_target_cap = 8u;
    fn->const_pool = env->const_pool;
    fn->const_pool_count = 0u;
    fn->const_pool_cap = 16u;
    fn->home_tys = NULL;
    fn->home_count = 0u;
    fn->home_cap = 0u;
    fn->home_writes = NULL;
    fn->home_write_count = 0u;
    fn->home_write_cap = 0u;
    sym->ret_ty = ret_ty;
    sym->is_variadic = variadic ? 1u : 0u;
}

static uint32_t wf_trait_emit(WfTraitEnv* env, uint8_t op, uint8_t ty, uint16_t flags, uint32_t op0, uint32_t op1,
                              uint32_t op2, uint64_t imm, uint32_t meta, uint32_t alias_id)
{
    WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
    const uint32_t id = fn->inst_count++;
    fn->insts[id].op = op;
    fn->insts[id].ty = ty;
    fn->insts[id].flags = flags;
    fn->insts[id].op0 = op0;
    fn->insts[id].op1 = op1;
    fn->insts[id].op2 = op2;
    fn->aux[id].imm_u64 = imm;
    fn->aux[id].meta = meta;
    fn->aux[id].alias_id = alias_id;
    return id;
}

static uint32_t wf_trait_emit_iconst(WfTraitEnv* env, uint8_t ty, uint64_t val)
{
    return wf_trait_emit(env, WF_IR_OP_ICONST, ty, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                         BUSTER_WF_IR_VAL_NONE, val, 0u, 0u);
}

static uint32_t wf_trait_emit_fconst_bits(WfTraitEnv* env, uint8_t ty, uint64_t bits)
{
    return wf_trait_emit(env, WF_IR_OP_FCONST, ty, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                         BUSTER_WF_IR_VAL_NONE, bits, 0u, 0u);
}

static uint32_t wf_trait_emit_v128(WfTraitEnv* env, uint64_t lo, uint64_t hi)
{
    WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
    const uint32_t idx = fn->const_pool_count++;
    fn->const_pool[idx].lo = lo;
    fn->const_pool[idx].hi = hi;
    return wf_trait_emit(env, WF_IR_OP_FCONST, WF_IR_TY_V128, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                         BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(idx, 1u), 0u, 0u);
}

static uint32_t wf_trait_emit_symaddr(WfTraitEnv* env, uint32_t sym_id)
{
    return wf_trait_emit(env, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                         BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(sym_id, 0u), 0u, 0u);
}

static uint32_t wf_trait_emit_ret(WfTraitEnv* env, uint32_t val)
{
    return wf_trait_emit(env, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, val, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u,
                         0u);
}

static void wf_trait_finish_single_bb(WfTraitEnv* env)
{
    WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
    fn->blocks[0].inst_off = 0u;
    fn->blocks[0].inst_count = fn->inst_count;
}

static void wf_trait_run(WfTraitEnv* env, uint32_t target_iid, const WfInterpVal* args, uint32_t argc,
                         const uint8_t* rw0_init, const uint8_t* rw1_init, const uint8_t* ro0_init, WfTraitOutcome* out)
{
    WfInterpState* const st = &env->st;
    WfOptInterpResult* const res = &env->res;
    for (uint32_t i = env->base_objs; i < st->obj_count; i += 1u)
    {
        free(st->objs[i].data);
        free(st->objs[i].sh);
        memset(&st->objs[i], 0, sizeof(st->objs[i]));
    }
    st->obj_count = env->base_objs;
    st->next_page_va = env->base_next_va;
    st->depth = 0u;
    st->val_used = 0u;
    st->arg_used = 0u;
    st->agg_used = 0u;
    res->ok = true;
    res->exited = false;
    res->err = WF_INTERP_OK;
    res->exit_code = 0;
    res->ret_u64 = 0u;
    res->ret_hi64 = 0u;
    res->ret_f64 = 0.0;
    memset(res->ret_vec, 0, sizeof(res->ret_vec));
    res->steps = 0u;
    res->stdout_len = 0u;
    res->stderr_len = 0u;
    res->trace_count = 0u;
    res->msg[0] = '\0';

    WfInterpObj* const o0 = &st->objs[env->obj_rw0];
    WfInterpObj* const o1 = &st->objs[env->obj_rw1];
    WfInterpObj* const oro = &st->objs[env->obj_ro0];
    free(o0->sh);
    o0->sh = NULL;
    free(o1->sh);
    o1->sh = NULL;
    free(oro->sh);
    oro->sh = NULL;
    uint8_t* const p0 = o0->data + (size_t)(o0->base - o0->page_base);
    uint8_t* const p1 = o1->data + (size_t)(o1->base - o1->page_base);
    uint8_t* const pro = oro->data + (size_t)(oro->base - oro->page_base);
    if (rw0_init != NULL)
    {
        memcpy(p0, rw0_init, 64u);
    }
    else
    {
        memset(p0, 0, 64u);
    }
    if (rw1_init != NULL)
    {
        memcpy(p1, rw1_init, 64u);
    }
    else
    {
        memset(p1, 0, 64u);
    }
    if (ro0_init != NULL)
    {
        memcpy(pro, ro0_init, 64u);
    }

    wf_interp_call(st, env->sym_probe, args, argc);

    memset(out, 0, sizeof(*out));
    out->ok = res->ok;
    out->err = res->err;
    out->ret_u64 = res->ret_u64;
    out->trace_count = res->trace_count;
    out->stdout_len = res->stdout_len;
    out->stderr_len = res->stderr_len;
    out->obj_delta = st->obj_count - env->base_objs;
    const uint32_t tn = res->trace_count < 8u ? res->trace_count : 8u;
    for (uint32_t i = 0u; i < tn; i += 1u)
    {
        out->trace_kinds[i] = res->trace[i].kind;
        out->trace_v0[i] = res->trace[i].val0;
    }
    if (target_iid != BUSTER_WF_IR_VAL_NONE && out->ok)
    {
        const WfInterpVal* const v = &st->val_stack[target_iid];
        out->val_ty = v->ty;
        out->agg_size = v->agg_size;
        memcpy(out->val_bytes, v->v.bytes, 64u);
        memcpy(out->val_sh, v->sh, 64u);
    }
    memcpy(out->rw0, p0, 64u);
    memcpy(out->rw1, p1, 64u);
}

static bool wf_trait_val_eq(uint8_t ty, uint16_t agg_size, const uint8_t* ba, const uint8_t* sha, const uint8_t* bb,
                            const uint8_t* shb)
{
    bool eq = true;
    uint32_t sz = ty == WF_IR_TY_AGG ? (uint32_t)agg_size : wf_ir_type_bytes(ty);
    if (sz > 64u)
    {
        sz = 64u;
    }
    if (sz != 0u && memcmp(sha, shb, sz) != 0)
    {
        eq = false;
    }
    else if (ty == WF_IR_TY_F32)
    {
        float fa = 0.0f;
        float fb = 0.0f;
        memcpy(&fa, ba, 4u);
        memcpy(&fb, bb, 4u);
        eq = (isnan(fa) && isnan(fb)) || memcmp(ba, bb, 4u) == 0;
    }
    else if (ty == WF_IR_TY_F64)
    {
        double da = 0.0;
        double db = 0.0;
        memcpy(&da, ba, 8u);
        memcpy(&db, bb, 8u);
        eq = (isnan(da) && isnan(db)) || memcmp(ba, bb, 8u) == 0;
    }
    else if (ty == WF_IR_TY_F80)
    {
        WfF80 fa;
        WfF80 fb;
        memcpy(&fa, ba, 10u);
        memcpy(&fb, bb, 10u);
        eq = (wf_f80_is_nan(fa) && wf_f80_is_nan(fb)) || memcmp(ba, bb, 10u) == 0;
    }
    else if (sz != 0u)
    {
        eq = memcmp(ba, bb, sz) == 0;
    }
    return eq;
}

static bool wf_trait_outcome_eq(const WfTraitOutcome* a, const WfTraitOutcome* b)
{
    bool eq = a->ok == b->ok && a->err == b->err && a->ret_u64 == b->ret_u64 && a->trace_count == b->trace_count &&
              a->stdout_len == b->stdout_len && a->stderr_len == b->stderr_len && a->obj_delta == b->obj_delta &&
              a->val_ty == b->val_ty && a->agg_size == b->agg_size &&
              memcmp(a->trace_kinds, b->trace_kinds, sizeof(a->trace_kinds)) == 0 &&
              memcmp(a->trace_v0, b->trace_v0, sizeof(a->trace_v0)) == 0 && memcmp(a->rw0, b->rw0, 64u) == 0 &&
              memcmp(a->rw1, b->rw1, 64u) == 0;
    if (eq && a->ok)
    {
        eq = wf_trait_val_eq(a->val_ty, a->agg_size, a->val_bytes, a->val_sh, b->val_bytes, b->val_sh);
    }
    return eq;
}

static bool wf_trait_verify_current(WfTraitEnv* env, const char* label)
{
    const WfOptVerifyResult vr = wf_opt_verify_module(&env->vscratch, &env->mod);
    if (!vr.ok)
    {
        fprintf(stderr, "FAIL [traits/%s]: base probe failed verifier (err=%u): %s\n", label, (unsigned)vr.err, vr.msg);
    }
    return vr.ok;
}

static void wf_trait_fill_pat(uint8_t* dst, uint8_t seed)
{
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        dst[i] = (uint8_t)(seed + i * 7u);
    }
}

static void wf_trait_fill_va(uint8_t* dst, uint32_t next_arg)
{
    WfInterpVaState vs;
    vs.magic = BUSTER_WF_INTERP_VA_MAGIC;
    vs.frame_idx = 0u;
    vs.next_arg = next_arg;
    vs.active = 1u;
    memset(dst, 0x5Au, 64u);
    memcpy(dst, &vs, sizeof(vs));
}

// Helper for probing whether varying unused operand slots k in [start_k..2] changes the outcome of target_iid.
static void wf_trait_probe_tail_slots(WfTraitEnv* env, uint32_t target_iid, uint32_t start_k, uint32_t alt0,
                                      uint32_t alt1, const WfInterpVal* args, uint32_t argc, const uint8_t* rw0,
                                      const uint8_t* rw1, const uint8_t* ro0, WfTraitObs* obs)
{
    WfOptInst* const inst = &env->mod.funcs[env->probe_fi].insts[target_iid];
    const uint32_t orig[3] = { inst->op0, inst->op1, inst->op2 };
    WfTraitOutcome base;
    wf_trait_run(env, target_iid, args, argc, rw0, rw1, ro0, &base);
    for (uint32_t k = start_k; k < 3u; k += 1u)
    {
        uint32_t* const slot = k == 0u ? &inst->op0 : k == 1u ? &inst->op1 : &inst->op2;
        const uint32_t probes[2] = { alt0, alt1 };
        for (uint32_t p = 0u; p < 2u; p += 1u)
        {
            *slot = probes[p];
            WfTraitOutcome cur;
            wf_trait_run(env, target_iid, args, argc, rw0, rw1, ro0, &cur);
            if (!wf_trait_outcome_eq(&base, &cur))
            {
                obs->slot_affects[k] = true;
            }
        }
        *slot = orig[k];
    }
}

// Emit a probe value of type TY for input index IDX (0..7). Returns the SSA value ID.
// fp_kind: 0 = full IEEE-754 set (incl. +/-Inf, qNaN), 1 = in-range i32 signed doubles, 2 = in-range i32 unsigned doubles.
// small_len: for integer types picks 4 or 8; for V128 emits in-bounds 4x i32 byte offsets in [0..48] for gather/scatter.
static uint32_t wf_trait_emit_sample(WfTraitEnv* env, uint8_t ty, uint32_t idx, bool shift_rhs, bool small_len,
                                     uint8_t fp_kind)
{
    static const uint64_t i32_vals[8] = { 0u, 1u, UINT64_C(0xFFFFFFFF), 2u, 7u, 13u, UINT64_C(0x80000000),
                                          UINT64_C(0x7FFFFFFF) };
    static const uint64_t sh32_vals[8] = { 0u, 1u, 2u, 3u, 7u, 15u, 31u, 4u };
    static const uint64_t i64_vals[8] = { 0u,
                                          1u,
                                          UINT64_MAX,
                                          2u,
                                          7u,
                                          UINT64_C(0x123456789ABCDEF0),
                                          UINT64_C(0x8000000000000000),
                                          UINT64_C(0x7FFFFFFFFFFFFFFF) };
    static const uint64_t f64_vals[8] = {
        UINT64_C(0x0000000000000000), // +0.0
        UINT64_C(0x8000000000000000), // -0.0
        UINT64_C(0x3FF0000000000000), // 1.0
        UINT64_C(0xC004000000000000), // -2.5
        UINT64_C(0x404559999999999A), // 42.7
        UINT64_C(0x46293E5939A08CEA), // 1e30
        UINT64_C(0x7FF0000000000000), // +Inf
        UINT64_C(0x7FF8000000000000), // qNaN
    };
    static const double f64_si32_vals[8] = { 0.0, -0.0, 1.0, -2.5, 42.7, -100.25, 2147483647.0, -2147483648.0 };
    static const double f64_ui32_vals[8] = { 0.0, 0.5, 1.0, 2.5, 42.7, 100.25, 65535.0, 4294967295.0 };
    static const uint64_t f32_vals[8] = {
        UINT64_C(0x00000000), UINT64_C(0x80000000), UINT64_C(0x3F800000), UINT64_C(0xC0200000),
        UINT64_C(0x40500000), UINT64_C(0x7F800000), UINT64_C(0xFF800000), UINT64_C(0x7FC00000),
    };
    uint32_t vid = BUSTER_WF_IR_VAL_NONE;
    const uint32_t j = idx & 7u;
    if (ty == WF_IR_TY_I1)
    {
        vid = wf_trait_emit_iconst(env, WF_IR_TY_I1, j & 1u);
    }
    else if (ty == WF_IR_TY_I32)
    {
        const uint64_t v = small_len ? (j & 1u ? 8u : 4u) : (shift_rhs ? sh32_vals[j] : i32_vals[j]);
        vid = wf_trait_emit_iconst(env, WF_IR_TY_I32, v);
    }
    else if (ty == WF_IR_TY_I64)
    {
        const uint64_t v = small_len ? (j & 1u ? 8u : 4u) : i64_vals[j];
        vid = wf_trait_emit_iconst(env, WF_IR_TY_I64, v);
    }
    else if (ty == WF_IR_TY_I128)
    {
        const uint32_t lo = wf_trait_emit_iconst(env, WF_IR_TY_I64, i64_vals[j]);
        const uint32_t hi = wf_trait_emit_iconst(env, WF_IR_TY_I64, i64_vals[(j + 3u) & 7u]);
        vid = wf_trait_emit(env, WF_IR_OP_I128_MAKE, WF_IR_TY_I128, 0u, lo, hi, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    }
    else if (ty == WF_IR_TY_F32)
    {
        vid = wf_trait_emit_fconst_bits(env, WF_IR_TY_F32, f32_vals[j]);
    }
    else if (ty == WF_IR_TY_F64)
    {
        uint64_t bits = f64_vals[j];
        if (fp_kind == 1u)
        {
            memcpy(&bits, &f64_si32_vals[j], 8u);
        }
        else if (fp_kind == 2u)
        {
            memcpy(&bits, &f64_ui32_vals[j], 8u);
        }
        vid = wf_trait_emit_fconst_bits(env, WF_IR_TY_F64, bits);
    }
    else if (ty == WF_IR_TY_PTR)
    {
        vid = wf_trait_emit_symaddr(env, (j & 1u) == 0u ? env->sym_rw0 : env->sym_rw1);
    }
    else if (ty == WF_IR_TY_V128)
    {
        uint64_t lo = UINT64_C(0x0102030405060708) + (uint64_t)j * UINT64_C(0x0001000200030005);
        uint64_t hi = UINT64_C(0x1112131415161718) + (uint64_t)j * UINT64_C(0x0007000B000D0011);
        if (small_len)
        {
            const uint32_t base = (j & 3u) * 8u;
            lo = (uint64_t)base | ((uint64_t)(base + 4u) << 32);
            hi = (uint64_t)(base + 8u) | ((uint64_t)(base + 12u) << 32);
        }
        vid = wf_trait_emit_v128(env, lo, hi);
    }
    else if (ty == WF_IR_TY_K8)
    {
        static const uint64_t k8_vals[8] = { 0u, 15u, 5u, 10u, 1u, 14u, 3u, 12u };
        vid = wf_trait_emit_iconst(env, WF_IR_TY_K8, k8_vals[j]);
    }
    else if (ty == WF_IR_TY_AGG)
    {
        // Load two distinct 16-byte aggregates from @g_ro0 so setup never touches @g_rw0/@g_rw1.
        const uint32_t ro = wf_trait_emit_symaddr(env, env->sym_ro0);
        const uint32_t off = wf_trait_emit_iconst(env, WF_IR_TY_I64, (j & 1u) == 0u ? 0u : 16u);
        const uint32_t ptr = wf_trait_emit(env, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, ro, off, BUSTER_WF_IR_VAL_NONE, 0u,
                                           0u, 0u);
        vid = wf_trait_emit(env, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG, 0u, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                            wf_ir_aux_pack(16u, 0u), wf_ir_meta_pack(8u, 0u), 0u);
    }
    return vid;
}

typedef struct WfTraitAluSpec WfTraitAluSpec;
struct WfTraitAluSpec
{
    uint8_t nops;
    uint8_t res_ty;
    uint8_t op_ty[3];
    uint8_t fp_kind;
    uint16_t flags;
    uint64_t imm;
    uint32_t meta;
    bool shift_rhs;
    bool small_len;
    bool small_idx1;
    bool mem_ptr0;
    bool mem_ptr1;
    bool is_x86_sys;
};

static bool wf_trait_get_alu_spec(uint8_t op, WfTraitAluSpec* s)
{
    memset(s, 0, sizeof(*s));
    bool found = true;
    switch (op)
    {
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_MUL:
        case WF_IR_OP_SDIV:
        case WF_IR_OP_UDIV:
        case WF_IR_OP_SREM:
        case WF_IR_OP_UREM:
        case WF_IR_OP_AND:
        case WF_IR_OP_OR:
        case WF_IR_OP_XOR:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_I32;
            s->op_ty[1] = WF_IR_TY_I32;
            break;
        case WF_IR_OP_SMULH:
        case WF_IR_OP_UMULH:
            s->nops = 2;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I64;
            s->op_ty[1] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_SHL:
        case WF_IR_OP_LSHR:
        case WF_IR_OP_ASHR:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_I32;
            s->op_ty[1] = WF_IR_TY_I32;
            s->shift_rhs = true;
            break;
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_I32;
            break;
        case WF_IR_OP_I128_MAKE:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I128;
            s->op_ty[0] = WF_IR_TY_I64;
            s->op_ty[1] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_I128_LO:
        case WF_IR_OP_I128_HI:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I128;
            break;
        case WF_IR_OP_FADD:
        case WF_IR_OP_FSUB:
        case WF_IR_OP_FMUL:
        case WF_IR_OP_FDIV:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_F64;
            s->op_ty[1] = WF_IR_TY_F64;
            break;
        case WF_IR_OP_FNEG:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_F64;
            break;
        case WF_IR_OP_FMA:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_F64;
            s->op_ty[1] = WF_IR_TY_F64;
            s->op_ty[2] = WF_IR_TY_F64;
            break;
        case WF_IR_OP_ICMP:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I1;
            s->op_ty[0] = WF_IR_TY_I32;
            s->op_ty[1] = WF_IR_TY_I32;
            s->imm = WF_IR_ICMP_SLT;
            break;
        case WF_IR_OP_FCMP:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I1;
            s->op_ty[0] = WF_IR_TY_F64;
            s->op_ty[1] = WF_IR_TY_F64;
            s->imm = WF_IR_FCMP_OLT;
            break;
        case WF_IR_OP_SELECT:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I1;
            s->op_ty[1] = WF_IR_TY_I64;
            s->op_ty[2] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_TRUNC:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I32;
            break;
        case WF_IR_OP_FPTRUNC:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_F32;
            s->op_ty[0] = WF_IR_TY_F64;
            break;
        case WF_IR_OP_FPEXT:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_F32;
            break;
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_I32;
            break;
        case WF_IR_OP_FPTOSI:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_F64;
            s->fp_kind = 1u;
            break;
        case WF_IR_OP_FPTOUI:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_F64;
            s->fp_kind = 2u;
            break;
        case WF_IR_OP_PTRTOINT:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_PTR;
            break;
        case WF_IR_OP_INTTOPTR:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_PTR;
            s->op_ty[0] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_BITCAST:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_F64;
            s->op_ty[0] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_PTRADD:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_PTR;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            break;
        case WF_IR_OP_LOAD:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_STORE:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_MEMCPY:
        case WF_IR_OP_MEMMOVE:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_PTR;
            s->op_ty[2] = WF_IR_TY_I64;
            s->small_len = true;
            s->mem_ptr0 = true;
            s->mem_ptr1 = true;
            break;
        case WF_IR_OP_MEMSET:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I32;
            s->op_ty[2] = WF_IR_TY_I64;
            s->small_len = true;
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_AGG_LOAD:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_AGG;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->imm = wf_ir_aux_pack(16u, 0u);
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_AGG_STORE:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_AGG;
            s->imm = wf_ir_aux_pack(16u, 0u);
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_ATOMIC_LOAD:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->flags = wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_ATOMIC_STORE:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            s->flags = wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_ATOMIC_RMW:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            s->flags = wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
            s->imm = WF_IR_RMW_ADD;
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_ATOMIC_CAS:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            s->op_ty[2] = WF_IR_TY_I64;
            s->flags = wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
            s->meta = wf_ir_meta_pack(8u, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_LOAD_ALIGNED_PAGE:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_I64;
            s->op_ty[2] = WF_IR_TY_V128;
            s->imm = wf_ir_aux_pack(16u, 4u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_VBROADCAST:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_I32;
            break;
        case WF_IR_OP_VEXTRACT_LANE:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I32;
            s->op_ty[0] = WF_IR_TY_V128;
            s->imm = wf_ir_aux_pack(1u, 4u);
            break;
        case WF_IR_OP_VINSERT_LANE:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_V128;
            s->op_ty[1] = WF_IR_TY_I32;
            s->imm = wf_ir_aux_pack(1u, 4u);
            break;
        case WF_IR_OP_X86_UN:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I64;
            s->imm = wf_ir_vec_pack(WF_X86_POPCNT, 0u);
            break;
        case WF_IR_OP_X86_BIN:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_I64;
            s->op_ty[0] = WF_IR_TY_I64;
            s->op_ty[1] = WF_IR_TY_I64;
            s->imm = wf_ir_vec_pack(WF_X86_BZHI, 0u);
            break;
        case WF_IR_OP_X86_SYS:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->imm = wf_ir_vec_pack(WF_X86_SHA256RNDS2, 0u);
            s->mem_ptr0 = true;
            s->is_x86_sys = true;
            break;
        case WF_IR_OP_VEC_UN:
            s->nops = 1u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_V128;
            s->imm = wf_ir_vec_pack(WF_VEC_PSHUFD, 0x1Bu);
            break;
        case WF_IR_OP_VEC_BIN:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_V128;
            s->op_ty[1] = WF_IR_TY_V128;
            s->imm = wf_ir_vec_pack(WF_VEC_PSUBD, 0u);
            break;
        case WF_IR_OP_VEC_CMP:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_K8;
            s->op_ty[0] = WF_IR_TY_V128;
            s->op_ty[1] = WF_IR_TY_V128;
            s->op_ty[2] = WF_IR_TY_K8;
            s->imm = wf_ir_vec_pack(WF_VEC_CMPI32, 0u);
            break;
        case WF_IR_OP_VEC_TER:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_V128;
            s->op_ty[1] = WF_IR_TY_V128;
            s->op_ty[2] = WF_IR_TY_K8;
            s->imm = wf_ir_vec_pack(WF_VEC_BLENDD, 0u);
            break;
        case WF_IR_OP_VEC_LOAD:
            s->nops = 2u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_K8;
            s->imm = wf_ir_vec_pack(WF_VEC_LOADD, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_VEC_STORE:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_VOID;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_V128;
            s->op_ty[2] = WF_IR_TY_K8;
            s->imm = wf_ir_vec_pack(WF_VEC_STORED, 0u);
            s->mem_ptr0 = true;
            break;
        case WF_IR_OP_VEC_GATHER:
            s->nops = 3u;
            s->res_ty = WF_IR_TY_V128;
            s->op_ty[0] = WF_IR_TY_PTR;
            s->op_ty[1] = WF_IR_TY_V128;
            s->op_ty[2] = WF_IR_TY_K8;
            s->imm = wf_ir_vec_pack(WF_VEC_GATHERDD, 0u);
            s->small_idx1 = true;
            s->mem_ptr0 = true;
            break;
        default:
            found = false;
            break;
    }
    return found;
}

static void wf_trait_observe_alu(WfTraitEnv* env, uint8_t op, const WfTraitAluSpec* s, WfTraitObs* obs)
{
    uint8_t pat_a[64];
    uint8_t pat_b[64];
    uint8_t pat_r1[64];
    uint8_t pat_ro[64];
    wf_trait_fill_pat(pat_a, 0x11u);
    wf_trait_fill_pat(pat_b, 0x77u);
    wf_trait_fill_pat(pat_r1, 0x33u);
    wf_trait_fill_pat(pat_ro, 0x99u);
    if (s->is_x86_sys)
    {
        // Keep output region [0..15] identical initially, vary input region [16..47] so read dependence is unambiguous.
        memcpy(pat_b, pat_a, 16u);
    }
    if (op == WF_IR_OP_ATOMIC_CAS)
    {
        // Put 1 (sample index 1) in rw0[0..7] and 2 (sample index 3) in rw1[0..7] so exp=1 matches rw0 and misses rw1.
        uint64_t v0 = 1u;
        uint64_t v1 = 2u;
        memcpy(pat_a, &v0, 8u);
        memcpy(pat_b, &v1, 8u);
        memcpy(pat_r1, &v1, 8u);
        memcpy(pat_ro, &v0, 8u);
    }

    // 1. Build a verified base probe, then enumerate small inputs to observe traps, memory writes, traces, and slot effects.
    bool saw_ok = false;
    bool saw_trace = false;
    bool saw_alloc = false;
    bool saw_non_idemp = false;
    uint32_t good_idx[3] = { 0u, 0u, 0u };
    const uint32_t n0 = s->nops >= 1u ? (s->op_ty[0] == WF_IR_TY_I1 || s->op_ty[0] == WF_IR_TY_PTR ? 2u : 8u) : 1u;
    const uint32_t n1 = s->nops >= 2u ? (s->op_ty[1] == WF_IR_TY_PTR || s->op_ty[1] == WF_IR_TY_AGG ? 2u : 8u) : 1u;
    const uint32_t n2 = s->nops >= 3u ? (s->small_len ? 2u : 4u) : 1u;

    // Limit total combinations per op while always covering all edges (0, -1, INT_MIN, NaN, Inf, etc.).
    for (uint32_t i0 = 0u; i0 < n0; i0 += 1u)
    {
        for (uint32_t i1 = 0u; i1 < n1; i1 += 1u)
        {
            for (uint32_t i2 = 0u; i2 < n2; i2 += 1u)
            {
                if (s->nops == 3u && i0 > 2u && i1 > 2u)
                {
                    continue;
                }
                wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
                const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
                const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
                (void)alt0;
                (void)alt1;
                uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                if (s->nops >= 1u)
                {
                    ops[0] = wf_trait_emit_sample(env, s->op_ty[0], i0, false, false, s->fp_kind);
                }
                if (s->nops >= 2u)
                {
                    // For memcpy/memmove, avoid copying rw0->rw0 on the base case by picking i1^1 when both are ptr.
                    const uint32_t j1 = (s->mem_ptr0 && s->mem_ptr1) ? (i1 ^ 1u) : i1;
                    ops[1] = wf_trait_emit_sample(env, s->op_ty[1], j1, s->shift_rhs, s->small_idx1, 0u);
                }
                if (s->nops >= 3u)
                {
                    ops[2] = wf_trait_emit_sample(env, s->op_ty[2], i2, false, s->small_len, 0u);
                }
                const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm,
                                                   s->meta, 0u);
                (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
                wf_trait_finish_single_bb(env);

                if (!obs->verified)
                {
                    obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
                }

                WfTraitOutcome out;
                wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &out);
                if (!out.ok)
                {
                    obs->may_trap = true;
                }
                else
                {
                    if (!saw_ok)
                    {
                        saw_ok = true;
                        good_idx[0] = i0;
                        good_idx[1] = i1;
                        good_idx[2] = i2;
                    }
                    if (out.trace_count != 0u || out.stdout_len != 0u || out.stderr_len != 0u)
                    {
                        saw_trace = true;
                    }
                    if (out.obj_delta != 0u)
                    {
                        saw_alloc = true;
                    }
                    if (memcmp(out.rw0, pat_a, 64u) != 0 || memcmp(out.rw1, pat_r1, 64u) != 0)
                    {
                        obs->writes_mem = true;
                    }
                }
            }
        }
    }

    // 2. Operand slot sensitivity: verify each k < s->nops can change outcome, and each k >= s->nops never does.
    for (uint32_t k = 0u; k < s->nops; k += 1u)
    {
        // Choose a base tuple where slot k is actively exercised (e.g. cond=1 for select op1, cond=0 for select op2,
        // matching exp=1 for atomic.cas op2, active mask=0x1 for load.aligned_page op2, blend mask=0/15 for vec.ter).
        uint32_t base_i[3] = { good_idx[0], good_idx[1], good_idx[2] };
        if (op == WF_IR_OP_FMA)
        {
            base_i[0] = 2u;
            base_i[1] = 3u;
            base_i[2] = 2u;
        }
        else if (op == WF_IR_OP_SELECT)
        {
            base_i[0] = (k == 2u) ? 0u : 1u;
            base_i[1] = 2u;
            base_i[2] = 3u;
        }
        else if (op == WF_IR_OP_ATOMIC_CAS)
        {
            base_i[0] = 0u;
            base_i[1] = 1u;
            base_i[2] = 3u;
        }
        else if (op == WF_IR_OP_LOAD_ALIGNED_PAGE)
        {
            base_i[0] = 0u;
            base_i[1] = (k == 2u) ? 1u : 4u;
            base_i[2] = 0u;
        }
        else if (op == WF_IR_OP_VEC_CMP)
        {
            base_i[0] = 0u;
            base_i[1] = 0u;
            base_i[2] = 1u;
        }
        else if (op == WF_IR_OP_VEC_TER)
        {
            base_i[0] = 0u;
            base_i[1] = 1u;
            base_i[2] = (k == 0u) ? 0u : 1u;
        }
        else if (op == WF_IR_OP_VEC_STORE || op == WF_IR_OP_VEC_GATHER)
        {
            base_i[0] = 0u;
            base_i[1] = 0u;
            base_i[2] = 1u;
        }
        else if (op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE)
        {
            base_i[0] = 0u;
            base_i[1] = 0u;
            base_i[2] = 0u;
        }
        else if (op == WF_IR_OP_MEMSET)
        {
            base_i[0] = 0u;
            base_i[1] = 4u;
            base_i[2] = 0u;
        }
        else if (s->nops == 2u)
        {
            base_i[0] = (s->op_ty[0] == WF_IR_TY_PTR) ? 0u : 4u;
            base_i[1] = (s->op_ty[1] == WF_IR_TY_PTR) ? 1u
                        : (op == WF_IR_OP_VEC_LOAD)   ? 1u
                                                      : (s->shift_rhs || op == WF_IR_OP_FCMP ? 2u : 3u);
        }

        const uint32_t lim = k == 0u ? n0 : k == 1u ? n1 : n2;
        WfTraitOutcome first;
        bool have_first = false;
        for (uint32_t v = 0u; v < lim; v += 1u)
        {
            uint32_t cur_i[3] = { base_i[0], base_i[1], base_i[2] };
            cur_i[k] = v;
            wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
            uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
            if (s->nops >= 1u)
            {
                ops[0] = wf_trait_emit_sample(env, s->op_ty[0], cur_i[0], false, false, s->fp_kind);
            }
            if (s->nops >= 2u)
            {
                const uint32_t j1 = (s->mem_ptr0 && s->mem_ptr1) ? (cur_i[1] ^ 1u) : cur_i[1];
                ops[1] = wf_trait_emit_sample(env, s->op_ty[1], j1, s->shift_rhs, s->small_idx1, 0u);
            }
            if (s->nops >= 3u)
            {
                ops[2] = wf_trait_emit_sample(env, s->op_ty[2], cur_i[2], false, s->small_len, 0u);
            }
            const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
            (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
            wf_trait_finish_single_bb(env);

            WfTraitOutcome cur;
            wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &cur);
            if (!have_first)
            {
                first = cur;
                have_first = true;
            }
            else if (!wf_trait_outcome_eq(&first, &cur))
            {
                obs->slot_affects[k] = true;
            }
        }
    }
    // Probe unused tail slots k in [s->nops .. 2].
    if (s->nops < 3u)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
        uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        if (s->nops >= 1u)
        {
            ops[0] = wf_trait_emit_sample(env, s->op_ty[0], good_idx[0], false, false, s->fp_kind);
        }
        if (s->nops >= 2u)
        {
            const uint32_t j1 = (s->mem_ptr0 && s->mem_ptr1) ? (good_idx[1] ^ 1u) : good_idx[1];
            ops[1] = wf_trait_emit_sample(env, s->op_ty[1], j1, s->shift_rhs, s->small_idx1, 0u);
        }
        const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        wf_trait_probe_tail_slots(env, tid, s->nops, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
    }

    // 3. Memory-read detection: run with pat_a vs pat_b in memory (same SSA inputs) and compare result/dst/trace.
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        if (s->nops >= 1u)
        {
            const uint32_t i0 = (s->mem_ptr0 && s->mem_ptr1) ? 1u : (s->mem_ptr0 ? 0u : good_idx[0]);
            ops[0] = wf_trait_emit_sample(env, s->op_ty[0], i0, false, false, s->fp_kind);
        }
        if (s->nops >= 2u)
        {
            const uint32_t i1 = s->mem_ptr1 ? 0u
                                : (op == WF_IR_OP_LOAD_ALIGNED_PAGE ? 4u
                                   : op == WF_IR_OP_VEC_LOAD        ? 1u
                                                                    : good_idx[1]);
            ops[1] = wf_trait_emit_sample(env, s->op_ty[1], i1, s->shift_rhs, s->small_idx1, 0u);
        }
        if (s->nops >= 3u)
        {
            const uint32_t i2 = (op == WF_IR_OP_VEC_STORE || op == WF_IR_OP_VEC_GATHER) ? 1u : good_idx[2];
            ops[2] = wf_trait_emit_sample(env, s->op_ty[2], i2, false, s->small_len, 0u);
        }
        const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);

        WfTraitOutcome oa;
        WfTraitOutcome ob;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
        wf_trait_run(env, tid, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
        const bool val_diff = oa.ok != ob.ok || oa.err != ob.err || oa.trace_count != ob.trace_count ||
                              memcmp(oa.trace_v0, ob.trace_v0, sizeof(oa.trace_v0)) != 0 ||
                              !wf_trait_val_eq(oa.val_ty, oa.agg_size, oa.val_bytes, oa.val_sh, ob.val_bytes, ob.val_sh);
        const bool dst1_diff = memcmp(oa.rw1, ob.rw1, 64u) != 0;
        const uint32_t wr_len = op == WF_IR_OP_STORE || op == WF_IR_OP_ATOMIC_STORE               ? 8u
                                : op == WF_IR_OP_MEMSET                                           ? 4u
                                : op == WF_IR_OP_AGG_STORE || op == WF_IR_OP_VEC_STORE || s->is_x86_sys ? 16u
                                                                                                        : 0u;
        const bool wr_out_diff = wr_len != 0u && memcmp(oa.rw0, ob.rw0, wr_len) != 0;
        if (val_diff || dst1_diff || wr_out_diff)
        {
            obs->reads_mem = true;
        }
    }
    // Also verify RODATA write trap for direct-pointer ops (op0 == &g_ro0).
    if (s->mem_ptr0)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ops[0] = wf_trait_emit_symaddr(env, env->sym_ro0);
        if (s->nops >= 2u)
        {
            const uint32_t r1 = (op == WF_IR_OP_ATOMIC_CAS || op == WF_IR_OP_VEC_LOAD) ? 1u : 0u;
            ops[1] = wf_trait_emit_sample(env, s->op_ty[1], r1, s->shift_rhs, s->small_idx1, 0u);
        }
        if (s->nops >= 3u)
        {
            const uint32_t r2 = op == WF_IR_OP_ATOMIC_CAS                                ? 3u
                                : (op == WF_IR_OP_VEC_STORE || op == WF_IR_OP_VEC_GATHER) ? 1u
                                                                                          : 0u;
            ops[2] = wf_trait_emit_sample(env, s->op_ty[2], r2, false, s->small_len, 0u);
        }
        const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);

        WfTraitOutcome oro;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oro);
        if (!oro.ok && oro.err == WF_INTERP_ERR_RO_WRITE)
        {
            obs->writes_mem = true;
        }
    }

    // 4. Back-to-back idempotency check for purity.
    if (saw_ok && !obs->reads_mem && !obs->writes_mem && !saw_trace && !saw_alloc)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        uint32_t ops[3] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        if (s->nops >= 1u)
        {
            ops[0] = wf_trait_emit_sample(env, s->op_ty[0], good_idx[0], false, false, s->fp_kind);
        }
        if (s->nops >= 2u)
        {
            ops[1] = wf_trait_emit_sample(env, s->op_ty[1], good_idx[1], s->shift_rhs, s->small_idx1, 0u);
        }
        if (s->nops >= 3u)
        {
            ops[2] = wf_trait_emit_sample(env, s->op_ty[2], good_idx[2], false, s->small_len, 0u);
        }
        const uint32_t t0 = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
        const uint32_t t1 = wf_trait_emit(env, op, s->res_ty, s->flags, ops[0], ops[1], ops[2], s->imm, s->meta, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);

        WfTraitOutcome o;
        wf_trait_run(env, t0, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
        const WfInterpVal* const v0 = &env->st.val_stack[t0];
        const WfInterpVal* const v1 = &env->st.val_stack[t1];
        if (!o.ok || o.obj_delta != 0u ||
            !wf_trait_val_eq(v0->ty, v0->agg_size, v0->v.bytes, v0->sh, v1->v.bytes, v1->sh))
        {
            saw_non_idemp = true;
        }
    }
    obs->pure = !obs->reads_mem && !obs->writes_mem && !saw_trace && !saw_alloc && !saw_non_idemp;

    // 5. Commutativity check: only possible when 2 operands share a symmetric type, and op(a, b) == op(b, a) for all pairs.
    if (s->nops == 2u && s->op_ty[0] == s->op_ty[1])
    {
        bool all_comm = true;
        for (uint32_t i0 = 0u; i0 < n0 && all_comm; i0 += 1u)
        {
            for (uint32_t i1 = i0 + 1u; i1 < n1 && all_comm; i1 += 1u)
            {
                wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
                const uint32_t va = wf_trait_emit_sample(env, s->op_ty[0], i0, s->shift_rhs, false, s->fp_kind);
                const uint32_t vb = wf_trait_emit_sample(env, s->op_ty[1], i1, s->shift_rhs, false, s->fp_kind);
                const uint32_t tid = wf_trait_emit(env, op, s->res_ty, s->flags, va, vb, BUSTER_WF_IR_VAL_NONE, s->imm,
                                                   s->meta, 0u);
                (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
                wf_trait_finish_single_bb(env);

                WfTraitOutcome oab;
                wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oab);
                env->mod.funcs[env->probe_fi].insts[tid].op0 = vb;
                env->mod.funcs[env->probe_fi].insts[tid].op1 = va;
                WfTraitOutcome oba;
                wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oba);
                if (!wf_trait_outcome_eq(&oab, &oba))
                {
                    all_comm = false;
                }
            }
        }
        obs->commutative = all_comm;
    }
    obs->observed = true;
}

static void wf_trait_observe_special(WfTraitEnv* env, uint8_t op, WfTraitObs* obs)
{
    uint8_t pat_a[64];
    uint8_t pat_b[64];
    uint8_t pat_r1[64];
    uint8_t pat_ro[64];
    wf_trait_fill_pat(pat_a, 0x11u);
    wf_trait_fill_pat(pat_b, 0x77u);
    wf_trait_fill_pat(pat_r1, 0x33u);
    wf_trait_fill_pat(pat_ro, 0x99u);

    if (op == WF_IR_OP_INVALID || op == WF_IR_OP_SSA_READ)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t tid = wf_trait_emit(env, op, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        WfTraitOutcome o;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
        obs->invalid_ir = !o.ok && o.err == WF_INTERP_ERR_INVALID_IR;
        obs->verified = true;
        obs->observed = true;
    }
    else if (op == WF_IR_OP_NOP || op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST || op == WF_IR_OP_SYMADDR ||
             op == WF_IR_OP_BLOCKADDR || op == WF_IR_OP_UNDEF || op == WF_IR_OP_FENCE || op == WF_IR_OP_INLINE_ASM ||
             op == WF_IR_OP_X86_NUL)
    {
        const uint8_t rty = op == WF_IR_OP_ICONST || op == WF_IR_OP_X86_NUL ? WF_IR_TY_I64
                            : op == WF_IR_OP_FCONST ? WF_IR_TY_F64
                            : op == WF_IR_OP_SYMADDR || op == WF_IR_OP_BLOCKADDR ? WF_IR_TY_PTR
                            : op == WF_IR_OP_UNDEF ? WF_IR_TY_I64
                                                   : WF_IR_TY_VOID;
        const uint16_t fl = op == WF_IR_OP_FENCE ? wf_ir_pack_mo(WF_IR_MO_SEQ_CST)
                            : op == WF_IR_OP_INLINE_ASM ? BUSTER_WF_IR_F_VOLATILE
                                                        : 0u;
        const uint64_t imm = op == WF_IR_OP_ICONST ? UINT64_C(42)
                             : op == WF_IR_OP_FCONST ? UINT64_C(0x3FF0000000000000)
                             : op == WF_IR_OP_SYMADDR ? wf_ir_aux_pack(env->sym_rw0, 0u)
                             : op == WF_IR_OP_BLOCKADDR ? wf_ir_aux_pack(1u, 0u)
                             : op == WF_IR_OP_X86_NUL ? (uint64_t)WF_X86_FS0
                                                      : 0u;
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
        const uint32_t tid = wf_trait_emit(env, op, rty, fl, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, imm, 0u, 0u);
        const uint32_t tid2 = wf_trait_emit(env, op, rty, fl, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                            BUSTER_WF_IR_VAL_NONE, imm, 0u, 0u);
        if (op == WF_IR_OP_BLOCKADDR)
        {
            (void)wf_trait_emit(env, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(1u, 0u), 0u, 0u);
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = fn->inst_count;
            fn->blocks[0].succ_off = 0u;
            fn->blocks[0].succ_count = 1u;
            fn->succs[0] = 1u;
            fn->succ_count = 1u;
            fn->blocks[1].inst_off = fn->inst_count;
            (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
            fn->blocks[1].inst_count = 1u;
            fn->blocks[1].pred_off = 0u;
            fn->blocks[1].pred_count = 1u;
            fn->blocks[1].flags = BUSTER_WF_BB_ADDR_TAKEN;
            fn->preds[0] = 0u;
            fn->pred_count = 1u;
            fn->block_count = 2u;
            fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
        }
        else
        {
            (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
            wf_trait_finish_single_bb(env);
        }
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
        WfTraitOutcome oa;
        WfTraitOutcome ob;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
        const WfInterpVal v0 = env->st.val_stack[tid];
        const WfInterpVal v1 = env->st.val_stack[tid2];
        wf_trait_run(env, tid, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
        obs->may_trap = !oa.ok;
        obs->writes_mem = memcmp(oa.rw0, pat_a, 64u) != 0 || memcmp(oa.rw1, pat_r1, 64u) != 0;
        obs->reads_mem = !wf_trait_val_eq(oa.val_ty, oa.agg_size, oa.val_bytes, oa.val_sh, ob.val_bytes, ob.val_sh) ||
                         oa.trace_count != ob.trace_count;
        const bool idemp = wf_trait_val_eq(v0.ty, v0.agg_size, v0.v.bytes, v0.sh, v1.v.bytes, v1.sh);
        obs->pure = oa.ok && oa.trace_count == 0u && oa.obj_delta == 0u && !obs->reads_mem && !obs->writes_mem && idemp;
        wf_trait_probe_tail_slots(env, tid, 0u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        if (op == WF_IR_OP_X86_NUL)
        {
            // Qualify x86.nul's WF_IR_TR_VOLATILE contract (#6400): wf_opt_interp computes the exact same %fs:0 value
            // with zero trace events regardless of BUSTER_WF_IR_F_VOLATILE (volatile here is a verifier flag-legality
            // and B2 root-retention contract, not an interpreter trace side effect). Confirm the verifier accepts the
            // volatile flag on x86.nul and rejects it on a non-volatile opcode (iconst).
            fn->insts[tid].flags = BUSTER_WF_IR_F_VOLATILE;
            fn->insts[tid2].flags = BUSTER_WF_IR_F_VOLATILE;
            const bool vol_ok = wf_trait_verify_current(env, "x86.nul.volatile");
            WfTraitOutcome ov;
            wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &ov);
            fn->insts[tid].flags = 0u;
            fn->insts[tid2].flags = 0u;
            fn->insts[alt0].flags = BUSTER_WF_IR_F_VOLATILE;
            const WfOptVerifyResult neg_vr = wf_opt_verify_module(&env->vscratch, &env->mod);
            fn->insts[alt0].flags = 0u;
            obs->verified = obs->verified && vol_ok;
            obs->may_trap = obs->may_trap || !ov.ok;
            obs->volatile_allowed = vol_ok && ov.ok && ov.trace_count == 0u && wf_trait_outcome_eq(&oa, &ov) &&
                                    !neg_vr.ok && neg_vr.err == WF_VERIFY_ERR_FLAGS;
        }
        obs->observed = true;
    }
    else if (op == WF_IR_OP_PARAM)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t tid = wf_trait_emit(env, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, "param");
        WfInterpVal a0 = { 0 };
        WfInterpVal a1 = { 0 };
        a0.ty = WF_IR_TY_I64;
        a0.v.u64 = 10u;
        a1.ty = WF_IR_TY_I64;
        a1.v.u64 = 20u;
        WfTraitOutcome o0;
        WfTraitOutcome o1;
        WfTraitOutcome om;
        wf_trait_run(env, tid, &a0, 1u, pat_a, pat_r1, pat_ro, &o0);
        wf_trait_run(env, tid, &a1, 1u, pat_a, pat_r1, pat_ro, &o1);
        wf_trait_run(env, tid, &a0, 1u, pat_b, pat_r1, pat_ro, &om);
        obs->may_trap = !o0.ok || !o1.ok;
        obs->writes_mem = memcmp(o0.rw0, pat_a, 64u) != 0;
        obs->reads_mem = !wf_trait_val_eq(o0.val_ty, 0u, o0.val_bytes, o0.val_sh, om.val_bytes, om.val_sh);
        // PARAM depends on caller frame entry args even with 0 SSA operands, so it is not pure.
        obs->frame_dep = !wf_trait_val_eq(o0.val_ty, 0u, o0.val_bytes, o0.val_sh, o1.val_bytes, o1.val_sh);
        obs->pure = !obs->frame_dep && !obs->reads_mem && !obs->writes_mem;
        // Probe op0/op1/op2 slots directly in interp.
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
        const uint32_t pid = wf_trait_emit(env, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        wf_trait_probe_tail_slots(env, pid, 0u, alt0, alt1, &a0, 1u, pat_a, pat_r1, pat_ro, obs);
        obs->observed = true;
    }
    else if (op == WF_IR_OP_ALLOCA)
    {
        // Static alloca (op0 == VAL_NONE): check allocation side effect & non-idempotency (two allocas give p0 != p1).
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(8));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(16));
        const uint32_t a0 = wf_trait_emit(env, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                          BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(16u, 8u), 0u, 0u);
        const uint32_t a1 = wf_trait_emit(env, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                          BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(16u, 8u), 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, "alloca");
        WfTraitOutcome o;
        wf_trait_run(env, a0, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
        const bool distinct = env->st.val_stack[a0].v.u64 != env->st.val_stack[a1].v.u64;
        obs->slot_optional0 = o.ok;
        obs->may_trap = !o.ok;
        obs->writes_mem = memcmp(o.rw0, pat_a, 64u) != 0;
        obs->pure = o.obj_delta == 0u && !distinct;
        wf_trait_probe_tail_slots(env, a0, 1u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        // Dynamic alloca (op0 = 8 vs 16): accessing byte [8..15] traps OOB for size=8 and succeeds for size=16.
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        const uint32_t sz8 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 8u);
        const uint32_t sz16 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 16u);
        const uint32_t da = wf_trait_emit(env, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, sz8, BUSTER_WF_IR_VAL_NONE,
                                          BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 8u), 0u, 0u);
        const uint32_t p8 = wf_trait_emit(env, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, da, sz8, BUSTER_WF_IR_VAL_NONE, 0u,
                                          0u, 0u);
        (void)wf_trait_emit(env, WF_IR_OP_STORE, WF_IR_TY_VOID, 0u, p8, sz8, BUSTER_WF_IR_VAL_NONE, 0u,
                            wf_ir_meta_pack(8u, 0u), 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        WfTraitOutcome d8;
        WfTraitOutcome d16;
        wf_trait_run(env, da, NULL, 0u, pat_a, pat_r1, pat_ro, &d8);
        env->mod.funcs[env->probe_fi].insts[da].op0 = sz16;
        wf_trait_run(env, da, NULL, 0u, pat_a, pat_r1, pat_ro, &d16);
        obs->slot_affects[0] = !d8.ok && d8.err == WF_INTERP_ERR_OOB && d16.ok;
        obs->observed = true;
    }
    else if (op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        // bb0: param 0, cmp == 0, cond_br bb1#0, bb2#0
        const uint32_t p0 = wf_trait_emit(env, WF_IR_OP_PARAM, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                          BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t z = wf_trait_emit_iconst(env, WF_IR_TY_I64, 0u);
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(222));
        const uint32_t cmp = wf_trait_emit(env, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, p0, z, BUSTER_WF_IR_VAL_NONE,
                                           WF_IR_ICMP_EQ, 0u, 0u);
        (void)wf_trait_emit(env, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cmp, 1u, 2u, wf_ir_aux_pack(0u, 0u), 0u, 0u);
        fn->blocks[0].inst_off = 0u;
        fn->blocks[0].inst_count = fn->inst_count;
        fn->blocks[0].succ_off = 0u;
        fn->blocks[0].succ_count = 2u;
        fn->succs[0] = 1u;
        fn->succs[1] = 2u;
        // bb1: br bb3#0
        fn->blocks[1].inst_off = fn->inst_count;
        (void)wf_trait_emit(env, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                            BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(3u, 0u), 0u, 0u);
        fn->blocks[1].inst_count = 1u;
        fn->blocks[1].pred_off = 0u;
        fn->blocks[1].pred_count = 1u;
        fn->preds[0] = 0u;
        fn->blocks[1].succ_off = 2u;
        fn->blocks[1].succ_count = 1u;
        fn->succs[2] = 3u;
        // bb2: br bb3#1
        fn->blocks[2].inst_off = fn->inst_count;
        (void)wf_trait_emit(env, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                            BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(3u, 1u), 0u, 0u);
        fn->blocks[2].inst_count = 1u;
        fn->blocks[2].pred_off = 1u;
        fn->blocks[2].pred_count = 1u;
        fn->preds[1] = 0u;
        fn->blocks[2].succ_off = 3u;
        fn->blocks[2].succ_count = 1u;
        fn->succs[3] = 3u;
        // bb3: phi2/phi, ret
        fn->blocks[3].inst_off = fn->inst_count;
        fn->blocks[3].phi_count = 1u;
        uint32_t phi_id = 0u;
        if (op == WF_IR_OP_PHI2)
        {
            phi_id = wf_trait_emit(env, WF_IR_OP_PHI2, WF_IR_TY_I64, 0u, alt0, alt1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }
        else
        {
            fn->phi_args[0] = alt0;
            fn->phi_args[1] = alt1;
            fn->phi_arg_count = 2u;
            phi_id = wf_trait_emit(env, WF_IR_OP_PHI, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                   BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 2u), 0u, 0u);
        }
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        fn->blocks[3].inst_count = 2u;
        fn->blocks[3].pred_off = 2u;
        fn->blocks[3].pred_count = 2u;
        fn->preds[2] = 1u;
        fn->preds[3] = 2u;
        fn->pred_count = 4u;
        fn->succ_count = 4u;
        fn->block_count = 4u;
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
        obs->is_special_uses = true;
        WfInterpVal a0 = { 0 };
        WfInterpVal a1 = { 0 };
        a0.ty = WF_IR_TY_I64;
        a0.v.u64 = 0u;
        a1.ty = WF_IR_TY_I64;
        a1.v.u64 = 1u;
        WfTraitOutcome o0;
        WfTraitOutcome o1;
        WfTraitOutcome om;
        wf_trait_run(env, phi_id, &a0, 1u, pat_a, pat_r1, pat_ro, &o0);
        wf_trait_run(env, phi_id, &a1, 1u, pat_a, pat_r1, pat_ro, &o1);
        wf_trait_run(env, phi_id, &a0, 1u, pat_b, pat_r1, pat_ro, &om);
        obs->may_trap = !o0.ok || !o1.ok;
        obs->writes_mem = memcmp(o0.rw0, pat_a, 64u) != 0;
        obs->reads_mem = !wf_trait_val_eq(o0.val_ty, 0u, o0.val_bytes, o0.val_sh, om.val_bytes, om.val_sh);
        obs->pure = o0.ok && o1.ok && o0.trace_count == 0u && o0.obj_delta == 0u && !obs->reads_mem && !obs->writes_mem;
        wf_trait_probe_tail_slots(env, phi_id, op == WF_IR_OP_PHI2 ? 2u : 0u, alt0, alt1, &a0, 1u, pat_a, pat_r1,
                                  pat_ro, obs);
        obs->observed = true;
    }
    else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND)
    {
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, false);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        const uint32_t arg = wf_trait_emit_iconst(env, WF_IR_TY_I64, 7u);
        const uint32_t fn_rw = wf_trait_emit_symaddr(env, env->sym_callee_rw);
        const uint32_t fn_alt = wf_trait_emit_symaddr(env, env->sym_callee_alt);
        fn->call_args[0] = arg;
        fn->call_arg_count = 1u;
        fn->call_site_count = 1u;
        const uint32_t op0 = op == WF_IR_OP_CALL_IND ? fn_rw : BUSTER_WF_IR_VAL_NONE;
        const uint32_t alias_id = op == WF_IR_OP_CALL_IND ? 0u : env->sym_callee_rw;
        const uint32_t tid = wf_trait_emit(env, op, WF_IR_TY_I64, 0u, op0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                           wf_ir_aux_pack(0u, 1u), 0u, alias_id);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
        obs->is_special_uses = true;
        WfTraitOutcome oa;
        WfTraitOutcome ob;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
        wf_trait_run(env, tid, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
        obs->may_trap = !oa.ok || !ob.ok;
        obs->writes_mem = memcmp(oa.rw0, pat_a, 64u) != 0;
        obs->reads_mem = !wf_trait_val_eq(oa.val_ty, 0u, oa.val_bytes, oa.val_sh, ob.val_bytes, ob.val_sh);
        obs->pure = !obs->reads_mem && !obs->writes_mem && oa.trace_count == 0u;
        if (op == WF_IR_OP_CALL_IND)
        {
            fn->insts[tid].op0 = fn_alt;
            WfTraitOutcome oalt;
            wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oalt);
            obs->slot_affects[0] = !wf_trait_outcome_eq(&oa, &oalt);
            fn->insts[tid].op0 = fn_rw;
            wf_trait_probe_tail_slots(env, tid, 1u, fn_rw, fn_alt, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        }
        else
        {
            wf_trait_probe_tail_slots(env, tid, 0u, fn_rw, fn_alt, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        }
        obs->observed = true;
    }
    else if (op == WF_IR_OP_SYSCALL)
    {
        // Linux FUTEX (202) WAKE_OP_PRIVATE (5 | 128) with FUTEX_OP_ADD 1 on uaddr2 (&g_rw0): reads &g_rw0,
        // increments its first 32-bit word, writes it back, and emits WF_TRACE_SYSCALL.
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, false);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        const uint32_t s_num = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(202));
        const uint32_t p_u1 = wf_trait_emit_symaddr(env, env->sym_rw1);
        const uint32_t a_u1 = wf_trait_emit(env, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, p_u1, BUSTER_WF_IR_VAL_NONE,
                                            BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t s_op = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(5 | 128));
        const uint32_t s_z = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0));
        const uint32_t p_u2 = wf_trait_emit_symaddr(env, env->sym_rw0);
        const uint32_t a_u2 = wf_trait_emit(env, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, p_u2, BUSTER_WF_IR_VAL_NONE,
                                            BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t p_ro = wf_trait_emit_symaddr(env, env->sym_ro0);
        const uint32_t a_ro = wf_trait_emit(env, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, p_ro, BUSTER_WF_IR_VAL_NONE,
                                            BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t s_val3 = wf_trait_emit_iconst(env, WF_IR_TY_I64, (UINT64_C(1) << 28) | (UINT64_C(1) << 12));
        fn->call_args[0] = s_num;
        fn->call_args[1] = a_u1;
        fn->call_args[2] = s_op;
        fn->call_args[3] = s_z;
        fn->call_args[4] = s_z;
        fn->call_args[5] = a_u2;
        fn->call_args[6] = s_val3;
        fn->call_arg_count = 7u;
        fn->call_site_count = 1u;
        const uint32_t tid = wf_trait_emit(env, WF_IR_OP_SYSCALL, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 7u), 0u,
                                           0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, "syscall");
        obs->is_special_uses = true;
        WfTraitOutcome oa;
        WfTraitOutcome ob;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
        wf_trait_run(env, tid, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
        uint32_t in_a = 0u;
        uint32_t in_b = 0u;
        uint32_t out_a = 0u;
        uint32_t out_b = 0u;
        memcpy(&in_a, pat_a, 4u);
        memcpy(&in_b, pat_b, 4u);
        memcpy(&out_a, oa.rw0, 4u);
        memcpy(&out_b, ob.rw0, 4u);
        const bool tail_ok = memcmp(oa.rw0 + 4u, pat_a + 4u, 60u) == 0 && memcmp(ob.rw0 + 4u, pat_b + 4u, 60u) == 0;
        // Also confirm writing uaddr2 into RODATA (&g_ro0) traps WF_INTERP_ERR_RO_WRITE.
        fn->call_args[5] = a_ro;
        WfTraitOutcome oro;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &oro);
        fn->call_args[5] = a_u2;
        obs->may_trap = !oa.ok || !ob.ok;
        obs->writes_mem = oa.ok && ob.ok && out_a != in_a && out_b != in_b && tail_ok && !oro.ok &&
                          oro.err == WF_INTERP_ERR_RO_WRITE;
        obs->reads_mem = oa.ok && ob.ok && out_a == in_a + 1u && out_b == in_b + 1u && out_a != out_b && tail_ok;
        obs->pure = !obs->reads_mem && !obs->writes_mem && oa.trace_count == 0u;
        wf_trait_probe_tail_slots(env, tid, 0u, s_num, s_z, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        obs->observed = true;
    }
    else if (op == WF_IR_OP_VA_START || op == WF_IR_OP_VA_ARG || op == WF_IR_OP_VA_COPY || op == WF_IR_OP_VA_END)
    {
        uint8_t va_a[64];
        uint8_t va_b[64];
        uint8_t va_ro[64];
        wf_trait_fill_va(va_a, 1u);
        wf_trait_fill_va(va_b, 2u);
        wf_trait_fill_va(va_ro, 1u);
        WfInterpVal vargs[3];
        memset(vargs, 0, sizeof(vargs));
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            vargs[i].ty = WF_IR_TY_I64;
            vargs[i].v.u64 = 100u * (i + 1u);
        }
        const uint8_t rty = op == WF_IR_OP_VA_ARG ? WF_IR_TY_I64 : WF_IR_TY_VOID;
        const uint64_t imm = op == WF_IR_OP_VA_ARG ? wf_ir_aux_pack(8u, 8u) : 0u;
        wf_trait_probe_begin(env, WF_IR_TY_VOID, true, true);
        const uint32_t p0 = wf_trait_emit_symaddr(env, env->sym_rw0);
        const uint32_t p1 = wf_trait_emit_symaddr(env, env->sym_rw1);
        const uint32_t pro = wf_trait_emit_symaddr(env, env->sym_ro0);
        const uint32_t op1 = op == WF_IR_OP_VA_COPY ? p1 : BUSTER_WF_IR_VAL_NONE;
        const uint32_t tid = wf_trait_emit(env, op, rty, 0u, p0, op1, BUSTER_WF_IR_VAL_NONE, imm, 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);

        WfTraitOutcome oa;
        WfTraitOutcome ob;
        if (op == WF_IR_OP_VA_COPY)
        {
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_a, va_b, &oa);
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_b, va_b, &ob);
            obs->writes_mem = memcmp(oa.rw0, pat_a, 64u) != 0;
            obs->reads_mem = memcmp(oa.rw0, ob.rw0, 64u) != 0;
            // Probe op0 (dst: p0 vs p1), op1 (src: p1 holding va_a vs pro holding va_b), RODATA write trap, and swap.
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p1;
            WfTraitOutcome odst;
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_a, va_b, &odst);
            obs->slot_affects[0] = !wf_trait_outcome_eq(&oa, &odst);
            env->mod.funcs[env->probe_fi].insts[tid].op0 = pro;
            WfTraitOutcome oro;
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_a, va_b, &oro);
            if (!oro.ok && oro.err == WF_INTERP_ERR_RO_WRITE)
            {
                obs->writes_mem = true;
            }
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p0;
            env->mod.funcs[env->probe_fi].insts[tid].op1 = pro;
            WfTraitOutcome osrc;
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_a, va_b, &osrc);
            obs->slot_affects[1] = !wf_trait_outcome_eq(&oa, &osrc);
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p1;
            env->mod.funcs[env->probe_fi].insts[tid].op1 = p0;
            WfTraitOutcome osw;
            wf_trait_run(env, tid, vargs, 3u, pat_a, va_a, va_b, &osw);
            obs->commutative = wf_trait_outcome_eq(&oa, &osw);
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p0;
            env->mod.funcs[env->probe_fi].insts[tid].op1 = p1;
            wf_trait_probe_tail_slots(env, tid, 2u, p0, p1, vargs, 3u, pat_a, va_a, va_b, obs);
        }
        else
        {
            wf_trait_run(env, tid, vargs, 3u, va_a, va_b, va_ro, &oa);
            wf_trait_run(env, tid, vargs, 3u, va_b, va_b, va_ro, &ob);
            obs->writes_mem = memcmp(oa.rw0, va_a, 64u) != 0;
            if (op == WF_IR_OP_VA_ARG)
            {
                obs->reads_mem = !wf_trait_val_eq(oa.val_ty, 0u, oa.val_bytes, oa.val_sh, ob.val_bytes, ob.val_sh);
            }
            else if (op == WF_IR_OP_VA_START)
            {
                // Observe VA_START's implicit frame dependency directly: changing the current frame's fixed
                // parameter count alters the initialized va_list state written to op0 with identical SSA operands.
                WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
                const uint32_t saved_pc = fn->param_count;
                fn->param_count = saved_pc == 0u ? 1u : 0u;
                WfTraitOutcome ofrm;
                wf_trait_run(env, tid, vargs, 3u, va_a, va_b, va_ro, &ofrm);
                fn->param_count = saved_pc;
                obs->frame_dep = oa.ok && ofrm.ok && memcmp(oa.rw0, ofrm.rw0, 64u) != 0;
            }
            // Probe op0 (&g_rw0 vs &g_rw1).
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p1;
            WfTraitOutcome o1;
            wf_trait_run(env, tid, vargs, 3u, va_a, va_b, va_ro, &o1);
            obs->slot_affects[0] = !wf_trait_outcome_eq(&oa, &o1);
            // Probe RODATA write trap.
            env->mod.funcs[env->probe_fi].insts[tid].op0 = pro;
            WfTraitOutcome oro;
            wf_trait_run(env, tid, vargs, 3u, va_a, va_b, va_ro, &oro);
            if (!oro.ok && oro.err == WF_INTERP_ERR_RO_WRITE)
            {
                obs->writes_mem = true;
            }
            env->mod.funcs[env->probe_fi].insts[tid].op0 = p0;
            wf_trait_probe_tail_slots(env, tid, 1u, p0, p1, vargs, 3u, va_a, va_b, va_ro, obs);
            // Uninitialized alloca check: VA_END and VA_ARG read va_list (trapping UNDEF_USE); VA_START only writes.
            wf_trait_probe_begin(env, WF_IR_TY_VOID, true, true);
            const uint32_t ua = wf_trait_emit(env, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                              BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(32u, 8u), 0u,
                                              0u);
            const uint32_t ut = wf_trait_emit(env, op, rty, 0u, ua, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, imm,
                                              0u, 0u);
            (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
            wf_trait_finish_single_bb(env);
            WfTraitOutcome ou;
            wf_trait_run(env, ut, vargs, 3u, va_a, va_b, va_ro, &ou);
            if (!ou.ok && ou.err == WF_INTERP_ERR_UNDEF_USE)
            {
                obs->reads_mem = true;
            }
        }
        obs->may_trap = !oa.ok;
        obs->pure = !obs->reads_mem && !obs->writes_mem && !obs->frame_dep;
        obs->observed = true;
    }
    else if (op == WF_IR_OP_BR || op == WF_IR_OP_COND_BR || op == WF_IR_OP_BR_TABLE || op == WF_IR_OP_INDIRECT_BR ||
             op == WF_IR_OP_RET || op == WF_IR_OP_UNREACHABLE)
    {
        wf_trait_probe_begin(env, WF_IR_TY_I64, false, true);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 11u);
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 22u);
        uint32_t tid = 0u;
        if (op == WF_IR_OP_RET)
        {
            tid = wf_trait_emit_ret(env, alt0);
            wf_trait_finish_single_bb(env);
            obs->verified = wf_trait_verify_current(env, "ret");
            WfTraitOutcome o0;
            WfTraitOutcome o1;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o0);
            fn->insts[tid].op0 = alt1;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o1);
            obs->slot_affects[0] = o0.ok && o1.ok && o0.ret_u64 != o1.ret_u64;
            fn->insts[tid].op0 = alt0;
            wf_trait_probe_tail_slots(env, tid, 1u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
            // Void ret with op0 = VAL_NONE confirms optional op0.
            wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
            (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
            wf_trait_finish_single_bb(env);
            WfTraitOutcome ov;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &ov);
            obs->slot_optional0 = ov.ok;
            obs->may_trap = !o0.ok || !ov.ok;
        }
        else if (op == WF_IR_OP_UNREACHABLE)
        {
            tid = wf_trait_emit(env, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            wf_trait_finish_single_bb(env);
            obs->verified = wf_trait_verify_current(env, "unreachable");
            WfTraitOutcome o;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
            obs->may_trap = !o.ok && o.err != WF_INTERP_ERR_UNREACHABLE;
            wf_trait_probe_tail_slots(env, tid, 0u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        }
        else if (op == WF_IR_OP_BR)
        {
            tid = wf_trait_emit(env, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(1u, 0u), 0u, 0u);
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = fn->inst_count;
            fn->blocks[0].succ_off = 0u;
            fn->blocks[0].succ_count = 1u;
            fn->succs[0] = 1u;
            fn->succ_count = 1u;
            fn->blocks[1].inst_off = fn->inst_count;
            const uint32_t c1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 101u);
            (void)wf_trait_emit_ret(env, c1);
            fn->blocks[1].inst_count = 2u;
            fn->blocks[1].pred_off = 0u;
            fn->blocks[1].pred_count = 1u;
            fn->preds[0] = 0u;
            fn->pred_count = 1u;
            fn->block_count = 2u;
            obs->verified = wf_trait_verify_current(env, "br");
            WfTraitOutcome o;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
            obs->may_trap = !o.ok;
            wf_trait_probe_tail_slots(env, tid, 0u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        }
        else
        {
            // COND_BR, BR_TABLE, INDIRECT_BR: 3-block fanout to bb1 (returns 101) and bb2 (returns 202).
            uint32_t v0 = 0u;
            uint32_t v1 = 0u;
            if (op == WF_IR_OP_COND_BR)
            {
                v0 = wf_trait_emit_iconst(env, WF_IR_TY_I1, 0u);
                v1 = wf_trait_emit_iconst(env, WF_IR_TY_I1, 1u);
                tid = wf_trait_emit(env, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, v0, 1u, 2u, wf_ir_aux_pack(0u, 0u), 0u,
                                    0u);
                obs->is_cfg_op12 = true;
            }
            else if (op == WF_IR_OP_BR_TABLE)
            {
                v0 = wf_trait_emit_iconst(env, WF_IR_TY_I32, 0u);
                v1 = wf_trait_emit_iconst(env, WF_IR_TY_I32, 1u);
                fn->switch_cases[0].value = 0;
                fn->switch_cases[0].target_bb = 1u;
                fn->switch_cases[0].edge_ord = 0u;
                fn->switch_case_count = 1u;
                tid = wf_trait_emit(env, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u, v0, 2u, 0u, wf_ir_aux_pack(0u, 1u), 0u,
                                    0u);
                obs->is_cfg_op12 = true;
            }
            else
            {
                v0 = wf_trait_emit(env, WF_IR_OP_BLOCKADDR, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(1u, 0u), 0u, 0u);
                v1 = wf_trait_emit(env, WF_IR_OP_BLOCKADDR, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(2u, 0u), 0u, 0u);
                fn->ind_targets[0].target_bb = 1u;
                fn->ind_targets[0].edge_ord = 0u;
                fn->ind_targets[1].target_bb = 2u;
                fn->ind_targets[1].edge_ord = 0u;
                fn->ind_target_count = 2u;
                tid = wf_trait_emit(env, WF_IR_OP_INDIRECT_BR, WF_IR_TY_VOID, 0u, v0, BUSTER_WF_IR_VAL_NONE,
                                    BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 2u), 0u, 0u);
                fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = fn->inst_count;
            fn->blocks[0].succ_off = 0u;
            fn->blocks[0].succ_count = 2u;
            fn->succs[0] = op == WF_IR_OP_BR_TABLE ? 2u : 1u;
            fn->succs[1] = op == WF_IR_OP_BR_TABLE ? 1u : 2u;
            fn->succ_count = 2u;
            fn->blocks[1].inst_off = fn->inst_count;
            const uint32_t c1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 101u);
            (void)wf_trait_emit_ret(env, c1);
            fn->blocks[1].inst_count = 2u;
            fn->blocks[1].pred_off = 0u;
            fn->blocks[1].pred_count = 1u;
            fn->blocks[1].flags = op == WF_IR_OP_INDIRECT_BR ? BUSTER_WF_BB_ADDR_TAKEN : 0u;
            fn->preds[0] = 0u;
            fn->blocks[2].inst_off = fn->inst_count;
            const uint32_t c2 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 202u);
            (void)wf_trait_emit_ret(env, c2);
            fn->blocks[2].inst_count = 2u;
            fn->blocks[2].pred_off = 1u;
            fn->blocks[2].pred_count = 1u;
            fn->blocks[2].flags = op == WF_IR_OP_INDIRECT_BR ? BUSTER_WF_BB_ADDR_TAKEN : 0u;
            fn->preds[1] = 0u;
            fn->pred_count = 2u;
            fn->block_count = 3u;
            obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
            WfTraitOutcome o0;
            WfTraitOutcome o1;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o0);
            fn->insts[tid].op0 = v1;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o1);
            obs->may_trap = !o0.ok || !o1.ok;
            obs->slot_affects[0] = o0.ok && o1.ok && o0.ret_u64 != o1.ret_u64;
            fn->insts[tid].op0 = v0;
            if (!obs->is_cfg_op12)
            {
                wf_trait_probe_tail_slots(env, tid, 1u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
            }
        }
        // Control-flow terminators are never pure.
        obs->pure = false;
        obs->observed = true;
    }
    else if (op == WF_IR_OP_VEC_MASK || op == WF_IR_OP_VEC_SCATTER)
    {
        // vec.mask must immediately precede vec.scatter (WF_VERIFY_ERR_SCATTER_PAIR).
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, true);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        const uint32_t p0 = wf_trait_emit_symaddr(env, env->sym_rw0);
        const uint32_t p1 = wf_trait_emit_symaddr(env, env->sym_rw1);
        const uint32_t pro = wf_trait_emit_symaddr(env, env->sym_ro0);
        const uint32_t idx0 = wf_trait_emit_sample(env, WF_IR_TY_V128, 0u, false, true, 0u);
        const uint32_t idx1 = wf_trait_emit_sample(env, WF_IR_TY_V128, 2u, false, true, 0u);
        const uint32_t d0 = wf_trait_emit_sample(env, WF_IR_TY_V128, 0u, false, false, 0u);
        const uint32_t d1 = wf_trait_emit_sample(env, WF_IR_TY_V128, 1u, false, false, 0u);
        const uint32_t m0 = wf_trait_emit_iconst(env, WF_IR_TY_K8, 0u);
        const uint32_t m15 = wf_trait_emit_iconst(env, WF_IR_TY_K8, 15u);
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
        const uint32_t mid = wf_trait_emit(env, WF_IR_OP_VEC_MASK, WF_IR_TY_VOID, 0u, m15, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        const uint32_t sid = wf_trait_emit(env, WF_IR_OP_VEC_SCATTER, WF_IR_TY_VOID, 0u, p0, idx0, d0,
                                           wf_ir_vec_pack(WF_VEC_SCATTERDD, 0u), 0u, 0u);
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);

        if (op == WF_IR_OP_VEC_MASK)
        {
            WfTraitOutcome o15;
            WfTraitOutcome o0a;
            WfTraitOutcome o0b;
            wf_trait_run(env, mid, NULL, 0u, pat_a, pat_r1, pat_ro, &o15);
            fn->insts[mid].op0 = m0;
            wf_trait_run(env, mid, NULL, 0u, pat_a, pat_r1, pat_ro, &o0a);
            wf_trait_run(env, mid, NULL, 0u, pat_b, pat_r1, pat_ro, &o0b);
            obs->may_trap = !o15.ok || !o0a.ok || !o0b.ok;
            // Varying vec.mask's op0 changes the paired scatter's output despite vec.mask having no SSA result/users,
            // directly observing both op0 sensitivity and implicit state dependence (!PURE).
            obs->slot_affects[0] = !wf_trait_outcome_eq(&o15, &o0a);
            obs->frame_dep = obs->slot_affects[0];
            obs->writes_mem = memcmp(o0a.rw0, pat_a, 64u) != 0 || memcmp(o0a.rw1, pat_r1, 64u) != 0;
            obs->reads_mem = o0a.ok != o0b.ok || o0a.err != o0b.err || o0a.trace_count != o0b.trace_count;
            obs->pure = !obs->reads_mem && !obs->writes_mem && !obs->frame_dep;
            fn->insts[mid].op0 = m15;
            wf_trait_probe_tail_slots(env, mid, 1u, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        }
        else
        {
            WfTraitOutcome oa;
            WfTraitOutcome ob;
            wf_trait_run(env, sid, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
            wf_trait_run(env, sid, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
            obs->may_trap = !oa.ok || !ob.ok;
            obs->writes_mem = memcmp(oa.rw0, pat_a, 64u) != 0;
            obs->reads_mem = memcmp(oa.rw0, ob.rw0, 16u) != 0 || oa.ok != ob.ok;
            // Probe op0 (ptr: p0 vs p1), op1 (indices: idx0 vs idx1), op2 (data: d0 vs d1), and RODATA write trap.
            fn->insts[sid].op0 = p1;
            WfTraitOutcome op0_alt;
            wf_trait_run(env, sid, NULL, 0u, pat_a, pat_r1, pat_ro, &op0_alt);
            obs->slot_affects[0] = !wf_trait_outcome_eq(&oa, &op0_alt);
            fn->insts[sid].op0 = pro;
            WfTraitOutcome oro;
            wf_trait_run(env, sid, NULL, 0u, pat_a, pat_r1, pat_ro, &oro);
            if (!oro.ok && oro.err == WF_INTERP_ERR_RO_WRITE)
            {
                obs->writes_mem = true;
            }
            fn->insts[sid].op0 = p0;
            fn->insts[sid].op1 = idx1;
            WfTraitOutcome op1_alt;
            wf_trait_run(env, sid, NULL, 0u, pat_a, pat_r1, pat_ro, &op1_alt);
            obs->slot_affects[1] = !wf_trait_outcome_eq(&oa, &op1_alt);
            fn->insts[sid].op1 = idx0;
            fn->insts[sid].op2 = d1;
            WfTraitOutcome op2_alt;
            wf_trait_run(env, sid, NULL, 0u, pat_a, pat_r1, pat_ro, &op2_alt);
            obs->slot_affects[2] = !wf_trait_outcome_eq(&oa, &op2_alt);
            fn->insts[sid].op2 = d0;
            obs->pure = !obs->reads_mem && !obs->writes_mem;
        }
        obs->observed = true;
    }
    else if (op == WF_IR_OP_AGG_GET || op == WF_IR_OP_AGG_MAKE || op == WF_IR_OP_AGG_MAKE2)
    {
        wf_trait_probe_begin(env, WF_IR_TY_I64, false, true);
        WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
        fn->flags |= BUSTER_WF_IR_FN_HAS_AGG_OPS;
        const uint32_t c0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(11));
        const uint32_t c1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(29));
        const uint32_t c2 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(71));
        const uint32_t c1s = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(1));
        const uint32_t alt0 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x1111));
        const uint32_t alt1 = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(0x2222));
        uint32_t pid = 0u;
        uint32_t nops = 1u;
        uint32_t alt_op0 = c2;
        if (op == WF_IR_OP_AGG_GET)
        {
            const uint32_t a0 = wf_trait_emit(env, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, c0, c1,
                                              BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(16u, 0u), 0u, 0u);
            const uint32_t a1 = wf_trait_emit(env, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, c1, c0,
                                              BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(16u, 0u), 0u, 0u);
            pid = wf_trait_emit(env, WF_IR_OP_AGG_GET, WF_IR_TY_I64, 0u, a0, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 0u), 0u, 0u);
            (void)wf_trait_emit_ret(env, pid);
            alt_op0 = a1;
        }
        else if (op == WF_IR_OP_AGG_MAKE)
        {
            pid = wf_trait_emit(env, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, c0, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(8u, 0u), 0u, 0u);
            const uint32_t g = wf_trait_emit(env, WF_IR_OP_AGG_GET, WF_IR_TY_I64, 0u, pid, BUSTER_WF_IR_VAL_NONE,
                                             BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 0u), 0u, 0u);
            (void)wf_trait_emit_ret(env, g);
        }
        else
        {
            nops = 2u;
            pid = wf_trait_emit(env, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, c0, c1, BUSTER_WF_IR_VAL_NONE,
                                wf_ir_aux_pack(16u, 0u), 0u, 0u);
            const uint32_t g0 = wf_trait_emit(env, WF_IR_OP_AGG_GET, WF_IR_TY_I64, 0u, pid, BUSTER_WF_IR_VAL_NONE,
                                              BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 0u), 0u, 0u);
            const uint32_t g1 = wf_trait_emit(env, WF_IR_OP_AGG_GET, WF_IR_TY_I64, 0u, pid, BUSTER_WF_IR_VAL_NONE,
                                              BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(8u, 0u), 0u, 0u);
            const uint32_t hi2 = wf_trait_emit(env, WF_IR_OP_SHL, WF_IR_TY_I64, 0u, g1, c1s, BUSTER_WF_IR_VAL_NONE,
                                               0u, 0u, 0u);
            const uint32_t sum = wf_trait_emit(env, WF_IR_OP_ADD, WF_IR_TY_I64, 0u, g0, hi2, BUSTER_WF_IR_VAL_NONE,
                                               0u, 0u, 0u);
            (void)wf_trait_emit_ret(env, sum);
        }
        wf_trait_finish_single_bb(env);
        obs->verified = wf_trait_verify_current(env, wf_ir_op_names[op]);
        WfTraitOutcome oa;
        WfTraitOutcome ob;
        wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &oa);
        wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_b, pat_r1, pat_ro, &ob);
        obs->may_trap = !oa.ok || !ob.ok;
        obs->writes_mem = memcmp(oa.rw0, pat_a, 64u) != 0 || memcmp(oa.rw1, pat_r1, 64u) != 0;
        obs->reads_mem = oa.ok != ob.ok || oa.ret_u64 != ob.ret_u64 || oa.trace_count != ob.trace_count;
        const uint32_t orig_op0 = fn->insts[pid].op0;
        fn->insts[pid].op0 = alt_op0;
        WfTraitOutcome o0_alt;
        wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o0_alt);
        obs->slot_affects[0] = !wf_trait_outcome_eq(&oa, &o0_alt);
        fn->insts[pid].op0 = orig_op0;
        if (nops == 2u)
        {
            const uint32_t orig_op1 = fn->insts[pid].op1;
            fn->insts[pid].op1 = c2;
            WfTraitOutcome o1_alt;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &o1_alt);
            obs->slot_affects[1] = !wf_trait_outcome_eq(&oa, &o1_alt);
            fn->insts[pid].op0 = orig_op1;
            fn->insts[pid].op1 = orig_op0;
            WfTraitOutcome oswap;
            wf_trait_run(env, BUSTER_WF_IR_VAL_NONE, NULL, 0u, pat_a, pat_r1, pat_ro, &oswap);
            obs->commutative = wf_trait_outcome_eq(&oa, &oswap);
            fn->insts[pid].op0 = orig_op0;
            fn->insts[pid].op1 = orig_op1;
        }
        wf_trait_probe_tail_slots(env, pid, nops, alt0, alt1, NULL, 0u, pat_a, pat_r1, pat_ro, obs);
        obs->pure = !obs->reads_mem && !obs->writes_mem;
        obs->observed = true;
    }
}

// Conservative abstract IR contract traits that intentionally exceed what wf_opt_interp observes on bounded
// single-threaded, default-FENV inputs:
//   - FPTOSI / FPTOUI: WF_IR_TR_MAY_TRAP. C17 6.3.1.4p1 makes out-of-range/NaN float-to-int conversion undefined, and
//     unmasked FP environments or non-x86 targets may trap; under default masked x86-64 FENV (and host-independent
//     WfReal conversion), valid in-range conversions do not trap in wf_opt_interp.
//   - VA_START: WF_IR_TR_READS_MEMORY. Binds to the caller's variadic argument frame (System V register-save and
//     overflow-arg areas in memory); wf_opt_interp tracks varargs via frame metadata, so only WRITES_MEMORY and
//     implicit frame_dep are directly observed in the interpreter.
//   - INLINE_ASM: WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY. Empty-template compiler memory barrier; wf_opt_interp
//     models it as a no-op, so its memory-barrier traits (and resulting !PURE) are an abstract IR contract.
static uint32_t wf_trait_conservative_mask(uint8_t op)
{
    uint32_t mask = 0u;
    if (op == WF_IR_OP_FPTOSI || op == WF_IR_OP_FPTOUI)
    {
        mask = WF_IR_TR_MAY_TRAP;
    }
    else if (op == WF_IR_OP_VA_START)
    {
        mask = WF_IR_TR_READS_MEMORY;
    }
    else if (op == WF_IR_OP_INLINE_ASM)
    {
        mask = WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY;
    }
    return mask;
}

// Exhaustive dispatch over enum WfOptIrOp with no default: adding or renaming any opcode row triggers -Wswitch -Werror,
// and any unhandled opcode leaves obs->observed == false so wf_trait_match fails closed at runtime.
static void wf_trait_observe_op(WfTraitEnv* env, enum WfOptIrOp op, WfTraitObs* obs)
{
    switch (op)
    {
        case WF_IR_OP_ADD:
        case WF_IR_OP_SUB:
        case WF_IR_OP_MUL:
        case WF_IR_OP_SDIV:
        case WF_IR_OP_UDIV:
        case WF_IR_OP_SREM:
        case WF_IR_OP_UREM:
        case WF_IR_OP_SMULH:
        case WF_IR_OP_UMULH:
        case WF_IR_OP_AND:
        case WF_IR_OP_OR:
        case WF_IR_OP_XOR:
        case WF_IR_OP_SHL:
        case WF_IR_OP_LSHR:
        case WF_IR_OP_ASHR:
        case WF_IR_OP_NEG:
        case WF_IR_OP_NOT:
        case WF_IR_OP_I128_MAKE:
        case WF_IR_OP_I128_LO:
        case WF_IR_OP_I128_HI:
        case WF_IR_OP_FADD:
        case WF_IR_OP_FSUB:
        case WF_IR_OP_FMUL:
        case WF_IR_OP_FDIV:
        case WF_IR_OP_FNEG:
        case WF_IR_OP_FMA:
        case WF_IR_OP_ICMP:
        case WF_IR_OP_FCMP:
        case WF_IR_OP_SELECT:
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_SEXT:
        case WF_IR_OP_FPTRUNC:
        case WF_IR_OP_FPEXT:
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
        case WF_IR_OP_FPTOSI:
        case WF_IR_OP_FPTOUI:
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
        case WF_IR_OP_BITCAST:
        case WF_IR_OP_PTRADD:
        case WF_IR_OP_LOAD:
        case WF_IR_OP_STORE:
        case WF_IR_OP_MEMCPY:
        case WF_IR_OP_MEMMOVE:
        case WF_IR_OP_MEMSET:
        case WF_IR_OP_AGG_LOAD:
        case WF_IR_OP_AGG_STORE:
        case WF_IR_OP_ATOMIC_LOAD:
        case WF_IR_OP_ATOMIC_STORE:
        case WF_IR_OP_ATOMIC_RMW:
        case WF_IR_OP_ATOMIC_CAS:
        case WF_IR_OP_LOAD_ALIGNED_PAGE:
        case WF_IR_OP_VBROADCAST:
        case WF_IR_OP_VEXTRACT_LANE:
        case WF_IR_OP_VINSERT_LANE:
        case WF_IR_OP_X86_UN:
        case WF_IR_OP_X86_BIN:
        case WF_IR_OP_X86_SYS:
        case WF_IR_OP_VEC_UN:
        case WF_IR_OP_VEC_BIN:
        case WF_IR_OP_VEC_CMP:
        case WF_IR_OP_VEC_TER:
        case WF_IR_OP_VEC_LOAD:
        case WF_IR_OP_VEC_STORE:
        case WF_IR_OP_VEC_GATHER:
        {
            WfTraitAluSpec spec;
            if (wf_trait_get_alu_spec((uint8_t)op, &spec))
            {
                wf_trait_observe_alu(env, (uint8_t)op, &spec, obs);
            }
            break;
        }
        case WF_IR_OP_INVALID:
        case WF_IR_OP_NOP:
        case WF_IR_OP_PARAM:
        case WF_IR_OP_ICONST:
        case WF_IR_OP_FCONST:
        case WF_IR_OP_SYMADDR:
        case WF_IR_OP_BLOCKADDR:
        case WF_IR_OP_ALLOCA:
        case WF_IR_OP_UNDEF:
        case WF_IR_OP_PHI2:
        case WF_IR_OP_PHI:
        case WF_IR_OP_FENCE:
        case WF_IR_OP_CALL:
        case WF_IR_OP_CALL_IND:
        case WF_IR_OP_SYSCALL:
        case WF_IR_OP_INLINE_ASM:
        case WF_IR_OP_VA_START:
        case WF_IR_OP_VA_ARG:
        case WF_IR_OP_VA_COPY:
        case WF_IR_OP_VA_END:
        case WF_IR_OP_BR:
        case WF_IR_OP_COND_BR:
        case WF_IR_OP_BR_TABLE:
        case WF_IR_OP_INDIRECT_BR:
        case WF_IR_OP_RET:
        case WF_IR_OP_UNREACHABLE:
        case WF_IR_OP_SSA_READ:
        case WF_IR_OP_VEC_MASK:
        case WF_IR_OP_VEC_SCATTER:
        case WF_IR_OP_X86_NUL:
        case WF_IR_OP_AGG_GET:
        case WF_IR_OP_AGG_MAKE:
        case WF_IR_OP_AGG_MAKE2:
            wf_trait_observe_special(env, (uint8_t)op, obs);
            break;
        case WF_IR_OP_COUNT:
            break;
    }
}

static bool wf_trait_match(uint8_t op, const WfTraitObs* obs, uint8_t claimed_nops, uint32_t claimed_traits,
                           bool verbose)
{
    bool ok = true;
    const char* reason = NULL;
    const uint32_t cons = wf_trait_conservative_mask(op);
    const bool tr_pure = (claimed_traits & WF_IR_TR_PURE) != 0u;
    const bool tr_comm = (claimed_traits & WF_IR_TR_COMMUTATIVE) != 0u;
    const bool tr_trap = (claimed_traits & WF_IR_TR_MAY_TRAP) != 0u;
    const bool tr_read = (claimed_traits & WF_IR_TR_READS_MEMORY) != 0u;
    const bool tr_write = (claimed_traits & WF_IR_TR_WRITES_MEMORY) != 0u;
    const bool tr_use0 = (claimed_traits & WF_IR_TR_B2_USE0_EXTRA) != 0u;
    const bool tr_spec = (claimed_traits & WF_IR_TR_B2_SPECIAL_USES) != 0u;

    if (!obs->observed)
    {
        ok = false;
        reason = "opcode was not observed by trait harness (fail-closed)";
    }
    else if (!obs->verified)
    {
        ok = false;
        reason = "base probe did not verify";
    }
    else if (claimed_nops > 3u)
    {
        ok = false;
        reason = "operand count exceeds 3";
    }
    else if (obs->invalid_ir)
    {
        if (cons != 0u || claimed_nops != 0u || tr_pure || tr_comm || tr_trap || tr_read || tr_write)
        {
            ok = false;
            reason = "invalid/unfinalized opcode must have nops=0 and no execution traits";
        }
    }
    else if (((cons & WF_IR_TR_READS_MEMORY) != 0u && obs->reads_mem) ||
             ((cons & WF_IR_TR_WRITES_MEMORY) != 0u && obs->writes_mem) ||
             ((cons & WF_IR_TR_MAY_TRAP) != 0u && obs->may_trap))
    {
        ok = false;
        reason = "conservative contract duplicates directly observed interpreter behavior";
    }
    else if (op == WF_IR_OP_VA_START && !obs->frame_dep)
    {
        ok = false;
        reason = "va_start implicit frame dependency was not observed";
    }
    else if (op == WF_IR_OP_X86_NUL && (!obs->volatile_allowed || (claimed_traits & WF_IR_TR_VOLATILE) == 0u))
    {
        ok = false;
        reason = !obs->volatile_allowed ? "x86.nul volatile verifier/interp contract probe failed"
                                        : "x86.nul missing WF_IR_TR_VOLATILE trait";
    }
    else
    {
        // 1. Operand count against observed slot sensitivity.
        if (tr_use0)
        {
            if (claimed_nops != 0u || !obs->slot_optional0 || !obs->slot_affects[0] || obs->slot_affects[1] ||
                obs->slot_affects[2])
            {
                ok = false;
                reason = "optional-op0 operand count mismatch";
            }
        }
        else if (tr_spec)
        {
            if (claimed_nops != 0u || !obs->is_special_uses || obs->slot_affects[2])
            {
                ok = false;
                reason = "special-uses operand count mismatch";
            }
        }
        else
        {
            if (obs->slot_optional0 || obs->is_special_uses)
            {
                ok = false;
                reason = "special/optional operand encoding missing trait";
            }
            else if (obs->is_cfg_op12 && claimed_nops >= 2u)
            {
                ok = false;
                reason = "cfg-target op1/op2 counted as SSA operands";
            }
            for (uint32_t k = 0u; k < 3u && ok; k += 1u)
            {
                if (obs->is_cfg_op12 && k >= 1u)
                {
                    continue;
                }
                if (k < claimed_nops && !obs->slot_affects[k])
                {
                    ok = false;
                    reason = "operand inside claimed count never affected outcome";
                }
                else if (k >= claimed_nops && obs->slot_affects[k])
                {
                    ok = false;
                    reason = "operand past claimed count changed outcome";
                }
            }
        }
        // 2. Purity, memory reads/writes, may-trap, commutativity:
        //    Interpreter observations on bounded inputs are a soundness lower bound; any stricter trait must be
        //    declared explicitly in wf_trait_conservative_mask(op).
        const bool exp_read = obs->reads_mem || (cons & WF_IR_TR_READS_MEMORY) != 0u;
        const bool exp_write = obs->writes_mem || (cons & WF_IR_TR_WRITES_MEMORY) != 0u;
        const bool exp_trap = obs->may_trap || (cons & WF_IR_TR_MAY_TRAP) != 0u;
        const bool exp_pure = obs->pure && (cons & (WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY)) == 0u;
        const bool exp_comm = obs->commutative && claimed_nops == 2u;
        if (ok && tr_read != exp_read)
        {
            ok = false;
            reason = tr_read ? "READS_MEMORY set without interp observation or conservative contract"
                             : (obs->reads_mem ? "READS_MEMORY clear but interp read memory"
                                               : "READS_MEMORY clear against conservative contract");
        }
        if (ok && tr_write != exp_write)
        {
            ok = false;
            reason = tr_write ? "WRITES_MEMORY set without interp observation or conservative contract"
                              : (obs->writes_mem ? "WRITES_MEMORY clear but interp wrote memory"
                                                 : "WRITES_MEMORY clear against conservative contract");
        }
        if (ok && tr_trap != exp_trap)
        {
            ok = false;
            reason = tr_trap ? "MAY_TRAP set without interp trap or conservative contract"
                             : (obs->may_trap ? "MAY_TRAP clear but interp trapped"
                                              : "MAY_TRAP clear against conservative contract");
        }
        if (ok && tr_pure != exp_pure)
        {
            ok = false;
            reason = tr_pure ? "PURE set but interp/contract indicates side effect or frame dependence"
                             : "PURE clear without observed side effect, frame dependence, or contract";
        }
        if (ok && tr_comm != exp_comm)
        {
            ok = false;
            reason = tr_comm ? "COMMUTATIVE set but swapping operands changed outcome"
                             : "COMMUTATIVE clear but swapping operands never changed outcome";
        }
    }
    if (!ok && verbose)
    {
        fprintf(stderr, "FAIL [traits/%s]: %s (nops=%u traits=0x%x cons=0x%x)\n", wf_ir_op_names[op],
                reason != NULL ? reason : "mismatch", (unsigned)claimed_nops, (unsigned)claimed_traits, (unsigned)cons);
    }
    return ok;
}

static bool wf_trait_check_trace_events(WfTraitEnv* env)
{
    uint8_t pat_a[64];
    uint8_t pat_r1[64];
    uint8_t pat_ro[64];
    wf_trait_fill_pat(pat_a, 0x11u);
    wf_trait_fill_pat(pat_r1, 0x33u);
    wf_trait_fill_pat(pat_ro, 0x99u);
    static const struct
    {
        uint8_t op;
        uint8_t expected_kind;
    } cases[8] = {
        { WF_IR_OP_LOAD, WF_TRACE_VOLATILE_LOAD },
        { WF_IR_OP_STORE, WF_TRACE_VOLATILE_STORE },
        { WF_IR_OP_ATOMIC_LOAD, WF_TRACE_ATOMIC_LOAD },
        { WF_IR_OP_ATOMIC_STORE, WF_TRACE_ATOMIC_STORE },
        { WF_IR_OP_ATOMIC_RMW, WF_TRACE_ATOMIC_RMW },
        { WF_IR_OP_ATOMIC_CAS, WF_TRACE_ATOMIC_CAS },
        { WF_IR_OP_FENCE, WF_TRACE_FENCE },
        { WF_IR_OP_SYSCALL, WF_TRACE_SYSCALL },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        const uint8_t op = cases[i].op;
        wf_trait_probe_begin(env, WF_IR_TY_VOID, false, op != WF_IR_OP_SYSCALL);
        const uint32_t p = wf_trait_emit_symaddr(env, env->sym_rw0);
        const uint32_t v = wf_trait_emit_iconst(env, WF_IR_TY_I64, 5u);
        const uint32_t v2 = wf_trait_emit_iconst(env, WF_IR_TY_I64, 9u);
        uint32_t tid = 0u;
        if (op == WF_IR_OP_LOAD)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_I64, BUSTER_WF_IR_F_VOLATILE, p, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, 0u, wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_STORE)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE, p, v, BUSTER_WF_IR_VAL_NONE, 0u,
                                wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_ATOMIC_LOAD)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_I64, wf_ir_pack_mo(WF_IR_MO_SEQ_CST), p, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, 0u, wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_ATOMIC_STORE)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST), p, v, BUSTER_WF_IR_VAL_NONE,
                                0u, wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_ATOMIC_RMW)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_I64, wf_ir_pack_mo(WF_IR_MO_SEQ_CST), p, v, BUSTER_WF_IR_VAL_NONE,
                                WF_IR_RMW_ADD, wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_ATOMIC_CAS)
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_I64, wf_ir_pack_mo(WF_IR_MO_SEQ_CST), p, v, v2, 0u,
                                wf_ir_meta_pack(8u, 0u), 0u);
        }
        else if (op == WF_IR_OP_SYSCALL)
        {
            WfOptFunc* const fn = &env->mod.funcs[env->probe_fi];
            const uint32_t snum = wf_trait_emit_iconst(env, WF_IR_TY_I64, UINT64_C(4096));
            fn->call_args[0] = snum;
            fn->call_arg_count = 1u;
            fn->call_site_count = 1u;
            tid = wf_trait_emit(env, op, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(0u, 1u), 0u, 0u);
        }
        else
        {
            tid = wf_trait_emit(env, op, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST), BUSTER_WF_IR_VAL_NONE,
                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }
        (void)wf_trait_emit_ret(env, BUSTER_WF_IR_VAL_NONE);
        wf_trait_finish_single_bb(env);
        WfTraitOutcome o;
        wf_trait_run(env, tid, NULL, 0u, pat_a, pat_r1, pat_ro, &o);
        if (!o.ok || o.trace_count != 1u || o.trace_kinds[0] != cases[i].expected_kind)
        {
            fprintf(stderr, "FAIL [traits/trace/%s]: expected trace kind %u, got ok=%d count=%u kind=%u\n",
                    wf_ir_op_names[op], (unsigned)cases[i].expected_kind, o.ok ? 1 : 0, (unsigned)o.trace_count,
                    (unsigned)o.trace_kinds[0]);
            ok = false;
        }
    }
    return ok;
}

static bool test_opcode_traits_against_interp(void)
{
    printf("  [25/25] Generated opcode traits vs wf_opt_interp + planted wrong traits (#5679)...\n");
    bool ok = false;
    WfTraitEnv* const env = (WfTraitEnv*)calloc(1u, sizeof(WfTraitEnv));
    if (env != NULL && wf_trait_env_open(env))
    {
        ok = true;
        WfTraitObs obs_tbl[WF_IR_OP_COUNT];
        memset(obs_tbl, 0, sizeof(obs_tbl));
        uint32_t observed_cnt = 0u;
        uint32_t exact_obs_cnt = 0u;
        uint32_t conservative_cnt = 0u;
        for (uint32_t op = 0u; op < (uint32_t)WF_IR_OP_COUNT; op += 1u)
        {
            wf_trait_observe_op(env, (enum WfOptIrOp)op, &obs_tbl[op]);
            if (obs_tbl[op].observed)
            {
                observed_cnt += 1u;
            }
            if (wf_trait_conservative_mask((uint8_t)op) != 0u)
            {
                conservative_cnt += 1u;
            }
            else
            {
                exact_obs_cnt += 1u;
            }
            if (!wf_trait_match((uint8_t)op, &obs_tbl[op], wf_ir_op_operand_count_tbl[op], wf_ir_op_traits[op], true))
            {
                ok = false;
            }
        }
        if (observed_cnt != (uint32_t)WF_IR_OP_COUNT)
        {
            fprintf(stderr, "FAIL [traits]: only %u/%u opcodes observed (fail-closed)\n", observed_cnt,
                    (unsigned)WF_IR_OP_COUNT);
            ok = false;
        }
        ok = wf_trait_check_trace_events(env) && ok;

        // Negative self-test 1: unobserved opcodes must fail closed for every opcode row.
        WfTraitObs unobserved;
        memset(&unobserved, 0, sizeof(unobserved));
        uint32_t unobs_caught = 0u;
        for (uint32_t op = 0u; op < (uint32_t)WF_IR_OP_COUNT; op += 1u)
        {
            if (!wf_trait_match((uint8_t)op, &unobserved, wf_ir_op_operand_count_tbl[op], wf_ir_op_traits[op], false))
            {
                unobs_caught += 1u;
            }
            else
            {
                fprintf(stderr, "FAIL [traits/fail_closed/%s]: unobserved opcode was not rejected\n",
                        wf_ir_op_names[op]);
                ok = false;
            }
        }

        // Negative self-test 2: every single planted wrong trait or operand count across all opcodes must fail.
        static const uint32_t mut_bits[5] = {
            WF_IR_TR_PURE,
            WF_IR_TR_READS_MEMORY,
            WF_IR_TR_WRITES_MEMORY,
            WF_IR_TR_MAY_TRAP,
            WF_IR_TR_COMMUTATIVE,
        };
        uint32_t planted = 0u;
        uint32_t caught = 0u;
        for (uint32_t op = 0u; op < (uint32_t)WF_IR_OP_COUNT; op += 1u)
        {
            const uint8_t nops = wf_ir_op_operand_count_tbl[op];
            const uint32_t tr = wf_ir_op_traits[op];
            if (nops > 0u)
            {
                planted += 1u;
                if (!wf_trait_match((uint8_t)op, &obs_tbl[op], (uint8_t)(nops - 1u), tr, false))
                {
                    caught += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [traits/planted/%s]: nops-1 (%u) was not caught\n", wf_ir_op_names[op],
                            (unsigned)(nops - 1u));
                    ok = false;
                }
            }
            if (nops < 3u)
            {
                planted += 1u;
                if (!wf_trait_match((uint8_t)op, &obs_tbl[op], (uint8_t)(nops + 1u), tr, false))
                {
                    caught += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [traits/planted/%s]: nops+1 (%u) was not caught\n", wf_ir_op_names[op],
                            (unsigned)(nops + 1u));
                    ok = false;
                }
            }
            for (uint32_t b = 0u; b < 5u; b += 1u)
            {
                planted += 1u;
                if (!wf_trait_match((uint8_t)op, &obs_tbl[op], nops, tr ^ mut_bits[b], false))
                {
                    caught += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [traits/planted/%s]: toggled trait bit 0x%x was not caught\n",
                            wf_ir_op_names[op], (unsigned)mut_bits[b]);
                    ok = false;
                }
            }
            if (op == WF_IR_OP_X86_NUL)
            {
                planted += 1u;
                if (!wf_trait_match((uint8_t)op, &obs_tbl[op], nops, tr ^ WF_IR_TR_VOLATILE, false))
                {
                    caught += 1u;
                }
                else
                {
                    fprintf(stderr, "FAIL [traits/planted/%s]: toggled WF_IR_TR_VOLATILE was not caught\n",
                            wf_ir_op_names[op]);
                    ok = false;
                }
            }
        }
        if (ok)
        {
            printf("  [opcode_traits_interp] PASS (%u/%u opcodes observed: %u direct-interp + %u conservative-contract, "
                   "%u/%u planted wrong traits caught, %u/%u fail-closed unobserved caught)\n",
                   observed_cnt, (unsigned)WF_IR_OP_COUNT, exact_obs_cnt, conservative_cnt, caught, planted,
                   unobs_caught, (unsigned)WF_IR_OP_COUNT);
        }
        wf_trait_env_close(env);
    }
    free(env);
    return ok;
}

static bool test_agg_get_make(void)
{
    bool ok = true;
    const char* const src =
        "fn @swap_pair(agg 16) -> agg 16 [auto] {\n"
        "bb0:\n"
        "  %0:agg = param 0 size 16 abi 5\n"
        "  %1:i64 = agg.get %0, 0\n"
        "  %2:i64 = agg.get %0, 8\n"
        "  %3:i64 = iconst 7\n"
        "  %4:i64 = add.wrap %1, %3\n"
        "  %5:agg = agg.make2 %2, %4 size 16\n"
        "  ret %5 abi 5\n"
        "}\n"
        "fn @pad_tail(agg 16) -> agg 16 [auto] {\n"
        "bb0:\n"
        "  %0:agg = param 0 size 16 abi 10\n"
        "  %1:i64 = agg.get %0, 8\n"
        "  %2:i64 = iconst 3\n"
        "  %3:i64 = mul.wrap %1, %2\n"
        "  %4:agg = agg.make %3 off 8 size 16\n"
        "  ret %4 abi 10\n"
        "}\n"
        "fn @sub8_three(agg 3) -> i32 [auto] {\n"
        "bb0:\n"
        "  %0:agg = param 0 size 3 abi 4\n"
        "  %1:i32 = agg.get %0, 0\n"
        "  %2:i32 = iconst 0x00ffffff\n"
        "  %3:i32 = and %1, %2\n"
        "  ret %3\n"
        "}\n"
        "fn @entry() -> i64 [auto] {\n"
        "bb0:\n"
        "  %0:i64 = iconst 10\n"
        "  %1:i64 = iconst 20\n"
        "  %2:agg = agg.make2 %0, %1 size 16\n"
        "  %3:agg = call @swap_pair(%2) abi 16:5, 16:5\n"
        "  %4:i64 = agg.get %3, 0\n"
        "  %5:i64 = agg.get %3, 8\n"
        "  %6:agg = agg.make %5 off 8 size 16\n"
        "  %7:agg = call @pad_tail(%6) abi 16:10, 16:10\n"
        "  %8:i64 = agg.get %7, 8\n"
        "  %9:i32 = iconst 0x123456\n"
        "  %10:agg = agg.make %9 size 3\n"
        "  %11:i32 = call @sub8_three(%10) abi 3:4\n"
        "  %12:i64 = zext %11\n"
        "  %13:i64 = add.wrap %4, %8\n"
        "  %14:i64 = add.wrap %13, %12\n"
        "  ret %14\n"
        "}\n";
    WfOptModule m0;
    WfOptModule m1;
    WfOptModule m2;
    WfOptIrArena vs;
    char* text1 = (char*)calloc(1u, 65536u);
    char* text2 = (char*)calloc(1u, 65536u);
    uint8_t* bin = (uint8_t*)calloc(1u, 65536u);
    if (text1 != NULL && text2 != NULL && bin != NULL &&
        wf_opt_mod_init(&m0, UINT64_C(16) << 20) && wf_opt_mod_init(&m1, UINT64_C(16) << 20) &&
        wf_opt_mod_init(&m2, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20))
    {
        char perr[256];
        size_t l1 = 0u;
        size_t l2 = 0u;
        size_t blen = 0u;
        WfOptInterpResult ir;
        memset(&ir, 0, sizeof(ir));
        const bool parsed = wf_opt_parse_ir(src, strlen(src), &m0, perr, sizeof(perr));
        const bool v0 = parsed && wf_opt_verify_module(&vs, &m0).ok;
        const bool p1 = v0 && wf_opt_print_ir(&m0, text1, 65536u, &l1);
        const bool rt_text = p1 && wf_opt_parse_ir(text1, l1, &m1, perr, sizeof(perr)) &&
                             wf_opt_verify_module(&vs, &m1).ok && wf_opt_print_ir(&m1, text2, 65536u, &l2) &&
                             l1 == l2 && memcmp(text1, text2, l1) == 0;
        const bool rt_bin = v0 && wf_opt_dump_bin(&m0, bin, 65536u, &blen) &&
                            wf_opt_load_bin(bin, blen, &m2, perr, sizeof(perr)) &&
                            wf_opt_verify_module(&vs, &m2).ok && wf_opt_print_ir(&m2, text2, 65536u, &l2) &&
                            l1 == l2 && memcmp(text1, text2, l1) == 0;
        const bool ran = rt_bin && wf_opt_interp_run(&m2, "entry", NULL, 0u, UINT64_C(200000), &ir) &&
                         ir.ok && ir.ret_u64 == UINT64_C(20 + 51 + 0x123456);
        if (!ran)
        {
            fprintf(stderr, "  FAIL [agg_get_make]: parsed=%d v0=%d rt_text=%d rt_bin=%d ok=%d got=0x%llx err=%s\n",
                    parsed ? 1 : 0, v0 ? 1 : 0, rt_text ? 1 : 0, rt_bin ? 1 : 0, ir.ok ? 1 : 0,
                    (unsigned long long)ir.ret_u64, ir.msg);
            ok = false;
        }
        wf_opt_interp_result_destroy(&ir);
        wf_opt_ir_arena_destroy(&vs);
        wf_opt_mod_destroy(&m2);
        wf_opt_mod_destroy(&m1);
        wf_opt_mod_destroy(&m0);
    }
    else
    {
        ok = false;
    }
    free(bin);
    free(text2);
    free(text1);
    static const struct
    {
        const char* name;
        const char* ir;
        uint8_t err;
    } bad[] = {
        { "agg_get_undef",
          "fn @f() -> i64 [auto] {\nbb0:\n  %0:agg = undef\n  %1:i64 = agg.get %0, 0\n  ret %1\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_get_oob",
          "fn @f(agg 8) -> i64 [auto] {\nbb0:\n  %0:agg = param 0 size 8 abi 4\n  %1:i64 = agg.get %0, 8\n  ret %1\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_get_unaligned_over",
          "fn @f(agg 8) -> i64 [auto] {\nbb0:\n  %0:agg = param 0 size 8 abi 4\n  %1:i64 = agg.get %0, 4\n  ret %1\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_get_mask",
          "fn @f(agg 8) -> void [auto, x86-64-v4] {\nbb0:\n  %0:agg = param 0 size 8 abi 4\n  %1:k8 = agg.get %0, 0\n  ret\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_make_zero",
          "fn @f(i64) -> void [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:agg = agg.make %0 size 0\n  ret\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_make_bad_off",
          "fn @f(i64) -> void [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:agg = agg.make %0 off 4 size 16\n  ret\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_make2_small",
          "fn @f(i64, i64) -> void [auto] {\nbb0:\n  %0:i64 = param 0\n  %1:i64 = param 1\n  %2:agg = agg.make2 %0, %1 size 8\n  ret\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
        { "agg_make2_vec",
          "fn @f(v128, i64) -> void [auto] {\nbb0:\n  %0:v128 = param 0\n  %1:i64 = param 1\n  %2:agg = agg.make2 %0, %1 size 16\n  ret\n}\n",
          WF_VERIFY_ERR_TYPE_MISMATCH },
    };
    for (uint32_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i += 1u)
    {
        ok = wf_test_expect_verify_err(bad[i].name, bad[i].ir, bad[i].err) && ok;
    }
    if (ok)
    {
        printf("  [agg_get_make] PASS (text+binary roundtrip, interp, %u malformed forms refused)\n",
               (uint32_t)(sizeof(bad) / sizeof(bad[0])));
    }
    return ok;
}

static bool test_promote_pass(void)
{
    bool ok = true;
    static const struct
    {
        const char* name;
        const char* ir;
        uint64_t want;
        uint32_t want_allocas;
    } cases[] = {
        { "pun_f32_i32_5759",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:f32 = fconst 0x40490fdb\n"
          "  %1:ptr = alloca size 4 align 4\n"
          "  store %1, %0 align 4 alias 0\n"
          "  %2:i32 = load %1 align 4 alias 0\n"
          "  %3:i64 = zext %2\n  ret %3\n}\n",
          UINT64_C(0x40490fdb), 0u },
        { "partial_overlap_kept",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 0x1122334455667788\n"
          "  store %0, %1 align 8 alias 0\n"
          "  %2:i32 = load %0 align 4 alias 0\n"
          "  %3:i64 = zext %2\n  ret %3\n}\n",
          UINT64_C(0x55667788), 1u },
        { "volatile_kept",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 99\n"
          "  store.volatile %0, %1 align 8 alias 0\n"
          "  %2:i64 = load.volatile %0 align 8 alias 0\n"
          "  ret %2\n}\n",
          UINT64_C(99), 1u },
        { "scalar_only_ptr_bitcast_kept",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 0x123456789abcdef0\n"
          "  store %0, %1 align 8 alias 0\n"
          "  %3:ptr = bitcast %0\n"
          "  %4:i64 = load %3 align 8 alias 0\n"
          "  ret %4\n}\n",
          UINT64_C(0x123456789abcdef0), 1u },
        { "scalar_only_multi_bb_scalar",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 10\n"
          "  store %0, %1 align 8 alias 0\n"
          "  %3:i64 = iconst 0\n"
          "  br bb1\n"
          "bb1:\n"
          "  %5:i64 = phi2 %3, %11\n"
          "  %6:i64 = load %0 align 8 alias 0\n"
          "  %7:i64 = iconst 3\n"
          "  %8:i64 = add.wrap %6, %7\n"
          "  store %0, %8 align 8 alias 0\n"
          "  %10:i64 = iconst 1\n"
          "  %11:i64 = add.wrap %5, %10\n"
          "  %12:i64 = iconst 4\n"
          "  %13:i1 = icmp ult %11, %12\n"
          "  cond_br %13, bb1, bb2\n"
          "bb2:\n"
          "  %15:i64 = load %0 align 8 alias 0\n"
          "  ret %15\n}\n",
          UINT64_C(22), 0u },
        { "scalar_only_i128_v128_pun_kept",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 16 align 16\n"
          "  %1:i64 = iconst 0x0102030405060708\n"
          "  %2:i64 = iconst 0x1112131415161718\n"
          "  %3:i128 = i128.make %1, %2\n"
          "  store %0, %3 align 16 alias 0\n"
          "  %5:v128 = load %0 align 16 alias 0\n"
          "  %6:ptr = alloca size 16 align 16\n"
          "  store %6, %5 align 16 alias 0\n"
          "  %8:i64 = load %6 align 8 alias 0\n"
          "  ret %8\n}\n",
          UINT64_C(0x0102030405060708), 2u },
        { "pun_ptr_f64_via_i64",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 0x0000123456789abc\n"
          "  %2:ptr = inttoptr %1\n"
          "  store %0, %2 align 8 alias 0\n"
          "  %4:f64 = load %0 align 8 alias 0\n"
          "  %5:ptr = alloca size 8 align 8\n"
          "  store %5, %4 align 8 alias 0\n"
          "  %7:ptr = load %5 align 8 alias 0\n"
          "  %8:i64 = ptrtoint %7\n"
          "  ret %8\n}\n",
          UINT64_C(0x0000123456789abc), 0u },
        { "dom_def_cross_bb_diamond",
          "fn @entry() -> i64 [auto] {\nbb0:\n"
          "  %0:ptr = alloca size 8 align 8\n"
          "  %1:i64 = iconst 1\n"
          "  %2:i64 = iconst 0\n"
          "  %3:i1 = icmp ne %1, %2\n"
          "  br bb1\n"
          "bb1:\n"
          "  %5:i64 = iconst 42\n"
          "  store %0, %5 align 8 alias 0\n"
          "  cond_br %3, bb2, bb3\n"
          "bb2:\n"
          "  %8:i64 = load %0 align 8 alias 0\n"
          "  %9:i64 = iconst 10\n"
          "  %10:i64 = add.wrap %8, %9\n"
          "  ret %10\n"
          "bb3:\n"
          "  %12:i64 = load %0 align 8 alias 0\n"
          "  ret %12\n}\n",
          UINT64_C(52), 0u },
    };
    for (uint32_t c = 0u; c < sizeof(cases) / sizeof(cases[0]); c += 1u)
    {
        WfOptModule mod;
        WfOptIrArena vs;
        WfOptIrArena ps;
        if (wf_opt_mod_init(&mod, UINT64_C(16) << 20) && wf_opt_ir_arena_init(&vs, UINT64_C(4) << 20) &&
            wf_opt_ir_arena_init(&ps, UINT64_C(4) << 20))
        {
            char perr[256];
            WfOptInterpResult before;
            WfOptInterpResult after;
            memset(&before, 0, sizeof(before));
            memset(&after, 0, sizeof(after));
            const bool parsed = wf_opt_parse_ir(cases[c].ir, strlen(cases[c].ir), &mod, perr, sizeof(perr));
            const bool v_pre = parsed && wf_opt_verify_module(&vs, &mod).ok;
            const bool r_pre = v_pre && wf_opt_interp_run(&mod, "entry", NULL, 0u, UINT64_C(200000), &before) &&
                               before.ok && before.ret_u64 == cases[c].want;
            for (uint32_t fi = 0u; fi < mod.func_count && r_pre; fi += 1u)
            {
                (void)wf_opt_promote_func(&mod, &mod.funcs[fi], &ps, NULL);
            }
            const WfOptVerifyResult vr = r_pre ? wf_opt_verify_module(&vs, &mod) : (WfOptVerifyResult){ 0 };
            const bool r_post = vr.ok && wf_opt_interp_run(&mod, "entry", NULL, 0u, UINT64_C(200000), &after) &&
                                after.ok && after.ret_u64 == cases[c].want;
            uint32_t allocas = 0u;
            for (uint32_t fi = 0u; fi < mod.func_count && r_post; fi += 1u)
            {
                for (uint32_t i = 0u; i < mod.funcs[fi].inst_count; i += 1u)
                {
                    allocas += mod.funcs[fi].insts[i].op == WF_IR_OP_ALLOCA ? 1u : 0u;
                }
            }
            if (!r_post || allocas != cases[c].want_allocas)
            {
                fprintf(stderr, "  FAIL [promote/%s]: pre=%d v_post=%d(%s) post=%d got=0x%llx want=0x%llx allocas=%u want_allocas=%u\n",
                        cases[c].name, r_pre ? 1 : 0, vr.ok ? 1 : 0, vr.msg, r_post ? 1 : 0,
                        (unsigned long long)after.ret_u64, (unsigned long long)cases[c].want,
                        allocas, cases[c].want_allocas);
                ok = false;
            }
            wf_opt_interp_result_destroy(&after);
            wf_opt_interp_result_destroy(&before);
            wf_opt_ir_arena_destroy(&ps);
            wf_opt_ir_arena_destroy(&vs);
            wf_opt_mod_destroy(&mod);
        }
        else
        {
            ok = false;
        }
    }
    if (ok)
    {
        printf("  [promote_pass] PASS (%u cases: promoted IR verifies, matches pre-pass interp, expected allocas remain)\n",
               (uint32_t)(sizeof(cases) / sizeof(cases[0])));
    }
    return ok;
}

static bool wf_opt_ir_test_run(void)
{
    printf("=== Wavefront M1a Opt-2.1 (#5523) & Opt-3 (#5524) Test Suite ===\n");
    bool ok = true;
    ok = test_ir_roundtrip_and_binary() && ok;
    ok = test_text_tables() && ok;
    ok = test_binary_version() && ok;
    ok = test_function_features() && ok;
    ok = test_opcode_row_consumers() && ok;
    ok = test_ssa_builder_2tier_and_4337_irreducible() && ok;
    ok = test_verifier_negative_suite() && ok;
    ok = test_copy_pieces() && ok;
    ok = test_interp_indirect_call_signature() && ok;
    ok = test_linear_complexity_guards() && ok;
    ok = test_interp_scalar_int_and_i128() && ok;
    ok = test_interp_fp_f32_f64_f80() && ok;
    ok = test_interp_x87() && ok;
    ok = test_interp_jump_table_and_computed_goto() && ok;
    ok = test_interp_aggregates_and_variadics() && ok;
    ok = test_interp_volatile_and_atomics_trace() && ok;
    ok = test_interp_t3_mapped_page_and_bounds() && ok;
    ok = test_interp_libc_allowlist_and_refusal() && ok;
    ok = test_interp_definedness_5568() && ok;
    ok = test_vector_operations() && ok;
    ok = test_vector_arithmetic() && ok;
    ok = test_agg_get_make() && ok;
    ok = test_promote_pass() && ok;
    ok = test_c_op_family_opt1_integration() && ok;
    ok = test_arena_dirty_top_and_reuse() && ok;
    ok = test_passes_without_room() && ok;
    ok = test_hoist_ranges() && ok;
    ok = test_table_growth() && ok;
    ok = test_opcode_traits_against_interp() && ok;
    if (ok)
    {
        printf("=== Wavefront M1a (#5523 Opt-2.1 + #5524 Opt-3.1/3.2): ALL 29 TEST GROUPS PASS ===\n");
    }
    else
    {
        fprintf(stderr, "=== Wavefront M1a (#5523/#5524): FAILED ===\n");
    }
    return ok;
}
